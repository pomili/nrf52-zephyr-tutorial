# 第2章：GPIO 中断、PWM 与内核定时器

## 2.1 本章概述

本章在 Blinky 基础上深入 Zephyr 的中断处理机制和定时器系统，涵盖以下主题：

- GPIO 输入配置与按键消抖策略
- 中断服务例程 (ISR) 与延迟工作 (deferred work)
- PWM (脉冲宽度调制) 输出
- 内核定时器 (k_timer) 的使用
- 日志子系统 (logging) 基础

## 2.2 Devicetree 中的 GPIO 中断绑定

### 2.2.1 GPIO 中断标志

Zephyr 的 GPIO 中断通过 `gpio_dt_spec` 结构体和专门的 API 配置。与中断相关的 Devicetree 标志包括：

```c
/* 常用的 GPIO 中断触发方式 */
#define GPIO_INT_EDGE_RISING    /* 上升沿触发（低→高） */
#define GPIO_INT_EDGE_FALLING   /* 下降沿触发（高→低） */
#define GPIO_INT_EDGE_BOTH      /* 双边沿触发 */
#define GPIO_INT_EDGE_TO_ACTIVE  /* 边沿变化到活跃状态时触发 */
#define GPIO_INT_EDGE_TO_INACTIVE /* 边沿变化到非活跃状态时触发 */
#define GPIO_INT_LEVEL_LOW      /* 低电平触发 */
#define GPIO_INT_LEVEL_HIGH     /* 高电平触发 */
```

`GPIO_INT_EDGE_TO_ACTIVE` 是推荐用法：它会根据 Devicetree 中的 `GPIO_ACTIVE_LOW` / `GPIO_ACTIVE_HIGH` 标志自动选择正确的边沿方向。对于 nRF52840 DK 的按钮（active-low + 上拉），这等同于下降沿触发。

### 2.2.2 nRF52840 DK 按钮和 LED 引脚映射

| 名称 | 别名 | 引脚 | 方向 | 备注 |
|---|---|---|---|---|
| Button 1 | `sw0` | P0.11 | 输入，上拉，active-low | 按下 = GND |
| Button 2 | `sw1` | P0.12 | 输入，上拉，active-low | 按下 = GND |
| Button 3 | `sw2` | P0.24 | 输入，上拉，active-low | 按下 = GND |
| Button 4 | `sw3` | P0.25 | 输入，上拉，active-low | 按下 = GND |
| LED 1 | `led0` | P0.13 | 输出，active-low | 低电平 = 亮 |
| LED 2 | `led1` | P0.14 | 输出，active-low | 低电平 = 亮 |
| LED 3 | `led2` | P0.15 | 输出，active-low | 低电平 = 亮 |
| LED 4 | `led3` | P0.16 | 输出，active-low | 低电平 = 亮 |

> **注意**：nRF52840 DK 上的按钮电路没有外部上拉电阻。必须通过 GPIO 内部上拉 (`GPIO_PULL_UP`) 确保按钮未按下时引脚为确定的高电平。

## 2.3 Zephyr 中断模型

### 2.3.1 直接 ISR vs 延迟工作

Zephyr 对中断处理有两种模式：

| 模式 | 描述 | 适用场景 |
|---|---|---|
| **直接 ISR 处理** | 在中断上下文中直接执行所有逻辑 | 极短的操作（设置标志、递增计数器） |
| **延迟工作 (Deferred Work)** | ISR 提交工作项到系统工作队列，在**线程上下文**中执行 | 需要调用内核 API、日志输出、I2C/SPI 操作等 |

**为什么要使用延迟工作？**

1. **ISR 运行在中断上下文中**，优先级高于所有线程
2. ISR 中无法调用大多数内核 API（如 `k_sleep`、`k_mutex_lock`）
3. ISR 执行时间过长会导致系统延迟增加
4. 日志输出等操作涉及缓冲区操作，不适合在 ISR 中执行

### 2.3.2 GPIO 中断 API 链

完整的 GPIO 中断配置分为以下步骤：

```c
/* 步骤 1：获取 GPIO 描述符 */
static const struct gpio_dt_spec button =
    GPIO_DT_SPEC_GET(DT_ALIAS(sw0), gpios);

/* 步骤 2：配置引脚为输入 */
gpio_pin_configure_dt(&button, GPIO_INPUT | GPIO_PULL_UP);

/* 步骤 3：配置中断触发条件 */
gpio_pin_interrupt_configure_dt(&button, GPIO_INT_EDGE_TO_ACTIVE);

/* 步骤 4：定义 GPIO 回调结构体 */
static struct gpio_callback button_cb;

/* 步骤 5：定义 ISR 函数 */
void button_isr(const struct device *dev, struct gpio_callback *cb,
                uint32_t pins)
{
    /* 极短的操作：提交工作项 */
    k_work_submit(&button_work);
}

/* 步骤 6：初始化和注册回调 */
gpio_init_callback(&button_cb, button_isr, BIT(button.pin));
gpio_add_callback(button.port, &button_cb);
```

**API 详解：**

- **`gpio_init_callback`**：初始化 `gpio_callback` 结构体，绑定 ISR 函数和关注的引脚掩码
- **`gpio_add_callback`**：将回调注册到 GPIO 端口的中断分发列表
- **`gpio_pin_interrupt_configure_dt`**：启用/禁用/重新配置单个引脚的中断

> **关键点**：`gpio_init_callback` 只初始化结构体，`gpio_add_callback` 才实际注册到驱动中。中断的硬件使能由 `gpio_pin_interrupt_configure_dt` 控制。

### 2.3.3 延迟工作 API

```c
/* 定义工作项结构体 */
static struct k_work button_work;

/* 定义工作处理函数 */
void button_work_handler(struct k_work *work)
{
    /* 在线程上下文中安全地执行操作 */
    LOG_INF("Button pressed");
}

/* 在初始化时绑定处理函数 */
k_work_init(&button_work, button_work_handler);

/* 在 ISR 中提交工作 */
k_work_submit(&button_work);

/* 或者提交到特定工作队列（Zephyr 3.6+） */
k_work_submit_to_queue(&system_work_q, &button_work);
```

工作项的生命周期：

1. `k_work_init` — 初始化并绑定处理函数
2. `k_work_submit` — 提交到系统工作队列（线程优先级最低）
3. 系统工作队列线程调度执行 `button_work_handler`
4. 工作项可以重复提交（需等待前一次执行完成）

## 2.4 PWM 输出

### 2.4.1 PWM 子系统概述

PWM (Pulse Width Modulation) 通过调节方波的占空比来控制 LED 亮度、电机转速等。Zephyr 的 PWM API 使用纳秒精度的周期/脉宽参数：

```c
struct pwm_dt_spec {
    const struct device *dev;  // PWM 控制器设备
    uint32_t channel;          // PWM 通道号
    uint32_t period;           // 周期（纳秒），从 devicetree 获取
    uint32_t flags;            // 标志位
};
```

### 2.4.2 PWM 设备树绑定

nRF52840 有 3 个 PWM 外设 (PWM0-PWM3)，支持 up to 4 通道。在 Devicetree 中配置：

```dts
/* app.overlay */
&pwm0 {
    status = "okay";
    pinctrl-0 = <&pwm0_default>;
    pinctrl-1 = <&pwm0_sleep>;
    pinctrl-names = "default", "sleep";
    ch0-pin = <13>; /* P0.13 = led0 */
};
```

在应用代码中：

```c
#define PWM_NODE DT_NODELABEL(pwm0)
static const struct pwm_dt_spec pwm_led0 = PWM_DT_SPEC_GET(PWM_NODE);

/* 设置 PWM：周期 20ms，脉宽 1.5ms（高电平时间） */
pwm_set_dt(&pwm_led0, PWM_NSEC(20000000), PWM_MSEC(1500));
```

### 2.4.3 PWM 参数计算

PWM 的关键参数关系：

```
频率 (Hz) = 1 / 周期 (秒)
占空比 (%) = (脉宽 / 周期) × 100%
```

Zephyr 的辅助宏：
```c
#define PWM_HZ(x)    PWM_NSEC(1000000000UL / (x))       // 频率 → 周期 (ns)
#define PWM_USEC(x)  (x * 1000UL)                        // 微秒 → 纳秒
#define PWM_MSEC(x)  PWM_USEC(x * 1000UL)                // 毫秒 → 纳秒
#define PWM_SEC(x)   PWM_MSEC(x * 1000UL)                // 秒 → 纳秒
```

**实用示例：**

```c
/* LED 渐亮：50 Hz, 占空比 30% */
pwm_set_dt(&led_pwm, PWM_HZ(50),
           PWM_HZ(50) * 30 / 100);

/* 舵机控制：50 Hz, 1.5ms 脉宽（中位） */
pwm_set_dt(&servo_pwm, PWM_MSEC(20), PWM_USEC(1500));
```

### 2.4.4 软 PWM 替代方案

当硬件 PWM 通道不足或无需精确控制时，可以使用 GPIO + 内核定时器实现软 PWM：

```c
/* 基于 k_timer 或 GPIO 的简化脉冲输出 */
void soft_pwm_pulse(void)
{
    gpio_pin_set_dt(&led, 1);
    k_busy_wait(50);     /* 微秒级延时，高电平 */
    gpio_pin_set_dt(&led, 0);
}
```

> **注意**：`k_busy_wait` 是忙等待，会阻塞 CPU。对精确的微秒级延时有用，但不应在循环中使用。生产代码应使用硬件 PWM。

## 2.5 内核定时器 (k_timer)

### 2.5.1 k_timer API

`k_timer` 是 Zephyr 提供的周期性触发定时器：

```c
struct k_timer my_timer;

/* 定时器到期回调 */
void timer_handler(struct k_timer *timer_id)
{
    /* 定时器到期时执行 */
    LOG_INF("Timer expired!");
}

/* 初始化 */
k_timer_init(&my_timer, timer_handler, NULL);

/* 启动：首次到期时间 + 周期 */
k_timer_start(&my_timer, K_SECONDS(1), K_SECONDS(2));
// 1 秒后首次触发，之后每 2 秒触发一次

/* 停止 */
k_timer_stop(&my_timer);

/* 查询状态 */
uint32_t remaining = k_timer_remaining_get(&my_timer);
bool pending = k_timer_status_get(&my_timer) > 0;
```

### 2.5.2 k_timer 与 k_timer 的区别

| 功能 | `k_timer` | `k_timer` (工作队列) | `k_sleep` |
|---|---|---|---|
| 回调上下文 | 系统定时器 ISR | 工作队列线程 | 当前线程 |
| 阻塞调用 | 支持 | 不支持 | 阻塞当前线程 |
| 适用场景 | 精确的周期性触发 | 周期性任务处理 | 线程内延时 |
| 回调中能否调用阻塞 API | 否 | 是 | N/A |

### 2.5.3 k_uptime_get 与 k_uptime_delta

```c
/* 获取系统启动后的运行时间（毫秒） */
int64_t uptime = k_uptime_get();

/* 计算两个时间点之间的差值 */
int64_t t1 = k_uptime_get();
k_sleep(K_MSEC(100));
int64_t t2 = k_uptime_get();
int64_t elapsed = k_uptime_delta(&t1);  // ≈ 100 ms
```

> **注意**：`k_uptime_get()` 返回的是 `int64_t` 类型的毫秒值。该值在系统启动后单调递增，适合测量时间间隔。

## 2.6 上拉 (Pull-Up) 与下拉 (Pull-Down) 配置

### 2.6.1 硬件原理

GPIO 内部电阻配置：

```
无上拉/下拉：
  引脚 ──── GPIO（悬空时电平不确定）

上拉 (Pull-Up)：
  VDD ──[~40kΩ]── GPIO（悬空时读为高电平）

下拉 (Pull-Down)：
  GND ──[~40kΩ]── GPIO（悬空时读为低电平）
```

### 2.6.2 nRF52840 DK 按钮的正确配置

nRF52840 DK 的按钮电路：
- 按钮一端连接 GPIO 引脚
- 按钮另一端连接 GND
- **无外部上拉电阻**

因此必须启用内部上拉：
```c
gpio_pin_configure_dt(&button, GPIO_INPUT | GPIO_PULL_UP);
```

配置后：
- 按钮未按下：引脚被上拉至高电平（读取为 1）
- 按钮按下：引脚被拉至 GND（读取为 0）

结合 Devicetree 中的 `GPIO_ACTIVE_LOW` 标志，`GPIO_INT_EDGE_TO_ACTIVE` 自动在**下降沿**（1→0，即按钮按下）触发中断。

## 2.7 日志子系统入门

### 2.7.1 LOG_MODULE_REGISTER

```c
#include <zephyr/logging/log.h>
LOG_MODULE_REGISTER(my_module, LOG_LEVEL_INF);
```

每个源文件注册一个日志模块。日志级别（由低到高）：

| 级别 | 宏 | 用途 |
|---|---|---|
| 0 | `LOG_LEVEL_NONE` | 关闭日志 |
| 1 | `LOG_LEVEL_ERR` | 错误信息 |
| 2 | `LOG_LEVEL_WRN` | 警告信息 |
| 3 | `LOG_LEVEL_INF` | 常规信息 |
| 4 | `LOG_LEVEL_DBG` | 调试信息 |

### 2.7.2 日志宏

```c
LOG_ERR("Error: value=%d", val);
LOG_WRN("Warning: threshold exceeded");
LOG_INF("System started at %lld ms", k_uptime_get());
LOG_DBG("Debug: register=0x%02x", reg);

/* 十六进制转储 */
LOG_HEXDUMP_INF(buffer, len, "RX data");
```

## 2.8 构建与测试

```bash
cd chapter02-gpio-interrupt
west build -b nrf52840dk_nrf52840
west flash
```

### 2.8.1 预期行为

1. **启动时**：日志输出内核版本和初始化信息
2. **每 2 秒**：输出系统运行时间
3. **按下 Button 1 (sw0)**：LED1 翻转，日志输出按键计数
4. **LED 行为**：
   - LED1 (led1)：每次按键翻转
   - 软 PWM 脉冲在每次按键时也在 LED1 上产生（短暂闪灭）

### 2.8.2 日志输出示例

```
[00:00:00.000] <inf> gpio_int: === nRF52840 Zephyr Tutorial - Chapter 02 ===
[00:00:00.001] <inf> gpio_int: Kernel version: Zephyr version 3.6.99
[00:00:00.002] <inf> gpio_int: Board: nrf52840dk_nrf52840
[00:00:00.003] <inf> gpio_int: Button (sw0) initialized on pin 11
[00:00:00.004] <inf> gpio_int: PWM LED (led1) initialized on pin 14
[00:00:00.005] <inf> gpio_int: Uptime timer started (interval: 2000 ms)
[00:00:02.000] <inf> gpio_int: System uptime: 2000 ms
[00:00:04.000] <inf> gpio_int: System uptime: 4000 ms
[00:00:05.123] <inf> gpio_int: Button pressed 1 times
[00:00:06.000] <inf> gpio_int: System uptime: 6000 ms
[00:00:07.456] <inf> gpio_int: Button pressed 2 times
```

## 2.9 常见问题排查

| 问题 | 可能原因 | 解决方案 |
|---|---|---|
| 按键无响应 | 未启用上拉，引脚电平不确定 | 添加 `GPIO_PULL_UP` 标志 |
| ISR 中调用 LOG_INF 导致硬错误 | 日志在 ISR 上下文中不安全 | 使用 `k_work_submit` 延迟处理 |
| `k_work_submit` 未定义 | Zephyr 版本 < 3.6 | 使用 `k_work_submit_to_queue(&k_sys_work_q, ...)` |
| 定时器不触发 | k_timer 回调中调用了阻塞 API | 定时器回调在 ISR 上下文，不能调用阻塞 API |
| PWM 输出异常 | Devicetree 中未使能 PWM 节点 | 在 overlay 中添加 `status = "okay"` |

## 2.10 小结

本章介绍了 Zephyr 的 GPIO 中断处理、PWM 输出和内核定时器：

- **GPIO 中断**：使用 `gpio_init_callback` + `gpio_add_callback` 注册 ISR，通过 `GPIO_INT_EDGE_TO_ACTIVE` 自动匹配极性
- **延迟工作**：`k_work_submit` 将 ISR 中的处理安全地转移到线程上下文
- **PWM 控制**：`pwm_dt_spec` + `pwm_set_dt` 实现纳秒精度的占空比控制
- **内核定时器**：`k_timer` 提供周期性事件触发，配合 `k_uptime_get` 获取系统时间
- **日志系统**：`LOG_MODULE_REGISTER` + `LOG_INF` 等宏提供分级日志

下一章将介绍 I2C 通信和传感器 API，通过 BME280 环境传感器获取温度、湿度和气压数据。
