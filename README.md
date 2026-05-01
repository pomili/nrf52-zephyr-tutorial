# nRF52840 + Zephyr 全栈嵌入式教程

基于 nRF52840 DK 开发板 + nRF Connect SDK (Zephyr 3.6 LTS) 的全栈嵌入式教程，覆盖 BLE、Thread、USB、文件系统、功耗管理等话题。

## 硬件要求

| 项目 | 说明 |
|------|------|
| 主控 | nRF52840 DK (PCA10056) |
| 调试器 | 板载 SEGGER J-Link OB |
| 传感器 | BME280 (I2C) — 可选，第3章需要 |
| USB | Micro-USB 连接电脑 (供电+调试+USB演示) |

### nRF52840 DK 板载资源

```
nRF52840 SoC: Cortex-M4F @ 64MHz, 1MB Flash, 256KB RAM
外设: BLE 5.4, 802.15.4 (Thread/Zigbee), USB 2.0 FS, NFC, QSPI
板载: 4 LEDs (LED1-4), 4 Buttons (BTN1-4), MX25R64 QSPI Flash (8MB)
```

## 软件环境

### 安装 nRF Connect SDK

```bash
# 1. 安装 nRF Util (工具链管理器)
# macOS
brew install nordic-nrf-command-line-tools/nrfutil/nrfutil
# Linux
# 从 https://www.nordicsemi.com/Products/Development-tools/nrf-util 下载

# 2. 安装 nRF Connect SDK 工具链
nrfutil install toolchain-manager
nrfutil toolchain-manager install

# 3. 初始化 west 工作区
west init -m https://github.com/nrfconnect/sdk-nrf --mr v2.6.1 ncs
cd ncs
west update

# 4. 激活工具链环境
west zephyr-export
```

> **注意**：所有章节代码假设 NCS 已正确安装，`ZEPHYR_BASE` 环境变量已设置。

## 编译与烧录

每个章节是独立的 Zephyr Application，使用 `west` 构建：

```bash
cd chapter01-setup
west build -b nrf52840dk_nrf52840
west flash           # 烧录到 nRF52840 DK
west build -t clean  # 清理
```

在 VS Code 中可使用 nRF Connect Extension 获得图形化构建/调试体验。

## 章节索引

| 章节 | 目录 | 主题 | 关键 API |
|------|------|------|----------|
| 第1章 | `chapter01-setup` | 环境搭建与Blinky | `gpio_dt_spec`, `gpio_pin_toggle_dt` |
| 第2章 | `chapter02-gpio-interrupt` | GPIO中断与定时器 | `gpio_init_callback`, `k_timer`, `pwm_dt_spec` |
| 第3章 | `chapter03-sensor-i2c-spi` | I2C/SPI传感器 | `sensor_sample_fetch`, `SENSOR_CHAN_AMBIENT_TEMP` |
| 第4章 | `chapter04-logging-shell` | 日志/Shell/RTT | `LOG_MODULE_REGISTER`, `SHELL_CMD_ARG` |
| 第5章 | `chapter05-ble-peripheral` | BLE外设 | `BT_GATT_SERVICE_DEFINE`, `bt_gatt_notify` |
| 第6章 | `chapter06-ble-central` | BLE中心设备 | `bt_le_scan_start`, `bt_gatt_discover` |
| 第7章 | `chapter07-ble-security` | BLE配对与安全 | `bt_conn_set_security`, `BT_GATT_PERM_*` |
| 第8章 | `chapter08-thread` | Thread/OpenThread | `coap_packet_init`, `otInstance` |
| 第9章 | `chapter09-usb` | USB CDC/HID | `usb_enable`, CDC ACM, HID report |
| 第10章 | `chapter10-filesystem` | LittleFS文件系统 | `fs_mount`, `fs_open`, `fs_write` |
| 第11章 | `chapter11-power-mgmt` | 功耗管理 | `pm_policy_state_lock_get`, System OFF |
| 第12章 | `chapter12-multiprotocol` | BLE+Thread共存 | MPSL timeslot, Radio arbitration |

## 工程结构

```
chapterXX-name/
├── CMakeLists.txt      # Zephyr CMake (find_package(Zephyr))
├── prj.conf            # Kconfig 配置片段
├── app.overlay         # Devicetree 覆盖 (部分章节)
├── src/
│   └── main.c          # 主程序
└── XX.md               # 中文教程文档
```

## 验证方法

- **第1-2章**：板载 LED/Button 直接验证
- **第3章**：需外接 BME280 传感器模块到 I2C 引脚
- **第4章**：通过 J-Link RTT Viewer 查看日志 / 串口 Shell
- **第5-7章**：使用 nRF Connect 手机 App 扫描并连接验证
- **第8章**：需两个 nRF52840 DK 组建 Thread 网络
- **第9章**：连接电脑 USB 后识别 CDC 串口 / HID 键盘
- **第10章**：操作板载 MX25R64 QSPI Flash
- **第11章**：配合 Nordic PPK2 电流测量
- **第12章**：需支持 802.15.4 嗅探器验证

## 参考资料

- [nRF Connect SDK 文档](https://docs.nordicsemi.com/bundle/ncs-latest/page/nrf/index.html)
- [Zephyr Project 文档](https://docs.zephyrproject.org/latest/)
- [nRF52840 Product Specification](https://infocenter.nordicsemi.com/pdf/nRF52840_PS_v1.1.pdf)
- [Zephyr Bluetooth API](https://docs.zephyrproject.org/latest/connectivity/bluetooth/api.html)
- [OpenThread 文档](https://openthread.io/)
