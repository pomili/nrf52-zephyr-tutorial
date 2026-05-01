# 第1章：Zephyr 环境搭建与 Blinky 入门

## 1.1 什么是 Zephyr RTOS？

Zephyr 是一个由 Linux 基金会托管的开源实时操作系统（RTOS），专为资源受限的嵌入式设备设计。它支持多种架构（ARM Cortex-M、RISC-V、x86、Xtensa 等），具有以下核心特性：

- **基于 Devicetree 的硬件抽象**：硬件配置与应用程序代码解耦
- **Kconfig 配置系统**：源自 Linux 内核，灵活控制功能模块
- **模块化驱动框架**：GPIO、I2C、SPI、Sensor 等子系统
- **丰富的网络协议栈**：BLE、Thread、Zigbee、TCP/IP
- **安全特性**：Trusted Firmware-M (TF-M) 集成

## 1.2 nRF Connect SDK 简介

Nordic Semiconductor 的 nRF Connect SDK (NCS) 是基于 Zephyr 的完整软件开发套件，专为 nRF52、nRF53、nRF91 系列芯片优化。NCS 在 Zephyr 基础上增加了：

- 蓝牙 LE 协议栈 (SoftDevice Controller)
- Matter、Thread、Zigbee 协议栈
- nRF 系列外设 HAL 驱动
- 功耗优化和 DFU (Device Firmware Update) 支持

本教程使用 nRF Connect SDK v2.6+ 版本，对应的 Zephyr 版本为 3.6+。

## 1.3 开发环境安装

### 1.3.1 macOS 安装步骤

**第一步：安装命令行工具**

```bash
# 安装 Homebrew（如果没有安装）
/bin/bash -c "$(curl -fsSL https://raw.githubusercontent.com/Homebrew/install/HEAD/install.sh)"

# 安装必要工具
brew install cmake ninja gperf python3 ccache qemu dtc wget \
             libmagic openocd
```

**第二步：获取 nRF Connect SDK**

```bash
# 安装 nRF Command Line Tools（包含 nrfjprog）
# 从 Nordic 官网下载或使用 Homebrew
brew install --cask nordic-nrf-command-line-tools

# 安装 west 工具
pip3 install west

# 初始化 west 工作空间
mkdir ~/ncs && cd ~/ncs
west init -m https://github.com/nrfconnect/sdk-nrf --mr v2.6.0
west update
```

**第三步：安装 Python 依赖**

```bash
pip3 install -r ~/ncs/zephyr/scripts/requirements.txt
pip3 install -r ~/ncs/nrf/scripts/requirements.txt
pip3 install -r ~/ncs/bootloader/mcuboot/scripts/requirements.txt
```

**第四步：设置环境变量**

将以下内容添加到 `~/.zshrc`：

```bash
export ZEPHYR_BASE=~/ncs/zephyr
export ZEPHYR_TOOLCHAIN_VARIANT=gnuarmemb
export GNUARMEMB_TOOLCHAIN_PATH=/usr/local
```

### 1.3.2 Linux (Ubuntu) 安装步骤

```bash
# 安装系统依赖
sudo apt update
sudo apt install --no-install-recommends git cmake ninja-build \
    gperf ccache dfu-util device-tree-compiler wget \
    python3-dev python3-pip python3-setuptools \
    python3-tk python3-wheel xz-utils file \
    make gcc gcc-multilib g++-multilib libsdl2-dev libmagic1

# 安装 west
pip3 install west

# 初始化工作空间
mkdir ~/ncs && cd ~/ncs
west init -m https://github.com/nrfconnect/sdk-nrf --mr v2.6.0
west update

# 安装 Python 依赖
pip3 install -r ~/ncs/zephyr/scripts/requirements.txt
pip3 install -r ~/ncs/nrf/scripts/requirements.txt
pip3 install -r ~/ncs/bootloader/mcuboot/scripts/requirements.txt

# 安装 GNU Arm Embedded Toolchain
wget https://developer.arm.com/-/media/Files/downloads/gnu-rm/10.3-2021.10/gcc-arm-none-eabi-10.3-2021.10-x86_64-linux.tar.bz2
sudo tar -xjf gcc-arm-none-eabi-10.3-2021.10-x86_64-linux.tar.bz2 -C /opt

# 设置环境变量 (~/.bashrc)
export ZEPHYR_BASE=~/ncs/zephyr
export ZEPHYR_TOOLCHAIN_VARIANT=gnuarmemb
export GNUARMEMB_TOOLCHAIN_PATH=/opt/gcc-arm-none-eabi-10.3-2021.10
```

## 1.4 West 工作空间结构

安装完成后，你的 `~/ncs` 目录结构如下：

```
~/ncs/
├── .west/              # west 配置目录
├── bootloader/         # MCUboot 引导程序
├── modules/            # 第三方模块（HAL、加密库等）
├── nrf/                # Nordic 扩展（库、驱动、示例）
├── nrfxlib/            # Nordic 专有协议栈库
├── test/               # 测试框架
├── tools/              # 构建辅助工具
└── zephyr/             # Zephyr 内核源码
    ├── arch/           # 架构相关代码
    ├── boards/         # 板级支持
    ├── drivers/        # 设备驱动
    ├── include/        # 公共头文件
    ├── kernel/         # 内核实现
    ├── samples/        # 官方示例
    ├── subsys/         # 子系统（日志、Shell、存储等）
    └── tests/          # 测试用例
```

## 1.5 Devicetree 概念

### 1.5.1 什么是 Devicetree？

Devicetree（设备树）是一种硬件描述语言，用于将硬件信息与操作系统内核解耦。在 Zephyr 中，Devicetree 描述了：

- SoC 外设（GPIO、I2C、SPI、UART 等）
- 板级外设（LED、按钮、传感器）
- 引脚映射和配置
- 时钟和电源域

Zephyr 的构建系统将 Devicetree 源文件（.dts）编译为 C 宏，应用程序通过这些宏访问硬件。

### 1.5.2 Devicetree 宏与别名

**常用宏：**

| 宏 | 用途 | 示例 |
|---|---|---|
| `DT_ALIAS(name)` | 通过别名获取节点标识符 | `DT_ALIAS(led0)` |
| `DT_NODELABEL(label)` | 通过节点标签获取节点标识符 | `DT_NODELABEL(uart0)` |
| `DT_PATH(path)` | 通过路径获取节点标识符 | `DT_PATH(soc, uart_40002000)` |
| `DT_COMPAT_GET_ANY_STATUS_OKAY(compat)` | 获取任意兼容并启用的设备 | `DT_COMPAT_GET_ANY_STATUS_OKAY(nordic_nrf_temp)` |
| `GPIO_DT_SPEC_GET(node_id, prop)` | 从节点属性获取 GPIO 描述符 | `GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios)` |
| `PWM_DT_SPEC_GET(node_id)` | 从节点获取 PWM 描述符 | `PWM_DT_SPEC_GET(DT_ALIAS(pwm_led0))` |

**nRF52840 DK 的预定义别名：**

| 别名 | 硬件资源 | 用途 |
|---|---|---|
| `led0` | P0.13 | LED 1（绿色） |
| `led1` | P0.14 | LED 2（绿色） |
| `led2` | P0.15 | LED 3（绿色） |
| `led3` | P0.16 | LED 4（绿色） |
| `sw0` | P0.11 | 按钮 1 |
| `sw1` | P0.12 | 按钮 2 |
| `sw2` | P0.24 | 按钮 3 |
| `sw3` | P0.25 | 按钮 4 |
| `i2c0` | P0.27 (SDA), P0.26 (SCL) | Arduino I2C 接口 |
| `spi1` | P0.29-31 | Arduino SPI 接口 |
| `qspi` | P0.17-20 | 外部 QSPI Flash (MX25R64) |

### 1.5.3 `gpio_dt_spec` 结构体

`gpio_dt_spec` 是 Zephyr GPIO 驱动框架中的核心结构体，封装了 GPIO 操作所需的所有信息：

```c
struct gpio_dt_spec {
    const struct device *port;   // GPIO 端口设备指针
    gpio_pin_t pin;              // 引脚编号
    gpio_dt_flags_t dt_flags;    // 标志位（方向、偏置、驱动强度等）
};
```

**GPIO 标志位说明：**

| 标志 | 含义 |
|---|---|
| `GPIO_ACTIVE_LOW` | 低电平为有效状态（nRF52840 DK 的 LED 使用此模式） |
| `GPIO_ACTIVE_HIGH` | 高电平为有效状态 |
| `GPIO_INPUT` | 配置为输入 |
| `GPIO_OUTPUT` | 配置为输出 |
| `GPIO_PULL_UP` | 启用上拉电阻 |
| `GPIO_PULL_DOWN` | 启用下拉电阻 |
| `GPIO_OPEN_DRAIN` | 开漏输出 |

## 1.6 nRF52840 DK LED 的 Active-Low 说明

nRF52840 DK 上的 4 个用户 LED 采用**共阳极**连接方式：

- LED 阳极通过限流电阻连接到 VDD（3.3V）
- LED 阴极连接到 nRF52840 的 GPIO 引脚

因此：
- **高电平输出 (3.3V)**：LED 两端电压差为 0，**LED 熄灭**
- **低电平输出 (0V)**：LED 两端电压差为 3.3V，**LED 点亮**

这就是 "active-low" 的含义：逻辑上的"激活"（点亮 LED）对应物理上的低电平。Zephyr 的 GPIO API 会自动处理这一逻辑反转：

```c
/* 即使硬件是 active-low，API 也能正确对应逻辑状态 */
gpio_pin_set_dt(&led, 1);   // 点亮 LED（GPIO 输出低电平）
gpio_pin_set_dt(&led, 0);   // 熄灭 LED（GPIO 输出高电平）
```

## 1.7 `k_msleep` vs `k_sleep`

Zephyr 提供了两种最常用的延时函数：

| 特性 | `k_msleep(ms)` | `k_sleep(duration)` |
|---|---|---|
| 参数类型 | `int32_t` 毫秒值 | `k_timeout_t` |
| 精度 | 毫秒 | 任意精度（tick、ms、us、forever） |
| 实现 | 宏，内部调用 `k_sleep` | 内核函数 |
| 典型用法 | 简短延时（ms 级别） | 灵活延时控制 |
| 示例 | `k_msleep(500);` | `k_sleep(K_MSEC(500));` |
| 永久睡眠 | 不适用 | `k_sleep(K_FOREVER);` |

两者的行为相同：让出 CPU 给其他线程，经过指定时间后恢复运行。对于大多数应用场景，`k_msleep` 更简洁易读。

## 1.8 项目文件解析

### 1.8.1 CMakeLists.txt

```cmake
cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(chapter01_setup)
target_sources(app PRIVATE src/main.c)
```

逐行解释：

1. **`cmake_minimum_required(VERSION 3.20.0)`**：指定 CMake 最低版本要求。Zephyr 3.6+ 需要 CMake 3.20 或更高版本。

2. **`find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})`**：
   - `find_package(Zephyr REQUIRED)` 在系统中查找 Zephyr CMake 包
   - `HINTS $ENV{ZEPHYR_BASE}` 指定在 `ZEPHYR_BASE` 环境变量指向的目录中优先搜索
   - 该语句会加载 Zephyr 的构建系统基础设施，包括编译器配置、设备树处理、Kconfig 解析等

3. **`project(chapter01_setup)`**：定义项目名称。Zephyr 要求 project() 必须在 find_package 之后调用。

4. **`target_sources(app PRIVATE src/main.c)`**：将 main.c 添加到 Zephyr CMake 内置的 `app` 目标中。

### 1.8.2 prj.conf

`prj.conf` 是 Kconfig 配置文件片段。构建系统会将此文件的内容合并到最终的 `.config` 中。本章的 `prj.conf` 最小化 —— 不需要任何特殊配置，因为 GPIO 驱动默认启用。

常用 Kconfig 选项模式：
```ini
CONFIG_<模块名>=y     # 启用某个功能模块
CONFIG_<MODULE>_LOG_LEVEL_DBG=y    # 为该模块启用调试级别日志
```

### 1.8.3 src/main.c 解析

本章的 Blinky 程序展示了 Zephyr 应用的基本结构：

1. **头文件包含**：`<zephyr/kernel.h>` 提供内核 API，`<zephyr/drivers/gpio.h>` 提供 GPIO API
2. **设备树绑定**：`GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios)` 将硬件引脚与 C 结构体绑定
3. **设备就绪检查**：`gpio_is_ready_dt()` 验证 GPIO 端口可用
4. **引脚配置**：`gpio_pin_configure_dt()` 设置引脚方向
5. **主循环**：`while(1)` 中交替切换 LED 状态

## 1.9 构建与烧录工作流

### 1.9.1 标准构建命令

```bash
cd chapter01-setup

# 构建（仅编译，不烧录）
west build -b nrf52840dk_nrf52840

# 清理后重新构建
west build -b nrf52840dk_nrf52840 -p always

# 构建并将编译日志输出到文件
west build -b nrf52840dk_nrf52840 2>&1 | tee build.log
```

### 1.9.2 烧录到开发板

```bash
# 构建并烧录
west build -b nrf52840dk_nrf52840
west flash

# 使用 nrfjprog 直接烧录（west flash 的内部实现）
nrfjprog --program build/zephyr/zephyr.hex --chiperase --verify --reset

# 只擦除芯片
nrfjprog --eraseall
```

### 1.9.3 调试与串口输出

```bash
# 使用 J-Link RTT Viewer 查看日志
JLinkRTTViewer

# 或使用 minicom 查看 UART 串口输出
minicom -D /dev/ttyACM0 -b 115200
```

### 1.9.4 常用构建选项

```bash
# 详细输出
west build -b nrf52840dk_nrf52840 -v

# 指定构建目录
west build -b nrf52840dk_nrf52840 -d build_debug

# 查看 menuconfig
west build -b nrf52840dk_nrf52840 -t menuconfig

# 查看生成的设备树头文件
cat build/zephyr/include/generated/devicetree_generated.h

# 查看最终 .config
cat build/zephyr/.config
```

## 1.10 预期输出

烧录成功后，你将看到：

1. **串口输出**（通过 RTT 或 UART）：
   ```
   === nRF52840 Zephyr Tutorial - Chapter 01 ===
   Kernel version: Zephyr version 3.6.99
   Board: nrf52840dk_nrf52840
   LED blinky started. LED will toggle every 500 ms.
   ```

2. **LED 1 (led0)** 以 1 Hz 频率闪烁（500ms 亮，500ms 灭）

## 1.11 常见问题排查

| 问题 | 可能原因 | 解决方案 |
|---|---|---|
| `find_package(Zephyr)` 失败 | `ZEPHYR_BASE` 未设置 | 检查环境变量 `echo $ZEPHYR_BASE` |
| `error: 'DT_ALIAS' undeclared` | 头文件包含顺序不正确 | 确保 `<zephyr/kernel.h>` 或 `<zephyr/devicetree.h>` 在引用 DT 宏之前包含 |
| `GPIO_DT_SPEC_GET` 编译错误 | 别名 `led0` 在设备树中不存在 | 检查板级 DTS 文件确认别名名称 |
| LED 不闪烁 | GPIO 配置错误或引脚冲突 | 使用逻辑分析仪检查引脚电平 |
| `west flash` 失败 | nrfjprog 未安装或 J-Link 未连接 | 确认 J-Link 固件版本和连接状态 |

## 1.12 小结

本章完成了以下学习目标：

- 了解 Zephyr RTOS 和 nRF Connect SDK 的基本概念
- 完成 macOS / Linux 上的开发环境安装
- 理解 Devicetree 的工作原理和常用宏
- 掌握 `gpio_dt_spec` 结构体和 GPIO API
- 理解 nRF52840 DK 的 active-low LED 机制
- 熟悉 `west build/flash` 工作流

下一章将介绍 GPIO 中断、PWM 输出和内核定时器（k_timer）。
