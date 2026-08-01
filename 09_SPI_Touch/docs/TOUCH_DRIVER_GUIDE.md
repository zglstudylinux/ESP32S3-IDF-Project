# 09_SPI_Touch 驱动原理与代码详解（XPT2046 + ESP32-S3）

> 面向新手的 SPI 电阻触摸屏入门教程。本文档配合 `09_SPI_Touch` 工程阅读，把"为什么这样写"讲清楚。
>
> 📖 **建议先阅读**：本工程建立在 [`08_SPI_LCD`](../08_SPI_LCD/docs/LCD_DRIVER_GUIDE.md) 之上，请先阅读 LCD 文档理解 ST7789 显示部分，本文专注触摸部分。

---

## 0. 30 秒明白版（TL;DR）

本工程在 08_SPI_LCD 的基础上加了一块 **XPT2046 电阻触摸屏**，通过独立的 **SPI3 总线**与 ESP32-S3 通信。点亮"显示 + 触摸"完整闭环只要这几行：

```c
lcd_dev_t lcd;        // 显示设备
touch_init();         // 1. 初始化 SPI3 + XPT2046

lcd_init(&lcd);
lcd_fill_color(&lcd, COLOR_WHITE);  // 白屏

while (1) {
    touch_dev_t t;
    if (touch_read(&t)) {                     // 2. 读触摸坐标
        ESP_LOGI("Touch", "X:%d Y:%d", t.x, t.y);
    }
    vTaskDelay(pdMS_TO_TICKS(50));           // 3. 20Hz 轮询
}
```

底层封装在 `components/touch_set/touch_set.c`（约 65 行），驱动是社区维护的 `atanisoft/esp_lcd_touch_xpt2046` 组件。

---

## 1. 硬件原理

### 1.1 电阻触摸屏的结构

电阻触摸屏由 **两层透明的 ITO（氧化铟锡）导电薄膜** 组成，中间用极小的绝缘点隔开：

```
            手指按下 → 两层薄膜接触
  ┌────────────────────────────┐  ← 顶层 ITO（Y 电极）
  │   ▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓▓   │
  ├────────────────────────────┤  ← 接触点（手指按压）
  │   ░░░░░░░░░░░░░░░░░░░░░░   │
  └────────────────────────────┘  ← 底层 ITO（X 电极）
```

每层各有两根电极（X+、X-、Y+、Y-）。未触摸时两层不导通；按下时接触点把上下两层电阻网络"短路"形成一个分压器，XPT2046 通过测量这个分压得到坐标。

### 1.2 XPT2046 是什么？

**XPT2046**（TI 的 TSC2046 兼容）是电阻触摸屏专用芯片：

- 内置 **12-bit ADC**（0~4095）
- SPI 接口（**最高 2.5 MHz**，本工程用 1 MHz 求稳）
- 4 线制电阻屏接口（XP/XM/YP/YM）
- 内置 **PENIRQ 引脚**：触摸时拉低，用于中断唤醒
- 工作电压：2.2V ~ 3.6V

### 1.3 触摸采集的三步曲

XPT2046 通过 SPI 命令读取不同的 ADC 通道，得到三类数据：

| 命令字节 | 通道 | 含义 | 用途 |
|---|---|---|---|
| `0x80` | X | X 坐标电压 | 计算横坐标 |
| `0x90` | Y | Y 坐标电压 | 计算纵坐标 |
| `0xB0` | Z1 | 接触点正向电阻 | 压力计算 |
| `0xC0` | Z2 | 接触点反向电阻 | 压力计算 |

**压力计算公式**：`pressure = (Z1 / 4096) × (X_position × (Z2 / Z1 - 1))`
当 `pressure >= Z_THRESHOLD`(默认 400) 时认为"真有触摸"，否则视为抖动/无触摸。

### 1.4 SPI 引脚与 IRQ 引脚

| ESP32-S3 引脚 | XPT2046 引脚 | 含义 |
|---|---|---|
| GPIO15 | CLK | SPI 时钟 |
| GPIO6 | DIN | MOSI（主机→XPT2046 发送命令） |
| GPIO5 | DO | MISO（XPT2046→主机返回 ADC 数据） |
| GPIO7 | CS | 片选 |
| GPIO4 | PENIRQ | 触摸中断输出（按下时拉低） |

> 与 LCD 引脚（9~14 + 12）**完全无重叠**：LCD 占 GPIO 9~14，Touch 占 GPIO 4~7 + 15。

### 1.5 引脚对照表（与 08_SPI_LCD）

| 功能 | GPIO（LCD） | GPIO（Touch） | 是否冲突 |
|---|---|---|---|
| SCK | 12 | 15 | ❌ |
| MOSI | 11 | 6 | ❌ |
| MISO | 13 | 5 | ❌ |
| CS | 10 | 7 | ❌ |
| DC | 9 | (无) | — |
| RST | NC | NC | — |
| LED | 14 | (无) | — |
| IRQ | (无) | 4 | — |

### 1.6 为什么需要"独立 SPI 总线"？

ESP32-S3 有 4 个 SPI 控制器：

| 控制器 | 用途 |
|---|---|
| SPI0 / SPI1 | **系统占用**：连接内部 Flash / PSRAM，不能给用户 |
| SPI2 / SPI3 | **用户可用** |

08_SPI_LCD 已经占了 SPI2，所以触摸只能挂 SPI3。两套独立 SPI 总线也避免了 SPI 事务冲突。

---

## 2. 软件分层框架

触摸驱动也采用"应用 → 封装 → 驱动 → 接口 → 总线"分层，与 LCD 完全对应：

```mermaid
flowchart TB
    A["应用层<br/>main/app_main()<br/>调用 touch_read()"]
    B["封装层 components/touch_set<br/>touch_init / touch_read"]
    C["抽象框架 espressif/esp_lcd_touch<br/>esp_lcd_touch_read_data<br/>esp_lcd_touch_get_coordinates<br/>(vtable 多态)"]
    D["具体驱动 atanisoft esp_lcd_touch_xpt2046<br/>esp_lcd_touch_new_spi_xpt2046<br/>(含 Z1/Z2 算法 + ADC→坐标)"]
    E["接口层 esp_lcd_panel_io_spi<br/>处理 SPI 事务 / CS"]
    F["总线层 driver/spi_master<br/>spi_bus_initialize(SPI3_HOST)"]
    G["硬件 XPT2046"]
    A --> B --> C --> D --> E --> F --> G
```

**核心架构思想**：换触摸 IC 只需改驱动层（第 4 层），上层 API 保持不变。这就是 ESP-IDF 用 vtable 多态抽象触摸框架的原因。

### 与 LCD 框架的对比

| 层级 | LCD（08_SPI_LCD） | Touch（本工程） |
|---|---|---|
| 抽象框架 | `esp_lcd_panel_*` | `esp_lcd_touch_*` |
| 具体驱动 | `esp_lcd_new_panel_st7789` | `esp_lcd_touch_new_spi_xpt2046` |
| 接口层 | `esp_lcd_new_panel_io_spi` | **同一个**（复用） |
| 总线层 | `spi_bus_initialize(SPI2_HOST)` | `spi_bus_initialize(SPI3_HOST)` |
| 设备类型 | `esp_lcd_panel_handle_t` | `esp_lcd_touch_handle_t` |

---

## 3. 工程结构

```
09_SPI_Touch/
├── CMakeLists.txt                        # 项目顶层
├── sdkconfig.defaults                    # 目标芯片 esp32s3
├── sdkconfig                             # 完整配置（含 XPT2046_* 开关）
├── main/
│   ├── CMakeLists.txt                    # REQUIRES lcd_set touch_set
│   ├── 9.SPI_Touch.c                     # 主程序：白屏 + 轮询打印坐标
│   └── idf_component.yml                 # ← 由 idf.py add-dependency 生成
├── components/
│   ├── lcd_set/                          # 复用 08_SPI_LCD
│   │   ├── CMakeLists.txt
│   │   ├── include/lcd_set.h
│   │   └── lcd_set.c
│   └── touch_set/                        # ← 本文档重点
│       ├── CMakeLists.txt
│       ├── include/touch_set.h
│       └── touch_set.c
├── managed_components/                   # 自动下载的依赖（勿手动编辑）
│   ├── atanisoft__esp_lcd_touch_xpt2046/ # XPT2046 驱动
│   └── espressif__esp_lcd_touch/         # 触摸抽象框架
└── docs/
    └── TOUCH_DRIVER_GUIDE.md             # 本文档
```

### `idf_component.yml` 是什么？

```yaml
dependencies:
  idf:
    version: '>=4.1.0'
  atanisoft/esp_lcd_touch_xpt2046: ^1.0.6
```

这是 **idf-component-manager** 的清单文件，由 `idf.py add-dependency` 自动生成。它声明：
- 本工程依赖 esp-idf ≥ 4.1.0
- 依赖 `atanisoft/esp_lcd_touch_xpt2046` 1.x 最新版

第一次 `idf.py build` 时会自动从 [components.espressif.com](https://components.espressif.com) 下载到 `managed_components/` 目录。

### 组件依赖关系

```mermaid
flowchart LR
    Main["main<br/>REQUIRES: lcd_set, touch_set"]
    Lcd["lcd_set<br/>REQUIRES: esp_lcd, esp_driver_spi, esp_driver_gpio"]
    Touch["touch_set<br/>REQUIRES: esp_driver_gpio, esp_driver_spi<br/>PRIV_REQUIRES: atanisoft__esp_lcd_touch_xpt2046"]
    Driver["atanisoft__esp_lcd_touch_xpt2046<br/>(managed)"]
    Framework["espressif__esp_lcd_touch<br/>(managed)"]
    Main --> Lcd
    Main --> Touch
    Touch --> Driver
    Driver --> Framework
```

注意 `touch_set` 用 `PRIV_REQUIRES` 引用 XPT2046 驱动——这样上层（main）不需要知道 XPT2046 驱动存在，只能通过 `touch_set.h` 调用，封装性更好。

---

## 4. 引脚与常量定义（来自 `touch_set.h`）

```c
// === 触摸 SPI 引脚 ===
#define TOUCH_CLK_PIN   GPIO_NUM_15   // SPI3 时钟
#define TOUCH_DIN_PIN   GPIO_NUM_6    // MOSI（主机→触摸）
#define TOUCH_DO_PIN    GPIO_NUM_5    // MISO（触摸→主机）
#define TOUCH_CS_PIN    GPIO_NUM_7    // 片选
#define TOUCH_IRQ_PIN   GPIO_NUM_4    // PENIRQ 中断（轮询模式未启用）

// === 触摸分辨率（与 LCD 一致） ===
#define TOUCH_WIDTH     320
#define TOUCH_HEIGHT    240
```

**触摸设备结构体**：

```c
typedef struct {
    uint16_t x;        // 触摸 X 坐标 [0, 320)
    uint16_t y;        // 触摸 Y 坐标 [0, 240)
    bool     pressed;  // 当前是否有触摸
} touch_dev_t;
```

**公共 API**：

| 函数 | 作用 |
|---|---|
| `touch_init(void)` | 初始化 SPI3 总线 + XPT2046 驱动实例 |
| `touch_read(touch_dev_t *)` | 读取一次触摸，返回 `true` 表示有效触摸 |

---

## 5. 初始化流程详解（**核心章节**）

打开 `components/touch_set/touch_set.c`，看 `touch_init()` 的 4 大步骤：

```mermaid
flowchart TD
    S0["开始 touch_init"]
    S1["① spi_bus_config_t 构造<br/>(CLK=15/MOSI=6/MISO=5/max=64)"]
    S2["② spi_bus_initialize SPI3_HOST<br/>+ SPI_DMA_CH_AUTO"]
    S3["③ ESP_LCD_TOUCH_IO_SPI_XPT2046_CONFIG 宏<br/>(一键配置:1MHz/mode0/dc=NC)"]
    S4["④ esp_lcd_new_panel_io_spi SPI3 → io_handle"]
    S5["⑤ esp_lcd_touch_config_t 构造<br/>(x_max=320/y_max=240/rst=NC/int=IRQ)"]
    S6["⑥ esp_lcd_touch_new_spi_xpt2046<br/>→ touch_handle (静态保存)"]
    S7["结束"]
    S0 --> S1 --> S2 --> S3 --> S4 --> S5 --> S6 --> S7
```

下面按代码顺序逐段解释。

### 步骤 ①② 初始化 SPI3 总线

```c
spi_bus_config_t bus_cfg = {
    .sclk_io_num = TOUCH_CLK_PIN,        // GPIO15
    .mosi_io_num = TOUCH_DIN_PIN,        // GPIO6
    .miso_io_num = TOUCH_DO_PIN,         // GPIO5
    .quadwp_io_num = -1,
    .quadhd_io_num = -1,
    .max_transfer_sz = 64,               // 单次最大 64 字节（XPT2046 一帧只有 3 字节）
};
spi_bus_initialize(SPI3_HOST, &bus_cfg, SPI_DMA_CH_AUTO);
```

要点：
- **`SPI3_HOST`**：与 LCD 的 `SPI2_HOST` 完全独立，互不干扰。
- **`max_transfer_sz = 64`**：XPT2046 一帧只有"1 命令 + 2 数据"= 3 字节。64 是上限保护，足够。
- **`SPI_DMA_CH_AUTO`**：自动分配 DMA 通道；触摸采样频率低（20Hz），即使不用 DMA 也能跑，但用 DMA 更稳。

### 步骤 ③④ 创建 panel_io（一行宏搞定）

```c
esp_lcd_panel_io_handle_t io_handle = NULL;
esp_lcd_panel_io_spi_config_t io_config =
    ESP_LCD_TOUCH_IO_SPI_XPT2046_CONFIG(TOUCH_CS_PIN);   // 一行宏！
esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI3_HOST,
                         &io_config, &io_handle);
```

要点：
- **`ESP_LCD_TOUCH_IO_SPI_XPT2046_CONFIG(cs)`** 是 `atanisoft/esp_lcd_touch_xpt2046` 提供的**版本适配宏**：自动填充当前 IDF 版本的 `esp_lcd_panel_io_spi_config_t` 字段（包括 1 MHz、mode 0、`dc_gpio_num = GPIO_NUM_NC`）。
- **DC 引脚设为 NC**：因为 XPT2046 的"命令/数据"选择靠 SPI 帧的第 1 个字节本身（bit7 = 0/1），不需要额外的 DC 引脚。
- 这一步与 LCD 的 panel_io 创建**完全相同的 API**，只是参数不同。

### 步骤 ⑤⑥ 创建 XPT2046 驱动

```c
esp_lcd_touch_handle_t touch_handle = NULL;
esp_lcd_touch_config_t touch_cfg = {
    .x_max        = TOUCH_WIDTH,        // 320
    .y_max        = TOUCH_HEIGHT,       // 240
    .rst_gpio_num = GPIO_NUM_NC,        // 复位未接
    .int_gpio_num = TOUCH_IRQ_PIN,      // GPIO4（轮询模式无效但配置上）
    .levels = {
        .reset     = 0,
        .interrupt = 0,
    },
    .flags = {
        .swap_xy  = 0,                  // X/Y 不交换
        .mirror_x = 0,                  // X 不镜像
        .mirror_y = 0,                  // Y 不镜像
    },
};
esp_lcd_touch_new_spi_xpt2046(io_handle, &touch_cfg, &touch_handle);
```

要点：
- **`x_max / y_max`**：告诉驱动"屏幕是 320×240"，驱动内部会自动把 12-bit ADC（0~4095）线性映射到 [0, 320) × [0, 240)。
- **`rst_gpio_num = NC`**：XPT2046 内部有上电复位，无需外接。
- **`int_gpio_num = TOUCH_IRQ_PIN`**：虽然 `sdkconfig` 里 `CONFIG_XPT2046_INTERRUPT_MODE` 未启用，但 `int_gpio_num` 还是要配置；启用中断时才生效（详见第 10.1 节）。
- **`flags.swap_xy / mirror_x / mirror_y`**：硬件方向调整。本屏安装方向刚好和 LCD 匹配，所以全 0；如果方向反了改这里（比改 LCD 那边更省事，详见 FAQ）。

---

## 6. 触摸读取原理

### 6.1 数据流图

```mermaid
flowchart LR
    A["手指按压屏幕<br/>两层 ITO 接触"]
    B["XPT2046 内部 ADC<br/>采样 Z1/Z2/X/Y 四个通道"]
    C["SPI3 主机发送命令<br/>+ 时钟读回 12-bit ADC"]
    D["驱动 esp_lcd_touch_read_data<br/>计算 Z 压力 + 多次采样平均"]
    E["缓存到 touch_handle->points"]
    F["应用调用 esp_lcd_touch_get_coordinates<br/>取出并清空缓存"]
    G["应用拿到 x, y, pressed"]
    A --> B --> C --> D --> E --> F --> G
```

### 6.2 XPT2046 的 SPI 通信时序

```mermaid
sequenceDiagram
    participant MCU as ESP32-S3 (SPI3)
    participant XP as XPT2046

    Note over MCU: CS 拉低选中 XPT2046
    MCU->>XP: 发送命令字节 (如 0xD0 = 读 X)
    XP->>XP: ADC 采样
    XP-->>MCU: 返回 2 字节（12-bit ADC 在低 12 位）
    Note over MCU: CS 拉高结束本次

    Note over MCU: 同样流程读 Y (0x90)、Z1 (0xB0)、Z2 (0xC0)
```

要点：
- 每次传输 3 字节：**1 字节命令 + 2 字节数据**。
- 命令字节的 bit7 表示"开始位"，bit6~4 表示通道选择（X/Y/Z1/Z2），bit3 = 1 表示 12-bit 模式（XPT2046 必须 bit3=1，否则是 8-bit）。
- 返回的 16 位数据中，**高 4 位是命令回显**，低 12 位才是 ADC 值。

### 6.3 `touch_read()` 代码详解

```c
bool touch_read(touch_dev_t *data)
{
    data->pressed = false;                          // ① 默认无触摸
    if (touch_handle == NULL) return false;

    esp_lcd_touch_read_data(touch_handle);          // ② 触发一次 SPI 采样

    uint16_t x[1], y[1], strength[1];
    uint8_t  point_num = 0;
    bool touched = esp_lcd_touch_get_coordinates(   // ③ 取出缓存
        touch_handle, x, y, strength, &point_num, 1);

    if (touched && point_num > 0) {
        data->x = x[0];
        data->y = y[0];
        data->pressed = true;
        return true;
    }
    return false;
}
```

**三个关键调用**：

#### ① `esp_lcd_touch_read_data(touch_handle)` —— 触发采样

驱动内部按这个流程跑：

```
读 Z1 → 读 Z2 → 计算 Z 压力
   ↓ Z >= Z_THRESHOLD (400) 才继续
丢弃一次采样（剔除抖动）
   ↓
连续读 N 次 X、Y（N = CONFIG_ESP_LCD_TOUCH_MAX_POINTS = 5）
   ↓
剔除越界点（不在 [50, 4046] 范围内的）
   ↓
取平均值，存到 touch_handle->points[0]
```

#### ② `esp_lcd_touch_get_coordinates(...)` —— 取出缓存

- 把 `touch_handle->points[0]` 拷贝到 `x[0], y[0]`
- **同时清空缓存**（下次再调会返回 `(0, 0, false)`）
- 这就是为什么"连续两次 `touch_read()` 第二次一定无触摸"——这是设计，不是 bug。

#### ③ Z 阈值的作用

`CONFIG_XPT2046_Z_THRESHOLD=400`：
- Z < 400 → 视为"无触摸"或"轻微抖动"，丢弃本次采样
- Z ≥ 400 → 认为是有效触摸，继续读 X/Y
- 想更灵敏（更易触发）：把阈值调低到 200~300
- 想更稳定（避免误触）：把阈值调高到 500~800

### 6.4 ADC→坐标映射（驱动自动完成）

XPT2046 返回的是 12-bit ADC 值（0~4095），映射到屏幕坐标的公式：

```
x_screen = (adc_x - x_min) / (x_max - x_min) * TOUCH_WIDTH
y_screen = (adc_y - y_min) / (y_max - y_min) * TOUCH_HEIGHT
```

驱动内部用 sdkconfig 中的 `CONFIG_XPT2046_CONVERT_ADC_TO_COORDS=y` + `x_max/y_max` 自动完成，**应用层拿到的就是已经转换好的屏幕坐标**。

> 📌 **校准**：默认参数假设电阻屏四周均匀（这是大多数工业级触摸屏的近似）。如果你的屏出厂时需要更精确校准，详见第 10.2 节。

---

## 7. 主程序 `main/9.SPI_Touch.c` 详解

```c
#include "lcd_set.h"
#include "touch_set.h"

void app_main(void)
{
    lcd_dev_t lcd_dev;
    lcd_init(&lcd_dev);
    lcd_fill_color(&lcd_dev, COLOR_WHITE);   // 1. 白屏背景
    touch_init();                              // 2. 初始化触摸

    while (1) {
        touch_dev_t touch;
        if (touch_read(&touch)) {              // 3. 每 50ms 读一次
            ESP_LOGI("Touch", "X:%d Y:%d", touch.x, touch.y);
        }
        vTaskDelay(pdMS_TO_TICKS(50));        // 4. 20Hz 轮询
    }
}
```

**三个值得关注的点**：

1. **`touch_dev_t touch` 声明在循环里**：每次循环都是新的局部变量，但驱动内部的状态（`touch_handle`、缓存）在 `touch_set.c` 里是 `static`，跨循环持续。

2. **`if (touch_read(&touch))` 的语义**：只有"真有触摸"才打印坐标；无触摸时直接跳过。避免日志刷屏。

3. **轮询而非中断**：当前 sdkconfig `CONFIG_XPT2046_INTERRUPT_MODE` 未启用，所以 GPIO4 这个 IRQ 引脚实际上没起中断作用；驱动每次 `esp_lcd_touch_read_data` 都是用 SPI 直接询问 XPT2046。

> 💡 **改进提示**：当前 demo 只在串口打印坐标，没把触摸画到屏幕上。进阶玩法见第 10.4 节。

---

## 8. 编译与运行

```bash
cd 09_SPI_Touch

# 首次或换芯片时设置目标
idf.py set-target esp32s3

# 编译
idf.py build

# 烧录 + 监视串口（COMx 替换为你的实际端口）
idf.py -p COMx flash monitor
```

**预期现象**：
- 屏幕亮起纯白色
- 串口每 50ms 输出一次（无触摸时无输出）
- 用手指或触摸笔按屏幕：串口立刻打印 `Touch X:160 Y:120` 之类的坐标
- 坐标随手指位置实时变化

**退出监视器**：按 `Ctrl + ]`。

---

## 9. 新手常见问题 FAQ

### ❓ 串口一直不打印坐标

排查清单：
1. **接线**：CS=7, CLK=15, MOSI(DIN)=6, MISO(DO)=5 是否接错？
2. **电源**：XPT2046 的 VCC 必须给（2.2~3.6V）
3. **CS 一直拉低**：CS 接到 GND 等于一直选中，但 MCU SPI 协议要求 CS 脉冲；检查 CS 是否能正常被 GPIO7 控制
4. **换一根 SPI 总线**：如果硬件改过，修改 `touch_set.h` 中的引脚宏

### ❓ 坐标一直是 (0, 0)

- 检查 XPT2046 是否真的在响应（用逻辑分析仪抓 SPI 波形）
- 检查 `TOUCH_CS_PIN` 是否被外设拉低
- 可能是 `esp_lcd_touch_read_data` 内部判定 Z < 阈值（无触摸），把 `CONFIG_XPT2046_Z_THRESHOLD` 临时调到 100 看是否出数据

### ❓ X 方向反了

修改 `touch_set.c` 中的 `touch_cfg.flags`：

```c
.flags = {
    .swap_xy  = 1,   // ← 交换 X/Y
    .mirror_x = 0,
    .mirror_y = 0,
},
```

### ❓ Y 方向反了

```c
.flags = {
    .swap_xy  = 0,
    .mirror_x = 0,
    .mirror_y = 1,   // ← Y 镜像
},
```

### ❓ X 和 Y 都反了（横竖屏颠倒）

直接 `swap_xy = 1`。

### ❓ SPI 冲突 / 编译报 "SPI host already initialized"

LCD 和 Touch **绝不能共用同一个 SPI 控制器**。
- LCD → SPI2_HOST
- Touch → SPI3_HOST
- SPI0/1 → 系统保留，不能用

如果改过 `SPI*_HOST` 宏，确保两者不同。

### ❓ 想把触摸点画到屏幕上

```c
if (touch_read(&touch)) {
    // 画一个 4×4 像素的红色方块
    uint16_t red_block[4*4];
    for (int i = 0; i < 16; i++) red_block[i] = COLOR_RED;
    lcd_flush(&lcd_dev, touch.x-2, touch.y-2, touch.x+2, touch.y+2, red_block);
}
```

进阶玩法见第 10.4 节（画轨迹）。

### ❓ 触摸不灵敏 / 太灵敏

调整 `CONFIG_XPT2046_Z_THRESHOLD`（sdkconfig）：
- 太灵敏（误触多）：调高到 500~800
- 不灵敏（按下去没反应）：调低到 200~300

---

## 10. 进阶扩展

### 10.1 开启中断模式（替代轮询）

当前每 50ms 主动问一次 XPT2046（轮询）；也可以让 XPT2046 按下时主动通知 ESP32（中断）。

**步骤 1**：`idf.py menuconfig` → `Component config → XPT2046 Touch Driver` → 勾选 `Enable interrupt mode`

**步骤 2**：在 `touch_set.c` 中注册中断回调：

```c
static void touch_interrupt_handler(esp_lcd_touch_handle_t tp)
{
    // 在中断里只置 flag，实际读取在任务里做
    BaseType_t xHigherPriorityTaskWoken = pdFALSE;
    // xSemaphoreGiveFromISR(touch_sem, &xHigherPriorityTaskWoken);
    // portYIELD_FROM_ISR(xHigherPriorityTaskWoken);
}

esp_lcd_touch_config_t touch_cfg = {
    .x_max = TOUCH_WIDTH,
    .y_max = TOUCH_HEIGHT,
    .rst_gpio_num = GPIO_NUM_NC,
    .int_gpio_num = TOUCH_IRQ_PIN,                  // GPIO4
    .interrupt_callback = touch_interrupt_handler, // ← 新增
    .levels = { .reset = 0, .interrupt = 0 },
    .flags = { .swap_xy = 0, .mirror_x = 0, .mirror_y = 0 },
};
esp_lcd_touch_new_spi_xpt2046(io_handle, &touch_cfg, &touch_handle);
```

**步骤 3**：在任务里等待信号量后调用 `esp_lcd_touch_read_data()`。

### 10.2 坐标校准

如果你的电阻屏出厂时坐标有明显偏差（比如右上角明明点在屏幕内但报告 X=400），可以加一个校准回调：

```c
static void touch_process_coordinates(esp_lcd_touch_handle_t tp,
                                      uint16_t *x, uint16_t *y,
                                      uint8_t *point_cnt, uint8_t max_point_cnt)
{
    // 4 点校准的简化版（生产环境建议用完整矩阵变换）
    if (*point_cnt > 0) {
        *x = (*x * 320) / 4095;   // 按实际屏比例调整
        *y = (*y * 240) / 4095;
    }
}

esp_lcd_touch_config_t touch_cfg = {
    // ... 其他字段
    .process_coordinates = touch_process_coordinates,  // ← 新增
};
```

### 10.3 接入 LVGL

`touch_read` 已经返回了标准 `(x, y, pressed)` 三个值，接 LVGL 只需写一个 read_cb：

```c
#include "lvgl.h"

static lcd_dev_t lcd_dev;
static lv_disp_drv_t disp_drv;
static lv_indev_drv_t indev_drv;
static lv_indev_t *indev;

static void touch_lvgl_read_cb(lv_indev_drv_t *drv, lv_indev_data_t *data)
{
    touch_dev_t t;
    if (touch_read(&t)) {
        data->point.x = t.x;
        data->point.y = t.y;
        data->state   = LV_INDEV_STATE_PRESSED;
    } else {
        data->state   = LV_INDEV_STATE_RELEASED;
    }
}

void lvgl_port_init(void)
{
    lcd_init(&lcd_dev);
    touch_init();
    lv_init();
    // ... 注册 disp_drv（详见 LCD_DRIVER_GUIDE §10.1）

    lv_indev_drv_init(&indev_drv);
    indev_drv.type    = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb = touch_lvgl_read_cb;   // ← 触摸接入
    indev = lv_indev_drv_register(&indev_drv);
}
```

之后 LVGL 的按钮、滑条、键盘全部可以点击了。

### 10.4 画触摸轨迹

把触摸点连成线，画到 LCD 上做"涂鸦板"：

```c
static uint16_t last_x = 0, last_y = 0;
static bool has_last = false;

void draw_touch_point(lcd_dev_t *lcd, touch_dev_t *t)
{
    uint16_t dot[9] = { COLOR_RED, COLOR_RED, COLOR_RED,
                        COLOR_RED, COLOR_RED, COLOR_RED,
                        COLOR_RED, COLOR_RED, COLOR_RED };
    lcd_flush(lcd, t->x - 1, t->y - 1, t->x + 2, t->y + 2, dot);
}

void app_main(void)
{
    lcd_dev_t lcd;
    lcd_init(&lcd);
    lcd_fill_color(&lcd, COLOR_WHITE);
    touch_init();

    while (1) {
        touch_dev_t t;
        if (touch_read(&t)) {
            if (has_last) {
                // 在 last→t 之间用 Bresenham 画线（此处简化）
                draw_touch_point(&lcd, &t);
            } else {
                draw_touch_point(&lcd, &t);
                has_last = true;
            }
            last_x = t.x; last_y = t.y;
        } else {
            has_last = false;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
```

### 10.5 降低功耗

触摸空闲时关闭 XPT2046 的 ADC（省电 ~2mA）：

```c
esp_lcd_touch_enter_sleep(touch_handle);   // 关闭 ADC
// ... 几分钟后 ...
esp_lcd_touch_exit_sleep(touch_handle);    // 唤醒
```

---

## 附录：关键 API 速查表

| API | 所在头文件 | 一句话作用 |
|---|---|---|
| `spi_bus_initialize` | `driver/spi_master.h` | 申请并初始化一个 SPI 总线 |
| `esp_lcd_new_panel_io_spi` | `esp_lcd_panel_io.h` | 创建 SPI panel IO（LCD 与 Touch 共用） |
| `esp_lcd_touch_new_spi_xpt2046` | `esp_lcd_touch_xpt2046.h` | 创建 XPT2046 驱动实例 |
| `ESP_LCD_TOUCH_IO_SPI_XPT2046_CONFIG` | `esp_lcd_touch_xpt2046.h` | 一键配置 XPT2046 用的 panel_io_spi |
| `esp_lcd_touch_read_data` | `esp_lcd_touch.h` | 触发一次 SPI 采样（驱动内部调用） |
| `esp_lcd_touch_get_coordinates` | `esp_lcd_touch.h` | 取出缓存的坐标（取一次清空） |
| `esp_lcd_touch_get_data` | `esp_lcd_touch.h` | 同上，但支持多点（v1.2+ 新 API） |
| `esp_lcd_touch_set_swap_xy` | `esp_lcd_touch.h` | 运行时切换 X/Y |
| `esp_lcd_touch_set_mirror_x/y` | `esp_lcd_touch.h` | 运行时切换 X/Y 镜像 |
| `esp_lcd_touch_register_interrupt_callback` | `esp_lcd_touch.h` | 注册中断回调 |
| `esp_lcd_touch_enter_sleep` | `esp_lcd_touch.h` | 进入低功耗（关 ADC） |
| `esp_lcd_touch_exit_sleep` | `esp_lcd_touch.h` | 退出低功耗 |

---

## 推荐阅读

- 官方文档：[LCD Touch Panel - ESP-IDF 编程指南](https://docs.espressif.com/projects/esp-idf/zh_CN/latest/esp32s3/api-reference/peripherals/lcd_touch.html)
- 配套 LCD 文档：[`08_SPI_LCD/docs/LCD_DRIVER_GUIDE.md`](../08_SPI_LCD/docs/LCD_DRIVER_GUIDE.md)
- XPT2046 数据手册：[搜索 "XPT2046 datasheet pdf"](https://www.google.com/search?q=XPT2046+datasheet)
- atanisoft 驱动仓库：<https://github.com/atanisoft/esp_lcd_touch_xpt2046>
- 本工程源码：[`components/touch_set/`](../../components/touch_set/)、[`main/9.SPI_Touch.c`](../../main/9.SPI_Touch.c)

---

> 文档版本：v1.0 · 适配 ESP-IDF v5.5.5 · 配合 `08_SPI_LCD/docs/LCD_DRIVER_GUIDE.md` 阅读
