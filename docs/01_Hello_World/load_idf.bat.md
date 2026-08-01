# `load_idf.bat` 使用说明

## 是什么

一个手动加载 ESP-IDF 开发环境的 Windows 批处理脚本。

- 脚本路径：`D:\software_download\code\idf\install\load_idf.bat`
- 适用环境：ESP-IDF **v5.5.5** + 离线安装包路径 `D:\software_download\code\idf\install`

## 为什么需要它

直接运行 ESP-IDF 自带的 `export.bat` 时会报 `Error: The following tools are not installed: python`，
原因是离线安装包里的 `idf-env` 工具在某些情况下无法正确把 Python 虚拟环境加入 `PATH`。
`load_idf.bat` 绕开 `idf-env`，直接以绝对路径设置好 `IDF_PATH`、`IDF_TOOLS_PATH` 和 `PATH`，
再调用 `export.bat` 完成剩下的初始化。

## 怎么用

### 1. 每次开新 cmd 窗口运行一次

**方式 A：双击运行**
资源管理器里找到 `D:\software_download\code\idf\install\load_idf.bat`，双击。会弹出一个 cmd 窗口并保持打开。

**方式 B：从 cmd 里运行**

```cmd
D:\software_download\code\idf\install\load_idf.bat
```

加载成功后窗口里会显示：

```
============================================================
  ESP-IDF v5.5.5 ready. Now you can run e.g.:
    cd /d "D:\software_download\code\idf\install\frameworks\esp-idf-v5.5.5\workspace\1.Hello World"
    idf.py build
============================================================
```

> 注意：环境变量只对**当前 cmd 窗口**有效。关掉窗口后下次还要重新运行一次。

### 2. 在加载好环境后编译项目

```cmd
cd /d "D:\software_download\code\idf\install\frameworks\esp-idf-v5.5.5\workspace\1.Hello World"
idf.py build
```

### 3. 验证环境是否生效

```cmd
where python
where idf.py
python --version
```

预期结果示例：

```
D:\...\python_env\idf5.5_py3.11_env\Scripts\python.exe
D:\...\frameworks\esp-idf-v5.5.5\tools\idf.py
Python 3.11.2
```

## 它做了什么

依次：

1. 设置 `IDF_PATH` 指向 ESP-IDF 框架目录 `frameworks\esp-idf-v5.5.5`。
2. 设置 `IDF_TOOLS_PATH` 指向离线安装根目录 `D:\software_download\code\idf\install`。
3. 设置 `IDF_PYTHON_ENV_PATH` 指向 Python 虚拟环境 `python_env\idf5.5_py3.11_env`。
4. 把下列工具加到 `PATH` 最前面：
   - ESP-IDF Python 虚拟环境（`Scripts`）
   - `idf-git` 2.44.0
   - `cmake` 3.30.2
   - `ninja`
   - `xtensa-esp-elf`（ESP32-S3 等 Xtensa 目标编译器）
   - `riscv32-esp-elf`（ESP32-C 系列 RISC-V 编译器）
   - ESP-IDF 内置 Python 3.11.2（兜底）
5. 清空 `PYTHONPATH`、`PYTHONHOME`，并设置 `PYTHONNOUSERSITE=True`，
   避免其它 Python 环境的干扰。
6. 调用 `%IDF_PATH%\export.bat` 完成 ESP-IDF 自己的环境初始化（注册 `idf.py`、`esptool.py` 等别名）。
7. 打印提示信息。

## 常见问题

### 跑完脚本 `python --version` 报“不是内部或外部命令”

可能原因：

- 旧的 cmd 窗口里残留了错误的 `IDF_PATH`。先关掉所有旧 cmd，再开一个新的运行脚本。
- 脚本中的路径写死了。如果你的 ESP-IDF 安装位置与本说明不一致，需要编辑脚本里的三个路径变量：
  - `IDF_PATH`
  - `IDF_TOOLS_PATH`
  - `IDF_PYTHON_ENV_PATH`

### 报 `'null' 不是内部或外部命令`

说明 `%IDF_PATH%` 为空（旧 cmd 残留）。关掉窗口开新 cmd 再跑。

### `idf.py build` 报工具链找不到

确认 `where xtensa-esp32s3-elf-gcc` 能输出实际路径，否则检查 `xtensa-esp-elf` 版本号是否仍是 `esp-14.2.0_20260121`（脚本里硬编码），不一致就改脚本里的目录名。

## 相关路径速查

| 用途 | 路径 |
| --- | --- |
| ESP-IDF 框架 | `D:\software_download\code\idf\install\frameworks\esp-idf-v5.5.5` |
| 离线安装根 | `D:\software_download\code\idf\install` |
| Python 虚拟环境 | `D:\software_download\code\idf\install\python_env\idf5.5_py3.11_env` |
| 内置 Python | `D:\software_download\code\idf\install\tools\idf-python\3.11.2\python.exe` |
| 工作区 | `D:\software_download\code\idf\install\frameworks\esp-idf-v5.5.5\workspace` |
| Hello World 示例 | `...\workspace\1.Hello World` 或 `...\workspace\01_Hello_World` |
