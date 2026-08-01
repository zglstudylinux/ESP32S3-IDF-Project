# 08_SPI_LCD 驱动原理与代码详解（ST7789 + ESP32-S3）

> 面向新手的 SPI LCD 入门教程。本文档配合 `08_SPI_LCD` 工程阅读，把"为什么这样写"讲清楚。

---

## 0. 30 秒明白版（TL;DR）

本工程用 **ESP32-S3** 通过 **SPI 接口** 驱动一块 **ST7789** 控制器的小尺寸 TFT LCD（320×240，RGB565）。
点亮屏幕只需要 3 件事：

```c
lcd_dev_t lcd;          // 1. 定义一个设备句柄
lcd_init(&lcd);         // 2. 初始化 SPI 总线 + ST7789 驱动 + 打开背光
lcd_fill_color(&lcd, COLOR_RED);  // 3. 填色（红/绿/蓝 循环）
```

底层的"魔法"全部封装在 `components/lcd_set/lcd_set.c` 这一个文件里（约 80 行），其余都是 ESP-IDF 现成的组件。

---

## 1. 硬件原理

### 1.1 LCD 是怎么显示图像的？

一块 TFT LCD 屏幕的核心是 **像素矩阵**：

- 一块 **320×240 = 76,800 个像素** 排成 240 行 × 320 列
- 每个像素由 **RGB 三色子像素** 组成，靠液晶分子旋转控制背光透过来呈现颜色
- 屏幕内部有一颗 **驱动 IC**（本工程是 ST7789），负责：
  - 接收 MCU 发来的"在某位置画某种颜色"
  - 把数据存进内置 GRAM（图形 RAM）
  - 按行扫描刷新到液晶面板上

所以 MCU 其实**不需要持续送数据**——把一帧画好塞给 ST7789 即可，刷新由 ST7789 自己完成。

### 1.2 ST7789 是什么？

**ST7789V** 是 Sitronix 推出的一颗常用小尺寸 TFT 驱动 IC：

- 最高支持 **240×320** 像素
- 接口类型：SPI（4 线最常用）、8080 并口、RGB
- 内置 **GRAM**（约 240×320×18bit = 172,800 字节）
- 自带初始化命令序列（接通电源后需要按特定流程发命令才能工作）

### 1.3 SPI 通信与 DC 引脚

SPI 全双工串行通信，需要 **SCK（时钟）+ MOSI（主出从入）**。本工程里多了两个关键控制线：

| 引脚 | 含义 | 作用 |
|---|---|---|
| **CS** (Chip Select) | 片选 | 拉低选中 ST7789；本工程用 GPIO 控制 |
| **DC** (Data/Command) | 数据/命令选择 | 0=命令，1=数据（SPI 同一根 MOSI 线，先发命令告诉 ST7789 "接下来是什么含义"，再发数据） |

**为什么需要 DC？**
因为 SPI 只负责传字节流，自己不区分"这个字节是命令还是数据"。所以每次传输前，MCU 先拉低 DC 发命令字节（告诉 ST7789 做什么），再拉高 DC 发数据字节（告诉 ST7789 具体内容）。这个切换由 `esp_lcd_panel_io` 帮我们做了。

### 1.4 引脚接线表

| ESP32-S3 引脚 | LCD 引脚 | 说明 |
|---|---|---|
| GPIO12 (SCK) | SCL | SPI 时钟 |
| GPIO11 (MOSI) | SDA | SPI 数据 |
| GPIO13 (MISO) | (未用) | ST7789 单向通信，预留 |
| GPIO10 (CS) | CS | 片选 |
| GPIO9 (DC) | DC | 数据/命令 |
| GPIO14 (LED) | BLK | 背光开关 |
| NC (未接) | RST | 复位（用 ST7789 上电自复位） |

> 本工程里 RST 引脚设为 `GPIO_NUM_NC`，意思是"不复位"。ST7789 上电会自动复位，所以可以省掉一根线。

### 1.5 RGB565 颜色格式

LCD 屏幕每个像素用 16 bit = 2 字节表示颜色：

```
bit 15-11 (5 bit)  R (红)
bit 10-5  (6 bit)  G (绿)  ← 人眼对绿色最敏感，分辨率最高
bit 4-0   (5 bit)  B (蓝)
```

| 颜色 | RGB565 十六进制 |
|---|---|
| 纯红 | `0xF800` |
| 纯绿 | `0x07E0` |
| 纯蓝 | `0x001F` |
| 白 | `0xFFFF` |
| 黑 | `0x0000` |

`main/8.SPI_LCD.c` 里宏定义了这 5 个常用颜色。

---

## 2. 软件分层框架

ESP-IDF 把 LCD 驱动拆成 **4 层**，每层职责清晰。理解这张图后，看任何 LCD 代码都不慌：

```mermaid
flowchart TB
    A["应用层<br/>main/app_main()<br/>调用 lcd_fill_color()"]
    B["封装层 components/lcd_set<br/>lcd_init / lcd_fill_color / lcd_flush"]
    C["驱动层 esp_lcd_panel_drv<br/>esp_lcd_new_panel_st7789 + 面板 ops<br/>(reset/init/swap_xy/draw_bitmap ...)"]
    D["接口层 esp_lcd_panel_io<br/>esp_lcd_new_panel_io_spi<br/>(处理 DC/CS 切换 + 事务队列)"]
    E["总线层 driver/spi_master<br/>spi_bus_initialize<br/>(SPI2 控制器驱动)"]
    F["硬件 GPIO + SPI 控制器<br/>→ ST7789"]
    A --> B --> C --> D --> E --> F
```

**每一层的职责：**

| 层 | 头文件 | 职责 |
|---|---|---|
| 应用层 | `main/8.SPI_LCD.c` | 用户逻辑（你要显示什么） |
| 封装层 | `components/lcd_set/*` | 项目级 API（封装初始化、绘图） |
| 驱动层 | `esp_lcd_panel_*` | 不同 IC 的命令序列、方向控制 |
| 接口层 | `esp_lcd_panel_io_*` | SPI/并口/I2C 不同总线的适配 |
| 总线层 | `driver/spi_master` | ESP32 硬件 SPI 控制器的通用驱动 |

> **核心思想**：换屏只换"驱动层"（如 ST7789 → ILI9341）；换总线只换"接口层"（SPI → I2C）。这就是 ESP-IDF 把 LCD 拆这么细的原因。

### 初始化时序图（时序角度）

```mermaid
sequenceDiagram
    participant App as app_main()
    participant Lcd as lcd_init()
    participant Spi as SPI2 驱动
    participant IO as panel_io
    participant Pnl as ST7789 面板
    participant BL as 背光 GPIO

    App->>Lcd: lcd_init(&lcd_dev)
    Lcd->>Spi: spi_bus_initialize(SPI2_HOST,...)
    Spi-->>Lcd: ok (总线就绪)
    Lcd->>IO: esp_lcd_new_panel_io_spi()
    IO-->>Lcd: io_handle (DC/CS 自动切换)
    Lcd->>Pnl: esp_lcd_new_panel_st7789()
    Pnl-->>Lcd: panel_handle
    Lcd->>Pnl: reset() + init() + swap_xy(true)
    Pnl->>Pnl: 内部发送几十条 init 命令
    Lcd->>Pnl: disp_on_off(true)
    Lcd->>BL: gpio_set_level(LED, 1)
    BL-->>Lcd: 背光亮起
    Lcd-->>App: 完成，lcd_dev->panel 可用
```

---

## 3. 工程结构

```
08_SPI_LCD/
├── CMakeLists.txt                    # 项目顶层（指定 IDF）
├── sdkconfig.defaults                # 默认配置：目标芯片 esp32s3
├── main/
│   ├── CMakeLists.txt                # 主组件（依赖 lcd_set）
│   └── 8.SPI_LCD.c                   # 主程序：循环填充三色
├── components/
│   ├── lcd_set/                      # ← 本文档重点
│   │   ├── CMakeLists.txt            # 声明依赖 esp_lcd + spi + gpio
│   │   ├── include/lcd_set.h         # 公共 API + 引脚宏
│   │   └── lcd_set.c                 # 初始化 + 绘图函数
│   ├── rgb_set/, key_set/, ...       # 其它外设组件（本例程未用）
└── docs/
    └── LCD_DRIVER_GUIDE.md           # 本文档
```

### 三个 `CMakeLists.txt` 各管什么？

| 文件 | 内容 | 作用 |
|---|---|---|
| 顶层 `CMakeLists.txt` | `project(08_SPI_LCD)` | 启动 ESP-IDF 构建系统 |
| `main/CMakeLists.txt` | `REQUIRES lcd_set` | 让 main 能 `#include "lcd_set.h"` |
| `components/lcd_set/CMakeLists.txt` | `REQUIRES esp_lcd esp_driver_spi esp_driver_gpio` | 让 lcd_set 能用 ESP-IDF 的 LCD/SPI/GPIO API |

---

## 4. 引脚与常量定义（来自 `lcd_set.h`）

```c
// === LCD 引脚定义 ===
#define LCD_SCK_PIN     GPIO_NUM_12   // SPI 时钟
#define LCD_MOSI_PIN    GPIO_NUM_11   // SPI 主出从入（数据）
#define LCD_MISO_PIN    GPIO_NUM_13   // SPI 主入从出（本屏未用，预留）
#define LCD_CS_PIN      GPIO_NUM_10   // 片选
#define LCD_DC_PIN      GPIO_NUM_9    // 数据/命令切换
#define LCD_LED_PIN     GPIO_NUM_14   // 背光
#define LCD_RST_PIN     GPIO_NUM_NC   // 复位（不接，用上电自复位）

// === 分辨率 ===
#define LCD_WIDTH       320
#define LCD_HEIGHT      240
```

**LCD 设备句柄**——一个简单 struct 包住面板句柄：

```c
typedef struct {
    esp_lcd_panel_handle_t panel;   // 面板句柄（所有操作都通过它）
} lcd_dev_t;
```

> **为什么用 struct 而不是直接传 `esp_lcd_panel_handle_t`？**
> 将来想加 SPI 总线句柄、io 句柄、互斥锁、背光亮度等级，都可以塞进这个 struct 不影响 API。

### 公共 API

| 函数 | 作用 |
|---|---|
| `lcd_init(lcd_dev_t *)` | 初始化 SPI 总线 + ST7789 + 背光 |
| `lcd_flush(dev, x1, y1, x2, y2, data)` | 画一个矩形区域（**已对齐 LVGL 的 flush_cb 签名**） |
| `lcd_fill_color(dev, color)` | 整屏填充单一颜色（演示用） |

---

## 5. 初始化流程详解（**核心章节**）

打开 `components/lcd_set/lcd_set.c`，看 `lcd_init()` 的 7 大步骤：

```mermaid
flowchart TD
    S0["开始 lcd_init"]
    S1["① spi_bus_config_t 构造<br/>(SCK/MOSI/MISO/max_transfer_sz)"]
    S2["② spi_bus_initialize SPI2_HOST<br/>+ SPI_DMA_CH_AUTO"]
    S3["③ esp_lcd_panel_io_spi_config_t 构造<br/>(DC/CS/PCLK 40MHz/cmd=8bit/trans_queue=10)"]
    S4["④ esp_lcd_new_panel_io_spi → io_handle"]
    S5["⑤ esp_lcd_panel_dev_config_t<br/>(reset=RST_PIN_NC, rgb_endian=RGB, bpp=16)"]
    S6["⑥ esp_lcd_new_panel_st7789 → panel_handle"]
    S7["⑦ panel_reset + panel_init"]
    S8["⑧ panel_swap_xy true + panel_mirror false/false<br/>(横屏)"]
    S9["⑨ panel_disp_on_off true"]
    S10["⑩ gpio_config LED 引脚<br/>gpio_set_level LED=1 (亮背光)"]
    S11["保存 panel_handle 到 lcd_dev→panel"]
    S12["结束"]
    S0 --> S1 --> S2 --> S3 --> S4 --> S5 --> S6 --> S7 --> S8 --> S9 --> S10 --> S11 --> S12
```

下面按代码顺序逐段解释。

### 步骤 ① ② 初始化 SPI 总线

```c
spi_bus_config_t bus_cfg = {
    .sclk_io_num = LCD_SCK_PIN,                            // GPIO12
    .mosi_io_num = LCD_MOSI_PIN,                           // GPIO11
    .miso_io_num = LCD_MISO_PIN,                           // GPIO13（本屏不用）
    .quadwp_io_num = -1,                                   // 不使用 QSPI
    .quadhd_io_num = -1,                                   // 不使用 QSPI
    .max_transfer_sz = LCD_WIDTH * LCD_HEIGHT * sizeof(uint16_t),  // 153600 字节
};
spi_bus_initialize(SPI2_HOST, &bus_cfg, SPI_DMA_CH_AUTO);
```

要点：
- **`SPI2_HOST`**：ESP32 有 SPI0/1（内部 flash 专用）、SPI2/3（用户可用）。本工程用 SPI2。
- **`SPI_DMA_CH_AUTO`**：让驱动自动分配 DMA 通道。DMA 让 SPI 传输期间 CPU 可以做别的事，否则 153,600 字节的传输会卡住 CPU。
- **`max_transfer_sz`**：单次 SPI 事务的最大字节数。设为全屏大小意味着可以一次刷整屏。本工程 `lcd_fill_color` 实际每次只传 1 行（640 字节），这个值是上限保护。

### 步骤 ③④ 创建 panel_io（处理 DC/CS 切换）

```c
esp_lcd_panel_io_handle_t io_handle = NULL;
esp_lcd_panel_io_spi_config_t io_config = {
    .dc_gpio_num = LCD_DC_PIN,         // GPIO9，自动帮你切 DC
    .cs_gpio_num = LCD_CS_PIN,         // GPIO10，自动帮你拉 CS
    .pclk_hz = 40 * 1000 * 1000,      // SPI 时钟 40 MHz（ST7789 上限）
    .lcd_cmd_bits = 8,                // 命令字节 8 bit
    .lcd_param_bits = 8,              // 参数/数据字节 8 bit
    .spi_mode = 0,                    // SPI mode 0（CPOL=0, CPHA=0）
    .trans_queue_depth = 10,          // 事务队列深度 10
};
esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &io_config, &io_handle);
```

要点：
- **`.dc_gpio_num`** 是 panel_io 的灵魂：它帮你把"`拉低 DC 发命令 → 拉高 DC 发数据`"封装好了，上层调用 `esp_lcd_panel_draw_bitmap()` 时完全不需要管 DC。
- **`.trans_queue_depth = 10`**：驱动内部维护一个最多 10 个事务的队列。发送事务时可异步排队，适合配合 DMA + 多任务。

### 步骤 ⑤⑥ 创建 ST7789 驱动（加载 init 命令序列）

```c
esp_lcd_panel_handle_t panel_handle = NULL;
esp_lcd_panel_dev_config_t panel_config = {
    .reset_gpio_num = LCD_RST_PIN,     // NC = 不硬件复位
    .rgb_endian = LCD_RGB_ENDIAN_RGB,  // RGB 顺序
    .bits_per_pixel = 16,              // RGB565
};
esp_lcd_new_panel_st7789(io_handle, &panel_config, &panel_handle);
```

要点：
- 这一步实际是加载 ST7789 的"驱动"。`esp_lcd_new_panel_st7789` 内部存有 ST7789 的初始化命令表（几十条厂商规定的命令）。
- 之后调用 `panel_init()` 时就会自动按顺序把这些命令发出去。
- **`rgb_endian`**：ST7789 支持 BGR/RGR 字节序切换；如果发现颜色红蓝反了，可以改成 `LCD_RGB_ENDIAN_BGR`。

### 步骤 ⑦⑧⑨ 复位、初始化、设置方向、开启显示

```c
esp_lcd_panel_reset(panel_handle);          // 硬件复位（如果 reset_gpio_num=NC 则跳过）
esp_lcd_panel_init(panel_handle);           // 发厂商 init 命令序列
esp_lcd_panel_swap_xy(panel_handle, true);  // 横屏（交换 X/Y）
esp_lcd_panel_mirror(panel_handle, false, false);  // 不镜像
esp_lcd_panel_disp_on_off(panel_handle, true);     // 开启显示
```

要点：
- `panel_init()` 实际会发几十条 ST7789 命令（SLPOUT、COLMOD 16bit、INVON、DISPON 等），都是驱动内部封装的。
- `swap_xy` + `mirror` 组合决定屏幕方向：

| swap_xy | mirror(0) | mirror(1) | 方向 |
|---|---|---|---|
| false | false | false | 竖屏（默认） |
| **true** | **false** | **false** | **横屏（本工程）** |
| true | true | false | 180° 旋转 |
| false | false | true | 镜像竖屏 |

### 步骤 ⑩ 点亮背光

```c
gpio_config_t io_conf = {
    .pin_bit_mask = (1ULL << LCD_LED_PIN),  // GPIO14
    .mode = GPIO_MODE_OUTPUT,
    .pull_up_en = GPIO_PULLUP_DISABLE,
    .pull_down_en = GPIO_PULLDOWN_DISABLE,
    .intr_type = GPIO_INTR_DISABLE,
};
gpio_config(&io_conf);
gpio_set_level(LCD_LED_PIN, 1);   // 高电平点亮背光
```

> ⚠️ **新手最常踩的坑**：忘了这一步，结果 LCD 一直黑屏，但打印日志说"初始化成功"。背光是独立于 ST7789 的另一根线，必须自己拉高。

---

## 6. 绘图原理

### 6.1 数据流图

```mermaid
flowchart LR
    A["像素缓冲区 color_data<br/>(RGB565 数组)"]
    B["esp_lcd_panel_draw_bitmap<br/>(panel_draw_bitmap)"]
    C["panel_io 事务队列<br/>(自动切 DC=1 写命令 0x2C)"]
    D["SPI2 总线 DMA 传输"]
    E["ST7789 GRAM<br/>(内部显存)"]
    F["扫描到液晶面板<br/>人眼看到图像"]
    A --> B --> C --> D --> E --> F
```

### 6.2 `esp_lcd_panel_draw_bitmap` 到底干了什么？

```c
esp_lcd_panel_draw_bitmap(panel_handle, x_start, y_start, x_end, y_end, color_data);
```

它帮我们完成以下工作：

1. **设置窗口**：先发命令 `0x2A`（列地址范围）+ 参数 `(x_start, x_end-1)`，再发命令 `0x2B`（行地址范围）+ 参数 `(y_start, y_end-1)`。
2. **开始写显存**：发命令 `0x2C`（Memory Write），DC 切到数据模式。
3. **连续发送 `color_data`**：每个像素 2 字节，按顺序写到 ST7789 的 GRAM。
4. **ST7789 自动滚动显示**。

这就是 SPI LCD 显示图像的全部秘密——**先框定区域，再连续写像素**。

### 6.3 `lcd_fill_color` 代码详解

```c
void lcd_fill_color(lcd_dev_t *lcd_dev, uint16_t color)
{
    uint16_t *buffer = heap_caps_malloc(LCD_WIDTH * sizeof(uint16_t), MALLOC_CAP_DMA);
    for (int i = 0; i < LCD_WIDTH; i++) {
        buffer[i] = color;                          // ① 准备一行 320 像素的纯色
    }
    for (int y = 0; y < LCD_HEIGHT; y++) {
        esp_lcd_panel_draw_bitmap(lcd_dev->panel, 0, y, LCD_WIDTH, y + 1, buffer);  // ② 一次刷 1 行
    }
    free(buffer);
}
```

**为什么不一次刷整屏（省 DMA 内存）？**

- 全屏 320×240×2 = 153,600 字节 ≈ 150 KB 的 DMA buffer
- ESP32-S3 普通 SRAM 紧张，但 PSRAM 速度慢
- 这种"一行一行刷"的方式只占 640 字节（320×2），适合填纯色演示
- 缺点是速度慢（240 次小事务）

**生产环境**推荐做法：

```c
// 整屏刷图——一次 DMA 写完
uint16_t *fb = heap_caps_malloc(LCD_WIDTH * LCD_HEIGHT * sizeof(uint16_t), MALLOC_CAP_DMA);
// 填充 fb 后：
esp_lcd_panel_draw_bitmap(panel, 0, 0, LCD_WIDTH, LCD_HEIGHT, fb);
```

### 6.4 `lcd_flush` 代码详解

```c
void lcd_flush(lcd_dev_t *lcd_dev, int x_start, int y_start, int x_end, int y_end, const uint16_t *color_data)
{
    esp_lcd_panel_draw_bitmap(lcd_dev->panel, x_start, y_start, x_end, y_end, color_data);
}
```

**函数签名看起来眼熟？**——是的，它与 LVGL 的 `flush_cb` 回调签名完全一致：

```c
void my_flush_cb(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *color_p);
```

→ 详见第 10.1 节 LVGL 接入示例。

---

## 7. 主程序 `main/8.SPI_LCD.c` 详解

```c
#include "lcd_set.h"

#define COLOR_RED     0xF800   // RGB565 纯红
#define COLOR_GREEN   0x07E0   // RGB565 纯绿
#define COLOR_BLUE    0x001F   // RGB565 纯蓝

void app_main(void)
{
    lcd_dev_t lcd_dev;
    lcd_init(&lcd_dev);          // 1. 初始化
    ESP_LOGI("LCD", "LCD init done, starting color sweep");

    while (1) {
        lcd_fill_color(&lcd_dev, COLOR_RED);    // 2. 整屏刷红
        ESP_LOGI("LCD", "RED");
        lcd_fill_color(&lcd_dev, COLOR_GREEN);  // 3. 整屏刷绿
        ESP_LOGI("LCD", "GREEN");
        lcd_fill_color(&lcd_dev, COLOR_BLUE);   // 4. 整屏刷蓝
        ESP_LOGI("LCD", "BLUE");
    }
}
```

> 💡 **改进提示**：没有 `vTaskDelay`，CPU 会一直空转刷屏。可以加上 `vTaskDelay(pdMS_TO_TICKS(1000));` 让每色停留 1 秒。

---

## 8. 编译与运行

```bash
# 进入工程目录
cd 08_SPI_LCD

# 设置目标芯片（首次或换芯片时执行）
idf.py set-target esp32s3

# 编译
idf.py build

# 烧录并打开串口监视器（替换 COMx 为你的实际端口）
idf.py -p COMx flash monitor
```

**预期现象**：上电后屏幕按 **红 → 绿 → 蓝 → 红 → ...** 快速循环切换。
**退出监视器**：按 `Ctrl + ]`。

---

## 9. 新手常见问题 FAQ

### ❓ 屏幕不亮（黑屏）

排查清单：
1. **背光**：`gpio_set_level(LCD_LED_PIN, 1);` 是否执行？
2. **接线**：CS/DC/SCK/MOSI 是否接错？用万用表量一下通断。
3. **复位**：如果 RST 引脚接了，但 `reset_gpio_num` 设为 `NC` 了，会导致 ST7789 没复位成功。
4. **电源**：ST7789 通常需要 3.3V，确认供电正常。

### ❓ 颜色不对（红蓝反、绿红反）

修改 `esp_lcd_panel_dev_config_t` 中的 `.rgb_endian`：

```c
.rgb_endian = LCD_RGB_ENDIAN_BGR,   // 改为 BGR
```

或在 init 后用 `esp_lcd_panel_invert_color(panel, true);` 翻转。

### ❓ 屏幕方向不对

调整 `swap_xy` 和 `mirror` 组合（见第 5 节表格）。比如想让屏幕竖过来：

```c
esp_lcd_panel_swap_xy(panel_handle, false);
esp_lcd_panel_mirror(panel_handle, false, false);
```

### ❓ 屏幕刷新有"撕裂" / 闪烁

- 降低 SPI 时钟：`.pclk_hz = 20 * 1000 * 1000;`
- 使用双缓冲（LVGL 自带）
- 改用 PSRAM 作为 framebuffer（更大但稍慢）

### ❓ `max_transfer_sz` 设置多大？

- 至少 ≥ 单次 `draw_bitmap` 的像素数 × 2 字节
- 设太大浪费内存；太小会导致驱动自动拆分成多次事务
- 本工程全屏刷的安全值：`LCD_WIDTH * LCD_HEIGHT * sizeof(uint16_t) = 153600`

### ❓ 怎么显示一张图片？

1. 把图片转成 RGB565 数组（可用 `LVGL online image converter` 或 `Image2LCD`）
2. 保存为 `image.h`，声明 `extern const uint16_t image[153600];`
3. 调用：

```c
esp_lcd_panel_draw_bitmap(lcd_dev.panel, 0, 0, LCD_WIDTH, LCD_HEIGHT, image);
```

---

## 10. 进阶扩展

### 10.1 接入 LVGL 图形库

本工程的 `lcd_flush` 函数签名**已对齐 LVGL flush_cb**，只需几步即可接入 LVGL。

**Step 1**: 在 `main/CMakeLists.txt` 增加 LVGL 依赖（参考 `idf_component_manager` 添加 `lvgl` 组件）。

**Step 2**: 创建 `main/lvgl_port.c`：

```c
#include "lcd_set.h"
#include "lvgl.h"

static lcd_dev_t lcd_dev;
static lv_disp_draw_buf_t disp_buf;
static lv_color_t *buf1;   // LVGL 内部 buffer（建议 1/10 屏）

static void my_flush_cb(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *color_p)
{
    lcd_flush(&lcd_dev, area->x1, area->y1, area->x2 + 1, area->y2 + 1,
              (const uint16_t *)color_p);
    lv_disp_flush_ready(drv);   // 告诉 LVGL 刷新完成
}

void lvgl_port_init(void)
{
    lcd_init(&lcd_dev);

    lv_init();
    buf1 = heap_caps_malloc(LCD_WIDTH * 40 * sizeof(lv_color_t), MALLOC_CAP_DMA);  // 40 行 buffer

    lv_disp_draw_buf_init(&disp_buf, buf1, NULL, LCD_WIDTH * 40);
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = LCD_WIDTH;
    disp_drv.ver_res = LCD_HEIGHT;
    disp_drv.flush_cb = my_flush_cb;
    disp_drv.draw_buf = &disp_buf;
    lv_disp_drv_register(&disp_drv);
}

// 别忘了创建一个 lvgl 心跳任务周期性调用 lv_timer_handler()
void lvgl_tick_task(void *arg)
{
    while (1) {
        lv_task_handler();
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
```

**Step 3**: 在 `app_main()` 中 `xTaskCreate(lvgl_tick_task, ...)`。

之后就可以用 LVGL 强大的控件、动画、主题系统了。

### 10.2 局部刷新 vs 全屏刷新

| 模式 | 适用场景 | 优点 | 缺点 |
|---|---|---|---|
| 全屏刷 | 显示图片、动态视频 | 实现简单 | 慢、闪烁 |
| 局部刷（指定矩形） | 菜单、按钮、文本 | 快、省带宽 | 需要双缓冲防止撕裂 |

本工程 `lcd_flush` 接收 `(x_start, y_start, x_end, y_end)` 4 个参数，正是为局部刷新而生。

### 10.3 使用 PSRAM 作为 framebuffer

ESP32-S3 通常带 2~8MB PSRAM，可以用做超大全屏 buffer：

```c
uint16_t *fb = heap_caps_malloc(LCD_WIDTH * LCD_HEIGHT * sizeof(uint16_t),
                                MALLOC_CAP_SPIRAM);  // ← 改成 SPIRAM
```

注意：PSRAM 速度比 SRAM 慢，DMA 无法直接访问，需要配置 `SPIRAM_SPEED_80M` 等选项。

### 10.4 DMA 通道与性能调优

- `SPI_DMA_CH_AUTO` 自动分配。固定通道用 `SPI_DMA_CH1` 或 `SPI_DMA_CH2`。
- 提高 `.pclk_hz`（最大 80MHz，ST7789 通常跑 40~62.5MHz 稳定）。
- `trans_queue_depth` 适当加大（10~30），允许更多事务排队。

---

## 附录：关键 API 速查表

| API | 所在头文件 | 一句话作用 |
|---|---|---|
| `spi_bus_initialize` | `driver/spi_master.h` | 申请并初始化一个 SPI 总线 |
| `spi_bus_free` | 同上 | 释放 SPI 总线 |
| `esp_lcd_new_panel_io_spi` | `esp_lcd_panel_io.h` | 创建 SPI panel IO（处理 DC/CS） |
| `esp_lcd_new_panel_st7789` | `esp_lcd_panel_vendor.h` | 创建 ST7789 驱动（自带 init 命令） |
| `esp_lcd_panel_reset` | `esp_lcd_panel_ops.h` | 硬件复位 |
| `esp_lcd_panel_init` | 同上 | 发厂商 init 命令 |
| `esp_lcd_panel_disp_on_off` | 同上 | 开关显示 |
| `esp_lcd_panel_swap_xy` | 同上 | 交换 X/Y（横竖屏切换） |
| `esp_lcd_panel_mirror` | 同上 | X/Y 方向镜像 |
| `esp_lcd_panel_draw_bitmap` | 同上 | 画一块矩形区域（核心绘图 API） |
| `esp_lcd_panel_invert_color` | 同上 | 颜色反转 |
| `gpio_config` / `gpio_set_level` | `driver/gpio.h` | GPIO 配置与读写 |

---

## 推荐阅读

- 官方文档：[LCD - ESP-IDF 编程指南](https://docs.espressif.com/projects/esp-idf/zh_CN/latest/esp32s3/api-reference/peripherals/lcd.html)
- [ST7789 数据手册（Datasheet）](https://www.google.com/search?q=ST7789+datasheet+pdf)
- 本工程源码：[`components/lcd_set/`](../../components/lcd_set/)、[`main/8.SPI_LCD.c`](../../main/8.SPI_LCD.c)

---

> 文档版本：v1.0 · 适配 ESP-IDF v5.5.5 · 作者：项目维护者
