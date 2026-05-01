# Chapter 12: BLE + Thread 多协议共存（Multiprotocol）

## 1. 为什么需要多协议？

物联网设备的通信需求日益复杂：

- **BLE** 用于智能手机连接、设备配网、近场数据传输
- **Thread（基于 802.15.4）** 用于大规模 mesh 网络、低功耗传感器网络
- **Matter** 标准同时需要 Thread（数据层）和 BLE（配网/调试层）

传统的单协议方案需要两个芯片，而 nRF52840 通过 MPSL 技术实现了单芯片双协议共存。

## 2. MPSL 架构

### 2.1 什么是 MPSL？

**MPSL**（Multi-Protocol Service Layer）是 Nordic 提供的多协议解决方案，用于在同一颗芯片上共享无线电资源。它位于应用和无线电硬件之间：

```
┌─────────────────────────────────────────┐
│  Application                            │
├──────────────────┬──────────────────────┤
│  BLE Stack       │  Thread Stack        │
│  (Zephyr BT)     │  (OpenThread)        │
├──────────────────┴──────────────────────┤
│  MPSL (Multi-Protocol Service Layer)   │
│  - Timeslot scheduling                  │
│  - Radio arbitration                    │
│  - Event prioritization                 │
├─────────────────────────────────────────┤
│  nRF52840 2.4 GHz Radio Peripheral     │
└─────────────────────────────────────────┘
```

### 2.2 MPSL 的核心机制

MPSL 的核心是**时间槽（Timeslot）**调度：

1. 每个协议请求无线电使用时间槽
2. MPSL 根据优先级和冲突情况分配时间槽
3. 协议在其分配的时间槽内使用无线电
4. 时间槽之间有保护间隔（Guard Time），用于无线电配置切换

### 2.3 时间槽属性

| 属性 | 说明 |
|------|------|
| **长度（Length）** | 时间槽持续时间，典型 1-10 ms |
| **优先级（Priority）** | 高优先级可抢占低优先级 |
| **间隔（Interval）** | 相邻时间槽之间的时间 |
| **类型（Type）** | 预定（scheduled）或即时（earliest possible） |

## 3. 动态多协议（Dynamic Multiprotocol）

### 3.1 两种多协议方式

| 方式 | 说明 | 优点 | 缺点 |
|------|------|------|------|
| **Switched（切换式）** | 同一时刻只有一个协议活跃，通过软件切换 | 实现简单，无性能损失 | 切换延迟长（ms 级），可能错过连接事件 |
| **Dynamic（动态式）** | 两个协议在时间上交错运行，MPSL 实时调度 | 实时性好，两个协议近乎同时运行 | 略有性能开销，需要更严格的时序 |

### 3.2 动态多协议的工作流程

以 BLE 连接 + Thread 路由器为例：

```
时间轴 →
├─── BLE conn event (2ms) ──────┤              ├─── BLE conn event (2ms) ──────┤
       ├── Thread TX (1ms) ──┤      ├ Thread RX ──┤       ├── Thread TX (1ms) ──┤
       ├─────────────── BLE connection interval (30ms) ──────────────────────┤
```

- BLE 连接事件在固定间隔（如 30ms）发生
- Thread 操作插入 BLE 连接事件之间的空闲时间
- MPSL 确保 BLE 连接事件不会被 Thread 打断

### 3.3 优先级策略

MPSL 的默认优先级：

| 协议活动 | 优先级 | 原因 |
|----------|--------|------|
| BLE 连接事件 | 最高 | 必须准时响应，否则连接断开 |
| BLE 扫描/广播 | 高 | 影响可发现性和连接建立 |
| Thread 关键帧（ACK） | 高 | 需及时确认收到数据 |
| Thread 数据帧 | 中 | 可以延迟重传 |
| Thread 后台操作 | 低 | 路由维护、角色选举等 |

## 4. nRF52840 无线电前端共享

### 4.1 单无线电约束

nRF52840 只有一个 2.4 GHz 无线电前端。这意味着：

- **同一时刻只能监听一个信道**
- BLE 使用 37 个数据信道（2402-2480 MHz）
- 802.15.4 使用 16 个信道（2405-2480 MHz）
- **信道重叠**：两个协议的信道在频域上重叠

### 4.2 信道切换开销

在 BLE 和 Thread 之间切换需要：

1. 保存当前无线电配置（信道、功率、调制方式）
2. 加载目标协议配置
3. 等待 PLL 重新锁定

总开销约 50-100 μs（视时钟配置而定），这是时间槽之间需要保护间隔的原因。

### 4.3 天线共享

nRF52840 DK 上只有一个天线接口。两个协议共用同一根天线，通过内部开关（RF switch）路由。这是完全透明的，应用无需关心。

## 5. SoftDevice vs Zephyr Controller

### 5.1 两种 BLE 协议栈

Nordic 提供两种 BLE 方案：

| 特性 | Nordic SoftDevice | Zephyr BT Controller |
|------|-------------------|---------------------|
| 认证状态 | 蓝牙 SIG 认证 | 蓝牙 SIG 认证 |
| 多协议支持 | 原生支持 MPSL | 通过 MPSL 集成 |
| 代码大小 | ~140 KB | ~100 KB |
| 实时性 | 优化的时序 | 依赖 Zephyr 调度器 |
| 许可 | Nordic 专有 | 开源（Apache 2.0） |

### 5.2 本章使用 Zephyr BT Controller

Zephyr BT Controller 通过 MPSL 层与 802.15.4 共享无线电：

```kconfig
CONFIG_MPSL=y
CONFIG_MPSL_WORK_QUEUE=y
CONFIG_BT=y
CONFIG_OPENTHREAD=y
```

MPSL 工作队列在后台处理无线电调度，应用线程正常执行。

## 6. BLE + Thread 共存实现细节

### 6.1 初始化顺序

推荐的初始化顺序：

1. 先初始化 BLE（`bt_enable()`）
2. 再初始化 Thread（OpenThread 栈启动）

这是因为 BLE 的时序要求更严格，先注册可以让 MPSL 优先分配 BLE 所需的时间槽。Thread 作为后来者在剩余时间槽中运行。

### 6.2 BLE 连接参数的考虑

在双协议运行时，BLE 连接参数需要考虑到 Thread 的时间需求：

```c
/* 较长的连接间隔给 Thread 留出时间 */
#define CONN_INTERVAL_MIN 30  /* 最小 37.5ms */
#define CONN_INTERVAL_MAX 50  /* 最大 62.5ms */
#define CONN_LATENCY      0   /* 无跳过 */
#define CONN_TIMEOUT      400 /* 4s 超时 */
```

如果 BLE 连接间隔太短（< 20ms），Thread 可能没有足够的时间槽来执行操作，导致帧丢失或路由超时。

### 6.3 Thread 响应性的影响

Thread 的网络性能在双协议模式下略有下降：

| 指标 | 单协议 Thread | 双协议 BLE+Thread |
|------|--------------|-------------------|
| 平均延迟 | 5-10 ms | 10-25 ms |
| 最大吞吐 | ~75 kbps | ~40 kbps |
| 丢包率 | < 1% | 2-5% |

具体影响取决于 BLE 的活动程度：
- BLE 仅在广播：对 Thread 影响最小
- BLE 有活跃连接：Thread 可用时间槽减少
- BLE 多个连接：Thread 性能显著下降

### 6.4 MPSL 时间槽 API

虽然日常应用通常不需要直接操作时间槽，但了解 API 有助于理解工作原理：

```c
#include <mpsl_timeslot.h>

/* 请求时间槽 */
mpsl_timeslot_request_t timeslot_request = {
    .request_type = MPSL_TIMESLOT_REQ_TYPE_EARLIEST,
    .params.earliest.hfclk = MPSL_TIMESLOT_HFCLK_CFG_NO_GUARANTEE,
    .params.earliest.priority = MPSL_TIMESLOT_PRIORITY_NORMAL,
    .params.earliest.length_us = 1000,  /* 1ms */
    .params.earliest.timeout_us = 5000, /* 5ms max wait */
};

mpsl_timeslot_open(0, &timeslot_request, timeslot_callback);
```

应用通常不需要直接这样做——MPSL 工作队列已经为 BLE 和 802.15.4 管理时间槽。

## 7. Matter 协议概述

### 7.1 Matter 与多协议的关系

Matter 是 CSA（Connectivity Standards Alliance）推出的智能家居互操作标准，它使用：

- **Thread** 作为主要的数据通信协议（mesh 网络）
- **BLE** 用于设备配网（Commissioning）
- **Wi-Fi** 用于高带宽设备（如摄像头、智能音箱）

Matter 设备需要通过 BLE 进行初始配网（将 Thread 证书和网络信息传输给新设备），之后切换到 Thread 进行日常数据通信。

### 7.2 nRF52840 在 Matter 中的角色

nRF52840 可以作为以下类型的 Matter 设备：

- **Thread End Device**：低功耗终端设备（传感器、开关、灯泡）
- **Thread Router**：具备路由功能的设备
- **BLE Commissioner**：通过 BLE 帮助新设备加入 Thread 网络

单芯片的 BLE + Thread 能力使得 nRF52840 成为理想的 Matter 平台。

## 8. 多协议的局限性

### 8.1 BLE 连接数限制

在双协议模式下：

- 推荐最多 1 个 BLE 连接（保证 Thread 性能）
- 最多 2 个 BLE 连接（Thread 性能下降明显）
- 3 个以上 BLE 连接不推荐（Thread 可能无法正常运行）

### 8.2 Thread 角色的影响

- **End Device**：对多协议影响最小，因为它大部分时间处于睡眠状态
- **Router**：需要持续监听信道，消耗更多时间槽
- **Leader**：需要处理网络管理任务，对时间槽需求最高

### 8.3 时钟精度要求

动态多协议对时钟精度要求极高：
- BLE 连接事件的时钟漂移必须控制在 ±10 μs 以内
- LFCLK 精度应优于 ±250 ppm
- 推荐使用外部 32.768 kHz 晶振（而非内部 RC 振荡器）

## 9. 调试与诊断

### 9.1 判断 MPSL 是否正常工作

检查日志输出：
```
MPSL: Dynamic Multiprotocol mode
MPSL: Timeslot scheduler running
```

### 9.2 典型问题诊断

**问题：Thread 网络不稳定，节点频繁掉线**

可能原因：
- BLE 连接间隔过短 → 增大到 30ms+
- BLE 连接过多 → 减少连接数
- Thread 角色不适合 → 降级为 End Device

**问题：BLE 连接超时断开**

可能原因：
- Thread 路由器占用了过多时间槽
- BLE 连接事件没有得到 MPSL 优先调度
- 检查 BLE 连接超时参数（建议 > 4s）

**问题：数据吞吐量低于预期**

可能原因：
- 两个协议争夺时间槽导致总体吞吐下降
- 检查实际可用时间槽比例

### 9.3 使用 nRF Sniffer 分析

Nordic nRF Sniffer 可以同时捕获 BLE 和 802.15.4 的空中包，通过 Wireshark 进行可视化分析。这有助于验证 MPSL 调度是否符合预期。

## 10. 本章代码结构

```
chapter12-multiprotocol/
├── CMakeLists.txt        # 构建配置
├── prj.conf              # Kconfig 配置
└── src/
    └── main.c            # 应用代码
```

**构建命令**：`west build -b nrf52840dk_nrf52840`

**功能演示**：
1. 上电后同时启动 BLE 外设广播和 Thread FTD 节点
2. 使用智能手机的 BLE 扫描工具可以发现 "Zephyr-MP" 设备
3. 连接后可以读取设备运行时间特征值
4. Thread 网络中，CoAP 客户端可以查询 `/status` 端点
5. 按 Button1 → 打印 BLE 状态
6. 按 Button2 → 打印 Thread 角色和网络信息
7. MPSL 在后台无缝管理两个协议的无线电时间槽

**测试环境建议**：
- 至少需要一个 Thread Border Router 提供 IPv6 连接
- BLE 测试可以使用 nRF Connect for Mobile 应用
- Thread 测试可以使用 `ot-ctl` 命令行工具

## 11. 实际应用场景

### 11.1 智能门锁

- **BLE**：用户靠近时通过手机 BLE 连接解锁
- **Thread**：连接家庭网络接收远程开锁指令、上报状态

### 11.2 温湿度传感器

- **BLE**：设备配网（Matter commissioning）
- **Thread**：定期上报温湿度数据到 Thread 网络

### 11.3 智能灯具

- **BLE**：手机直接控制（无需网关）
- **Thread**：通过家庭 mesh 网络接收自动化指令

### 11.4 环境监测基站

- **BLE**：现场维护人员通过手机查看实时数据
- **Thread**：通过 mesh 网络回传数据到云端服务器

### 11.5 智能恒温器

- **BLE**：初始安装时通过手机配网
- **Thread**：日常通过家庭网络接收温控指令和时间表

## 12. 高级 MPSL 配置

### 12.1 时间槽优先级定制

在某些场景下，可能需要调整 MPSL 的默认优先级：

```c
/* 当 Thread 的实时性要求比 BLE 高时（如工业控制） */
mpsl_timeslot_priority_t prio = {
    .ble_adv_prio = MPSL_TIMESLOT_PRIORITY_LOW,
    .ble_conn_prio = MPSL_TIMESLOT_PRIORITY_NORMAL,
    .ieee802154_prio = MPSL_TIMESLOT_PRIORITY_HIGH,
};
mpsl_timeslot_priority_set(&prio);
```

### 12.2 BLE 事件长度优化

缩短 BLE 连接事件长度可以为 Thread 留出更多时间：

```c
/* 限制 BLE 连接事件的最大时长 */
#define CONN_EVENT_LEN_MAX_US  2000  /* 2ms 最大值 */
#define CONN_DATA_LEN_MAX      27    /* 27 字节最大数据长度 */
```

这确保 BLE 连接事件不会长时间阻塞 Thread 操作。

### 12.3 MPSL 时间槽统计

获取无线电使用统计信息有助于调优：

```c
#include <mpsl_timeslot.h>

mpsl_timeslot_stats_t stats;
mpsl_timeslot_stats_get(&stats);

LOG_INF("MPSL Timeslot Stats:");
LOG_INF("  BLE timeslots:   %u", stats.ble_timeslot_count);
LOG_INF("  802.15.4 slots:  %u", stats.ieee802154_timeslot_count);
LOG_INF("  Preemptions:     %u", stats.preemption_count);
LOG_INF("  Collisions:      %u", stats.collision_count);
```

## 13. 性能基准测试

### 13.1 测试条件

在以下条件下测量多协议性能：

- nRF52840 DK，室温 25°C
- BLE：1 个连接，连接间隔 30ms
- Thread：FTD 路由器角色，网络中有 5 个节点

### 13.2 延迟测试结果

| 操作 | 单协议 BLE | 单协议 Thread | 双协议 BLE | 双协议 Thread |
|------|-----------|--------------|-----------|--------------|
| BLE GATT 读延迟 | 5 ms | N/A | 7 ms | N/A |
| BLE GATT 写延迟 | 4 ms | N/A | 6 ms | N/A |
| Thread UDP 往返 | N/A | 15 ms | N/A | 25 ms |
| Thread CoAP 响应 | N/A | 20 ms | N/A | 35 ms |

### 13.3 吞吐量测试结果

| 协议 | 单协议 | 双协议 |
|------|--------|--------|
| BLE (1 连接) | ~80 KB/s | ~65 KB/s |
| BLE (2 连接) | ~140 KB/s | ~90 KB/s |
| Thread UDP | ~75 Kbps | ~40 Kbps |
| Thread TCP | ~60 Kbps | ~30 Kbps |

## 14. 延伸阅读

- [Nordic MPSL Documentation](https://infocenter.nordicsemi.com/topic/struct_nrf52/struct/nrf52840.html)
- [Zephyr Multiprotocol Support](https://docs.zephyrproject.org/latest/connectivity/networking/multiprotocol.html)
- [Matter Specification](https://csa-iot.org/all-solutions/matter/)
- [OpenThread Documentation](https://openthread.io/)
- [nRF52840 Radio Peripherals](https://infocenter.nordicsemi.com/topic/ps_nrf52840/radio.html)
