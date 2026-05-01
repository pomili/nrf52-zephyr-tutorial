/*
 * Chapter 5: BLE Peripheral + GATT Server + Notifications
 * nRF52840 DK — Zephyr BLE Peripheral Example
 *
 * Demonstrates:
 *  - BLE advertising as a connectable peripheral
 *  - Custom GATT service with READ, WRITE, and NOTIFY characteristics
 *  - GPIO button (SW0) to increment a counter and notify a connected central
 *  - GPIO LED1 controlled via a GATT write
 *  - CCCD (Client Characteristic Configuration Descriptor) for notification subscription
 *  - k_work deferred interrupt handling
 *  - Connection / disconnection management with auto re-advertising
 */

#include <zephyr/kernel.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(ble_periph, LOG_LEVEL_INF);

/* ── Device information ──────────────────────────────────────────────────── */

#define DEVICE_NAME     CONFIG_BT_DEVICE_NAME
#define DEVICE_NAME_LEN (sizeof(DEVICE_NAME) - 1)

/* ── Custom GATT Service UUIDs ───────────────────────────────────────────── */

#define BT_UUID_CUSTOM_SERVICE     BT_UUID_DECLARE_16(0x1234)
#define BT_UUID_DEVICE_NAME_CHAR   BT_UUID_DECLARE_16(0x1235)
#define BT_UUID_BUTTON_COUNT_CHAR  BT_UUID_DECLARE_16(0x1236)
#define BT_UUID_LED_CONTROL_CHAR   BT_UUID_DECLARE_16(0x1237)

/* ── Hardware aliases ────────────────────────────────────────────────────── */

#define LED0_NODE   DT_ALIAS(led0)   /* LED1 on nRF52840 DK */
#define SW0_NODE    DT_ALIAS(sw0)    /* Button 1 on nRF52840 DK */

static const struct gpio_dt_spec led  = GPIO_DT_SPEC_GET(LED0_NODE, gpios);
static const struct gpio_dt_spec sw0  = GPIO_DT_SPEC_GET(SW0_NODE, gpios);
static struct gpio_callback sw0_cb_data;

/* ── Application state ───────────────────────────────────────────────────── */

static uint8_t  button_count;
static uint8_t  led_state;
static bool     notify_enabled;              /* CCCD subscription state */

/* Syswork item for deferred button processing (ISR -> thread) */
static struct k_work    button_work;

/* ── Forward declarations ────────────────────────────────────────────────── */
static void ccc_cfg_changed(const struct bt_gatt_attr *attr, uint16_t value);

/* ═══════════════════════════════════════════════════════════════════════════
 * GATT Service definition
 * ═══════════════════════════════════════════════════════════════════════════ */

/*
 * Read callback – shared by all three characteristics.
 * Uses bt_gatt_attr_read_chr() helper to return a fixed-length value.
 */
static ssize_t read_device_name(struct bt_conn *conn,
                                const struct bt_gatt_attr *attr,
                                void *buf, uint16_t len, uint16_t offset)
{
        const char *name = "nRF52840 Zephyr";
        return bt_gatt_attr_read_chr(attr, buf, len, offset, name,
                                     strlen(name));
}

static ssize_t read_button_count(struct bt_conn *conn,
                                 const struct bt_gatt_attr *attr,
                                 void *buf, uint16_t len, uint16_t offset)
{
        return bt_gatt_attr_read_chr(attr, buf, len, offset,
                                     &button_count, sizeof(button_count));
}

static ssize_t read_led_state(struct bt_conn *conn,
                              const struct bt_gatt_attr *attr,
                              void *buf, uint16_t len, uint16_t offset)
{
        return bt_gatt_attr_read_chr(attr, buf, len, offset,
                                     &led_state, sizeof(led_state));
}

/*
 * Write callback – LED Control characteristic.
 * Parses the incoming uint8_t value and updates LED1 accordingly.
 */
static ssize_t write_led_state(struct bt_conn *conn,
                               const struct bt_gatt_attr *attr,
                               const void *buf, uint16_t len,
                               uint16_t offset, uint8_t flags)
{
        uint8_t val;

        if (offset != 0) {
                return BT_GATT_ERR(BT_ATT_ERR_INVALID_OFFSET);
        }
        if (len != sizeof(val)) {
                return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
        }

        val = *((const uint8_t *)buf);
        if (val > 1) {
                return BT_GATT_ERR(BT_ATT_ERR_VALUE_NOT_ALLOWED);
        }

        led_state = val;
        gpio_pin_set_dt(&led, led_state);
        LOG_INF("LED state written to %u", led_state);

        return len;
}

/*
 * CCCD configuration-changed callback.
 * The stack calls this when the client enables or disables notifications.
 */
static void ccc_cfg_changed(const struct bt_gatt_attr *attr, uint16_t value)
{
        notify_enabled = (value == BT_GATT_CCC_NOTIFY);
        LOG_INF("Notifications %s", notify_enabled ? "enabled" : "disabled");
}

/* GATT service macro — single static definition of the entire service tree. */
BT_GATT_SERVICE_DEFINE(custom_svc,
        BT_GATT_PRIMARY_SERVICE(BT_UUID_CUSTOM_SERVICE),

        /* Characteristic 0x1235 — Device Name (READ only) */
        BT_GATT_CHARACTERISTIC(BT_UUID_DEVICE_NAME_CHAR,
                BT_GATT_CHRC_READ,
                BT_GATT_PERM_READ,
                read_device_name, NULL, NULL),

        /* Characteristic 0x1236 — Button Count (READ | NOTIFY) */
        BT_GATT_CHARACTERISTIC(BT_UUID_BUTTON_COUNT_CHAR,
                BT_GATT_CHRC_READ | BT_GATT_CHRC_NOTIFY,
                BT_GATT_PERM_READ,
                read_button_count, NULL, &button_count),
        BT_GATT_CCC(ccc_cfg_changed,
                BT_GATT_PERM_READ | BT_GATT_PERM_WRITE),

        /* Characteristic 0x1237 — LED Control (READ | WRITE) */
        BT_GATT_CHARACTERISTIC(BT_UUID_LED_CONTROL_CHAR,
                BT_GATT_CHRC_READ | BT_GATT_CHRC_WRITE,
                BT_GATT_PERM_READ | BT_GATT_PERM_WRITE,
                read_led_state, write_led_state, NULL),
);

/* ═══════════════════════════════════════════════════════════════════════════
 * Advertising data
 * ═══════════════════════════════════════════════════════════════════════════ */

static const struct bt_data ad[] = {
        BT_DATA_BYTES(BT_DATA_FLAGS, (BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR)),
        BT_DATA(BT_DATA_NAME_COMPLETE, DEVICE_NAME, DEVICE_NAME_LEN),
};

static const struct bt_data sd[] = {
        BT_DATA_BYTES(BT_DATA_TX_POWER, 0),
};

/* ═══════════════════════════════════════════════════════════════════════════
 * Connection callbacks
 * ═══════════════════════════════════════════════════════════════════════════ */

static void connected(struct bt_conn *conn, uint8_t err)
{
        char addr_str[BT_ADDR_LE_STR_LEN];

        if (err) {
                LOG_ERR("Connection failed (err %u)", err);
                return;
        }

        bt_addr_le_to_str(bt_conn_get_dst(conn), addr_str, sizeof(addr_str));
        LOG_INF("Connected: %s", addr_str);
}

static void disconnected(struct bt_conn *conn, uint8_t reason)
{
        char addr_str[BT_ADDR_LE_STR_LEN];

        bt_addr_le_to_str(bt_conn_get_dst(conn), addr_str, sizeof(addr_str));
        LOG_INF("Disconnected: %s (reason %u)", addr_str, reason);

        /* Re-start advertising so the next central can connect */
        int err = bt_le_adv_start(BT_LE_ADV_CONN, ad, ARRAY_SIZE(ad),
                                  sd, ARRAY_SIZE(sd));
        if (err) {
                LOG_ERR("Failed to restart advertising (err %d)", err);
        }
}

BT_CONN_CB_DEFINE(conn_callbacks) = {
        .connected = connected,
        .disconnected = disconnected,
};

/* ═══════════════════════════════════════════════════════════════════════════
 * Button handling (k_work — deferred from ISR)
 * ═══════════════════════════════════════════════════════════════════════════ */

static void button_pressed(struct k_work *work)
{
        static struct bt_gatt_attr *chr_attr;

        button_count++;

        LOG_INF("Button pressed — count = %u", button_count);

        /* Send notification if CCCD is enabled and a connection exists */
        if (notify_enabled) {
                int err = bt_gatt_notify(NULL,
                        &custom_svc.attrs[3], /* points to Button Count value */
                        &button_count, sizeof(button_count));
                if (err) {
                        LOG_ERR("Failed to send notification (err %d)", err);
                }
        }
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Button ISR — offloads work to the system workqueue
 * ═══════════════════════════════════════════════════════════════════════════ */

static void sw0_isr(const struct device *dev, struct gpio_callback *cb,
                    uint32_t pins)
{
        LOG_DBG("SW0 interrupt fired");
        k_work_submit(&button_work);
}

static int button_init(void)
{
        int err;

        if (!device_is_ready(sw0.port)) {
                LOG_ERR("SW0 GPIO device not ready");
                return -ENODEV;
        }

        err = gpio_pin_configure_dt(&sw0, GPIO_INPUT);
        if (err) {
                LOG_ERR("Cannot configure SW0 (err %d)", err);
                return err;
        }

        err = gpio_pin_interrupt_configure_dt(&sw0, GPIO_INT_EDGE_TO_ACTIVE);
        if (err) {
                LOG_ERR("Cannot configure SW0 interrupt (err %d)", err);
                return err;
        }

        gpio_init_callback(&sw0_cb_data, sw0_isr, BIT(sw0.pin));
        gpio_add_callback(sw0.port, &sw0_cb_data);

        k_work_init(&button_work, button_pressed);

        LOG_INF("Button (SW0) initialized");
        return 0;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * LED initialisation
 * ═══════════════════════════════════════════════════════════════════════════ */

static int led_init(void)
{
        if (!device_is_ready(led.port)) {
                LOG_ERR("LED GPIO device not ready");
                return -ENODEV;
        }

        gpio_pin_configure_dt(&led, GPIO_OUTPUT_INACTIVE);
        LOG_INF("LED initialized");
        return 0;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Main
 * ═══════════════════════════════════════════════════════════════════════════ */

void main(void)
{
        int err;

        LOG_INF("=== BLE Peripheral example (Chapter 5) ===");

        /* Hardware */
        err = led_init();
        if (err) return;
        err = button_init();
        if (err) return;

        /* Bluetooth stack */
        err = bt_enable(NULL);
        if (err) {
                LOG_ERR("bt_enable failed (err %d)", err);
                return;
        }
        LOG_INF("Bluetooth initialised");

        /* Start advertising as a connectable peripheral */
        err = bt_le_adv_start(BT_LE_ADV_CONN, ad, ARRAY_SIZE(ad),
                              sd, ARRAY_SIZE(sd));
        if (err) {
                LOG_ERR("Advertising start failed (err %d)", err);
                return;
        }
        LOG_INF("Advertising started as \"%s\"", DEVICE_NAME);

        /* Nothing else to do — callbacks drive everything */
}
