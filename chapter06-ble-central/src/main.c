/*
 * Chapter 6: BLE Central + GATT Client + CCCD Subscribe
 * nRF52840 DK — Zephyr BLE Central Example
 *
 * Demonstrates:
 *  - Active scanning with advertising-data filtering
 *  - Initiating a connection when the target peripheral is found
 *  - GATT service discovery (primary service → characteristics)
 *  - GATT characteristic read / write from the client side
 *  - CCCD subscription (enabling notifications on the peripheral)
 *  - Receiving and logging GATT notifications
 *  - Auto re-scan on disconnection
 *
 * Target: the Chapter 5 peripheral advertising "Zephyr-Periph".
 */

#include <zephyr/kernel.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/addr.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(ble_central, LOG_LEVEL_INF);

/* ── Target configuration ────────────────────────────────────────────────── */

#define TARGET_NAME    "Zephyr-Periph"   /* device name to scan for */

/* Custom service / char UUIDs (must match Chapter 5) */
#define BT_UUID_CUSTOM_SERVICE    BT_UUID_DECLARE_16(0x1234)
#define BT_UUID_DEVICE_NAME_CHAR  BT_UUID_DECLARE_16(0x1235)
#define BT_UUID_BUTTON_COUNT_CHAR BT_UUID_DECLARE_16(0x1236)
#define BT_UUID_LED_CONTROL_CHAR  BT_UUID_DECLARE_16(0x1237)

/* ── Connection handle ───────────────────────────────────────────────────── */

static struct bt_conn *default_conn;

/* ── GATT discovery parameters reused across callbacks ───────────────────── */

static uint16_t button_count_handle;   /* value handle for Button Count */
static uint16_t cccd_handle;           /* CCCD handle for Button Count */
static uint16_t led_handle;            /* value handle for LED Control */

/* ── Forward declarations ────────────────────────────────────────────────── */

static void gatt_discover_cb(struct bt_conn *conn,
                             const struct bt_gatt_attr *attr,
                             struct bt_gatt_discover_params *params);
static uint8_t notify_handler(struct bt_conn *conn,
                              struct bt_gatt_subscribe_params *sub_params,
                              const void *data, uint16_t len);

/* ═══════════════════════════════════════════════════════════════════════════
 * Scan filter — parse advertising data looking for the target name
 * ═══════════════════════════════════════════════════════════════════════════ */

static bool eir_found(struct bt_data *data, void *user_data)
{
        const char *target = (const char *)user_data;
        char *name = NULL;

        if (data->type == BT_DATA_NAME_COMPLETE ||
            data->type == BT_DATA_NAME_SHORTENED) {

                /* bt_data.name is a buf slice, so compare with target */
                for (int i = 0; i < data->data_len; i++) {
                        if (data->data[i] != target[i]) {
                                return false;  /* continue iteration */
                        }
                }
                if (target[data->data_len] == '\0') {
                        /* exact match */
                        return true;
                }
        }
        return false;
}

static void scan_filter_cb(const bt_addr_le_t *addr, int8_t rssi,
                           uint8_t adv_type, struct net_buf_simple *ad)
{
        char name[32] = {0};
        struct bt_data parsed;

        /* Try to extract the device name from advertising data */
        bt_data_parse(ad, eir_found, TARGET_NAME);

        /* We can't easily check the parse result this way; instead iterate */
        while (bt_data_parse(ad, eir_found, TARGET_NAME)) {
                char addr_str[BT_ADDR_LE_STR_LEN];
                bt_addr_le_to_str(addr, addr_str, sizeof(addr_str));
                LOG_INF("Found target \"%s\" at %s (RSSI %d)",
                        TARGET_NAME, addr_str, rssi);

                /* Stop scanning and connect */
                int err = bt_le_scan_stop();
                if (err) {
                        LOG_ERR("Failed to stop scan (err %d)", err);
                        return;
                }

                err = bt_conn_le_create(addr, BT_CONN_LE_CREATE_CONN,
                                        BT_LE_CONN_PARAM_DEFAULT,
                                        &default_conn);
                if (err) {
                        LOG_ERR("Failed to create connection (err %d)", err);
                        bt_le_scan_start(BT_LE_SCAN_ACTIVE, NULL);
                }
                return;
        }
}

BT_LE_SCAN_CB_INIT(scan_cb, scan_filter_cb, NULL, NULL, NULL);

/* ═══════════════════════════════════════════════════════════════════════════
 * Connection callbacks
 * ═══════════════════════════════════════════════════════════════════════════ */

static void connected(struct bt_conn *conn, uint8_t err)
{
        char addr_str[BT_ADDR_LE_STR_LEN];

        bt_addr_le_to_str(bt_conn_get_dst(conn), addr_str, sizeof(addr_str));

        if (err) {
                LOG_ERR("Connection to %s failed (err %u)", addr_str, err);
                bt_le_scan_start(BT_LE_SCAN_ACTIVE, NULL);
                return;
        }

        LOG_INF("Connected: %s", addr_str);
        default_conn = bt_conn_ref(conn);

        /* Exchange MTU to handle larger packets */
        err = bt_gatt_exchange_mtu(conn, NULL);
        if (err) {
                LOG_WRN("MTU exchange failed (err %d)", err);
        }

        /* Discover the primary service first */
        struct bt_gatt_discover_params *disc_params;
        static struct bt_gatt_discover_params dp;
        dp.uuid     = BT_UUID_CUSTOM_SERVICE;
        dp.func     = gatt_discover_cb;
        dp.start_handle = BT_ATT_FIRST_ATTRIBUTE_HANDLE;
        dp.end_handle   = BT_ATT_LAST_ATTRIBUTE_HANDLE;
        dp.type     = BT_GATT_DISCOVER_PRIMARY;

        err = bt_gatt_discover(conn, &dp);
        if (err) {
                LOG_ERR("Service discovery failed (err %d)", err);
        }
}

static void disconnected(struct bt_conn *conn, uint8_t reason)
{
        char addr_str[BT_ADDR_LE_STR_LEN];

        bt_addr_le_to_str(bt_conn_get_dst(conn), addr_str, sizeof(addr_str));
        LOG_INF("Disconnected: %s (reason %u)", addr_str, reason);

        if (default_conn) {
                bt_conn_unref(default_conn);
                default_conn = NULL;
        }

        button_count_handle = 0;
        cccd_handle = 0;
        led_handle = 0;

        /* Restart scanning */
        int err = bt_le_scan_start(BT_LE_SCAN_ACTIVE, NULL);
        if (err) {
                LOG_ERR("Failed to restart scan (err %d)", err);
        }
}

BT_CONN_CB_DEFINE(conn_callbacks) = {
        .connected = connected,
        .disconnected = disconnected,
};

/* ═══════════════════════════════════════════════════════════════════════════
 * GATT notify callback — called when a notification arrives
 * ═══════════════════════════════════════════════════════════════════════════ */

static struct bt_gatt_subscribe_params sub_params;

static uint8_t notify_handler(struct bt_conn *conn,
                              struct bt_gatt_subscribe_params *params,
                              const void *data, uint16_t len)
{
        if (data && len == 1) {
                uint8_t count = *((const uint8_t *)data);
                LOG_INF("Notification: Button Count = %u", count);
        }
        return BT_GATT_ITER_CONTINUE;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * GATT discovery callback — step through service / characteristic discovery
 * ═══════════════════════════════════════════════════════════════════════════ */

static void read_led_cb(struct bt_conn *conn, uint8_t err,
                        struct bt_gatt_read_params *params,
                        const void *data, uint16_t len)
{
        if (err) {
                LOG_ERR("LED read failed (err %u)", err);
                return;
        }
        if (data && len == 1) {
                uint8_t val = *((const uint8_t *)data);
                LOG_INF("Current LED state: %u", val);
        }
}

static void write_led_cb(struct bt_conn *conn, uint8_t err,
                         struct bt_gatt_write_params *params)
{
        if (err) {
                LOG_ERR("LED write failed (err %u)", err);
                return;
        }
        LOG_INF("LED state toggled");
}

static void gatt_discover_cb(struct bt_conn *conn,
                             const struct bt_gatt_attr *attr,
                             struct bt_gatt_discover_params *params)
{
        int err;

        if (!attr) {
                /* Discovery complete for this round */
                if (params->type == BT_GATT_DISCOVER_PRIMARY) {
                        LOG_INF("Service discovery complete");
                        return;
                }
                if (params->type == BT_GATT_DISCOVER_CHARACTERISTIC) {
                        LOG_INF("Characteristic discovery complete");

                        /* If we found the CCCD handle, subscribe */
                        if (cccd_handle) {
                                sub_params.notify = notify_handler;
                                sub_params.value = BT_GATT_CCC_NOTIFY;
                                sub_params.ccc_handle = cccd_handle;
                                sub_params.value_handle = button_count_handle;

                                err = bt_gatt_subscribe(conn, &sub_params);
                                if (err) {
                                        LOG_ERR("Subscribe failed (err %d)", err);
                                } else {
                                        LOG_INF("Subscribed to Button Count notifications");
                                }
                        }

                        /* Read LED state */
                        if (led_handle) {
                                static struct bt_gatt_read_params rp;
                                rp.single.handle = led_handle;
                                rp.single.offset = 0;
                                rp.func = read_led_cb;
                                rp.handle_count = 1;

                                err = bt_gatt_read(conn, &rp);
                                if (err) {
                                        LOG_ERR("GATT read LED failed (err %d)", err);
                                }

                                /* Toggle LED after a short delay */
                                k_sleep(K_SECONDS(2));
                                static uint8_t new_val = 1;
                                static struct bt_gatt_write_params wp;
                                wp.data = &new_val;
                                wp.length = sizeof(new_val);
                                wp.handle = led_handle;
                                wp.func = write_led_cb;

                                err = bt_gatt_write(conn, &wp);
                                if (err) {
                                        LOG_ERR("GATT write LED failed (err %d)", err);
                                }
                        }
                        return;
                }
                return;
        }

        /* Process the discovered attribute */
        if (params->type == BT_GATT_DISCOVER_PRIMARY) {
                /* Found our custom service — discover its characteristics */
                LOG_INF("Found service UUID 0x1234 (handle range %u - %u)",
                        attr->handle, attr->handle + 10); /* approximate */

                params->uuid = NULL;
                params->start_handle = attr->handle + 1;
                params->end_handle   = attr->handle + 20;
                params->type = BT_GATT_DISCOVER_CHARACTERISTIC;

                err = bt_gatt_discover(conn, params);
                if (err) {
                        LOG_ERR("Characteristic discovery failed (err %d)", err);
                }
                return;
        }

        if (params->type == BT_GATT_DISCOVER_CHARACTERISTIC) {
                const struct bt_gatt_chrc *chrc = &attr->data.chrc;
                char uuid_str[37];

                bt_uuid_to_str(chrc->uuid, uuid_str, sizeof(uuid_str));
                LOG_INF("Found characteristic %s (props 0x%02x)",
                        uuid_str, chrc->properties);

                /* Match known UUIDs and store their value handles */
                uint16_t chrc_uuid_16;
                bt_uuid_to_u16(chrc->uuid, &chrc_uuid_16);

                if (chrc_uuid_16 == 0x1236) {
                        button_count_handle = chrc->value_handle;
                        /* CCCD is typically at value_handle + 1 */
                        cccd_handle = chrc->value_handle + 1;
                        LOG_INF("  -> Button Count (handle %u, CCCD %u)",
                                button_count_handle, cccd_handle);
                } else if (chrc_uuid_16 == 0x1237) {
                        led_handle = chrc->value_handle;
                        LOG_INF("  -> LED Control (handle %u)", led_handle);
                }
        }
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Main
 * ═══════════════════════════════════════════════════════════════════════════ */

void main(void)
{
        int err;

        LOG_INF("=== BLE Central example (Chapter 6) ===");

        /* Initialise Bluetooth stack */
        err = bt_enable(NULL);
        if (err) {
                LOG_ERR("bt_enable failed (err %d)", err);
                return;
        }
        LOG_INF("Bluetooth initialised");

        /* Start active scanning */
        err = bt_le_scan_start(BT_LE_SCAN_ACTIVE, NULL);
        if (err) {
                LOG_ERR("Scan start failed (err %d)", err);
                return;
        }
        LOG_INF("Scanning for \"%s\" ...", TARGET_NAME);
}
