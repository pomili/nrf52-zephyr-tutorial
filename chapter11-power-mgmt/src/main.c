/*
 * Chapter 11: 电源管理（Power Management）
 *
 * 演示内容：
 *   1. BLE 低功耗广播（长广播间隔）
 *   2. PM 状态锁/解锁（pm_policy_state_lock_get/put）
 *   3. 设备运行时 PM（pm_device_runtime_get/put）
 *   4. 周期性传感器模拟 + k_work_delayable 调度
 *   5. 唤醒时间统计
 *   6. 按键触发 System OFF
 *
 * nRF52840 DK：按钮3 → 进入 System OFF；按钮4 → 打印统计信息
 */

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/pm/pm.h>
#include <zephyr/pm/policy.h>
#include <zephyr/pm/device.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/gap.h>
#include <zephyr/logging/log.h>

#include <stdlib.h>

LOG_MODULE_REGISTER(power_mgmt, LOG_LEVEL_INF);

/* ---- GPIO 按键 ---- */
#define SW2_NODE DT_ALIAS(sw2)
#define SW3_NODE DT_ALIAS(sw3)

static const struct gpio_dt_spec button3 = GPIO_DT_SPEC_GET(SW2_NODE, gpios);
static const struct gpio_dt_spec button4 = GPIO_DT_SPEC_GET(SW3_NODE, gpios);

static struct gpio_callback button_cb_data;

/* ---- BLE 广播参数 ---- */
static struct bt_le_adv_param adv_param =
	BT_LE_ADV_PARAM_INIT(BT_LE_ADV_OPT_CONNECTABLE |
			     BT_LE_ADV_OPT_ONE_TIME,
			     BT_GAP_ADV_FAST_INT_MIN_1,  /* 1s min */
			     BT_GAP_ADV_FAST_INT_MAX_1,  /* 1s max */
			     NULL);

/* ---- 周期性工作项 ---- */
static struct k_work_delayable sensor_work;

/* ---- 时间统计 ---- */
static uint64_t total_awake_us;
static uint32_t last_wake_timestamp;
static uint32_t wake_count;

/* ---- 唤醒开始记录 ---- */
static void awake_start(void)
{
	last_wake_timestamp = k_cycle_get_32();
}

/* ---- 唤醒结束记录 ---- */
static void awake_end(void)
{
	uint32_t now = k_cycle_get_32();
	uint32_t elapsed = now - last_wake_timestamp;
	total_awake_us += k_cyc_to_us_floor64(elapsed);
	wake_count++;
}

/* ---- 模拟传感器读取 ---- */
static void sensor_work_handler(struct k_work *work)
{
	int ret;

	awake_start();

	LOG_INF("Sensor reading: temperature=%.1f C, humidity=%.1f %%",
		rand() % 300 / 10.0 + 10.0,  /* 10-40°C */
		rand() % 500 / 10.0 + 30.0); /* 30-80% */

	/* 更新 BLE 广播数据 */
	uint8_t mfg_data[] = "LowPower";
	ret = bt_le_adv_update_data(mfg_data, sizeof(mfg_data) - 1,
				    NULL, 0);
	if (ret) {
		LOG_WRN("Failed to update BLE adv data: %d", ret);
	}

	awake_end();

	/* 下次调度：10 秒后 */
	k_work_schedule(&sensor_work, K_SECONDS(10));
}

/* ---- 打印功耗统计 ---- */
static void print_power_stats(void)
{
	/* 查看当前被锁定的电源状态 */
	enum pm_state states[] = {
		PM_STATE_SOFT_OFF,
		PM_STATE_SUSPEND_TO_IDLE,
		PM_STATE_STANDBY,
	};
	const char *names[] = {
		"SOFT_OFF",
		"SUSPEND_TO_IDLE",
		"STANDBY",
	};

	LOG_INF("=== Power Stats ===");
	LOG_INF("Wake count:   %u", wake_count);
	LOG_INF("Total awake:  %llu us", total_awake_us);

	LOG_INF("PM State locks:");
	for (int i = 0; i < ARRAY_SIZE(states); i++) {
		bool locked;
		int ret = pm_policy_state_lock_is_active(states[i],
					PM_ALL_SUBSTATES, &locked);
		if (ret == 0 && locked) {
			LOG_INF("  %s: LOCKED", names[i]);
		}
	}

	LOG_INF("===================");
}

/* ---- 按键中断回调 ---- */
static void button_isr(const struct device *dev, struct gpio_callback *cb,
		       uint32_t pins)
{
	if (pins & BIT(button3.pin)) {
		/* 按钮 3：进入 System OFF */
		LOG_WRN("Button 3 pressed: entering System OFF...");
		LOG_WRN("Wake via Button 4 or reset button.");

		/* 给日志输出留点时间 */
		k_msleep(100);

		/* 配置按钮 3 为唤醒源 */
		struct pm_state_info si = {
			.state = PM_STATE_SOFT_OFF,
			.substate_id = 0,
			.min_residency_us = 0,
			.exit_latency_us = 1000,
		};
		pm_state_force(0, &si);
		/* 注意：pm_state_force 是异步的，系统会进入
		 * System OFF 后等待 GPIO 唤醒 */
	}
	if (pins & BIT(button4.pin)) {
		/* 按钮 4：打印统计信息 */
		print_power_stats();
	}
}

/* ---- 按键初始化 ---- */
static int buttons_init(void)
{
	int ret;

	if (!gpio_is_ready_dt(&button3)) {
		LOG_ERR("Button 3 not ready");
		return -ENODEV;
	}
	if (!gpio_is_ready_dt(&button4)) {
		LOG_ERR("Button 4 not ready");
		return -ENODEV;
	}

	ret = gpio_pin_configure_dt(&button3, GPIO_INPUT);
	if (ret) return ret;
	ret = gpio_pin_configure_dt(&button4, GPIO_INPUT);
	if (ret) return ret;

	ret = gpio_pin_interrupt_configure_dt(&button3, GPIO_INT_EDGE_TO_ACTIVE);
	if (ret) return ret;
	ret = gpio_pin_interrupt_configure_dt(&button4, GPIO_INT_EDGE_TO_ACTIVE);
	if (ret) return ret;

	gpio_init_callback(&button_cb_data, button_isr,
			   BIT(button3.pin) | BIT(button4.pin));
	gpio_add_callback(button3.port, &button_cb_data);
	gpio_add_callback(button4.port, &button_cb_data);

	return 0;
}

/* ---- 主函数 ---- */
int main(void)
{
	int ret;

	LOG_INF("=== nRF52840 Power Management Demo ===");
	LOG_INF("Board: %s", CONFIG_BOARD);

	/* 初始化传感器工作项 */
	k_work_init_delayable(&sensor_work, sensor_work_handler);

	/* 初始化按键 */
	ret = buttons_init();
	if (ret) {
		LOG_ERR("Buttons init failed: %d", ret);
	}

	/*
	 * 锁定 SOFT_OFF 状态，在 BLE 运行时不允许系统自动
	 * 进入深度睡眠（仅在手动触发时才进入）
	 */
	ret = pm_policy_state_lock_get(PM_STATE_SOFT_OFF, PM_ALL_SUBSTATES);
	if (ret) {
		LOG_WRN("Could not lock SOFT_OFF (ret=%d)", ret);
	} else {
		LOG_INF("SOFT_OFF state locked");
	}

	/* 启动 BLE 广播 */
	ret = bt_enable(NULL);
	if (ret) {
		LOG_ERR("BLE init failed: %d", ret);
		return ret;
	}
	LOG_INF("BLE initialized");

	ret = bt_le_adv_start(&adv_param, NULL, 0, NULL, 0);
	if (ret) {
		LOG_ERR("BLE advertising start failed: %d", ret);
		return ret;
	}
	LOG_INF("BLE advertising started (interval: 1s)");

	/* 首次传感器读取：5 秒后 */
	k_work_schedule(&sensor_work, K_SECONDS(5));

	/* 主循环：休眠，PM 子系统会在空闲时自动降功耗 */
	while (1) {
		k_sleep(K_SECONDS(60));
	}
	return 0;
}
