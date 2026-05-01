# Chapter 11: 电源管理（Power Management）

## 1. nRF52840 电源模式

### 1.1 模式概览

nRF52840 支持两种主要电源模式：

| 模式 | 电流消耗 | 唤醒延迟 | RAM 保持 |
|------|---------|---------|----------|
| System ON - Active | ~3.3 mA (64 MHz) | N/A | 全部 |
| System ON - Idle | ~2 μA | < 1 μs | 全部 |
| System OFF | ~0.4 μA | ~300 μs | 无（需重新初始化） |

### 1.2 System ON 模式

System ON 是正常运行模式，包含两个子状态：

- **Active**：CPU 在执行代码。功耗取决于时钟频率和活动外设数量
- **Idle**：CPU 通过 WFI（Wait For Interrupt）暂停，等待中断唤醒。所有外设和 RAM 均保持供电

当 Zephyr 内核发现没有线程需要执行且没有待处理的工作项时，自动执行 WFI 进入 Idle 态。

### 1.3 System OFF 模式

System OFF 是深度睡眠模式：

- **关闭所有时钟**：HFCLK、LFCLK 均停止
- **RAM 断电**：所有 RAM 内容丢失
- **仅 GPIO 和 NFC 可唤醒**：配置为唤醒源的 GPIO 引脚可唤醒系统
- **唤醒后行为**：等同于冷复位，从 main() 重新开始执行

进入 System OFF 前需要：
1. 保存必要的数据到非易失存储器（Flash）
2. 配置唤醒源（GPIO 或 NFC 场检测）
3. 将 RAM 中重要的状态写入 Noinit 区域（如果使用）

### 1.4 各子模式电流消耗细节

以 nRF52840 DK 典型测量值（使用 Nordic PPK2 测量）：

| 运行模式 | 电流 |
|----------|------|
| CPU 运行 @ 64 MHz, 所有外设关闭 | ~3.3 mA |
| CPU 运行 @ 64 MHz + BLE TX (0 dBm) | ~7.0 mA |
| CPU Idle + BLE 广播 (1s interval, 0 dBm) | ~15 μA 平均 |
| CPU Idle + BLE 广播 (1s interval, -40 dBm) | ~5 μA 平均 |
| System ON Idle, LPCOMP 唤醒 | ~2.0 μA |
| System OFF, GPIO 唤醒 | ~0.4 μA |

## 2. Zephyr 电源管理（PM）子系统

### 2.1 PM 架构

Zephyr PM 子系统分为三个层次：

```
┌──────────────────────────┐
│  Application             │
│  - 状态锁/解锁            │
│  - 设备 PM 调用           │
├──────────────────────────┤
│  PM Policy               │
│  - 选择最佳睡眠状态        │
│  - 检查约束条件            │
├──────────────────────────┤
│  PM State Implementation  │
│  - SoC 级别电源状态转换    │
│  - 时钟和外设控制          │
└──────────────────────────┘
```

### 2.2 电源状态定义

Zephyr 定义了以下标准电源状态：

| 状态 | 宏 | 说明 |
|------|------|------|
| ACTIVE | `PM_STATE_ACTIVE` | CPU 全速运行 |
| RUNTIME_IDLE | `PM_STATE_RUNTIME_IDLE` | CPU 空闲（WFI） |
| SUSPEND_TO_IDLE | `PM_STATE_SUSPEND_TO_IDLE` | 浅度休眠（部分外设关闭） |
| STANDBY | `PM_STATE_STANDBY` | 中度休眠（更多外设关闭） |
| SOFT_OFF | `PM_STATE_SOFT_OFF` | 深度休眠（System OFF） |

nRF52840 主要使用 `PM_STATE_ACTIVE`（System ON）和 `PM_STATE_SOFT_OFF`（System OFF）。

### 2.3 约束机制：状态锁

某些操作要求系统不能进入深度休眠（例如 BLE 连接期间、SD 卡操作期间）。PM Policy 使用约束（constraint）机制来管理：

```c
/* 锁定 SOFT_OFF：系统不能自动进入深度休眠 */
pm_policy_state_lock_get(PM_STATE_SOFT_OFF, PM_ALL_SUBSTATES);

/* 执行临界操作... */

/* 解锁 SOFT_OFF：系统可以再次进入深度休眠 */
pm_policy_state_lock_put(PM_STATE_SOFT_OFF, PM_ALL_SUBSTATES);
```

约束是引用计数的——多次 `lock_get` 需要相同次数的 `lock_put` 才能解除约束。

查询状态是否被锁定：

```c
bool locked;
pm_policy_state_lock_is_active(PM_STATE_SOFT_OFF, PM_ALL_SUBSTATES, &locked);
if (locked) {
    /* 该状态被至少一个约束锁定 */
}
```

### 2.4 PM Policy 工作流程

每次进入空闲循环时，PM Policy 会：

1. 收集所有未满足的约束
2. 按功耗从低到高遍历可用状态
3. 选择满足约束的最低功耗状态
4. 检查该状态的最小驻留时间（min_residency_us）
5. 如果预计空闲时间 > min_residency_us，进入该状态
6. 否则选择更浅的休眠状态

### 2.5 强制进入特定状态

可以通过 `pm_state_force()` 强制进入指定状态：

```c
struct pm_state_info si = {
    .state = PM_STATE_SOFT_OFF,
    .substate_id = 0,
    .min_residency_us = 0,
    .exit_latency_us = 1000,
};
pm_state_force(0, &si);
```

注意：`pm_state_force` 仅在 CPU 进入空闲时执行。调用后 CPU 会执行完当前上下文，然后在下一次空闲时进入目标状态。

## 3. 设备运行时 PM（Device Runtime PM）

### 3.1 概念

Device Runtime PM 管理的是单个外设设备的电源状态，而非整个 SoC：

- **设备挂起（Suspend）**：设备进入低功耗模式（时钟门控或完全断电）
- **设备恢复（Resume）**：设备恢复到正常工作模式
- **引用计数**：多个使用者可以同时"拥有"一个设备，最后一个释放时设备挂起

### 3.2 API

```c
/* 获取设备（增引用计数，确保设备不挂起） */
pm_device_runtime_get(device);

/* 释放设备（减引用计数，可能触发挂起） */
pm_device_runtime_put(device);
```

例如，当一个线程需要使用 UART 发送数据时：

```c
pm_device_runtime_get(uart_dev);
/* 发送数据... */
pm_device_runtime_put(uart_dev);
/* UART 可能在上一个引用释放后自动挂起 */
```

### 3.3 设备 PM 状态定义

```c
enum pm_device_state {
    PM_DEVICE_STATE_ACTIVE,        /* 正常工作 */
    PM_DEVICE_STATE_LOW_POWER,     /* 低功耗模式 */
    PM_DEVICE_STATE_SUSPENDED,     /* 已挂起（时钟关闭） */
    PM_DEVICE_STATE_OFF,           /* 已断电 */
};
```

## 4. BLE 低功耗广播技术

### 4.1 降低广播功耗的策略

BLE 广播功耗主要取决于三个因素：

**a) 广播间隔（Advertising Interval）**

| 间隔 | 平均电流 | 可发现性 |
|------|---------|----------|
| 20 ms | ~500 μA | 极快（< 50ms） |
| 100 ms | ~100 μA | 快（< 500ms） |
| 500 ms | ~30 μA | 中等（~2s） |
| 1 s | ~15 μA | 慢（~5s） |
| 5 s | ~5 μA | 很慢（~25s） |

**b) 广播类型**

- `BT_LE_ADV_OPT_CONNECTABLE`：需要扫描响应，功耗较高
- `BT_LE_ADV_OPT_NONE`（Non-connectable）：仅发送，功耗最低
- `BT_LE_ADV_OPT_USE_IDENTITY`：使用静态随机地址

**c) TX 功率**

nRF52840 支持可调 TX 功率：

| dBm | mW | 相对范围 |
|-----|-----|----------|
| +8 | 6.3 | 最大范围 |
| 0 | 1.0 | 标准范围 |
| -8 | 0.16 | 约 1/3 范围 |
| -20 | 0.01 | 近距离（< 2m） |
| -40 | 0.0001 | 极近（< 0.5m） |

### 4.2 优化配置示例

```c
/* 低功耗广播参数 */
struct bt_le_adv_param adv_param =
    BT_LE_ADV_PARAM_INIT(
        BT_LE_ADV_OPT_NONE,       /* 不可连接，最低功耗 */
        BT_GAP_ADV_SLOW_INT_MIN,  /* 最慢广播间隔 */
        BT_GAP_ADV_SLOW_INT_MAX,
        NULL);
```

## 5. k_work_delayable 周期性唤醒

### 5.1 传统方式 vs 延迟工作

**传统方式（高功耗）**：

```c
while (1) {
    k_sleep(K_SECONDS(10));
    do_work();  /* 实际执行 ~1ms */
}
```

**延迟工作方式（低功耗）**：

```c
void work_handler(struct k_work *work) {
    do_work();
    k_work_schedule(work, K_SECONDS(10));
}

/* 在初始化时 */
k_work_init_delayable(&my_work, work_handler);
k_work_schedule(&my_work, K_SECONDS(10));

/* 主循环：完全空闲 */
while (1) {
    k_sleep(K_FOREVER); /* PM 子系统降功耗 */
}
```

优点：
- 主循环直接进入永久休眠（`K_FOREVER`），允许 PM Policy 选择最佳的休眠状态
- 精确的唤醒时间
- CPU 在非工作期间完全空闲

### 5.2 功耗对比

使用 PPK2 测量的实际结果（BLE 不活跃时）：

| 方案 | 平均电流 |
|------|---------|
| 无 PM + `k_sleep(10000)` 循环 | ~350 μA |
| `k_work_delayable` + PM Policy | ~15 μA |
| System OFF + GPIO 唤醒 | ~0.4 μA |

## 6. System OFF 和唤醒源

### 6.1 唤醒源配置

nRF52840 System OFF 模式支持以下唤醒源：

- **GPIO（SENSE 信号）**：配置为输入的任何 GPIO 引脚都可唤醒。上升沿/下降沿均可
- **NFC 场检测**：NFC 天线附近的场变化可唤醒
- **复位引脚**：NRESET 引脚被拉低后系统复位并从 System OFF 中唤醒
- **VBUS 检测**：USB VBUS 插入/拔出

### 6.2 GPIO 唤醒配置

通过 devicetree 或运行时配置：

```dts
/ {
    gpio-wakeup {
        compatible = "nordic,gpio-wakeup";
        wakeup-gpios = <&gpio0 24 GPIO_ACTIVE_LOW>;
    };
};
```

注意：唤醒后系统从 System OFF 中复位，RAM 内容丢失，程序从 `main()` 重新开始。

## 7. Zephyr Tickless 内核与功耗

### 7.1 Tickless 模式

传统的 RTOS 使用周期性时钟中断（tick）来驱动调度器，即使系统空闲时钟中断也不间断。nRF52840 的 32.768 kHz RTC 产生 1 tick/ms 会消耗约 2-3 μA。

Zephyr 的 Tickless 模式（`CONFIG_TICKLESS_KERNEL=y`）：
- 在系统空闲时不产生时钟中断
- 仅在下一个预定的定时器到期时唤醒
- RTC 比较寄存器设置到最近的未来事件

### 7.2 功耗对比

| 模式 | 空闲电流 |
|------|---------|
| Tick 模式（1kHz）| ~100 μA |
| Tickless 模式 | ~2 μA |

Tickless 模式默认启用，对功耗优化至关重要。

## 8. Nordic PPK2 功耗测量

### 8.1 PPK2 简介

Nordic Power Profiler Kit II（PPK2）是一款专用的功耗测量工具：

- **测量范围**：100 nA - 1 A
- **分辨率**：~100 nA
- **采样率**：100 kHz
- **模式**：Source Meter（供电 + 测量）、Ampere Meter（仅测量）
- **软件**：nRF Connect for Desktop - Power Profiler 应用

### 8.2 nRF52840 DK 连接方式

nRF52840 DK 上的 P22 排针是电流测量点。默认由短路块短接。使用 PPK2 时：

1. 移除 P22 的短路块
2. 将 PPK2 的 VOUT 连接到 P22 的中央引脚（VDD_nRF）
3. 将 PPK2 的 GND 连接到 DK 的 GND
4. 使用 nRF Connect Power Profiler 软件开始测量

### 8.3 典型波形分析

一个典型的 BLE 广播电流波形：
```
3 mA ┤  ╲╱╲╱           ╲╱╲╱
      │       idle  idle      idle
3 μA └────────────────────────────
      ├── 1s interval ──┤
```

- **尖峰（3 mA）**：广播事件（TX），持续约 1-2 ms
- **平坦（3 μA）**：空闲期间（System ON Idle）
- **平均电流** ≈ 尖峰电流 * 占空比 + 空闲电流 * (1 - 占空比)

## 9. 本章代码结构

```
chapter11-power-mgmt/
├── CMakeLists.txt        # 构建配置
├── prj.conf              # Kconfig 配置
└── src/
    └── main.c            # 应用代码
```

**构建命令**：`west build -b nrf52840dk_nrf52840`

**功能演示**：
1. 启动 BLE 低功耗广播（1s 间隔）
2. 每 10 秒模拟传感器读取并更新广播数据
3. 按 Button3 → 进入 System OFF（按 Button4 或复位唤醒）
4. 按 Button4 → 打印功耗统计信息（唤醒次数、总活跃时间）
5. 系统在空闲时自动进入最低功耗模式

## 10. 最佳实践

### 10.1 功耗优化清单

1. **使用 Tickless 内核**（默认）
2. **减少不必要的外设时钟**：仅打开需要的外设
3. **使用延迟工作队列**：而非循环 + sleep
4. **选择合适的 BLE 参数**：广播间隔、TX 功率
5. **利用 System OFF**：在长时间不活动时
6. **使用 PPK2 验证**：实际测量功耗，不要仅靠理论推算

### 10.2 常见陷阱

- 日志输出（`LOG_INF`、`printk`）会使 UART 保持活跃，显著增加功耗。发布固件时禁用日志
- 频繁的 GPIO 读取会阻止睡眠。使用中断而非轮询
- 未处理的约束会阻止深度休眠。用 `pm_policy_state_lock_is_active()` 检查

## 11. 延伸阅读

- [nRF52840 Product Specification - Power Management](https://infocenter.nordicsemi.com/topic/ps_nrf52840/power.html)
- [Zephyr Power Management Documentation](https://docs.zephyrproject.org/latest/services/pm/index.html)
- [Nordic PPK2 User Guide](https://infocenter.nordicsemi.com/topic/ug_ppk2/UG/ppk/PPK_user_guide_Intro.html)
- [nRF52840 Current Consumption Guide](https://infocenter.nordicsemi.com/topic/ug_nrf52840_dk/UG/nrf52840_DK/hw_description/hw_measure_current.html)
