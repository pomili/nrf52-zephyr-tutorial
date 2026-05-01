# 第五章：BLE 外设模式 — GATT 服务器与通知

本章指导你在 nRF52840 DK 上基于 Zephyr RTOS 构建一个完整的 BLE 外设（Peripheral）设备。设备作为 GATT 服务器，提供自定义服务，支持读取、写入和通知操作，并通过板载按钮和 LED 进行交互式演示。

---

## 1. BLE 角色概述

BLE 规范定义了四种 GAP（Generic Access Profile）角色：

| 角色 | 描述 | 典型设备 |
|------|------|----------|
| **Peripheral（外设）** | 发送广告、接受连接、作为 GATT 服务器 | 传感器标签、心率带、智能灯泡 |
| **Central（中心）** | 扫描广告、发起连接、作为 GATT 客户端 | 手机、平板、PC |
| **Observer（观察者）** | 仅扫描广告，不发起连接 | 信标监测器、室内定位锚点 |
| **Broadcaster（广播者）** | 仅发送广告，不接受连接 | iBeacon、Eddystone 信标 |

在本章中，我们的设备扮演 **Peripheral** 角色。Central 角色将在第六章中实现。

---

## 2. GAP：通用访问配置文件

### 2.1 广播（Advertising）

当外设想要被中心设备发现时，它通过三个广播信道（37、38、39）以固定间隔发送广播包。

**广播类型：**

- **ADV_IND（可连接的一般广播）**：最常用的广播类型。允许中心设备发起连接或请求扫描回复。对应 Zephyr 宏 `BT_LE_AD_GENERAL`。
- **ADV_DIRECT_IND**：定向广播，仅发送给特定地址的设备。
- **ADV_NONCONN_IND**：不可连接广播，仅用于信标等场景。
- **ADV_SCAN_IND**：可扫描但不可连接广播。

在本章中使用 `BT_LE_ADV_CONN` 启动广播，类型为 `BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR`（一般可发现 + 非经典蓝牙）。

### 2.2 广播数据（Advertising Data）

广播数据由一系列 AD Structure 组成，每个结构包含：
- 长度（1 字节）
- AD 类型（1 字节）
- AD 数据（长度 - 1 字节）

Zephyr 使用 `bt_data` 结构体配合 `BT_DATA` 和 `BT_DATA_BYTES` 宏定义广播数据：

```c
static const struct bt_data ad[] = {
    // 广播标志：一般可发现模式 + 仅 LE
    BT_DATA_BYTES(BT_DATA_FLAGS, (BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR)),
    // 完整设备名称
    BT_DATA(BT_DATA_NAME_COMPLETE, DEVICE_NAME, DEVICE_NAME_LEN),
};
```

**常用 AD 类型：**

| AD 类型 | 宏名称 | 说明 |
|---------|--------|------|
| 0x01 | `BT_DATA_FLAGS` | 广播标志 |
| 0x09 | `BT_DATA_NAME_COMPLETE` | 完整设备名称 |
| 0x0A | `BT_DATA_TX_POWER` | 发射功率 |
| 0x02-0x07 | `BT_DATA_UUID16_ALL` 等 | 16/32/128 位服务 UUID |
| 0x19 | `BT_DATA_APPEARANCE` | 外观图标 |

### 2.3 扫描回复数据（Scan Response）

当中心设备发起主动扫描时，外设可以在收到扫描请求后发送额外的扫描回复数据，提供更多信息而不增加广播包的负载。

```c
static const struct bt_data sd[] = {
    BT_DATA_BYTES(BT_DATA_TX_POWER, 0),
};
```

### 2.4 连接参数

连接建立后，中心设备根据外设提供的连接间隔范围选择连接参数：

- **连接间隔（Connection Interval）**：7.5ms ~ 4s，步进 1.25ms。较短的间隔提高吞吐量但增加功耗。
- **从设备延迟（Slave Latency）**：外设可以跳过多个连接事件以节省功耗。
- **监控超时（Supervision Timeout）**：链路丢失检测的超时时间。

**nRF Connect App 使用提示**：
1. 打开 nRF Connect（iOS/Android）
2. 扫描设备列表，找到 "Zephyr-Periph"
3. 建立连接
4. 进入 "Services" 标签页，展开服务 UUID 0x1234
5. 读取/写入对应特征值，订阅 0x1236 的通知

---

## 3. GATT：通用属性配置文件

### 3.1 GATT 层次结构

GATT 定义了 BLE 设备之间数据交换的协议。其层次结构如下：

```
Profile（配置文件）
  └── Service（服务）
        ├── Characteristic（特征）
        │     ├── Properties（属性：Read/Write/Notify...）
        │     ├── Value（值）
        │     └── Descriptor（描述符）
        │           └── CCCD（客户端特征配置描述符）
        └── Characteristic（特征）
              └── ...
```

- **Profile**：一个或多个服务的集合，对应特定应用场景（如心率监测 Profile）。
- **Service**：一组相关的特征和其他服务的容器，由 UUID 标识。
- **Characteristic**：服务中的核心数据容器，包含值属性、属性标志和可选的描述符。
- **Descriptor**：描述特征值的元数据，CCCD 是最重要的描述符之一。

### 3.2 UUID 格式

- **16 位 UUID**：SIG 预分配的短 UUID（如 0x180D 心率服务）
- **128 位 UUID**：自定义服务，可基于 128 位 UUID 生成规范格式

Zephyr 中使用 `BT_UUID_DECLARE_16(val)` 声明 16 位 UUID，使用 `BT_UUID_DECLARE_128(...)` 声明 128 位 UUID。对于自定义服务，建议使用非 SIG 分配的 UUID 范围（0x1234 等仅供示例使用）。

### 3.3 特征属性（Characteristic Properties）

| 宏 | 位值 | 说明 |
|----|------|------|
| `BT_GATT_CHRC_BROADCAST` | 0x01 | 广播 |
| `BT_GATT_CHRC_READ` | 0x02 | 可读 |
| `BT_GATT_CHRC_WRITE_WITHOUT_RESP` | 0x04 | 无应答写入 |
| `BT_GATT_CHRC_WRITE` | 0x08 | 写入（带应答） |
| `BT_GATT_CHRC_NOTIFY` | 0x10 | 通知 |
| `BT_GATT_CHRC_INDICATE` | 0x20 | 指示 |

**Notify 与 Indicate 的区别：**
- **Notify**：服务器主动发送数据，不需要客户端确认。速度快但可靠性较低。
- **Indicate**：服务器发送数据后等待客户端的确认消息。可靠性高但速度较慢。

### 3.4 特征权限（Characteristic Permissions）

| 宏 | 说明 |
|----|------|
| `BT_GATT_PERM_READ` | 可读 |
| `BT_GATT_PERM_WRITE` | 可写 |
| `BT_GATT_PERM_READ_ENCRYPT` | 需加密连接才能读取 |
| `BT_GATT_PERM_WRITE_ENCRYPT` | 需加密连接才能写入 |
| `BT_GATT_PERM_READ_AUTHEN` | 需认证的加密连接才能读取 |
| `BT_GATT_PERM_WRITE_AUTHEN` | 需认证的加密连接才能写入 |

---

## 4. BT_GATT_SERVICE_DEFINE 宏详解

Zephyr 通过 `BT_GATT_SERVICE_DEFINE` 宏以声明式方式定义 GATT 服务。该宏在编译时构建完整的属性表。

### 4.1 宏结构

```c
BT_GATT_SERVICE_DEFINE(my_svc,                    // 服务变量名，生成 my_svc.attrs[]
    BT_GATT_PRIMARY_SERVICE(my_uuid),             // 主服务声明
    BT_GATT_CHARACTERISTIC(char_uuid,             // 特征 UUID
        BT_GATT_CHRC_READ | BT_GATT_CHRC_NOTIFY,  // 特征属性
        BT_GATT_PERM_READ,                        // 特征权限
        read_cb, write_cb, user_data),            // 回调函数和用户数据
    BT_GATT_CCC(ccc_cb,                           // CCCD 回调
        BT_GATT_PERM_READ | BT_GATT_PERM_WRITE),  // CCCD 权限
);
```

### 4.2 属性表索引

`BT_GATT_SERVICE_DEFINE` 生成一个 `bt_gatt_service_static` 结构体，其 `attrs` 数组包含所有属性项。属性的顺序与宏参数的顺序一致：
- `attrs[0]`：主服务声明
- `attrs[1]`：特征声明
- `attrs[2]`：特征值
- `attrs[3]`：CCCD（如果有）

在 `bt_gatt_notify` 中需要传入特征值的属性指针。可以使用 `&my_svc.attrs[2]` 方式引用。

### 4.3 读取回调函数

读取回调函数签名：

```c
static ssize_t read_cb(struct bt_conn *conn,
                       const struct bt_gatt_attr *attr,
                       void *buf, uint16_t len, uint16_t offset);
```

参数说明：
- `conn`：客户端连接对象
- `attr`：被读取的属性指针
- `buf`：输出缓冲区，由调用者分配
- `len`：输出缓冲区大小
- `offset`：读取偏移量（支持长特征值分段读取）

返回值：实际读取的字节数，或负错误码。

使用 `bt_gatt_attr_read_chr()` 辅助函数可以简化固定长度值的读取：

```c
return bt_gatt_attr_read_chr(attr, buf, len, offset, data, data_len);
```

### 4.4 写入回调函数

写入回调函数签名：

```c
static ssize_t write_cb(struct bt_conn *conn,
                        const struct bt_gatt_attr *attr,
                        const void *buf, uint16_t len,
                        uint16_t offset, uint8_t flags);
```

---

## 5. CCCD：客户端特征配置描述符

### 5.1 CCCD 机制

CCCD（Client Characteristic Configuration Descriptor）是 BLE 中最重要的描述符之一。它用于控制服务器向客户端发送通知或指示的行为。

CCCD 是一个 16 位字段：
- `0x0000`：通知和指示都被禁用（默认值）
- `0x0001`：启用通知（Notification）
- `0x0002`：启用指示（Indication）

### 5.2 CCCD 在 Zephyr 中的使用

使用 `BT_GATT_CCC` 宏定义 CCCD 描述符，并指定回调函数：

```c
BT_GATT_CCC(ccc_cfg_changed, BT_GATT_PERM_READ | BT_GATT_PERM_WRITE),
```

`ccc_cfg_changed` 回调在客户端更新 CCCD 值时被调用：

```c
static void ccc_cfg_changed(const struct bt_gatt_attr *attr, uint16_t value)
{
    notify_enabled = (value == BT_GATT_CCC_NOTIFY);
}
```

每个连接的 CCCD 状态独立维护，Zephyr 栈自动管理。

---

## 6. bt_gatt_notify API

`bt_gatt_notify` 用于向已订阅通知的客户端发送数据：

```c
int bt_gatt_notify(struct bt_conn *conn,
                   const struct bt_gatt_attr *attr,
                   const void *data, uint16_t len);
```

参数：
- `conn`：目标连接。若为 `NULL`，则通知所有已连接的设备。
- `attr`：通知所对应的特征值属性。
- `data`：要发送的数据。
- `len`：数据长度。

返回值：0 表示成功（注意：如果连接尚未启用 CCCD，函数不发送数据但也返回 0）。

---

## 7. BLE 连接回调模式

Zephyr 使用 `BT_CONN_CB_DEFINE` 宏注册 BLE 连接事件回调：

```c
BT_CONN_CB_DEFINE(conn_callbacks) = {
    .connected = connected,
    .disconnected = disconnected,
};
```

### 7.1 连接回调

```c
static void connected(struct bt_conn *conn, uint8_t err);
```
- `conn`：新建的连接对象
- `err`：0 表示连接成功，非 0 表示连接失败的错误原因

### 7.2 断开回调

```c
static void disconnected(struct bt_conn *conn, uint8_t reason);
```
- `conn`：已断开的连接对象
- `reason`：断开原因（如 `BT_HCI_ERR_REMOTE_USER_TERM_CONN` 表示对方主动断开）

### 7.3 获取对端地址

```c
const bt_addr_le_t *addr = bt_conn_get_dst(conn);
bt_addr_le_to_str(addr, addr_str, sizeof(addr_str));
```

---

## 8. GPIO 中断与 k_work 延迟处理

在 BLE 应用中，不能在 GPIO 中断服务例程（ISR）中直接调用 BLE API。应使用 `k_work` 将处理延迟到系统工作队列线程中：

```c
static void isr_handler(const struct device *dev, struct gpio_callback *cb,
                        uint32_t pins)
{
    k_work_submit(&button_work);  // 仅提交 work，返回后 ISR 完成
}

// 初始化
k_work_init(&button_work, button_pressed_handler);
```

在 `button_pressed_handler` 中可安全调用 `bt_gatt_notify` 等 BLE API。

---

## 9. 完整代码导读

本章示例代码位于 `src/main.c`，约 200 行。以下逐步解析关键代码段。

### 9.1 头文件引入与模块注册

```c
#include <zephyr/kernel.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(ble_periph, LOG_LEVEL_INF);
```

### 9.2 UUID 定义

```c
#define BT_UUID_CUSTOM_SERVICE     BT_UUID_DECLARE_16(0x1234)
#define BT_UUID_DEVICE_NAME_CHAR   BT_UUID_DECLARE_16(0x1235)
#define BT_UUID_BUTTON_COUNT_CHAR  BT_UUID_DECLARE_16(0x1236)
#define BT_UUID_LED_CONTROL_CHAR   BT_UUID_DECLARE_16(0x1237)
```

三个特征的功能：
- **0x1235（Device Name）**：只读，返回固定字符串 "nRF52840 Zephyr"
- **0x1236（Button Count）**：只读 + 通知，记录按钮按下次数，每次按下通过通知推送给客户端
- **0x1237（LED Control）**：读/写，写入 0 或 1 控制板载 LED1 的亮灭状态

### 9.3 GATT 服务定义

```c
BT_GATT_SERVICE_DEFINE(custom_svc,
    BT_GATT_PRIMARY_SERVICE(BT_UUID_CUSTOM_SERVICE),
    BT_GATT_CHARACTERISTIC(BT_UUID_DEVICE_NAME_CHAR,
        BT_GATT_CHRC_READ,
        BT_GATT_PERM_READ,
        read_device_name, NULL, NULL),
    BT_GATT_CHARACTERISTIC(BT_UUID_BUTTON_COUNT_CHAR,
        BT_GATT_CHRC_READ | BT_GATT_CHRC_NOTIFY,
        BT_GATT_PERM_READ,
        read_button_count, NULL, &button_count),
    BT_GATT_CCC(ccc_cfg_changed,
        BT_GATT_PERM_READ | BT_GATT_PERM_WRITE),
    BT_GATT_CHARACTERISTIC(BT_UUID_LED_CONTROL_CHAR,
        BT_GATT_CHRC_READ | BT_GATT_CHRC_WRITE,
        BT_GATT_PERM_READ | BT_GATT_PERM_WRITE,
        read_led_state, write_led_state, NULL),
);
```

注意特征顺序决定了 `attrs[]` 中的索引。Button Count 特征的 CCCD 紧跟在特征声明和值属性之后，占用 `attrs[3]`。

### 9.4 连接管理

连接时记录对端地址；断开时重新启动广播，以便下一个中心设备可以连接：

```c
BT_CONN_CB_DEFINE(conn_callbacks) = {
    .connected = connected,
    .disconnected = disconnected,
};
```

### 9.5 main 函数

```c
void main(void)
{
    led_init();
    button_init();
    bt_enable(NULL);
    bt_le_adv_start(BT_LE_ADV_CONN, ad, ARRAY_SIZE(ad), sd, ARRAY_SIZE(sd));
}
```

`main()` 函数仅执行初始化操作，之后所有逻辑由中断和回调驱动。

---

## 10. Kconfig 配置说明

```
CONFIG_BT=y                    # 启用蓝牙子系统
CONFIG_BT_PERIPHERAL=y         # 编译外设角色支持
CONFIG_BT_DEVICE_NAME=...      # 设置广播中的设备名称
CONFIG_BT_DEVICE_APPEARANCE=833 # 外观图标编号（833=通用标签）
CONFIG_BT_MAX_CONN=1           # 最大同时连接数
CONFIG_BT_MAX_PAIRED=1         # 最大配对/绑定设备数
CONFIG_BT_GATT_DYNAMIC_DB=n    # 关闭动态数据库（使用编译时定义的服务）
```

nRF52840 DK 默认使用 Zephyr 内置的软件 BLE 控制器（`CONFIG_BT_CTLR=y`），无需额外选择控制器。

---

## 11. 编译与烧录

```bash
# 切换到项目目录
cd chapter05-ble-peripheral

# 编译
west build -b nrf52840dk_nrf52840

# 烧录
west flash
```

---

## 12. 测试步骤

1. 编译并烧录固件到 nRF52840 DK。
2. 通过串口终端（115200 8N1）观察日志输出。
3. 在手机上打开 nRF Connect 应用。
4. 扫描设备，找到 "Zephyr-Periph" 并连接。
5. 浏览服务，找到 UUID 为 0x1234 的自定义服务。
6. 读取 0x1235 特征，验证返回 "nRF52840 Zephyr"。
7. 订阅 0x1236 特征的通知，按下 DK 上的 Button 1，观察手机端收到的计数器值递增。
8. 向 0x1237 特征写入 0x01，观察 LED1 点亮；写入 0x00，观察 LED1 熄灭。
9. 断开连接，验证设备重新开始广播。

---

## 13. 常见问题

**Q：无法在 nRF Connect 中看到设备？**
A：检查控制台日志确认 "Advertising started" 消息已输出。确认 `CONFIG_BT_PERIPHERAL=y` 已配置。

**Q：通知未收到？**
A：确认在 nRF Connect 中已订阅（点击通知特征旁的下箭头按钮）。检查 CCCD 回调日志确认订阅状态变为 "enabled"。

**Q：按钮按下无反应？**
A：检查 `CONFIG_GPIO=y` 是否启用。确认按钮引脚 DT 别名 "sw0" 正确（nRF52840 DK 上对应 P0.11）。

---

## 14. 本章小结

通过本章的学习，你已掌握：
- BLE 外设角色的广播和连接流程
- GATT 服务的定义和实现
- 特征属性的读写回调编写
- CCCD 描述符和通知机制的实现
- GPIO 中断与 BLE 操作的正确协调处理

下一章（第六章）将实现中心设备角色，与本章的外设配对使用。
