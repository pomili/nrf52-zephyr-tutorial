# Chapter 09: USB CDC ACM + HID 复合设备

## 1. nRF52840 USB 控制器概述

nRF52840 SoC 集成了一个 USB 2.0 Full-Speed（12 Mbps）设备控制器。该控制器支持：

- **USB 2.0 Full-Speed（12 Mbps）**：作为总线供电或自供电设备运行
- **最多 8 个双向端点**：包括一个控制端点（EP0）+ 7 个可配置的 IN/OUT 端点
- **批量传输（Bulk）、中断传输（Interrupt）、同步传输（Isochronous）**：支持所有标准 USB 传输类型
- **DMA 支持**：通过 EasyDMA 实现数据从 RAM 到 USB 的自动传输
- **无外部晶振**：使用内部 48 MHz 振荡器即可满足 USB 时钟精度要求（<= 0.25%）

### 1.1 nRF52840 DK 的 USB 接口

nRF52840 DK 上的 Micro-USB 接口（J2）连接方式如下：

| 信号 | nRF52840 引脚 | 说明 |
|------|--------------|------|
| VBUS  | P0.28 (USBDETECT) | USB 总线电压检测（5V） |
| D+    | USB_D+       | USB 差分数据正信号 |
| D-    | USB_D-       | USB 差分数据负信号 |

Micro-USB 接口同时供给 5V 电源，通过板载 LDO（低压差稳压器）转换为 3.3V 给 nRF52840 供电。

### 1.2 USB 设备枚举流程

当设备插入 USB 主机时，会经历以下状态转换：

```
Powered → Default → Address → Configured
```

1. **Powered**：检测到 VBUS，设备上电
2. **Default**：USB 总线复位后进入此状态，可通过控制端点 EP0 通信
3. **Address**：主机分配唯一的 7 位地址
4. **Configured**：主机读取完所有描述符，设备可以使用除 EP0 外的其他端点

此外还有一个 **Suspended** 状态，当总线在 3ms 内没有任何活动时进入，设备需将功耗降到最低。

## 2. Zephyr USB 设备协议栈

Zephyr 的 USB 设备支持分为以下层次：

```
┌─────────────────────────────────┐
│  USB Class Drivers              │
│  (CDC ACM, HID, MSC, etc.)      │
├─────────────────────────────────┤
│  USB Device Stack (USBD)        │
│  - Device descriptors           │
│  - Endpoint management          │
│  - Standard requests            │
├─────────────────────────────────┤
│  USB Device Controller (UDC)    │
│  - nRF USBD driver              │
│  - Hardware register access     │
└─────────────────────────────────┘
```

- **UDC 驱动层**（`zephyr_udc0`）：与 nRF52840 的 USBD 外设直接交互，管理端点、传输数据
- **USBD 中间层**：处理标准 USB 请求（GET_DESCRIPTOR、SET_CONFIGURATION 等）
- **USB 类驱动**：实现具体的 USB 设备类，如 CDC ACM、HID、MSC

### 2.1 使能 USB 设备栈

在 `prj.conf` 中配置：

```kconfig
CONFIG_USB_DEVICE_STACK=y
```

然后通过 devicetree 定义 USB 设备节点：

```dts
&zephyr_udc0 {
    cdc_acm_uart: cdc_acm_uart {
        compatible = "zephyr,cdc-acm-uart";
    };
};
```

在代码中调用 `usb_enable()` 即可启动 USB 设备：

```c
#include <zephyr/usb/usb_device.h>

usb_enable(status_callback);
```

## 3. USB CDC ACM（虚拟串口）

### 3.1 什么是 CDC ACM？

**CDC**（Communication Device Class）是 USB-IF 定义的标准通信设备类。**ACM**（Abstract Control Model）是其中的一个子类，用于模拟传统串口（如 RS-232）。

当 nRF52840 通过 USB 连接到电脑时，操作系统会检测到 CDC ACM 设备并自动分配一个虚拟 COM 口：

- **Windows**：COM3、COM4 …（可在设备管理器中查看）
- **Linux**：/dev/ttyACM0、/dev/ttyACM1 …
- **macOS**：/dev/cu.usbmodemXXXXX

### 3.2 CDC ACM 的端点配置

CDC ACM 需要以下端点：

- **控制端点 EP0**（默认）：管理设备配置
- **中断 IN 端点**：用于发送串口状态通知（如 DCD、DSR 变化）
- **批量 IN 端点**：从设备到主机的串口数据
- **批量 OUT 端点**：从主机到设备的串口数据

在 Zephyr 中，CDC ACM UART 驱动会自动配置这些端点。

### 3.3 Zephyr 中 CDC ACM UART 的使用

CDC ACM UART 在 Zephyr 中被抽象为标准的 UART 设备。配置 `CONFIG_USB_CDC_ACM=y` 后，可以通过 devicetree 节点获取设备：

```c
const struct device *uart = DEVICE_DT_GET(DT_NODELABEL(cdc_acm_uart));
```

使用方式与普通 UART 相同，支持三种模式：

1. **轮询模式**（Polling）：`uart_poll_in()` / `uart_poll_out()`
2. **中断驱动模式**（Interrupt-driven）：`uart_irq_rx_enable()` + 回调
3. **异步模式**（Async）：`uart_tx()` / `uart_rx_enable()` + 回调

本章使用**中断驱动模式**，具体步骤：

1. 设置 UART 回调：`uart_callback_set(uart, callback, NULL)`
2. 使能接收中断：`uart_irq_rx_enable(uart)`
3. 在回调中处理接收：

```c
static void uart_callback(const struct device *dev, void *user_data)
{
    while (uart_irq_update(dev) && uart_irq_is_pending(dev)) {
        if (uart_irq_rx_ready(dev)) {
            uint8_t c;
            while (uart_fifo_read(dev, &c, 1) == 1) {
                uart_fifo_fill(dev, &c, 1);  // Echo
            }
        }
    }
}
```

### 3.4 DTR 信号

DTR（Data Terminal Ready）是传统串口中的一条控制信号。在 USB CDC ACM 中，主机通过 DTR 信号告诉设备"终端已打开"。

- 当用户在电脑上打开串口终端工具（如 Putty、minicom）时，DTR = 1
- 当关闭终端工具时，DTR = 0

通过 `uart_line_ctrl_get()` 可以查询 DTR 状态：

```c
uint32_t dtr;
uart_line_ctrl_get(uart, UART_LINE_CTRL_DTR, &dtr);
```

在 DTR 为 1 时才发送欢迎信息是一个常见的做法，可以避免在没有终端连接时发送数据导致的缓冲区问题。

## 4. USB HID（人机接口设备）

### 4.1 什么是 HID？

HID（Human Interface Device）是定义输入/输出设备的 USB 类，支持：

- **键盘、鼠标**：最常用的 HID 设备
- **游戏手柄、摇杆**：更高自由度的输入
- **传感器**：温度、湿度等模拟输入
- **LED 指示灯**：输出控制（如键盘上的 CapsLock 灯）

HID 使用**中断传输**，具有固定的轮询间隔（由 bInterval 定义）。

### 4.2 HID 报告描述符

HID 设备的核心是**报告描述符**（Report Descriptor），它定义了设备发送给主机的数据格式。一个 HID 键盘的报告描述符定义了如下的 8 字节报告：

| 字节 | 说明 |
|------|------|
| 0 | 修饰键位图（Ctrl/Shift/Alt/GUI） |
| 1 | 保留（始终为 0x00） |
| 2-7 | 6 个并发按键的键码 |

**修饰键位图**：

| Bit | 修饰键 |
|-----|--------|
| 0 | Left Control |
| 1 | Left Shift |
| 2 | Left Alt |
| 3 | Left GUI（Windows 键） |
| 4 | Right Control |
| 5 | Right Shift |
| 6 | Right Alt |
| 7 | Right GUI |

**HID 键码**（部分常用）：

| 键码 | 按键 |
|------|------|
| 0x04 | A |
| 0x05 | B |
| 0x28 | Enter（回车） |
| 0x39 | CapsLock |
| 0x53 | NumLock |
| 0xE1 | Left Shift |
| 0xE5 | Right Shift |

### 4.3 Zephyr 中的 HID 键盘实现

在 Zephyr 3.6 中，HID 键盘通过以下方式配置：

```kconfig
CONFIG_USB_HID=y
CONFIG_USB_HID_DEVICE=y
CONFIG_USB_HID_KEYBOARD=y
```

发送键盘报告使用 `hid_int_ep_write()`：

```c
static int hid_send_key(uint8_t keycode)
{
    uint8_t report[8];
    memset(report, 0, sizeof(report));

    // 按下
    report[2] = keycode;
    hid_int_ep_write(0, report, sizeof(report), NULL);

    k_msleep(50);

    // 释放
    memset(report, 0, sizeof(report));
    hid_int_ep_write(0, report, sizeof(report), NULL);
}
```

每次按键需要发送两次报告：
1. **按下报告**：键码出现在 report[2] 位置
2. **释放报告**：全零报告，表示按键已弹起

如果不发送释放报告，主机将认为按键一直处于按下状态（按键重复）。

## 5. USB 设备描述符

### 5.1 描述符层次

USB 设备向主机提供的描述符层次为：

```
Device Descriptor
├── Configuration Descriptor
│   ├── Interface Descriptor (CDC ACM Control)
│   │   └── Endpoint (Interrupt IN)
│   ├── Interface Descriptor (CDC ACM Data)
│   │   ├── Endpoint (Bulk IN)
│   │   └── Endpoint (Bulk OUT)
│   └── Interface Descriptor (HID Keyboard)
│       ├── HID Descriptor
│       └── Endpoint (Interrupt IN)
├── String Descriptor 0 (LANGID)
├── String Descriptor 1 (Manufacturer)
├── String Descriptor 2 (Product)
└── String Descriptor 3 (Serial Number)
```

### 5.2 自定义 VID/PID 和字符串

通过 Kconfig 选项可以自定义设备信息：

```kconfig
CONFIG_USB_DEVICE_MANUFACTURER="Nordic"
CONFIG_USB_DEVICE_PRODUCT="nRF52840 USB Demo"
```

VID/PID 使用 Zephyr 默认值，如果需要修改，可以设置 `CONFIG_USB_VID` 和 `CONFIG_USB_PID`。

## 6. USB 电源管理

### 6.1 电源状态

nRF52840 USB 设备栈支持以下电源状态：

- **Connected**：检测到 VBUS 电压，表明 USB 线缆已插入
- **Disconnected**：VBUS 消失，线缆已拔出
- **Suspended**：总线 3ms 无活动，设备应进入低功耗模式（电流 < 2.5mA）
- **Resumed**：总线恢复到活动状态
- **Reset**：主机发起总线复位
- **Configured**：主机完成设备配置

### 6.2 状态回调

通过 `usb_enable()` 注册的回调函数可以捕获所有这些状态变化，用于：
- 在 Configured 后初始化 UART/HID 就绪状态
- 在 Suspended 后关闭非必要的外设以降低功耗
- 在 Disconnected 后复位所有状态

## 7. 复合设备设计考虑

当 nRF52840 作为 USB 复合设备（CDC ACM + HID Keyboard）时，需要考虑：

### 7.1 带宽分配

CDC ACM 使用**批量传输**，HID 使用**中断传输**。批量传输在总线空闲时占用剩余带宽，不影响中断传输的实时性。因此两者可以很好地共存。

### 7.2 端点数量

CDC ACM:
- EP0：控制
- EP1 IN：中断（串口状态通知）
- EP2 IN：批量（数据发送）
- EP3 OUT：批量（数据接收）

HID Keyboard:
- EP4 IN：中断（键盘报告）

共使用 5 个端点（包括 EP0），nRF52840 支持最多 8 个端点，足够使用。

### 7.3 接口数量

复合设备使用一个配置描述符包含多个接口描述符（IAD 或 Compound Device）。Zephyr USB 协议栈会自动处理接口编号。

## 8. 调试技巧

### 8.1 USB 枚举调试

- **Windows**：使用 USB Device Tree Viewer（`usbdeview.exe`）查看描述符解析结果
- **Linux**：`lsusb -v` 显示完整描述符
- **Zephyr**：`CONFIG_USB_DEVICE_LOG_LEVEL_DBG=y` 打印 USB 栈调试信息

### 8.2 CDC ACM 通信调试

- 使用 `minicom`、`screen` 或 `picocom` 在 Linux 上连接 `/dev/ttyACM0`
- 使用 Putty 或 TeraTerm 在 Windows 上连接 COM 口
- 注意波特率设置对 USB CDC ACM 无效（数据传输基于 USB 总线而非 UART 时序）

### 8.3 HID 报告调试

- 使用 `evtest`（Linux）查看键盘事件
- 使用 `xev`（Linux X11）查看按键输入
- 确认报告格式与描述符一致（8 字节，修饰键 + 保留 + 6 键）

## 9. 本章代码结构

```
chapter09-usb/
├── CMakeLists.txt        # 构建配置
├── prj.conf              # Kconfig 配置
├── app.overlay           # Devicetree 覆盖
└── src/
    └── main.c            # 应用代码
```

**构建命令**：`west build -b nrf52840dk_nrf52840`

**功能演示**：
1. 将 nRF52840 DK 通过 Micro-USB 线连接到电脑
2. 电脑识别出两个设备：虚拟 COM 口 + HID 键盘
3. 打开串口终端（Putty/minicom），连接虚拟 COM 口
4. 终端显示欢迎信息
5. 在终端内输入字符，字符会被回显
6. 按 DK 上的 Button1 → 电脑收到 CapsLock 键
7. 按 DK 上的 Button2 → 电脑收到字母 'A'

## 10. USB HID 进阶话题

### 10.1 HID 报告描述符详解

HID 报告描述符使用 Item 格式，每个 Item 包含一个字节的前缀和可选的跟随字节。一个完整的键盘报告描述符如下：

```
Usage Page (Generic Desktop)     05 01
Usage (Keyboard)                 09 06
Collection (Application)         A1 01
  Usage Page (Keyboard/Keypad)   05 07
  Usage Minimum (Left Control)   19 E0
  Usage Maximum (Right GUI)      29 E7
  Logical Minimum (0)            15 00
  Logical Maximum (1)            25 01
  Report Size (1)                75 01
  Report Count (8)               95 08
  Input (Data, Var, Abs)         81 02
  Report Count (1)               95 01
  Report Size (8)                75 08
  Input (Cnst, Var, Abs)         81 01
  Report Count (6)               95 06
  Report Size (8)                75 08
  Logical Minimum (0)            15 00
  Logical Maximum (101)          25 65
  Usage Page (Keyboard/Keypad)   05 07
  Usage Minimum (0)              19 00
  Usage Maximum (101)            29 65
  Input (Data, Ary, Abs)         81 00
End Collection                   C0
```

这个描述符定义了：
- **8 个 1-bit 输入**：8 个修饰键位
- **1 个 8-bit 常量**：保留字节
- **6 个 8-bit 输入**：最多 6 个并发按键

### 10.2 多设备 HID 报告

一个 USB 接口可以包含多个 HID 报告 ID，实现键盘 + 鼠标复合设备：

```
Report ID 1: Keyboard (8 bytes)
Report ID 2: Mouse (4 bytes: buttons + X + Y + wheel)
Report ID 3: Consumer Control (2 bytes: media keys)
```

每个报告描述符使用 `Report ID` 前缀区分：

```c
uint8_t report[] = {0x02, 0x00, 0x0A, 0x00, 0x00};  // Report ID 2: Mouse
hid_int_ep_write(0, report, sizeof(report), NULL);
```

### 10.3 HID LED 输出

HID 键盘可以接收主机发送的 LED 状态（CapsLock、NumLock、ScrollLock），通过 OUT 端点接收。在 Zephyr 中：

```c
/* 注册 LED 输出回调 */
static void hid_led_cb(uint8_t report_id, const uint8_t *data, uint16_t len)
{
    if (data[0] & 0x02) {
        LOG_INF("CapsLock LED: ON");
    } else {
        LOG_INF("CapsLock LED: OFF");
    }
}

/* 在初始化时注册 */
hid_device_register_led_callback(hid_led_cb);
```

## 11. USB 设备开发常见陷阱

### 11.1 VBUS 检测问题

nRF52840 的 VBUS 检测引脚（P0.28）必须正确配置才能检测到 USB 线缆插入：

```dts
&usbd {
    status = "okay";
};
```

如果 VBUS 检测未配置，USB 栈将无法感知线缆插入，`usb_enable()` 会失败。

### 11.2 CDC ACM 数据丢失

批量端点的缓冲区大小有限（通常 64 字节）。高速数据流可能导致缓冲区溢出。解决方案：
- 使用流控制（RTS/CTS 或软件流控 XON/XOFF）
- 增大端点缓冲区大小
- 降低数据传输速率

### 11.3 HID 报告时序

按键按下和释放之间的间隔（50ms 在本示例中）影响用户体验：
- 过短（< 10ms）：主机可能无法识别按键
- 过长（> 100ms）：用户感知到延迟
- 推荐范围：20-80ms

### 11.4 Windows 驱动问题

Windows 可能需要安装 .inf 文件才能正确识别 CDC ACM 设备。使用 Zephyr 的默认 VID/PID 时：
- Windows 10/11 内置的 `usbser.sys` 驱动通常可以正常识别
- 如果未被识别，需手动安装驱动或使用 `zadig` 工具

## 12. 延伸阅读

- [USB 2.0 Specification](https://www.usb.org/document-library/usb-20-specification)
- [USB HID Usage Tables](https://www.usb.org/sites/default/files/documents/hut1_12v2.pdf)
- [USB HID Device Class Definition](https://www.usb.org/document-library/device-class-definition-hid-111)
- [Zephyr USB Device Stack Documentation](https://docs.zephyrproject.org/latest/connectivity/usb/device/usb_device.html)
- [nRF52840 Product Specification - USBD chapter](https://infocenter.nordicsemi.com/topic/ps_nrf52840/usbd.html)
