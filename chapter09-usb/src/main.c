/*
 * Chapter 09: USB CDC ACM + HID Keyboard on nRF52840 DK
 *
 * 功能：
 *   - USB CDC ACM：虚拟串口，支持回显（echo）
 *   - USB HID Keyboard：按键1 → 发送 CAPSLOCK，按键2 → 发送 'A'
 *
 * USB 插入后，主机会枚举出两个设备：
 *   1. USB CDC ACM → 虚拟 COM 口 (如 /dev/ttyACM0 或 COM3)
 *   2. USB HID Keyboard → 标准 HID 键盘
 */

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/usb/usb_device.h>
#include <zephyr/usb/usbd.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(usb_demo, LOG_LEVEL_INF);

/* ---- GPIO: 按键 ---- */
#define SW0_NODE DT_ALIAS(sw0)
#define SW1_NODE DT_ALIAS(sw1)

static const struct gpio_dt_spec button1 = GPIO_DT_SPEC_GET(SW0_NODE, gpios);
static const struct gpio_dt_spec button2 = GPIO_DT_SPEC_GET(SW1_NODE, gpios);

static struct gpio_callback button_cb_data;

/* ---- USB CDC ACM UART ---- */
static const struct device *cdc_uart;
static bool dtr_asserted;

/* ---- UART 回调 ---- */
static void usb_uart_callback(const struct device *dev, void *user_data)
{
	uint8_t c;

	if (!dtr_asserted) {
		return;
	}

	while (uart_irq_update(dev) && uart_irq_is_pending(dev)) {
		if (uart_irq_rx_ready(dev)) {
			/* 读取一个字节并回显 */
			while (uart_fifo_read(dev, &c, 1) == 1) {
				/* 回显：收到什么就发什么 */
				uart_fifo_fill(dev, &c, 1);
			}
		}
	}
}

/* ---- 安装 UART 中断驱动模式 ---- */
static int cdc_acm_setup(const struct device *uart)
{
	int ret;

	if (!device_is_ready(uart)) {
		LOG_ERR("CDC ACM UART device not ready");
		return -ENODEV;
	}

	ret = uart_callback_set(uart, usb_uart_callback, NULL);
	if (ret) {
		LOG_ERR("Failed to set UART callback: %d", ret);
		return ret;
	}

	uart_irq_rx_enable(uart);
	LOG_INF("CDC ACM UART ready");
	return 0;
}

/* ---- USB 状态变更通知 ---- */
static void usb_status_cb(enum usb_dc_status_code status, const uint8_t *param)
{
	switch (status) {
	case USB_DC_CONNECTED:
		LOG_INF("USB connected (VBUS detected)");
		break;
	case USB_DC_DISCONNECTED:
		LOG_INF("USB disconnected");
		dtr_asserted = false;
		break;
	case USB_DC_RESET:
		LOG_INF("USB bus reset");
		dtr_asserted = false;
		break;
	case USB_DC_CONFIGURED:
		LOG_INF("USB configured by host");
		break;
	case USB_DC_SUSPEND:
		LOG_INF("USB suspended");
		break;
	case USB_DC_RESUME:
		LOG_INF("USB resumed");
		break;
	case USB_DC_SOF:
		break;
	default:
		LOG_INF("USB status: %d", status);
		break;
	}
}

/* ---- 检查 DTR 信号（终端打开串口时触发）---- */
static void check_dtr(void)
{
	uint32_t dtr;

	if (!cdc_uart) {
		return;
	}

	if (uart_line_ctrl_get(cdc_uart, UART_LINE_CTRL_DTR, &dtr) == 0) {
		if (dtr && !dtr_asserted) {
			dtr_asserted = true;
			LOG_INF("DTR asserted: terminal connected");

			/* 打印欢迎信息 */
			static const char *msg =
				"\r\n"
				"================================\r\n"
				"  nRF52840 USB CDC ACM + HID\r\n"
				"  Chapter 09 Demo\r\n"
				"================================\r\n"
				"  Button 1 → CAPSLOCK\r\n"
				"  Button 2 → Letter 'A'\r\n"
				"  Type anything → Echo\r\n"
				"================================\r\n\r\n";

			for (int i = 0; msg[i]; i++) {
				uart_poll_out(cdc_uart, msg[i]);
			}
		} else if (!dtr) {
			dtr_asserted = false;
		}
	}
}

/* ---- HID Keyboard Report 发送 ---- */
/* 8 字节 HID Boot Keyboard Report:
 *   Byte 0: Modifier (Ctrl/Shift/Alt/GUI)
 *   Byte 1: Reserved (0x00)
 *   Byte 2-7: Key codes (最多 6 键同时按下)
 */

#define HID_KEY_CAPSLOCK  0x39
#define HID_KEY_A         0x04
#define HID_KEY_NONE      0x00

static int hid_send_key(uint8_t keycode)
{
	static uint8_t report[8];

	/* 清空报告 */
	memset(report, 0, sizeof(report));

	/* 按下: 设置键码 */
	report[2] = keycode;

	/* 通过 USB HID 写入报告 */
	int ret = hid_int_ep_write(0, report, sizeof(report), NULL);
	if (ret) {
		LOG_ERR("Failed to write HID report: %d", ret);
		return ret;
	}

	/* 稍等片刻让主机处理 */
	k_msleep(50);

	/* 释放: 发送全零报告 */
	memset(report, 0, sizeof(report));
	ret = hid_int_ep_write(0, report, sizeof(report), NULL);
	if (ret) {
		LOG_ERR("Failed to release HID report: %d", ret);
	}

	return ret;
}

/* ---- 按键中断回调 ---- */
static struct k_work hid_work;
static uint8_t pending_key;

static void hid_work_handler(struct k_work *work)
{
	if (pending_key != 0) {
		hid_send_key(pending_key);
		LOG_INF("HID key sent: 0x%02x", pending_key);
		pending_key = 0;
	}
}

static void button_isr(const struct device *dev, struct gpio_callback *cb,
		       uint32_t pins)
{
	if (pins & BIT(button1.pin)) {
		pending_key = HID_KEY_CAPSLOCK;
		k_work_submit(&hid_work);
	}
	if (pins & BIT(button2.pin)) {
		pending_key = HID_KEY_A;
		k_work_submit(&hid_work);
	}
}

/* ---- 按键初始化 ---- */
static int buttons_init(void)
{
	int ret;

	if (!gpio_is_ready_dt(&button1)) {
		LOG_ERR("Button 1 not ready");
		return -ENODEV;
	}
	if (!gpio_is_ready_dt(&button2)) {
		LOG_ERR("Button 2 not ready");
		return -ENODEV;
	}

	ret = gpio_pin_configure_dt(&button1, GPIO_INPUT);
	if (ret) {
		LOG_ERR("Button 1 config failed: %d", ret);
		return ret;
	}
	ret = gpio_pin_configure_dt(&button2, GPIO_INPUT);
	if (ret) {
		LOG_ERR("Button 2 config failed: %d", ret);
		return ret;
	}

	ret = gpio_pin_interrupt_configure_dt(&button1, GPIO_INT_EDGE_TO_ACTIVE);
	if (ret) {
		LOG_ERR("Button 1 IRQ config failed: %d", ret);
		return ret;
	}
	ret = gpio_pin_interrupt_configure_dt(&button2, GPIO_INT_EDGE_TO_ACTIVE);
	if (ret) {
		LOG_ERR("Button 2 IRQ config failed: %d", ret);
		return ret;
	}

	gpio_init_callback(&button_cb_data, button_isr,
			   BIT(button1.pin) | BIT(button2.pin));
	gpio_add_callback(button1.port, &button_cb_data);
	gpio_add_callback(button2.port, &button_cb_data);

	return 0;
}

/* ---- 主函数 ---- */
int main(void)
{
	int ret;

	LOG_INF("=== nRF52840 USB CDC ACM + HID Demo ===");
	LOG_INF("Board: %s", CONFIG_BOARD);

	/* 初始化 HID 工作队列项 */
	k_work_init(&hid_work, hid_work_handler);

	/* 初始化按键 */
	ret = buttons_init();
	if (ret) {
		LOG_ERR("Buttons init failed: %d", ret);
	}

	/* 获取 CDC ACM UART 设备 */
	cdc_uart = DEVICE_DT_GET(DT_NODELABEL(cdc_acm_uart));
	if (!cdc_uart) {
		/* 备选：通过设备名查找 */
		cdc_uart = device_get_binding("CDC_ACM_0");
	}
	if (!cdc_uart) {
		LOG_ERR("CDC ACM UART device not found");
		return -ENODEV;
	}

	ret = cdc_acm_setup(cdc_uart);
	if (ret) {
		LOG_ERR("CDC ACM setup failed: %d", ret);
	}

	/* 启用 USB 设备 */
	ret = usb_enable(usb_status_cb);
	if (ret) {
		LOG_ERR("Failed to enable USB: %d", ret);
		return ret;
	}
	LOG_INF("USB device stack enabled");

	/* 主循环：每 200ms 检查一次 DTR，其余时间睡眠 */
	while (1) {
		check_dtr();
		k_msleep(200);
	}

	return 0;
}
