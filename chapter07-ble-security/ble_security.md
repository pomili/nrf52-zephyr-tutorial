# 第七章：BLE 安全 — 配对、绑定与 LE Secure Connections

本章深入讲解 BLE 安全体系，包括安全管理器（Security Manager, SMP）的四阶段配对流程、IO 能力矩阵、LE Secure Connections（LESC）加密、绑定存储以及 GATT 安全权限机制。示例代码在 nRF52840 DK 上实现一个对安全性有分级要求的 GATT 服务器。

---

## 1. BLE 安全概述

### 1.1 安全模型的分层

BLE 安全分为三个层级：

| 层级 | 名称 | 说明 |
|------|------|------|
| 链路层 | 加密 | AES-CCM 对数据包进行加密（数据机密性 + 完整性） |
| SM 层 | 配对 | 生成共享的加密密钥 |
| GATT 层 | 权限 | 基于安全级别的特征访问控制 |

### 1.2 安全机制演进

- **LE Legacy Pairing（传统配对）**：基于 AES-CMAC 的临时密钥（TK）机制。安全性较低，易受被动窃听。
- **LE Secure Connections（LE 安全连接）**：基于 ECDH（Elliptic Curve Diffie-Hellman）P-256 椭圆曲线密钥交换。提供前向安全性和更强的抗窃听能力。

nRF52840 通过硬件加密引擎（CryptoCell 310）加速 ECDH 运算和 AES-CCM 加密，使安全连接几乎无性能损耗。

---

## 2. 安全管理器（SMP）四阶段配对流程

BLE 配对（Pairing）通过三个阶段完成：

### 2.1 阶段 1：配对特性交换

双方通过 **Pairing Request / Pairing Response** 消息交换以下信息：
- IO 能力（Display / Keyboard / NoIO）
- OOB 数据可用性（带外配对）
- 认证需求（是否需要 MITM 保护）
- 链路密钥大小要求
- 是否支持 LE Secure Connections

### 2.2 阶段 2：密钥生成

根据阶段 1 协商的参数，选择以下方法之一生成短期密钥（STK）或长期密钥（LTK）：

| 方法 | IO 组合 | 描述 |
|------|---------|------|
| **Just Works** | 无输入无输出 / 显示 + 无输入 | 双方使用 TK=0 自动配对。无 MITM 保护。 |
| **Passkey Entry（显示）** | 显示 + 键盘 | 一方显示 6 位数字，另一方输入。提供 MITM 保护。 |
| **Passkey Entry（输入）** | 键盘 + 显示 | 类似但输入方不同。 |
| **Numeric Comparison** | 显示+是/否 + 显示+是/否 | LESC 推荐方法。双方显示相同 6 位数字，用户确认匹配。提供 MITM 保护。 |
| **OOB** | 双方均有 OOB | 通过 NFC 等带外信道交换密钥。最高安全性。 |

### 2.3 阶段 3：密钥分发

配对完成后，双方可分发以下密钥供后续使用：

- **LTK（Long Term Key）**：用于加密后续连接
- **IRK（Identity Resolving Key）**：用于私密地址解析
- **CSRK（Connection Signature Resolving Key）**：用于数据签名
- **EDIV + Rand**：用于传统配对中的 LTK 查找

### 2.4 LE Secure Connections（LESC）

LESC 使用 ECDH P-256 替代传统配对的加密协议：
1. 双方生成各自的 ECDH 公私钥对
2. 交换公钥
3. 通过显示或比较方式确认无 MITM 攻击
4. 计算共享的 DHKey，导出 LTK

LESC 提供前向安全性：即使长期密钥泄露，过去的通信仍然安全。

---

## 3. IO 能力矩阵

BLE 规范定义了四种 IO 能力：

| IO 能力 | 说明 | 示例 |
|---------|------|------|
| `BT_SMP_IO_DISPLAY_ONLY` | 仅有显示能力 | 温度计、智能灯泡 |
| `BT_SMP_IO_DISPLAY_YESNO` | 显示 + 是/否按钮 | 手表、健身手环 |
| `BT_SMP_IO_KEYBOARD_ONLY` | 仅有键盘输入 | 键盘 |
| `BT_SMP_IO_KEYBOARD_DISPLAY` | 键盘 + 显示 | 手机、平板 |
| `BT_SMP_IO_NO_INPUT_OUTPUT` | 无输入无输出 | 耳机、传感器节点 |

**IO 能力与配对方法的映射：**

| 发起方 | 响应方 | 结果方法 |
|--------|--------|----------|
| DisplayOnly | DisplayOnly | Just Works（或 LESC 自动确认） |
| DisplayOnly | DisplayYesNo | Just Works |
| DisplayOnly | KeyboardOnly | Passkey Entry（发起方显示） |
| DisplayYesNo | DisplayYesNo | Numeric Comparison（LESC） |

本章例程使用 `BT_SMP_IO_DISPLAY_ONLY`（显示设备角色）。

---

## 4. 安全级别

Zephyr 定义了四个安全级别：

| 级别 | 宏 | 说明 |
|------|-----|------|
| L1 | `BT_SECURITY_L1` | 无安全（明文通信） |
| L2 | `BT_SECURITY_L2` | 仅加密（无需认证的配对） |
| L3 | `BT_SECURITY_L3` | 加密 + 认证（需 MITM 保护） |
| L4 | `BT_SECURITY_L4` | 加密 + 认证 + LESC（安全连接） |

### 4.1 GATT 权限与安全级别的对应

| GATT 权限宏 | 最低安全级别要求 |
|------------|-------------------|
| `BT_GATT_PERM_READ` | L1（无要求） |
| `BT_GATT_PERM_READ_ENCRYPT` | L2（需加密） |
| `BT_GATT_PERM_READ_AUTHEN` | L3（需认证加密） |
| `BT_GATT_PERM_WRITE_ENCRYPT` | L2 |
| `BT_GATT_PERM_WRITE_AUTHEN` | L3 |

本章代码使用三个特征演示分级安全：
- **0x5679 PUBLIC**（`PERM_READ`）：任何人可读，无需加密
- **0x567A ENCRYPT**（`PERM_READ_ENCRYPT`）：需要加密连接（L2+）才能读取
- **0x567B BONDED**（`PERM_READ_AUTHEN`）：需要认证加密 + LESC（L4）才能读取

---

## 5. bt_conn_auth_cb 认证回调

### 5.1 回调结构体

```c
struct bt_conn_auth_cb {
    void (*passkey_display)(struct bt_conn *conn, unsigned int passkey);
    void (*passkey_confirm)(struct bt_conn *conn, unsigned int passkey);
    void (*passkey_entry)(struct bt_conn *conn);
    void (*cancel)(struct bt_conn *conn);
    // ...
};
```

### 5.2 各个回调的触发条件

- **passkey_display**：设备需要向用户显示 Passkey 时触发（DisplayOnly / DisplayYesNo 角色）。Zephyr 自动生成 6 位随机 Passkey。
- **passkey_confirm**：LESC Numeric Comparison 中需要用户确认数字匹配时触发。需调用 `bt_conn_auth_passkey_confirm(conn)` 确认。
- **passkey_entry**：设备需要用户输入 Passkey 时触发（KeyboardOnly 角色）。
- **cancel**：配对被取消时触发。

### 5.3 注册认证回调

```c
bt_conn_auth_cb_register(&auth_callbacks);
bt_conn_auth_info_cb_register(&auth_info_callbacks);
```

`auth_info_callbacks` 中的 `pairing_complete` 和 `pairing_failed` 回调在配对结束时通知配对结果和绑定状态。

---

## 6. bt_conn_set_security

### 6.1 API 签名

```c
int bt_conn_set_security(struct bt_conn *conn, bt_security_t sec_level);
```

该函数将指定连接的安全级别提升到 `sec_level`。如果当前安全级别不足，栈自动发起配对过程。

### 6.2 安全级别枚举

```c
typedef enum {
    BT_SECURITY_L1,  // 无安全
    BT_SECURITY_L2,  // 仅加密
    BT_SECURITY_L3,  // 加密 + 认证
    BT_SECURITY_L4,  // LESC 安全连接
} bt_security_t;
```

### 6.3 安全级别变更回调

```c
static void security_changed(struct bt_conn *conn, bt_security_t level,
                             enum bt_security_err err);
```

通过 `bt_conn_cb_register` 注册此回调，在安全级别变更时获取通知。可在回调中获取连接信息（如加密密钥大小）：

```c
struct bt_conn_info info;
bt_conn_get_info(conn, &info);
LOG_INF("Key size: %u bits", info.security.enc_key_size * 8);
```

---

## 7. 绑定（Bonding）

### 7.1 绑定机制

绑定在配对完成后将密钥和身份信息持久化存储。绑定后的好处：
- 后续连接无需重新配对
- 可基于绑定状态实施访问控制
- 支持私密地址解析

### 7.2 绑定信息的存储内容

- LTK（长期密钥）
- IRK（身份解析密钥）
- CSRK（连接签名解析密钥）
- 对端地址和地址类型
- 身份信息

### 7.3 bt_foreach_bond

```c
void bt_foreach_bond(uint8_t id,
                     void (*func)(const struct bt_bond_info *info,
                                  void *user_data),
                     void *user_data);
```

遍历所有已绑定的设备信息。在启动时调用可列出之前保存的绑定设备。

---

## 8. Settings 子系统与 NVS

### 8.1 概述

Zephyr 的 Settings 子系统提供键值对的持久化存储。在 BLE 安全场景中，Settings 子系统通过 NVS（Non-Volatile Storage）将绑定信息保存到 Flash 中。

### 8.2 初始化流程

```c
settings_subsys_init();  // 初始化 Settings 子系统（含 NVS 后端）
settings_load();          // 从 Flash 加载已存储的配对环境（必须在 bt_enable() 前调用）
bt_enable(NULL);
```

**关键顺序**：
1. `settings_subsys_init()` — 初始化 Settings
2. `settings_load()` — 加载持久化数据（恢复之前的绑定）
3. `bt_enable()` — 启用蓝牙（此时已经加载了绑定信息）

如果 `settings_load()` 在 `bt_enable()` 之后调用，之前绑定的设备将无法被识别。

### 8.3 Kconfig 配置项

```
CONFIG_BT_SETTINGS=y   # 启用 BLE Settings 集成
CONFIG_SETTINGS=y      # 启用 Settings 子系统
CONFIG_FLASH=y         # 启用 Flash 驱动
CONFIG_FLASH_MAP=y     # 启用 Flash 映射（分区管理）
CONFIG_NVS=y           # 启用 NVS 作为 Settings 后端
```

---

## 9. nRF52840 安全硬件加速

nRF52840 SoC 集成了 **ARM CryptoCell 310** 加密硬件加速器：

- **ECDH P-256**：硬件加速椭圆曲线运算，使 LESC 配对速度显著提升
- **AES-CCM**：硬件加速的 BLE 链路层加密，无 CPU 负担
- **SHA-256**：硬件哈希加速
- **真随机数生成器（TRNG）**：用于密钥生成

在 Zephyr 中，这些硬件加速通过 CryptoCell 驱动自动启用，应用层无需额外配置。

---

## 10. 完整代码导读

### 10.1 安全分级服务设计

代码定义了一个 GATT 服务（UUID 0x5678），包含三个特征值，以演示不同的安全级别要求：

```
Service 0x5678
├── Characteristic 0x5679 PUBLIC
│   └── 权限：BT_GATT_PERM_READ（任何人可读）
├── Characteristic 0x567A ENCRYPT
│   └── 权限：BT_GATT_PERM_READ_ENCRYPT（需 L2 加密）
└── Characteristic 0x567B BONDED
    └── 权限：BT_GATT_PERM_READ_AUTHEN（需 L3/L4 认证加密）
```

### 10.2 认证回调配置

```c
static struct bt_conn_auth_cb auth_callbacks = {
    .passkey_display = passkey_display,   // 显示 6 位 Passkey
    .passkey_confirm = passkey_confirm,   // Numeric Comparison 确认
    .cancel = auth_cancel,                // 取消通知
};
```

本章代码在 `passkey_confirm` 回调中自动确认 Passkey（调用 `bt_conn_auth_passkey_confirm`），简化了演示流程。生产环境中应让用户参与确认。

### 10.3 连接后自动提升安全级别

```c
static void connected(struct bt_conn *conn, uint8_t err)
{
    k_sleep(K_SECONDS(2));                        // 等待链路稳定
    bt_conn_set_security(conn, BT_SECURITY_L4);   // 请求 L4 安全级别
}
```

设置 L4 后，若对方支持 LESC 且尚未绑定，则自动发起配对。配对成功后，安全级别变更为 L4，此时才能读取 BONDED 特征。

### 10.4 安全级别变更回调

```c
static void security_changed(struct bt_conn *conn, bt_security_t level,
                             enum bt_security_err err)
{
    // 记录当前安全级别
    // 通过 bt_conn_get_info 获取加密密钥大小和绑定状态
}
```

### 10.5 启动时恢复绑定

```c
settings_subsys_init();
settings_load();                // 必须在 bt_enable() 之前调用
bt_conn_auth_cb_register(&auth_callbacks);
bt_enable(NULL);
bt_foreach_bond(BT_ID_DEFAULT, bond_info, NULL);  // 列出所有绑定设备
```

---

## 11. 测试步骤

### 11.1 初次配对测试

1. 编译并烧录固件到 nRF52840 DK。
2. 通过串口终端观察日志，确认 "Advertising started as Zephyr-Secure"。
3. 在手机上打开 nRF Connect，扫描并连接 "Zephyr-Secure"。
4. 观察配对流程：
   - 串口输出 Passkey（6 位数字）：`Passkey for XX:XX:XX:XX:XX:XX: 123456`
   - 手机弹出配对确认对话框，可能需要输入或确认 Passkey
5. 配对成功后串口输出：`Pairing complete with XX:XX:XX:XX:XX:XX (bonded: yes)`
6. 在 nRF Connect 中浏览服务 0x5678：
   - 读取 PUBLIC 特征（0x5679）：应正常返回 "Public Data"
   - 读取 ENCRYPT 特征（0x567A）：需要加密连接，配对后应正常返回 "Encrypted Data"
   - 读取 BONDED 特征（0x567B）：需要 LESC，配对后应正常返回 "Bonded (LESC) Data"
7. 断开连接，设备重新开始广播

### 11.2 绑定持久化测试

1. 在上述配对测试完成后，复位 nRF52840 DK（按下 RESET 按钮）
2. 观察串口输出 `--- Bonded devices ---` 部分，应列出之前配对的手机地址
3. 在手机上重新连接，应直接加密而不需要再次弹出配对对话框

---

## 12. 编译与烧录

```bash
cd chapter07-ble-security
west build -b nrf52840dk_nrf52840
west flash
```

---

## 13. 常见问题

**Q：配对一直失败？**
A：检查 IO 能力设置是否与 nRF Connect 兼容。如果手机不显示配对对话框，尝试将 IO 能力改为 `BT_SMP_IO_DISPLAY_YESNO`。确认 `CONFIG_BT_SMP=y`。

**Q：绑定信息在复位后丢失？**
A：确认 `CONFIG_BT_SETTINGS=y`、`CONFIG_NVS=y` 和 `CONFIG_FLASH_MAP=y` 均已启用。检查 `settings_load()` 是否在 `bt_enable()` 之前调用。

**Q：无法读取 BONDED 特征？**
A：此特征需要 LESC 配对（BT_SECURITY_L4）。确认手机端最终安全级别达到 L4。检查配对日志确认配对方法是 "LE Secure Connections"。

**Q：复位后连接需要重新配对？**
A：确认 NVS 分区在设备树中正确定义。nRF52840 DK 默认的分区表通常已包含 `storage_partition`。若无此分区，需在 `boards/nrf52840dk_nrf52840.overlay` 中定义。

---

## 14. 本章小结

通过本章的学习，你已掌握：
- BLE 安全管理器的四阶段配对流程
- IO 能力矩阵和配对方法选择
- LE Legacy Pairing 与 LE Secure Connections 的区别
- 安全级别 L1-L4 的定义和使用
- GATT 权限与安全级别的对应关系
- bt_conn_set_security 提升安全级别的用法
- Binding 和 Settings/NVS 持久化存储
- nRF52840 CryptoCell 310 硬件加速

下一章（第八章）将脱离 BLE，探索 nRF52840 的 802.15.4 无线能力，使用 OpenThread 构建 Thread 网络，并结合 CoAP 协议实现 IoT 通信。
