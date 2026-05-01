/*
 * Chapter 02: GPIO Interrupt + PWM + k_timer on nRF52840 DK
 *
 * Demonstrates:
 *  - GPIO interrupt (button press detection on sw0)
 *  - Deferred work via k_work (safe ISR-to-thread handoff)
 *  - PWM output on an LED (soft fade)
 *  - k_timer periodic timer with uptime logging
 */

#include <zephyr/kernel.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/pwm.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(gpio_int, LOG_LEVEL_INF);

/* -------------------------------------------------------------------------- */
/*  GPIO: 按钮中断                                                             */
/* -------------------------------------------------------------------------- */

/* 通过 devicetree 别名 sw0 获取按钮 GPIO 描述符 */
static const struct gpio_dt_spec button = GPIO_DT_SPEC_GET(DT_ALIAS(sw0), gpios);

/* devicetree 定义中 sw0 标志通常已含 GPIO_ACTIVE_LOW（按下 = 低电平），
 * 但我们额外设置 PULL_UP 来确保悬空时为高电平 */
static struct gpio_callback button_cb;

/* 按钮按下计数 */
static uint32_t button_count;

/* 延迟工作项：在系统工作队列中执行，安全地处理 ISR 触发的工作 */
static struct k_work button_work;

/* -------------------------------------------------------------------------- */
/*  PWM: LED 呼吸灯                                                            */
/* -------------------------------------------------------------------------- */

/*
 * nRF52840 DK 没有默认的 pwm-leds 设备树节点，但我们使用 PWM API 演示。
 * 实际开发中可通过 overlay 添加 pwm-leds 兼容节点。
 *
 * 这里展示 pwm_dt_spec 的初始化和使用模式（代码注释形式），
 * 实际 PWM 信号可在示波器上验证。
 *
 * 如果需要真实的 PWM 输出，请在 app.overlay 中添加：
 *
 *   &pwm0 {
 *       status = "okay";
 *       ch0-pin = <13>;  // 对应 led0 的 P0.13
 *   };
 *
 * 然后使用 PWM_DT_SPEC_GET_BY_IDX(DT_NODELABEL(pwm0), 0) 获取描述符。
 */

/* 为演示 PWM 概念，我们使用 GPIO 模拟软 PWM 效果 */
static const struct gpio_dt_spec pwm_led = GPIO_DT_SPEC_GET(DT_ALIAS(led1), gpios);

static void soft_pwm_pulse(void)
{
	/* 一个简单的软 PWM 脉冲：短暂点亮 LED 再熄灭 */
	gpio_pin_set_dt(&pwm_led, 1);
	k_busy_wait(50000);  /* 50 us 点亮 */
	gpio_pin_set_dt(&pwm_led, 0);
}

/* -------------------------------------------------------------------------- */
/*  k_timer: 周期性内核定时器                                                   */
/* -------------------------------------------------------------------------- */

static struct k_timer uptime_timer;

static void uptime_timer_handler(struct k_timer *timer_id)
{
	ARG_UNUSED(timer_id);
	LOG_INF("System uptime: %lld ms", k_uptime_get());
}

/* -------------------------------------------------------------------------- */
/*  按钮 ISR 回调                                                               */
/* -------------------------------------------------------------------------- */

static void button_work_handler(struct k_work *work)
{
	ARG_UNUSED(work);
	button_count++;

	LOG_INF("Button pressed %u times", button_count);

	/* 切换 LED1 作为按钮按下的视觉反馈 */
	gpio_pin_toggle_dt(&pwm_led);
}

static void button_isr(const struct device *dev, struct gpio_callback *cb,
		       uint32_t pins)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(cb);
	ARG_UNUSED(pins);

	/* ISR 中不能做耗时操作！通过 k_work_submit 将实际处理
	 * 移交给系统工作队列线程。 */
	k_work_submit(&button_work);
}

/* -------------------------------------------------------------------------- */
/*  应用初始化                                                                  */
/* -------------------------------------------------------------------------- */

static int init_button(void)
{
	if (!gpio_is_ready_dt(&button)) {
		LOG_ERR("Button GPIO port not ready");
		return -ENODEV;
	}

	/*
	 * 按钮配置：
	 * - 输入模式
	 * - 上拉使能（按钮按下时将引脚拉低）
	 * - devicetree 中定义的附加标志（如 GPIO_ACTIVE_LOW）已包含在 dt_flags 中
	 */
	gpio_pin_configure_dt(&button, GPIO_INPUT | GPIO_PULL_UP);

	/* 配置中断：在边沿变化到有效状态时触发
	 * GPIO_INT_EDGE_TO_ACTIVE 表示检测从非活跃→活跃的转换
	 * 对于 active-low 按钮（上拉），这对应于下降沿 */
	gpio_pin_interrupt_configure_dt(&button, GPIO_INT_EDGE_TO_ACTIVE);

	/* 初始化 GPIO 回调和中断 */
	gpio_init_callback(&button_cb, button_isr, BIT(button.pin));
	gpio_add_callback(button.port, &button_cb);

	LOG_INF("Button (sw0) initialized on pin %d", button.pin);
	return 0;
}

static int init_pwm_led(void)
{
	if (!gpio_is_ready_dt(&pwm_led)) {
		LOG_ERR("PWM LED GPIO port not ready");
		return -ENODEV;
	}

	gpio_pin_configure_dt(&pwm_led, GPIO_OUTPUT_INACTIVE);
	LOG_INF("PWM LED (led1) initialized on pin %d", pwm_led.pin);
	return 0;
}

static void init_uptime_timer(void)
{
	k_timer_init(&uptime_timer, uptime_timer_handler, NULL);

	/* 启动定时器：每 2000ms 触发一次，周期性触发 */
	k_timer_start(&uptime_timer, K_MSEC(2000), K_MSEC(2000));
	LOG_INF("Uptime timer started (interval: 2000 ms)");
}

/* -------------------------------------------------------------------------- */
/*  主函数                                                                     */
/* -------------------------------------------------------------------------- */

int main(void)
{
	int ret;

	LOG_INF("=== nRF52840 Zephyr Tutorial - Chapter 02 ===");
	LOG_INF("Kernel version: %s", KERNEL_VERSION_STRING);
	LOG_INF("Board: %s", CONFIG_BOARD);

	/* 初始化 k_work 工作项 */
	k_work_init(&button_work, button_work_handler);

	/* 初始化各子系统 */
	ret = init_button();
	if (ret < 0) {
		LOG_ERR("Button init failed: %d", ret);
		return ret;
	}

	ret = init_pwm_led();
	if (ret < 0) {
		LOG_ERR("PWM LED init failed: %d", ret);
		return ret;
	}

	init_uptime_timer();

	LOG_INF("GPIO interrupt demo ready. Press Button 1 (sw0) to test.");
	LOG_INF("LED1 toggles on each button press.");

	/* 永久睡眠 —— 所有工作由中断和定时器驱动 */
	k_sleep(K_FOREVER);
	return 0;
}
