# 第4章：日志系统、Shell 与 RTT 调试通道

## 4.1 本章概述

本章介绍 Zephyr 的三个核心调试和交互子系统：

- **Logging 子系统**：分级日志输出，支持多种后端
- **Shell 子系统**：交互式命令行，支持内置和自定义命令
- **RTT (Real-Time Transfer)**：通过 J-Link 调试器传输日志和 Shell 数据，无需额外的 UART 连接

这三个子系统协同工作，形成高效的嵌入式调试工作流。

## 4.2 Zephyr 日志子系统

### 4.2.1 架构概览

```
应用程序 (LOG_INF, LOG_DBG, ...)
        │
        ▼
┌─────────────────────────┐
│   日志前端 (Frontend)     │  ← 宏展开、参数格式化
└───────────┬─────────────┘
            │
            ▼
┌─────────────────────────┐
│   过滤层 (Filtering)      │  ← 模块级 / 全局级别过滤
└───────────┬─────────────┘
            │
            ▼
┌─────────────────────────┐
│   后端层 (Backends)       │  ← RTT / UART / SWO / FS / Net
└─────────────────────────┘
```

日志消息从产生到输出经过三个处理阶段：

1. **前端**：应用调用 `LOG_INF` 等宏，预处理器展开并捕获日志级别、模块名、格式字符串和参数
2. **过滤**：根据编译时级别（`LOG_LEVEL_INF`）和运行时过滤规则，决定是否输出
3. **后端**：将日志转换为特定格式并通过硬件接口输出

### 4.2.2 日志模块注册

```c
#include <zephyr/logging/log.h>

/* 基本注册：模块名 + 日志级别 */
LOG_MODULE_REGISTER(my_module, LOG_LEVEL_INF);

/* 高级注册：额外指定日志后端配置 */
LOG_MODULE_REGISTER(my_module, LOG_LEVEL_DBG);
```

**每个 .c 文件需要独立的 LOG_MODULE_REGISTER**。不同文件的日志可以通过模块名区分和过滤。

### 4.2.3 日志级别

| 级别 | 枚举值 | 宏 | 用途 | 编译后存在 |
|---|---|---|---|---|
| 关闭 | 0 | `LOG_LEVEL_NONE` | 完全禁用日志 | 否 |
| 错误 | 1 | `LOG_LEVEL_ERR` | 严重错误 | 是 |
| 警告 | 2 | `LOG_LEVEL_WRN` | 警告信息 | 是 |
| 信息 | 3 | `LOG_LEVEL_INF` | 常规信息 | 是 |
| 调试 | 4 | `LOG_LEVEL_DBG` | 调试信息 | 是 |

**编译时过滤**：
- 设置 `LOG_LEVEL_INF` 后，所有 `LOG_DBG` 调用在编译阶段被移除，不占任何运行时资源
- 这是 Zephyr 日志系统的重要设计原则：**零开销的调试日志**

**运行时过滤**（仅在编译时级别 ≥ 运行时级别时生效）：
```c
/* 运行时修改日志级别（仅限编译时未过滤的级别） */
#include <zephyr/logging/log_ctrl.h>
log_filter_set(LOG_MODULE_NAME, LOG_LEVEL_DBG);
```

### 4.2.4 日志输出格式

默认输出格式：

```
[timestamp] <level> <module>: <message>
```

示例：
```
[00:00:05.123] <inf> log_demo: System uptime: 5123 ms
[00:00:05.456] <wrn> log_demo: Temperature threshold exceeded
[00:00:05.789] <err> sensor_demo: Failed to read sensor: -5
```

**格式组成**：
- `[timestamp]`：自启动以来的时间
- `<level>`：日志级别缩写 (err/wrn/inf/dbg)
- `<module>`：`LOG_MODULE_REGISTER` 注册的模块名
- `<message>`：用户提供的格式字符串和参数

### 4.2.5 日志宏详解

```c
/* 标准级别宏 */
LOG_ERR("Error code: %d", err);
LOG_WRN("Battery low: %d%%", pct);
LOG_INF("Sensor reading: %d.%06d hPa", val.val1, val.val2);
LOG_DBG("Register 0x%02x = 0x%02x", addr, value);

/* 十六进制转储 */
LOG_HEXDUMP_DBG(buffer, 16, "SPI RX data:");
LOG_HEXDUMP_ERR(regs, 4, "Fault registers:");

/* 条件日志 */
if (ret < 0) {
    LOG_ERR("I2C write failed at addr 0x%02x: %d", addr, ret);
}

/* 打印（无条件输出） */
LOG_PRINTK("Always printed, bypasses filtering\n");
```

### 4.2.6 立即模式 vs 延迟模式

| 特性 | Immediate (立即模式) | Deferred (延迟模式) |
|---|---|---|
| Kconfig | `CONFIG_LOG_MODE_IMMEDIATE=y` | `CONFIG_LOG_MODE_DEFERRED=y` |
| 日志写入 | 调用 LOG_* 时立即格式化并输出 | 先存入缓冲区，由后台线程处理 |
| CPU 占用 | 每条日志占用调用者线程时间 | 格式化在后端线程，调用者快速返回 |
| 实时性 | 高（日志时间戳更精确） | 中等（日志可能略有延迟） |
| ISR 安全 | 不可用（复杂格式化操作） | 可用（ISR 仅写入缓冲区） |
| RAM 占用 | 最小（无缓冲区） | 较大（需要日志缓冲区） |
| 推荐场景 | 少量日志、实时性高 | **推荐**，尤其是 ISR 和并发场景 |

**本教程使用延迟模式的原因**：
- 日志格式化在线程上下文中完成，对应用性能影响小
- ISR 中可以安全地调用日志宏
- RTT 后端在延迟模式下更稳定

## 4.3 RTT (Real-Time Transfer) 协议

### 4.3.1 什么是 RTT？

RTT 是 SEGGER 公司为 J-Link 调试器开发的实时数据传输协议。它通过 **SWD/JTAG 调试接口** 在目标 MCU 和调试主机之间传输数据，无需额外的 UART 引脚或外部硬件。

**RTT 的核心原理**：
- 目标 RAM 中分配环形缓冲区 (ring buffer)
- 应用代码写入数据到上行缓冲区 (Up Buffer)
- J-Link 调试器通过 SWD 接口直接读取目标 RAM，将数据传送到主机
- 主机 J-Link RTT Viewer 显示数据

### 4.3.2 RTT 的优势

| 对比 | RTT | UART | SWO |
|---|---|---|---|
| 额外引脚 | 无（走 SWD） | TX + RX (2 根) | SWO (1 根) |
| 速度 | ~1 MB/s | 115200 bps (0.1 MB/s) | ~10 MB/s |
| 是否占用外设 | 否 | 占用 UART 外设 | 占用 SWO 引脚 |
| 主机软件 | J-Link RTT Viewer | 任意串口终端 | J-Link SWO Viewer |
| 功耗 | 无额外功耗 | UART 外设有功耗 | SWO 引脚有功耗 |
| 双向通信 | 是（上下行双向） | 通常仅下行 | 仅下行（调试器→主机） |

> 对于 nRF52840 DK（板载 J-Link OB），RTT 是**零额外硬件成本**的最佳选择。

### 4.3.3 RTT 相关 Kconfig 选项

```ini
CONFIG_USE_SEGGER_RTT=y       # 启用 SEGGER RTT 库
CONFIG_RTT_CONSOLE=y          # 将 RTT 作为 printk 控制台
CONFIG_LOG_BACKEND_RTT=y      # 日志通过 RTT 输出
CONFIG_SHELL_BACKEND_RTT=y    # Shell 通过 RTT 交互
```

**缓冲区配置**（可选，在 prj.conf 中覆盖默认值）：
```ini
CONFIG_RTT_UP_BUFFER_SIZE=2048    # 上行缓冲区（目标 → 主机）
CONFIG_RTT_DOWN_BUFFER_SIZE=16    # 下行缓冲区（主机 → 目标，用于 Shell 输入）
CONFIG_RTT_TX_RETRY_CNT=4         # 缓冲区满时的重试次数
```

### 4.3.4 J-Link RTT Viewer 使用

**启动步骤**：

1. 将 nRF52840 DK 通过 USB 连接到电脑（DK 的 J-Link USB 口，非 nRF USB 口）
2. 启动 J-Link RTT Viewer

```bash
# macOS
open /Applications/SEGGER/JLink/JLinkRTTViewer.app

# Linux
JLinkRTTViewerExe
```

3. 配置连接参数：
   - **Device**: nRF52840_xxAA
   - **Target Interface**: SWD
   - **Speed**: 4000 kHz (默认)

4. 点击 "OK" 连接。如果 RTT 控制块在 RAM 中已初始化，RTT Viewer 将自动显示日志输出。

5. **Shell 交互**：在 RTT Viewer 底部的输入框中输入命令，按 Send 发送。

### 4.3.5 常见 RTT 问题

| 问题 | 原因 | 解决方案 |
|---|---|---|
| RTT Viewer 显示 "Could not find RTT Control Block" | 应用未启动或 RTT 控制块地址不匹配 | 确认应用已烧录并运行；尝试手动设置 RTT 搜索范围 |
| 日志数据不完整/丢失 | 上行缓冲区太小 | 增大 `CONFIG_RTT_UP_BUFFER_SIZE` |
| Shell 输入无响应 | 下行缓冲区为 0 | 设置 `CONFIG_SHELL_BACKEND_RTT=y` 并确保下行缓冲区 ≥ 16 |
| 断开后重连看不到日志 | RTT 缓冲区持续写入，Viewer 只显示增量 | 重启 RTT Viewer 或清空缓冲区 |

## 4.4 Shell 子系统

### 4.4.1 架构设计

```
用户输入 (RTT/UART/Telnet)
        │
        ▼
┌───────────────────────────┐
│   Shell Backend            │  ← RTT / UART / Telnet
└───────────┬───────────────┘
            │
            ▼
┌───────────────────────────┐
│   Shell Core               │  ← 命令解析、Tab 补全、历史记录
└───────────┬───────────────┘
            │
            ▼
┌───────────────────────────┐
│   Shell Commands           │  ← 内置 + 用户自定义命令
└───────────────────────────┘
```

### 4.4.2 内置命令

Zephyr Shell 子系统包含丰富的内置命令：

| 命令 | 功能 | 示例 |
|---|---|---|
| `help` | 列出所有已注册命令 | `help` |
| `kernel` | 内核信息（线程、内存、uptime） | `kernel threads` |
| `device` | 设备信息 | `device list` |
| `log` | 运行时日志控制 | `log status` |
| `version` | 版本信息 | `version` |
| `history` | 命令历史 | `history` |
| `clear` | 清屏 | `clear` |
| `resize` | 修改终端大小 | `resize` |

**启用内置命令的 Kconfig：**

```ini
CONFIG_SHELL_KERNEL=y     # kernel 命令
CONFIG_SHELL_DEVICE=y     # device 命令
CONFIG_SHELL_LOG_BACKEND=y  # log 命令
```

### 4.4.3 自定义命令：SHELL_CMD 和 SHELL_CMD_ARG

Zephyr 提供两种命令注册宏：

**SHELL_CMD — 简单命令（固定参数个数）：**

```c
static int cmd_hello(const struct shell *sh, size_t argc, char **argv)
{
    shell_print(sh, "Hello from Zephyr!");
    return 0;
}

SHELL_CMD(hello, NULL, "Print hello message", cmd_hello);
```

**SHELL_CMD_ARG — 复杂命令（可变参数，子命令模式）：**

```c
static int cmd_demo(const struct shell *sh, size_t argc, char **argv)
{
    /* argc: 参数个数（包括命令名本身）
     * argv: 参数数组  */
    if (strcmp(argv[1], "subcmd") == 0) {
        /* 处理子命令 */
    }
    return 0;
}

/* 参数说明：
 *   第1参数: 命令名
 *   第2参数: 子目录 (NULL = 根目录)
 *   第3参数: 帮助字符串
 *   第4参数: 处理函数
 *   第5参数: 最少参数个数 (含命令名)
 *   第6参数: 最多参数个数 (0 = 无限制)
 */
SHELL_CMD_ARG(demo, NULL, "Demo commands: led on|off, info",
              cmd_demo, 2, 0);
```

### 4.4.4 Shell 命令开发模式

**模式一：简单子命令分发**

```c
static int cmd_demo(const struct shell *sh, size_t argc, char **argv)
{
    if (argc < 2) {
        shell_help(sh);  /* 显示帮助信息 */
        return -EINVAL;
    }

    if (strcmp(argv[1], "on") == 0) {
        /* 处理 "demo on" */
    } else if (strcmp(argv[1], "off") == 0) {
        /* 处理 "demo off" */
    }
    return 0;
}
```

**模式二：使用 SHELL_SUBCMD_SET_CREATE 创建子命令组**

```c
/* 定义子命令集 */
SHELL_SUBCMD_SET_CREATE(sub_demo, (demo));

SHELL_SUBCMD_ADD((demo), led_on, NULL, "Turn LED on", cmd_led_on, 1, 0);
SHELL_SUBCMD_ADD((demo), led_off, NULL, "Turn LED off", cmd_led_off, 1, 0);

/* 注册到根目录 */
SHELL_CMD_REGISTER(demo, &sub_demo, "LED demo commands", NULL);
```

### 4.4.5 Shell 常用辅助函数

```c
/* 向 shell 终端输出文本 */
shell_print(sh, "Value: %d", value);

/* 输出带颜色的文本 */
shell_warn(sh, "Warning threshold exceeded");  /* 黄色 */
shell_error(sh, "Fatal error occurred");        /* 红色 */
shell_info(sh, "Operation completed");          /* 默认色 */

/* 显示命令帮助 */
shell_help(sh);

/* 获取 shell 的 fprintf 风格输出 */
shell_fprintf(sh, SHELL_NORMAL, "Formatted: %04x\n", val);
```

## 4.5 Shell 后端对比

| 后端 | Kconfig | 连接方式 | 适用场景 |
|---|---|---|---|
| RTT | `CONFIG_SHELL_BACKEND_RTT=y` | SWD/JTAG (J-Link) | **开发调试**（推荐，无需额外引脚） |
| UART | `CONFIG_SHELL_BACKEND_SERIAL=y` | UART TX/RX 引脚 | 生产控制台、外部 MCU 交互 |
| Telnet | `CONFIG_SHELL_BACKEND_TELNET=y` | Wi-Fi/Ethernet | 网络连接的生产设备 |
| Dummy | `CONFIG_SHELL_BACKEND_DUMMY=y` | 无 | 单元测试 |

## 4.6 日志后端对比

| 后端 | Kconfig | 优点 | 缺点 |
|---|---|---|---|
| RTT | `CONFIG_LOG_BACKEND_RTT=y` | 高速（~1 MB/s）、无额外引脚 | 需要 J-Link 调试器 |
| UART | `CONFIG_LOG_BACKEND_UART=y` | 标准接口、任何串口终端可读 | 速度慢、占用 UART 外设 |
| SWO | `CONFIG_LOG_BACKEND_SWO=y` | 高速、低 CPU 开销 | 需要 SWO 引脚（nRF52840 不支持） |
| File System | `CONFIG_LOG_BACKEND_FS=y` | 持久存储、离线分析 | 占用 Flash 写入寿命 |
| Network | `CONFIG_LOG_BACKEND_NET=y` | 远程诊断 | 需要网络栈 |
| Native Posix | 自动 | 嵌入式模拟器调试 | 仅模拟环境 |

## 4.7 调试工作流最佳实践

### 4.7.1 开发阶段：RTT 日志 + RTT Shell

```
nRF52840 DK (J-Link USB) ──── PC
    │
    ├── RTT Up Buffer   → 日志输出 → J-Link RTT Viewer (Terminal 选项卡)
    └── RTT Down Buffer ← Shell 输入 ← J-Link RTT Viewer (All Terminals)
```

**优点**：
- 一根 USB 线完成烧录、调试和日志查看
- 日志和 Shell 协作：日志显示系统状态，Shell 交互式查询和控制
- 不需要占用 UART 引脚，UART 可用于与其他 MCU 通信

### 4.7.2 生产阶段：日志分级 + UART Shell

```
nRF52840 DK (UART 引脚) ──── 外部设备 / 串口终端
    │
    ├── 日志级别降为 WRN（减少日志量）
    └── Shell 通过 UART 提供维护接口
```

### 4.7.3 典型调试会话示例

```
[RTT Viewer 日志输出]
[00:00:00.000] <inf> log_demo: === nRF52840 Zephyr Tutorial - Chapter 04 ===
[00:00:00.001] <inf> log_demo: Logging + Shell + RTT Demo
[00:00:00.001] <inf> log_demo: Shell ready. Type 'help' or press Tab
[00:00:03.000] <inf> log_demo: System uptime: 3000 ms
[00:00:06.000] <inf> log_demo: System uptime: 6000 ms

[RTT Viewer 输入栏 — 用户输入 Shell 命令]
> help
  demo      : Demo commands: led on|off, info
  kernel    : Kernel commands
  device    : Device commands
  ...

> demo led on
  LED is now ON

> demo info
  === System Info ===
  Kernel Version: Zephyr version 3.6.99
  Board:          nrf52840dk_nrf52840
  Uptime:         12500 ms
  Log Mode:       Deferred
  Shell Backend:  RTT
  All log levels demonstrated. Check RTT log output.
```

## 4.8 Kconfig 配置详解

本项目的 `prj.conf` 配置说明：

```ini
# 启用日志子系统
CONFIG_LOG=y

# 使用延迟模式（后台线程格式化日志）
CONFIG_LOG_MODE_DEFERRED=y

# 启用 Shell 子系统
CONFIG_SHELL=y

# Shell 后端：RTT（通过 J-Link SWD 通信）
CONFIG_SHELL_BACKEND_RTT=y

# 启用 SEGGER RTT 库
CONFIG_USE_SEGGER_RTT=y

# 将 RTT 作为 printk 控制台（printk 输出也走 RTT）
CONFIG_RTT_CONSOLE=y

# 日志输出到 RTT
CONFIG_LOG_BACKEND_RTT=y

# 关闭串口 Shell 后端（避免冲突）
CONFIG_SHELL_BACKEND_SERIAL=n
```

**关键点**：
- `CONFIG_SHELL_BACKEND_RTT=y` 和 `CONFIG_SHELL_BACKEND_SERIAL=n` 必须同时设置，避免 Shell 同时尝试使用两个后端
- `CONFIG_RTT_CONSOLE=y` 让 `printk()` 也通过 RTT 输出，统一输出通道
- 延迟模式需要足够的 RAM 存放日志缓冲区（默认 ~1024 字节）

## 4.9 构建与测试

```bash
cd chapter04-logging-shell
west build -b nrf52840dk_nrf52840
west flash
```

### 4.9.1 验证步骤

1. **连接 RTT**：
   - 打开 J-Link RTT Viewer
   - 选择 nRF52840_xxAA, SWD, 4000 kHz
   - 点击连接

2. **查看日志**：
   - 启动信息应出现在 RTT Viewer 的日志区域
   - 每 3 秒输出一次系统运行时间

3. **测试 Shell**：
   - 在 RTT Viewer 输入栏输入 `help` 并发送
   - 输入 `demo led on` 查看 LED 模拟控制
   - 输入 `demo info` 查看系统信息
   - 输入 `kernel threads` 查看线程列表

4. **测试 Tab 补全**：
   - 输入 `d` 然后按 Tab → 自动补全为 `demo`
   - 输入 `kernel ` 然后按 Tab → 显示 `kernel` 的子命令

### 4.9.2 预期日志输出

```
[00:00:00.000] <inf> log_demo: === nRF52840 Zephyr Tutorial - Chapter 04 ===
[00:00:00.001] <inf> log_demo: Logging + Shell + RTT Demo
[00:00:00.001] <inf> log_demo: Kernel version: Zephyr version 3.6.99
[00:00:00.001] <inf> log_demo: Board: nrf52840dk_nrf52840
[00:00:00.001] <inf> log_demo: Info message — always visible
[00:00:00.001] <wrn> log_demo: Warning message — visible
[00:00:00.001] <err> log_demo: Error message (simulated, no actual error)
[00:00:00.001] <inf> log_demo: Shell ready. Type 'help' or press Tab in RTT Viewer.
[00:00:00.001] <inf> log_demo: Available custom commands: demo led on|off, demo info
[00:00:03.000] <inf> log_demo: System uptime: 3000 ms
[00:00:06.000] <inf> log_demo: System uptime: 6000 ms
...
```

注意：`LOG_DBG` 消息不会出现，因为日志模块编译时级别为 `LOG_LEVEL_INF`。

### 4.9.3 启用调试日志

要查看所有调试日志，修改 `src/main.c`：

```c
// 将
LOG_MODULE_REGISTER(log_demo, LOG_LEVEL_INF);
// 改为
LOG_MODULE_REGISTER(log_demo, LOG_LEVEL_DBG);
```

重新构建后，`LOG_DBG` 消息将出现在输出中。

## 4.10 常见问题排查

| 问题 | 可能原因 | 解决方案 |
|---|---|---|
| RTT Viewer 无输出 | 缓冲区未初始化或地址错误 | 确认应用已烧录运行，尝试重启 RTT Viewer |
| Shell 命令无响应 | Shell 线程堆栈不足或后端未配置 | 检查 `CONFIG_SHELL_BACKEND_RTT=y` |
| LOG_DBG 不输出 | 编译时日志级别为 INF（过滤了 DBG） | 修改 `LOG_MODULE_REGISTER` 为 `LOG_LEVEL_DBG` |
| 延迟模式的日志有严重延迟 | 日志缓冲区过小或后台线程优先级过低 | 增大缓冲区或调整 Shell/Logging 线程优先级 |
| printk 和 LOG_INF 输出在不同通道 | RTT Console 未配置 | 设置 `CONFIG_RTT_CONSOLE=y` |
| 构建警告：SHELL_BACKEND_SERIAL 冲突 | 同时启用了多个 Shell 后端 | 确保 `CONFIG_SHELL_BACKEND_SERIAL=n`（使用 RTT） |

## 4.11 高级技巧

### 4.11.1 使用字典日志 (Dictionary Logging)

Zephyr 支持字典日志模式，将格式字符串替换为短 ID，大幅减少日志数据量：

```ini
CONFIG_LOG_DICTIONARY_SUPPORT=y
```

### 4.11.2 运行时日志控制

通过 Shell 内置的 `log` 命令动态控制日志：

```
> log status                    # 查看日志状态
> log disable                   # 禁用所有日志
> log enable                    # 重新启用
> log disable log_demo          # 禁用模块 log_demo 的日志
> log enable dbg log_demo       # 为模块 log_demo 启用 DBG 级别
```

### 4.11.3 RTT 带宽优化

```ini
# 调整上行缓冲区（平衡 RAM 和吞吐量）
CONFIG_RTT_UP_BUFFER_SIZE=4096

# 使用无阻塞模式（缓冲区满时丢弃而非阻塞）
CONFIG_RTT_TX_RETRY_CNT=0
```

## 4.12 小结

本章完成了 Zephyr 日志、Shell 和 RTT 子系统的学习：

- **日志子系统**：三级流水线架构（前端→过滤→后端），编译时零开销调试
- **延迟模式 vs 立即模式**：延迟模式推荐用于 ISR 和多线程场景
- **RTT (Real-Time Transfer)**：通过 SWD 接口高速传输日志和 Shell 数据，无需额外引脚
- **Shell 子系统**：交互式命令行，支持内置命令和自定义命令（`SHELL_CMD_ARG`）
- **调试工作流**：RTT 日志 + RTT Shell 是 nRF52840 DK 开发的最佳实践

本教程第 1-4 章覆盖了 Zephyr 开发的四大基础模块：
1. 环境搭建与 Devicetree (GPIO)
2. 中断、PWM 与定时器
3. I2C 通信与传感器 API
4. 日志、Shell 与 RTT 调试

这些模块构成了大多数 nRF52840 嵌入式项目的基础框架。
