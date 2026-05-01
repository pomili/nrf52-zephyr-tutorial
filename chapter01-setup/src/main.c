/*
 * Chapter 01: Zephyr Blinky on nRF52840 DK
 * Demonstrates GPIO output control via devicetree aliases.
 */

#include <zephyr/kernel.h>
#include <zephyr/drivers/gpio.h>

/* 通过 devicetree 别名 led0 获取 GPIO 描述符 */
static const struct gpio_dt_spec led = GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);

int main(void)
{
	printk("=== nRF52840 Zephyr Tutorial - Chapter 01 ===\n");
	printk("Kernel version: %s\n", KERNEL_VERSION_STRING);
	printk("Board: %s\n", CONFIG_BOARD);

	if (!gpio_is_ready_dt(&led)) {
		printk("Error: LED GPIO port is not ready\n");
		return 0;
	}

	/* 将 LED 引脚配置为输出，初始状态为关闭（active-low：高电平 = 灭） */
	gpio_pin_configure_dt(&led, GPIO_OUTPUT_INACTIVE);

	printk("LED blinky started. LED will toggle every 500 ms.\n");

	while (1) {
		gpio_pin_toggle_dt(&led);
		k_msleep(500);
	}

	return 0;
}
