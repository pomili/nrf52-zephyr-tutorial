/*
 * Chapter 12: BLE + Thread 多协议共存（Multiprotocol）
 *
 * 演示内容：
 *   1. MPSL（Multi-Protocol Service Layer）管理无线电时间片
 *   2. BLE 外设：设备名 "Zephyr-MP"，提供设备运行时间特征值
 *   3. OpenThread FTD 节点：注册 /status CoAP 端点
 *   4. 无线电仲裁：MPSL 自动调度 BLE 和 802.15.4 的时间槽
 *   5. 按键 1：打印 BLE 连接状态
 *   6. 按键 2：打印 Thread 角色和网络状态
 *
 * 工作方式：
 *   - BLE 获得连接事件的优先级
 *   - Thread 操作在 BLE 空闲时间槽内执行
 *   - MPSL 处理所有无线电调度，应用无需手动管理
 */

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/gap.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/net/openthread.h>
#include <zephyr/net/coap.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(multiprotocol, LOG_LEVEL_INF);

/* ---- 运行时间服务 UUID ---- */
/* 自定义 128-bit UUID: uptime characteristic */
#define BT_UUID_UPTIME_SERVICE_VAL \
	BT_UUID_128_ENCODE(0x12345678, 0x1234, 0x5678, 0x1234, 0x56789abcdef0)
#define BT_UUID_UPTIME_CHRC_VAL \
	BT_UUID_128_ENCODE(0x12345678, 0x1234, 0x5678, 0x1234, 0x56789abcdef1)

static struct bt_uuid_128 uptime_service_uuid =
	BT_UUID_INIT_128(BT_UUID_UPTIME_SERVICE_VAL);
static struct bt_uuid_128 uptime_chrc_uuid =
	BT_UUID_INIT_128(BT_UUID_UPTIME_CHRC_VAL);

/* ---- BLE GATT 读回调 ---- */
static ssize_t read_uptime(struct bt_conn *conn,
			   const struct bt_gatt_attr *attr,
			   void *buf, uint16_t len, uint16_t offset)
{
	uint32_t uptime = k_uptime_get_32();
	char str[32];
	int slen = snprintf(str, sizeof(str), "%u", uptime);

	return bt_gatt_attr_read(conn, attr, buf, len, offset,
				 str, slen);
}

/* ---- BLE GATT Service 定义 ---- */
BT_GATT_SERVICE_DEFINE(uptime_svc,
	BT_GATT_PRIMARY_SERVICE(&uptime_service_uuid),
	BT_GATT_CHARACTERISTIC(&uptime_chrc_uuid.uuid,
		BT_GATT_CHRC_READ,
		BT_GATT_PERM_READ,
		read_uptime, NULL, NULL),
);

/* ---- BLE 广播参数 ---- */
static struct bt_le_adv_param adv_param =
	BT_LE_ADV_PARAM_INIT(BT_LE_ADV_OPT_CONNECTABLE,
			     BT_GAP_ADV_FAST_INT_MIN_2,  /* ~100ms */
			     BT_GAP_ADV_FAST_INT_MAX_2,
			     NULL);

/* ---- BLE 连接状态回调 ---- */
static void ble_connected(struct bt_conn *conn, uint8_t err)
{
	if (err) {
		LOG_ERR("BLE connection failed: %u", err);
		return;
	}

	char addr_str[BT_ADDR_LE_STR_LEN];
	bt_addr_le_to_str(bt_conn_get_dst(conn), addr_str, sizeof(addr_str));
	LOG_INF("BLE connected: %s", addr_str);
}

static void ble_disconnected(struct bt_conn *conn, uint8_t reason)
{
	char addr_str[BT_ADDR_LE_STR_LEN];
	bt_addr_le_to_str(bt_conn_get_dst(conn), addr_str, sizeof(addr_str));
	LOG_INF("BLE disconnected: %s (reason: %u)", addr_str, reason);
}

BT_CONN_CB_DEFINE(conn_callbacks) = {
	.connected = ble_connected,
	.disconnected = ble_disconnected,
};

/* ---- Thread 状态回调 ---- */
static void ot_state_changed(otChangedFlags flags, void *ctx)
{
	struct openthread_context *ot_ctx = openthread_get_default_context();
	if (!ot_ctx) return;

	otInstance *instance = ot_ctx->instance;
	if (!instance) return;

	if (flags & OT_CHANGED_THREAD_ROLE) {
		otDeviceRole role = otThreadGetDeviceRole(instance);
		const char *role_str = "Unknown";
		switch (role) {
		case OT_DEVICE_ROLE_DISABLED:
			role_str = "Disabled"; break;
		case OT_DEVICE_ROLE_DETACHED:
			role_str = "Detached"; break;
		case OT_DEVICE_ROLE_CHILD:
			role_str = "Child"; break;
		case OT_DEVICE_ROLE_ROUTER:
			role_str = "Router"; break;
		case OT_DEVICE_ROLE_LEADER:
			role_str = "Leader"; break;
		}
		LOG_INF("Thread role changed: %s", role_str);
	}

	if (flags & OT_CHANGED_THREAD_NETWORK_NAME) {
		LOG_INF("Thread network: %s",
			otThreadGetNetworkName(instance));
	}
}

static struct openthread_state_changed_cb ot_cb = {
	.state_changed = ot_state_changed,
};

/* ---- CoAP /status 端点 ---- */
static int coap_status_handler(struct otCoapMessage *request,
			       struct otCoapResource *resource,
			       void *context)
{
	otInstance *instance = openthread_get_default_context()->instance;
	const char *response_payload = "{\"status\":\"ok\",\"uptime\":%u}";
	char buf[128];

	snprintf(buf, sizeof(buf), response_payload, k_uptime_get_32());

	otCoapHeader response;
	otCoapHeaderInit(&response, OT_COAP_TYPE_ACKNOWLEDGMENT,
			 OT_COAP_CODE_CONTENT);

	otCoapHeaderSetToken(&response, otCoapHeaderGetToken(request),
			     otCoapHeaderGetTokenLength(request));
	otCoapHeaderSetPayloadMarker(&response);

	otMessageInfo messageInfo;
	memset(&messageInfo, 0, sizeof(messageInfo));
	memcpy(&messageInfo.mPeerAddr, &request->mMessageInfo.mPeerAddr,
	       sizeof(messageInfo.mPeerAddr));
	messageInfo.mPeerPort = request->mMessageInfo.mPeerPort;

	otMessage *msg = otCoapNewMessage(instance, &response);
	if (msg) {
		otMessageAppend(msg, buf, strlen(buf));
		otCoapSendResponse(instance, msg, &messageInfo);
	}

	return 0;
}

static struct otCoapResource coap_status_resource = {
	.mUriPath = "status",
	.mHandler = coap_status_handler,
	.mContext = NULL,
};

/* ---- Thread 初始化 ---- */
static int thread_init(void)
{
	struct openthread_context *ot_ctx = openthread_get_default_context();
	if (!ot_ctx) {
		LOG_ERR("Failed to get OpenThread context");
		return -ENODEV;
	}

	/* 注册状态变化回调 */
	openthread_state_changed_cb_register(ot_ctx, &ot_cb);

	/* 在 OpenThread 中注册 CoAP 资源（需要等 OpenThread 启动后） */
	/* 注意：OpenThread API 需要在 openthread_start 后调用 */
	openthread_api_mutex_lock(ot_ctx);
	otCoapAddResource(ot_ctx->instance, &coap_status_resource);
	openthread_api_mutex_unlock(ot_ctx);

	LOG_INF("Thread CoAP /status endpoint registered");
	return 0;
}

/* ---- GPIO 按键 ---- */
#define SW0_NODE DT_ALIAS(sw0)
#define SW1_NODE DT_ALIAS(sw1)

static const struct gpio_dt_spec button1 = GPIO_DT_SPEC_GET(SW0_NODE, gpios);
static const struct gpio_dt_spec button2 = GPIO_DT_SPEC_GET(SW1_NODE, gpios);

static struct gpio_callback button_cb_data;

static void print_ble_status(void)
{
	LOG_INF("=== BLE Status ===");
	LOG_INF("Device name: %s", CONFIG_BT_DEVICE_NAME);
	LOG_INF("Advertising: active");
	LOG_INF("==================");
}

static void print_thread_status(void)
{
	struct openthread_context *ot_ctx = openthread_get_default_context();
	if (!ot_ctx || !ot_ctx->instance) {
		LOG_ERR("Thread not initialized");
		return;
	}

	otInstance *instance = ot_ctx->instance;
	otDeviceRole role = otThreadGetDeviceRole(instance);

	const char *role_str;
	switch (role) {
	case OT_DEVICE_ROLE_DISABLED: role_str = "Disabled"; break;
	case OT_DEVICE_ROLE_DETACHED: role_str = "Detached"; break;
	case OT_DEVICE_ROLE_CHILD:    role_str = "Child";    break;
	case OT_DEVICE_ROLE_ROUTER:   role_str = "Router";   break;
	case OT_DEVICE_ROLE_LEADER:   role_str = "Leader";   break;
	default: role_str = "Unknown"; break;
	}

	LOG_INF("=== Thread Status ===");
	LOG_INF("Role: %s", role_str);
	LOG_INF("Network: %s", otThreadGetNetworkName(instance));
	LOG_INF("Channel: %u", otLinkGetChannel(instance));
	LOG_INF("=====================");
}

static void button_isr(const struct device *dev, struct gpio_callback *cb,
		       uint32_t pins)
{
	if (pins & BIT(button1.pin)) {
		print_ble_status();
	}
	if (pins & BIT(button2.pin)) {
		print_thread_status();
	}
}

static int buttons_init(void)
{
	int ret;

	if (!gpio_is_ready_dt(&button1) || !gpio_is_ready_dt(&button2)) {
		LOG_ERR("Buttons not ready");
		return -ENODEV;
	}

	ret = gpio_pin_configure_dt(&button1, GPIO_INPUT);
	if (ret) return ret;
	ret = gpio_pin_configure_dt(&button2, GPIO_INPUT);
	if (ret) return ret;

	ret = gpio_pin_interrupt_configure_dt(&button1, GPIO_INT_EDGE_TO_ACTIVE);
	if (ret) return ret;
	ret = gpio_pin_interrupt_configure_dt(&button2, GPIO_INT_EDGE_TO_ACTIVE);
	if (ret) return ret;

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

	LOG_INF("=== nRF52840 BLE + Thread Multiprotocol Demo ===");
	LOG_INF("Board: %s", CONFIG_BOARD);
	LOG_INF("MPSL: Dynamic Multiprotocol mode");
	LOG_INF("  BLE:   Peripheral, adv interval ~100ms");
	LOG_INF("  Thread: FTD, CoAP /status endpoint");

	/* 初始化按键 */
	ret = buttons_init();
	if (ret) {
		LOG_ERR("Buttons init failed: %d", ret);
	}

	/* ---------- 初始化 BLE ---------- */
	LOG_INF("--- Initializing BLE ---");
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
	LOG_INF("BLE advertising started");

	/* ---------- 初始化 Thread ---------- */
	LOG_INF("--- Initializing Thread ---");
	ret = thread_init();
	if (ret) {
		LOG_ERR("Thread init failed: %d", ret);
	}

	LOG_INF("=== Multiprotocol demo running ===");
	LOG_INF("Button 1: Print BLE status");
	LOG_INF("Button 2: Print Thread status");

	/*
	 * 主循环：休眠。
	 * MPSL 在后台管理无线电时间槽：
	 *   - BLE 连接事件 → 高优先级
	 *   - Thread 802.15.4 通信 → 在空闲时间槽
	 * 应用无需干预调度。
	 */
	while (1) {
		static int tick;
		k_sleep(K_SECONDS(30));

		tick++;
		if (tick % 6 == 0) {
			/* 每 3 分钟打印一次运行状态 */
			LOG_INF("Multiprotocol running... uptime: %us",
				k_uptime_get_32() / 1000);
		}
	}

	return 0;
}
