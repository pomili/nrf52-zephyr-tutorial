# 第六章：BLE 中心模式 — GATT 客户端与 CCCD 订阅

本章指导你实现一个 BLE 中心（Central）设备。中心设备主动扫描周围的外设，建立连接后作为 GATT 客户端执行服务发现、特征读写和通知订阅。本章代码可与第五章的外设代码配合使用，完成完整的 BLE 通信闭环。

---

## 1. 中心角色概述

### 1.1 中心与外设的对比

| 方面 | 外设（Peripheral） | 中心（Central） |
|------|-------------------|-----------------|
| 发起方 | 被动等待连接 | 主动扫描并发起连接 |
| GATT 角色 | GATT Server | GATT Client |
| 典型设备 | 传感器、可穿戴设备 | 手机、网关、集线器 |
| 功耗 | 通常较低 | 通常较高 |
| 广播 | 发送广播 | 接收/解析广播 |
| 连接数 | 通常 1 至数个 | 可达多个（取决于芯片能力） |

### 1.2 中心设备的典型工作流程

```
扫描外设广播
    ↓
解析广播数据，匹配目标设备
    ↓
停止扫描，发起连接
    ↓
MTU 交换
    ↓
GATT 服务发现（主服务 → 特征 → 描述符）
    ↓
CCCD 订阅（如有通知/指示特征）
    ↓
读取 / 写入特征值
    ↓
处理通知 / 指示
    ↓
（断开后）重新扫描
```

---

## 2. 扫描参数配置

### 2.1 扫描间隔与扫描窗口

BLE 扫描在两个参数之间交替：
- **扫描间隔（Scan Interval）**：两次扫描之间的时间间隔
- **扫描窗口（Scan Window）**：每次扫描的持续时间

```
|<---- 扫描间隔 ---->|<---- 扫描间隔 ---->|
|<- 窗口 ->|          |<- 窗口 ->|
XXXXXXXXXXX___________XXXXXXXXXXX___________
```

- 窗口 ≤ 间隔：窗口不能超过间隔
- 窗口 = 间隔：连续扫描（100% 占空比，功耗最高）
- 窗口 < 间隔：间歇扫描（功耗较低，但发现延迟增加）

**Zephyr 默认值**：间隔 30ms，窗口 30ms（100% 占空比，主动扫描）。

### 2.2 主动扫描与被动扫描

- **主动扫描（Active Scan）**：扫描设备发出扫描请求（Scan Request），外设回复扫描回复（Scan Response），可获得更多广播数据。
- **被动扫描（Passive Scan）**：仅接收广播包，不发送扫描请求。

使用 `bt_le_scan_start(BT_LE_SCAN_ACTIVE, NULL)` 启动主动扫描。

### 2.3 扫描过滤器

Zephyr 提供多种扫描过滤方式：

1. **通过 `bt_le_scan_param` 设置过滤器**：可按地址类型、UUID 等过滤
2. **软件过滤器回调**：在扫描回调中自行解析广播数据并进行匹配

本章使用软件过滤器方案，在 `scan_filter_cb` 中解析广播数据包，匹配设备名称 "Zephyr-Periph"。

---

## 3. 广播数据解析

### 3.1 bt_data_parse 函数

```c
int bt_data_parse(struct net_buf_simple *ad,
                  bool (*func)(struct bt_data *data, void *user_data),
                  void *user_data);
```

该函数遍历广播数据包中的每个 AD Structure，对每个 AD Structure 调用 `func` 回调。`func` 返回 `true` 时停止遍历。

### 3.2 EIR（Extended Inquiry Response）类型

广播数据中的 AD 类型字段沿用经典蓝牙的 EIR 定义：

| EIR 类型 | 宏 | 说明 |
|----------|-----|------|
| 0x01 | `BT_DATA_FLAGS` | 广播标志 |
| 0x08 / 0x09 | `BT_DATA_NAME_SHORTENED` / `BT_DATA_NAME_COMPLETE` | 设备名称 |
| 0x0A | `BT_DATA_TX_POWER` | 发射功率 (dBm) |
| 0x19 | `BT_DATA_APPEARANCE` | 外观 |
| 0xFF | `BT_DATA_MANUFACTURER_DATA` | 厂商自定义数据 |

在代码中通过 `bt_data_parse(ad, eir_found, target_name)` 搜索目标设备名称。

### 3.3 解析示例

```c
static bool eir_found(struct bt_data *data, void *user_data)
{
    const char *target = (const char *)user_data;
    if (data->type == BT_DATA_NAME_COMPLETE) {
        // 比较 data->data[] 与 target
        for (int i = 0; i < data->data_len; i++) {
            if (data->data[i] != target[i]) return false;
        }
        if (target[data->data_len] == '\0') return true; // 精确匹配
    }
    return false;
}
```

---

## 4. 连接建立

### 4.1 bt_conn_le_create

```c
int bt_conn_le_create(const bt_addr_le_t *peer,
                      const struct bt_conn_le_create_param *create_params,
                      const struct bt_le_conn_param *conn_params,
                      struct bt_conn **conn);
```

参数：
- `peer`：对端地址（扫描时获取的 `bt_addr_le_t`）
- `create_params`：连接创建参数（如 `BT_CONN_LE_CREATE_CONN` 表示普通连接）
- `conn_params`：连接参数（使用 `BT_LE_CONN_PARAM_DEFAULT` 表示默认值）
- `conn`：输出参数，指向新建的连接对象

### 4.2 连接参数

```c
struct bt_le_conn_param {
    uint16_t interval_min;  // 最小连接间隔（单位 1.25ms）
    uint16_t interval_max;  // 最大连接间隔（单位 1.25ms）
    uint16_t latency;       // 从设备延迟
    uint16_t timeout;       // 监控超时（单位 10ms）
};
```

默认参数 `BT_LE_CONN_PARAM_DEFAULT`：
- interval_min = 30ms, interval_max = 50ms
- latency = 0
- timeout = 4000ms

### 4.3 连接对象管理

使用 `bt_conn_ref()` 和 `bt_conn_unref()` 管理连接对象的引用计数：

```c
default_conn = bt_conn_ref(conn);  // 增加引用，防止对象被释放
// ... 使用 default_conn ...
bt_conn_unref(default_conn);       // 释放引用
```

---

## 5. GATT 发现流程

### 5.1 发现步骤

GATT 客户端的发现过程是分步进行的：

```
1. 主服务发现（Primary Service Discovery）
   → bt_gatt_discover 使用 BT_GATT_DISCOVER_PRIMARY
   → 回调收到主服务 UUID 和句柄范围

2. 特征发现（Characteristic Discovery）
   → 在服务句柄范围内，使用 BT_GATT_DISCOVER_CHARACTERISTIC
   → 回调收到特征 UUID、属性标志和值句柄

3. 描述符发现（Descriptor Discovery，可选）
   → 在特征句柄范围内，使用 BT_GATT_DISCOVER_DESCRIPTOR
   → 回调收到描述符结构
```

### 5.2 bt_gatt_discover 函数

```c
int bt_gatt_discover(struct bt_conn *conn,
                     struct bt_gatt_discover_params *params);
```

### 5.3 bt_gatt_discover_params 结构体

```c
struct bt_gatt_discover_params {
    const struct bt_uuid *uuid;      // 要发现的 UUID（可为 NULL 获取所有）
    bt_gatt_discover_func_t func;    // 回调函数
    uint16_t start_handle;           // 起始句柄
    uint16_t end_handle;             // 结束句柄
    uint8_t type;                    // 发现类型
    // ...
};
```

### 5.4 发现类型

- `BT_GATT_DISCOVER_PRIMARY`：发现主服务
- `BT_GATT_DISCOVER_SECONDARY`：发现辅助服务
- `BT_GATT_DISCOVER_INCLUDE`：发现包含的服务
- `BT_GATT_DISCOVER_CHARACTERISTIC`：发现特征
- `BT_GATT_DISCOVER_DESCRIPTOR`：发现描述符
- `BT_GATT_DISCOVER_ATTRIBUTE`：发现所有属性

### 5.5 发现回调

```c
static void gatt_discover_cb(struct bt_conn *conn,
                             const struct bt_gatt_attr *attr,
                             struct bt_gatt_discover_params *params);
```

- 当 `attr != NULL`：收到一个属性项，可在此处理（如存储句柄、发起下一轮发现）
- 当 `attr == NULL`：发现完成

在回调中，可以通过检查 `params->type` 判断当前发现阶段，从而执行相应的后续操作：
- 主服务发现完成后 → 发起该服务内的特征发现
- 特征发现完成后 → 订阅 CCCD、读取特征值

---

## 6. MTU 交换

最大传输单元（MTU）决定了单次 GATT 操作可以传输的最大数据量。

### 6.1 bt_gatt_exchange_mtu

```c
int bt_gatt_exchange_mtu(struct bt_conn *conn,
                         bt_gatt_rsp_func_t func);
```

该函数触发 GATT MTU 交换过程，协商双方支持的 MTU 大小。默认 ATT MTU 为 23 字节（减去 3 字节 ATT 头部后有效载荷 20 字节）。

nRF52840 支持的 MTU 通常可达 247 字节。交换后可通过 `bt_gatt_get_mtu(conn)` 获取协商的 MTU 值。

---

## 7. CCCD 订阅（客户端侧）

### 7.1 订阅流程

客户端需要先通过特征发现找到 CCCD 的句柄（通常为特征值句柄 + 1），然后通过 `bt_gatt_subscribe` 启用通知或指示：

```c
struct bt_gatt_subscribe_params sub_params = {
    .notify = notify_handler,              // 通知回调
    .value = BT_GATT_CCC_NOTIFY,           // 订阅类型：通知
    .ccc_handle = cccd_handle,             // CCCD 的句柄
    .value_handle = button_count_handle,   // 特征值的句柄
};

bt_gatt_subscribe(conn, &sub_params);
```

### 7.2 通知回调

```c
static uint8_t notify_handler(struct bt_conn *conn,
                              struct bt_gatt_subscribe_params *params,
                              const void *data, uint16_t len)
{
    if (data && len == 1) {
        uint8_t count = *((const uint8_t *)data);
        LOG_INF("Notification: Button Count = %u", count);
    }
    return BT_GATT_ITER_CONTINUE;  // 继续接收通知
}
```

返回值 `BT_GATT_ITER_CONTINUE` 表示继续接收后续通知；`BT_GATT_ITER_STOP` 表示取消订阅。

---

## 8. GATT 读写操作（客户端侧）

### 8.1 GATT 读取

```c
static struct bt_gatt_read_params rp = {
    .single.handle = led_handle,       // 要读取的特征句柄
    .single.offset = 0,                // 偏移量
    .func = read_cb,                   // 完成回调
    .handle_count = 1,                 // 句柄数量
};

bt_gatt_read(conn, &rp);
```

```c
static void read_cb(struct bt_conn *conn, uint8_t err,
                    struct bt_gatt_read_params *params,
                    const void *data, uint16_t len)
{
    if (!err && data) {
        // data 中包含读取到的值
    }
}
```

### 8.2 GATT 写入

```c
static uint8_t val = 1;
static struct bt_gatt_write_params wp = {
    .data = &val,
    .length = sizeof(val),
    .handle = led_handle,
    .func = write_cb,
};

bt_gatt_write(conn, &wp);
```

---

## 9. 连接参数更新

在连接建立后，中心设备可以请求更新连接参数：

```c
struct bt_le_conn_param param = {
    .interval_min = 12,   // 15ms → 12 * 1.25
    .interval_max = 24,   // 30ms → 24 * 1.25
    .latency = 0,
    .timeout = 400,       // 4s → 400 * 10ms
};

bt_conn_le_param_update(conn, &param);
```

---

## 10. 完整代码导读

### 10.1 扫描与匹配

`scan_filter_cb` 在每次收到广播包时被调用。回调中通过 `bt_data_parse` 迭代广播数据，查找设备名称匹配的条目。匹配成功后：
1. 调用 `bt_le_scan_stop()` 停止扫描
2. 调用 `bt_conn_le_create()` 发起连接

### 10.2 连接后的处理

`connected` 回调中依次执行：
1. 保存并引用连接对象
2. 发起 MTU 交换
3. 启动主服务发现（搜索 UUID 0x1234）

### 10.3 发现回调的分阶段处理

`gatt_discover_cb` 根据不同阶段执行不同操作：

- **PRIMARY 阶段**：收到服务属性后，在该服务句柄范围内启动特征发现
- **CHARACTERISTIC 阶段**：
  - 记录 Button Count（0x1236）和 LED Control（0x1237）的句柄
  - 发现完成后：订阅 Button Count 通知、读取当前 LED 状态、写入新值切换 LED
- **发现完成**（`attr == NULL`）：根据 `type` 判断当前阶段，执行阶段结束操作

### 10.4 断开重连

`disconnected` 回调中释放连接对象、清空句柄变量、重新启动扫描。

### 10.5 主函数

```c
void main(void)
{
    bt_enable(NULL);
    bt_le_scan_start(BT_LE_SCAN_ACTIVE, NULL);
}
```

---

## 11. 编译与烧录

```bash
cd chapter06-ble-central
west build -b nrf52840dk_nrf52840
west flash
```

---

## 12. 配对测试（第五章 + 第六章）

在两块 nRF52840 DK 上分别运行第五章和第六章的固件：

1. DK #1 烧录第五章固件（外设 "Zephyr-Periph"）
2. DK #2 烧录第六章固件（中心设备，扫描 "Zephyr-Periph"）
3. 给两块板子上电
4. 通过串口终端观察日志：
   - DK #1：显示 "Advertising started as Zephyr-Periph"
   - DK #2：显示 "Scanning for Zephyr-Periph ..."，找到后 "Connected: ..."
5. DK #2 自动完成服务发现并订阅 Button Count 通知
6. 按下 DK #1 上的 Button 1，DK #2 的串口输出 "Notification: Button Count = n"
7. DK #2 自动读取 DK #1 的 LED 状态并切换

---

## 13. Kconfig 配置说明

```
CONFIG_BT_CENTRAL=y              # 编译中心角色支持
CONFIG_BT_SCAN=y                 # 启用扫描功能
CONFIG_BT_SCAN_FILTER_ENABLE=n   # 关闭硬件/固件过滤器，使用软件过滤
CONFIG_BT_GATT_CLIENT=y          # 启用 GATT 客户端支持
```

---

## 14. 常见问题

**Q：扫描不到外设？**
A：确认两块板子均正确供电。检查广播数据中的名称是否完全匹配（区分大小写）。确保外设配置了 `CONFIG_BT_PERIPHERAL=y`。

**Q：连接立即断开？**
A：检查连接参数是否被对方拒绝。查看 `disconnected` 回调中的 `reason` 参数以确定断开原因。

**Q：GATT 发现失败？**
A：确认外设的 GATT 服务 UUID 与中心设备中硬编码的 UUID 匹配。检查 `bt_gatt_discover` 返回值。

**Q：未收到通知？**
A：确认 CCCD 句柄正确（通常比特征值句柄大 1）。检查 `bt_gatt_subscribe` 的返回值是否为 0。确认外设已启用通知。

---

## 15. 本章小结

通过本章的学习，你已掌握：
- BLE 中心角色的扫描和连接流程
- 广播数据的软件解析和过滤
- GATT 客户端的分步发现过程
- MTU 交换的作用和实现
- CCCD 订阅和通知处理
- GATT 特征的客户端读写操作

下一章（第七章）将介绍 BLE 安全配对和绑定（bonding）。
