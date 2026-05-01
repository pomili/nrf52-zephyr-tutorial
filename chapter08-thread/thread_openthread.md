# 第八章：Thread 网络与 CoAP 应用协议

本章介绍如何使用 nRF52840 的 IEEE 802.15.4 无线收发器构建 Thread 网络，并通过 CoAP（Constrained Application Protocol）实现 IoT 设备间的应用层通信。示例代码实现一个 Full Thread Device（FTD），同时运行 CoAP 服务器和客户端。

---

## 1. IEEE 802.15.4 概述

### 1.1 物理层特性

IEEE 802.15.4 是低功耗无线个域网（LR-WPAN）的 PHY/MAC 层标准，Thread 网络构建于其之上。

| 参数 | 值 |
|------|-----|
| 频段 | 2.4 GHz ISM（全球通用） |
| 数据速率 | 250 kbps |
| 调制方式 | O-QPSK |
| 信道数量 | 16（信道 11-26） |
| 信道间隔 | 5 MHz |
| 发射功率 | 典型 +0 dBm（nRF52840 最大 +8 dBm） |
| 接收灵敏度 | 典型 -100 dBm |

**信道与频率对照：**

| 信道 | 中心频率 (MHz) |
|------|----------------|
| 11 | 2405 |
| 12 | 2410 |
| 15 | 2425 |
| 20 | 2450 |
| 25 | 2475 |
| 26 | 2480 |

选择信道 15 或 20 通常可避开 Wi-Fi 信道 1、6、11 的干扰。

### 1.2 MAC 层特性

- 帧长度：最大 127 字节（含 PHY 头）
- 地址：短地址（16 位）或扩展地址（64 位 EUI-64）
- CSMA/CA 信道访问机制
- 确认帧（ACK）机制
- 可选的信标使能模式

---

## 2. Thread 网络拓扑

### 2.1 设备角色

Thread 网络中的节点按照功能和能力分为四种角色：

| 角色 | 全称 | 描述 |
|------|------|------|
| **Leader** | Leader | 单一网络领导者，管理路由器 ID 分配，是整个网络中唯一的 Leader |
| **Router** | Router | 路由器，参与数据转发和路由决策，网络中最多 32 个 |
| **REED** | Router-Eligible End Device | 有资格成为路由器的终端设备，在需要时自动升级为 Router |
| **End Device** | End Device | 终端设备，仅与父节点通信，不参与路由转发 |
| **SED** | Sleepy End Device | 休眠终端设备，仅在唤醒期间接收数据，功耗极低 |

### 2.2 设备类型

Thread 规范定义了两种设备类型：

- **FTD（Full Thread Device）**：支持全部功能，可成为 Router 或 Leader。始终开启，需要更多的 RAM/ROM。
- **MTD（Minimal Thread Device）**：仅能作为 End Device 或 SED。功能受限，资源占用更少。

本章代码配置 `CONFIG_OPENTHREAD_FTD=y`，构建全功能设备。

### 2.3 路由器选举

当 REED 检测到网络需要更多路由器时，自动发起升级请求。Leader 分配 Router ID 后，REED 升级为 Router。路由器的选举基于：
- 现有路由器数量（目标 16-23 个路由器，最少 1 个）
- 链路质量和节点能力

### 2.4 网络拓扑示例

```
                  ┌─────────┐
                  │  Leader │
                  └───┬─┬───┘
            ┌─────────┘ └─────────┐
       ┌────┴────┐           ┌────┴────┐
       │ Router  │           │ Router  │
       └───┬─┬───┘           └────┬────┘
      ┌────┘ └────┐              │
  ┌───┴───┐   ┌───┴───┐      ┌───┴───┐
  │ Child │   │ Child │      │ Child │
  │ (SED) │   │ (REED)│      │ (REED)│
  └───────┘   └───────┘      └───────┘
```

**约束：**
- 最多 32 个活跃 Router
- 最多 511 个 Child（每个 Router 约 510 个）
- 网络总节点数可达数千个

---

## 3. IPv6 in Thread

### 3.1 地址类型

Thread 在 802.15.4 之上使用 6LoWPAN 适配层，支持 IPv6 协议。每个 Thread 节点具备多种 IPv6 地址：

| 地址类型 | 前缀 | 示例 | 用途 |
|----------|------|------|------|
| Link-Local | fe80::/64 | fe80::1234:5678:9abc:def0 | 单跳通信 |
| Mesh-Local | fd00::/8（可配置） | fd11:22::1:2:3:4 | 网络内路由通信 |
| Global | 全局路由前缀 | 2001:db8::1:2:3:4 | 外部网络通信 |

### 3.2 Mesh-Local 前缀配置

```c
otMeshLocalPrefixSet(ot, prefix);
```

Mesh-Local 前缀由网络管理者配置，所有节点使用相同前缀。本章代码使用 `fd11:22::/64` 示例前缀。

### 3.3 6LoWPAN 适配层

6LoWPAN 解决 IPv6（最小 MTU 1280 字节）与 802.15.4（最大帧 127 字节）之间的 MTU 不匹配问题，通过以下机制实现：
- **头压缩**：压缩 IPv6/UDP 头部（从 40+8 字节减少到约 5-10 字节）
- **分片与重组**：将大包分片后在 802.15.4 帧中传输
- **Mesh 寻址**：支持多跳转发

---

## 4. OpenThread 堆栈层次

OpenThread 是 Google 发布的 Thread 协议开源实现，集成于 Zephyr RTOS 中。其堆栈层次如下：

```
┌─────────────────────────────────┐
│         Application              │
├─────────────────────────────────┤
│    CoAP / UDP / TCP              │  ← 传输层
├─────────────────────────────────┤
│    IPv6 / 6LoWPAN                │  ← 网络层
├─────────────────────────────────┤
│    Thread (MLE / Routing)       │  ← 网络管理层
├─────────────────────────────────┤
│    IEEE 802.15.4 MAC             │  ← MAC 层
├─────────────────────────────────┤
│    IEEE 802.15.4 PHY (Radio)    │  ← 物理层
└─────────────────────────────────┘
```

**OpenThread 与 Zephyr 的集成：**
- OpenThread 通过 `CONFIG_OPENTHREAD=y` 启用
- Zephyr 网络栈通过 OpenThread 网络接口收发数据
- 使用标准 BSD Socket API 进行应用层通信
- OpenThread 的 `otInstance` 可通过 `openthread_get_default_instance()` 获取

---

## 5. Thread 入网与配置

### 5.1 网络数据集

Thread 网络的配置通过**操作数据集（Operational Dataset）**进行管理：

```c
typedef struct otOperationalDataset {
    otNetworkName     mNetworkName;        // 网络名称
    uint16_t          mPanId;              // PAN ID
    uint8_t           mChannel;            // 信道
    uint32_t          mChannelMask;        // 信道掩码
    otMasterKey       mMasterKey;          // 网络主密钥（16 字节）
    otMeshLocalPrefix mMeshLocalPrefix;    // Mesh-Local 前缀
    otExtendedPanId   mExtendedPanId;      // 扩展 PAN ID
    uint16_t          mPSKc;               // Commissioner 预共享密钥
    uint64_t          mActiveTimestamp;    // 活跃时间戳
} otOperationalDataset;
```

### 5.2 入网过程（Commissioning）

设备加入 Thread 网络的过程：

1. **扫描**：在信道 11-26 上搜索现有 Thread 网络
2. **获取数据集**：从活跃路由器获取网络操作数据集
3. **认证**：使用网络主密钥完成认证
4. **配置**：配置网络参数（地址、前缀等）
5. **附加**：选择父路由器，建立路由

### 5.3 独立网络构建

当没有现有网络时，率先启动的设备成为 Leader，后续设备通过相同的网络主密钥加入：

```c
otDatasetSetActive(ot, &ds);    // 设置操作数据集
otThreadSetEnabled(ot, true);   // 启动 Thread 协议
```

---

## 6. Thread 状态机

Thread 设备的生命周期状态转换：

```
                    ┌──────────┐
         启动 ────> │ Detached │ <── 失去父节点
                    └────┬─────┘
                         │ 找到父节点完成认证
                    ┌────┴─────┐
                    │   Child  │
                    └────┬─────┘
                    ┌────┴─────┐  (仅 FTD)
                    │  Router  │
                    └────┬─────┘
                    ┌────┴─────┐  (被选举)
                    │  Leader  │
                    └──────────┘
```

状态说明：
- **Disabled**：Thread 功能未启用
- **Detached**：正在搜索网络，尚未加入
- **Child**：已加入网络，连接到一个父路由器
- **Router**：已升级为路由器，参与数据转发
- **Leader**：网络的单一领导者

在 `thread_state_changed` 回调中可监控状态转换日志。

---

## 7. CoAP 协议

### 7.1 协议概述

CoAP（Constrained Application Protocol, RFC 7252）是专为受限 IoT 设备设计的 RESTful 协议，运行在 UDP 之上。

**与 HTTP 的对比：**

| 特性 | HTTP | CoAP |
|------|------|------|
| 传输层 | TCP | UDP |
| 报文格式 | 文本（头部 + JSON/XML） | 紧凑二进制 |
| 最小头部 | 约 100 字节 | 4 字节 |
| 方法 | GET/POST/PUT/DELETE/PATCH... | GET/POST/PUT/DELETE |
| 可靠性 | TCP 保证 | Confirmable 消息 + 重传 |
| 支持观测 | 否（需 WebSocket） | 原生支持 Observe |

### 7.2 消息类型

CoAP 定义了四种消息类型：

| 类型 | 宏 | 说明 |
|------|-----|------|
| **Confirmable (CON)** | `COAP_TYPE_CON` | 需要 ACK 确认，用于可靠请求 |
| **Non-Confirmable (NON)** | `COAP_TYPE_NON` | 不需要确认，用于重复上报 |
| **Acknowledgement (ACK)** | `COAP_TYPE_ACK` | 对 CON 消息的确认 |
| **Reset (RST)** | `COAP_TYPE_RESET` | 表示消息无法处理 |

### 7.3 请求方法

| 方法 | 响应码 | 语义 |
|------|--------|------|
| GET | 2.05 Content | 获取资源 |
| POST | 2.01 Created | 创建资源 |
| PUT | 2.04 Changed | 更新资源 |
| DELETE | 2.02 Deleted | 删除资源 |

本章代码中两个资源的语义：
- `GET /temp`：获取当前温度值（返回 JSON `{"temp":23.5}`）
- `PUT /led`：控制 LED 开关（接受 `{"led":0}` 或 `{"led":1}`）

---

## 8. Zephyr CoAP API

### 8.1 初始化 CoAP 报文

```c
int coap_packet_init(struct coap_packet *cpkt, uint8_t *data,
                     uint16_t len, uint8_t ver, uint8_t type,
                     uint8_t token_len, uint8_t *token,
                     uint8_t code, uint16_t id);
```

### 8.2 添加 CoAP 选项

```c
int coap_packet_append_option(struct coap_packet *cpkt,
                              uint16_t code,
                              const uint8_t *value, uint16_t len);
```

常用选项：
- `COAP_OPTION_URI_PATH`：URI 路径段（可多次追加构建路径，如 `temp`）
- `COAP_OPTION_CONTENT_FORMAT`：载荷格式（如 `COAP_CONTENT_FORMAT_APP_JSON`）

### 8.3 附加载荷

```c
int coap_packet_append_payload_marker(struct coap_packet *cpkt);
int coap_packet_append_payload(struct coap_packet *cpkt,
                                const uint8_t *payload, uint16_t len);
```

### 8.4 解析收到的 CoAP 报文

```c
int coap_packet_parse(struct coap_packet *cpkt, uint8_t *data,
                      uint16_t len, struct coap_option *options,
                      uint8_t opt_num);
```

### 8.5 处理请求 — coap_handle_request

```c
int coap_handle_request(struct coap_packet *cpkt,
                        struct coap_resource *resources,
                        struct sockaddr *addr, socklen_t addr_len);
```

### 8.6 资源定义

```c
static struct coap_resource resources[] = {
    {
        .get = handler_get,     // GET 处理器
        .put = handler_put,     // PUT 处理器
        .path = COAP_STRING_PATH("temp"),
    },
    { },
};
```

---

## 9. UDP Socket API in Zephyr

在 Thread 网络上使用 CoAP 时，应用层通过 Zephyr 的 BSD Socket API 进行 UDP 通信：

### 9.1 创建 Socket

```c
int sock = socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
```

### 9.2 绑定端口

```c
struct sockaddr_in6 addr = {
    .sin6_family = AF_INET6,
    .sin6_port   = htons(5683),
    .sin6_addr   = in6addr_any,
};
bind(sock, (struct sockaddr *)&addr, sizeof(addr));
```

### 9.3 发送数据

```c
sendto(sock, data, data_len, 0,
       (struct sockaddr *)&peer_addr, sizeof(peer_addr));
```

### 9.4 接收数据

```c
recvfrom(sock, buf, sizeof(buf), 0,
         (struct sockaddr *)&client_addr, &addr_len);
```

---

## 10. 完整代码导读

### 10.1 网络初始化与 Thread 启动

```c
thread_init();
```

`thread_init` 执行以下操作：
1. 获取默认 OpenThread 实例
2. 注册状态变更回调
3. 构建操作数据集（信道 15、PAN ID 0x1234、主密钥 16 字节）
4. 通过 `otDatasetSetActive` 设置活动数据集
5. 设置 Mesh-Local 前缀
6. 启用 IPv6 接口
7. 调用 `otThreadSetEnabled(ot, true)` 启动 Thread

### 10.2 等待网络加入

```c
while (otThreadGetDeviceRole(thread_instance) < OT_DEVICE_ROLE_CHILD) {
    k_sleep(K_SECONDS(2));
}
```

轮询等待设备从 Detached 状态变为 Child 或更高状态。

### 10.3 Thread 状态变更回调

```c
static void thread_state_changed(uint32_t flags, void *context)
{
    otDeviceRole role = otThreadGetDeviceRole(ot);
    switch (role) {
        case OT_DEVICE_ROLE_CHILD:    LOG_INF("Thread state: CHILD"); break;
        case OT_DEVICE_ROLE_ROUTER:   LOG_INF("Thread state: ROUTER"); break;
        case OT_DEVICE_ROLE_LEADER:   LOG_INF("Thread state: LEADER"); break;
        // ...
    }
}
```

### 10.4 CoAP 服务器

CoAP 服务器绑定 UDP 端口 5683，在 `coap_server_process` 中轮询接收请求并分发到对应的资源处理器。

**GET /temp 处理器：**
- 生成模拟温度值（23.0 ~ 27.9 摄氏度）
- 构建 JSON 响应 `{"temp":23.5}`
- 返回 2.05 Content

**PUT /led 处理器：**
- 解析载荷中的 LED 状态（0 或 1）
- 控制板载 LED1
- 返回 2.04 Changed

### 10.5 CoAP 客户端

每 10 秒发送一次 `GET /temp` 请求到对端节点：

```c
coap_client_get_temp();
```

使用 multicast 地址 `ff02::1` 作为示例目标。在实际部署中应替换为已知的对端 Mesh-Local 地址。

### 10.6 主循环

```c
while (1) {
    coap_server_process();    // 处理收到的 CoAP 请求
    // 每 10s 执行一次客户端请求
    if (k_uptime_get() > next_client_time) {
        coap_client_get_temp();
        next_client_time = k_uptime_get() + K_SECONDS(10);
    }
    k_sleep(K_MSEC(500));
}
```

---

## 11. Kconfig 配置详解

```
# 网络基础
CONFIG_NETWORKING=y            # 启用 Zephyr 网络栈
CONFIG_NET_UDP=y               # UDP 传输层支持
CONFIG_NET_TCP=n               # 不需要 TCP
CONFIG_NET_DHCPV4=n            # 不需要 DHCPv4
CONFIG_NET_IPV6=y              # 启用 IPv6（Thread 需要）
CONFIG_NET_IPV4=n              # 不需要 IPv4

# OpenThread
CONFIG_OPENTHREAD=y            # 启用 OpenThread 协议栈
CONFIG_OPENTHREAD_FTD=y        # 全功能设备（非 MTD）
CONFIG_OPENTHREAD_COAP=y       # OpenThread 集成 CoAP

# CoAP
CONFIG_COAP=y                  # 启用 Zephyr CoAP 库

# IEEE 802.15.4 无线
CONFIG_IEEE802154=y            # 启用 802.15.4 子层
CONFIG_IEEE802154_NRF5=y       # 使用 nRF52840 的 802.15.4 驱动
```

---

## 12. 编译与烧录

```bash
cd chapter08-thread
west build -b nrf52840dk_nrf52840
west flash
```

---

## 13. 测试步骤

### 13.1 单板测试（自治网络）

1. 烧录固件到单个 nRF52840 DK。
2. 通过串口终端（115200 8N1）观察启动日志。
3. 设备先进入 Detached 状态，因无其他节点，将自行成为 Leader。
4. 日志输出：
   ```
   Thread state: DETACHED
   Thread state: CHILD
   Thread state: ROUTER
   Thread state: LEADER
   CoAP server listening on port 5683
   ```
5. 设备作为 CoAP 服务器运行在主循环中。

### 13.2 双板测试（Thread 网络 + CoAP 通信）

1. 将相同固件烧录到两块 nRF52840 DK。
2. 分别供电，两块板子使用相同信道 15 和 PAN ID 0x1234。
3. 先启动的板子成为 Leader，后启动的加入网络成为 Child/Router。
4. 在串口终端上，两块板子应各自输出 Thread 状态变更日志。
5. CoAP 客户端每 10 秒通过多播发送 `GET /temp` 请求。
6. 如果配置了正确的单播地址，可以在 CoAP 服务器端看到请求日志。

### 13.3 通过外部 CoAP 客户端测试

如果有 Thread Border Router 连接，可从 Wi-Fi/LAN 网络使用 `coap-client` 工具测试：

```bash
# 获取温度
coap-client -m get coap://[fd11:22::1:2:3:4]/temp

# 控制 LED
coap-client -m put -e "1" coap://[fd11:22::1:2:3:4]/led
```

---

## 14. Thread 网络调试工具

### 14.1 OpenThread CLI

Zephyr 可启用 OpenThread CLI shell 用于调试：

```
CONFIG_OPENTHREAD_SHELL=y
CONFIG_OPENTHREAD_CLI=y
CONFIG_SHELL=y
```

通过串口输入以下命令：
```
> state           # 查看设备状态
> panid           # 查看 PAN ID
> channel         # 查看当前信道
> ipaddr          # 列出 IPv6 地址
> neighbor table  # 邻居表
> router table    # 路由表
> ping fd11:22::1 # Ping 对端节点
```

### 14.2 Wireshark 抓包

使用 nRF52840 USB Dongle 配合 Wireshark 的 IEEE 802.15.4 解析器可实时抓取 Thread 无线数据包。

---

## 15. 常见问题

**Q：Thread 无法启动？**
A：确认 `CONFIG_IEEE802154_NRF5=y` 已启用。检查 802.15.4 驱动是否正确加载。确认没有其他软件占用同一个无线前端。

**Q：无法加入网络？**
A：确认两块板子使用相同的操作数据集（信道、PAN ID、主密钥）。观察 `thread_state_changed` 回调的输出以确定当前状态。

**Q：CoAP 通信失败？**
A：检查 IPv6 地址是否正确。确认 CoAP 客户端使用的端口号与服务器绑定端口一致（默认 5683）。检查防火墙或网络过滤规则。

**Q：地址不可达？**
A：在两块板子上分别查询 Mesh-Local 地址，确认它们属于同一前缀（fd11:22::/64）。使用 ping 测试可达性。

**Q：编译错误 "undefined reference to ot..."？**
A：确认 `CONFIG_OPENTHREAD=y` 和 `CONFIG_OPENTHREAD_FTD=y` 均已正确配置。检查 prj.conf 文件是否存在语法错误。

---

## 16. Thread 与 BLE 的对比

| 特性 | BLE | Thread |
|------|-----|--------|
| 物理层 | 2.4 GHz GFSK | 2.4 GHz O-QPSK |
| 拓扑 | 星形（点对点） | Mesh（多跳） |
| 网络层 | 无（基于 GATT） | IPv6 / 6LoWPAN |
| IP 支持 | 需额外支持 | 原生 IPv6 |
| 节点数量 | 通常 < 10 | 可达数百 |
| 功耗 | 极低 | 低-中 |
| 典型场景 | 可穿戴、手机配件 | 智能家居、楼宇自动化 |
| 距离 | 10-50m | 经多跳扩展 |

---

## 17. 本章小结

通过本章的学习，你已掌握：
- IEEE 802.15.4 PHY/MAC 基础知识和 nRF52840 无线能力
- Thread 网络拓扑、设备角色和状态机
- IPv6 / 6LoWPAN 在受限网络中的适配
- OpenThread 协议栈的配置和启动
- Thread 操作数据集的配置
- CoAP 协议的消息模型和请求方法
- Zephyr CoAP API 的使用（服务器 + 客户端）
- UDP Socket API 在 Thread 网络上的使用

下一章（第九章）将介绍 nRF52840 的 USB 设备功能。
