/*
 * Chapter 7: BLE Security + Bonding + LE Secure Connections
 * nRF52840 DK — Zephyr BLE Security Example
 *
 * Demonstrates:
 *  - Security Manager (SMP) with LE Secure Connections
 *  - IO Capabilities configuration (Display Only)
 *  - Passkey display callback
 *  - Bonding with persistent storage via Settings / NVS
 *  - GATT characteristics with escalating security permissions:
 *    - PUBLIC:   plain read (no encryption)
 *    - ENCRYPT:  requires encryption (L2+)
 *    - BONDED:   requires authenticated LESC (L4+)
 *  - Connection security elevation via bt_conn_set_security()
 *  - Security-changed callback logging level / bond status / key size
 *  - Iterating bonded devices on startup
 */

#include <zephyr/kernel.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/settings/settings.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(ble_secure, LOG_LEVEL_INF);

/* ── Device information ──────────────────────────────────────────────────── */

#define DEVICE_NAME     CONFIG_BT_DEVICE_NAME
#define DEVICE_NAME_LEN (sizeof(DEVICE_NAME) - 1)

/* ── Custom GATT Service UUIDs (Chapter 7) ───────────────────────────────── */

#define BT_UUID_SECURE_SERVICE  BT_UUID_DECLARE_16(0x5678)
#define BT_UUID_PUBLIC_CHAR     BT_UUID_DECLARE_16(0x5679)
#define BT_UUID_ENCRYPT_CHAR    BT_UUID_DECLARE_16(0x567A)
#define BT_UUID_BONDED_CHAR     BT_UUID_DECLARE_16(0x567B)

/* ── Hardware ────────────────────────────────────────────────────────────── */

#define LED0_NODE   DT_ALIAS(led0)
static const struct gpio_dt_spec led = GPIO_DT_SPEC_GET(LED0_NODE, gpios);

/* ── Characteristic values ───────────────────────────────────────────────── */

static const char public_val[]   = "Public Data";
static const char encrypt_val[]  = "Encrypted Data";
static const char bonded_val[]   = "Bonded (LESC) Data";

/* ── Forward declarations ────────────────────────────────────────────────── */

static void security_changed(struct bt_conn *conn, bt_security_t level,
                             enum bt_security_err err);

/* ═══════════════════════════════════════════════════════════════════════════
 * GATT Service definition — 3 characteristics with escalating security
 * ═══════════════════════════════════════════════════════════════════════════ */

static ssize_t read_public(struct bt_conn *conn,
                           const struct bt_gatt_attr *attr,
                           void *buf, uint16_t len, uint16_t offset)
{
        return bt_gatt_attr_read_chr(attr, buf, len, offset,
                                     public_val, strlen(public_val));
}

static ssize_t read_encrypt(struct bt_conn *conn,
                            const struct bt_gatt_attr *attr,
                            void *buf, uint16_t len, uint16_t offset)
{
        return bt_gatt_attr_read_chr(attr, buf, len, offset,
                                     encrypt_val, strlen(encrypt_val));
}

static ssize_t read_bonded(struct bt_conn *conn,
                           const struct bt_gatt_attr *attr,
                           void *buf, uint16_t len, uint16_t offset)
{
        return bt_gatt_attr_read_chr(attr, buf, len, offset,
                                     bonded_val, strlen(bonded_val));
}

BT_GATT_SERVICE_DEFINE(secure_svc,
        BT_GATT_PRIMARY_SERVICE(BT_UUID_SECURE_SERVICE),

        /* 0x5679 — PUBLIC: no encryption required */
        BT_GATT_CHARACTERISTIC(BT_UUID_PUBLIC_CHAR,
                BT_GATT_CHRC_READ,
                BT_GATT_PERM_READ,
                read_public, NULL, NULL),

        /* 0x567A — ENCRYPT: encryption required (L2) */
        BT_GATT_CHARACTERISTIC(BT_UUID_ENCRYPT_CHAR,
                BT_GATT_CHRC_READ,
                BT_GATT_PERM_READ_ENCRYPT,
                read_encrypt, NULL, NULL),

        /* 0x567B — BONDED: authenticated LESC required (L4) */
        BT_GATT_CHARACTERISTIC(BT_UUID_BONDED_CHAR,
                BT_GATT_CHRC_READ,
                BT_GATT_PERM_READ_AUTHEN,
                read_bonded, NULL, NULL),
);

/* ═══════════════════════════════════════════════════════════════════════════
 * Advertising data
 * ═══════════════════════════════════════════════════════════════════════════ */

static const struct bt_data ad[] = {
        BT_DATA_BYTES(BT_DATA_FLAGS, (BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR)),
        BT_DATA(BT_DATA_NAME_COMPLETE, DEVICE_NAME, DEVICE_NAME_LEN),
};

/* ═══════════════════════════════════════════════════════════════════════════
 * Security Manager — authentication callbacks
 * ═══════════════════════════════════════════════════════════════════════════ */

static void passkey_display(struct bt_conn *conn, unsigned int passkey)
{
        char addr_str[BT_ADDR_LE_STR_LEN];

        bt_addr_le_to_str(bt_conn_get_dst(conn), addr_str, sizeof(addr_str));
        LOG_INF("Passkey for %s: %06u", addr_str, passkey);
}

static void passkey_confirm(struct bt_conn *conn, unsigned int passkey)
{
        char addr_str[BT_ADDR_LE_STR_LEN];

        bt_addr_le_to_str(bt_conn_get_dst(conn), addr_str, sizeof(addr_str));
        LOG_INF("Confirm passkey for %s: %06u", addr_str, passkey);

        /* Auto-confirm for demo purposes */
        bt_conn_auth_passkey_confirm(conn);
}

static void auth_cancel(struct bt_conn *conn)
{
        char addr_str[BT_ADDR_LE_STR_LEN];

        bt_addr_le_to_str(bt_conn_get_dst(conn), addr_str, sizeof(addr_str));
        LOG_WRN("Pairing cancelled: %s", addr_str);
}

static void pairing_complete(struct bt_conn *conn, bool bonded)
{
        char addr_str[BT_ADDR_LE_STR_LEN];

        bt_addr_le_to_str(bt_conn_get_dst(conn), addr_str, sizeof(addr_str));
        LOG_INF("Pairing complete with %s (bonded: %s)",
                addr_str, bonded ? "yes" : "no");
}

static void pairing_failed(struct bt_conn *conn, enum bt_security_err reason)
{
        char addr_str[BT_ADDR_LE_STR_LEN];

        bt_addr_le_to_str(bt_conn_get_dst(conn), addr_str, sizeof(addr_str));
        LOG_ERR("Pairing failed with %s (reason %d)", addr_str, reason);
}

static struct bt_conn_auth_cb auth_callbacks = {
        .passkey_display = passkey_display,
        .passkey_confirm = passkey_confirm,
        .cancel = auth_cancel,
};

static struct bt_conn_auth_info_cb auth_info_callbacks = {
        .pairing_complete = pairing_complete,
        .pairing_failed = pairing_failed,
};

/* ═══════════════════════════════════════════════════════════════════════════
 * Security changed callback
 * ═══════════════════════════════════════════════════════════════════════════ */

static void security_changed(struct bt_conn *conn, bt_security_t level,
                             enum bt_security_err err)
{
        char addr_str[BT_ADDR_LE_STR_LEN];

        bt_addr_le_to_str(bt_conn_get_dst(conn), addr_str, sizeof(addr_str));

        if (err) {
                LOG_ERR("Security change failed: %s level %d err %d",
                        addr_str, level, err);
                return;
        }

        LOG_INF("Security changed: %s -> level %d", addr_str, level);

        /* Log encryption key size if available */
        struct bt_conn_info info;
        int ret = bt_conn_get_info(conn, &info);
        if (ret == 0 && info.security.enc_key_size > 0) {
                LOG_INF("  Key size: %u bits (%s bonded)",
                        info.security.enc_key_size * 8,
                        (info.security.flags & BT_SECURITY_FLAG_BONDED)
                                ? "yes" : "no");
        }
}

static struct bt_conn_cb conn_callbacks = {
        .security_changed = security_changed,
};

/* ═══════════════════════════════════════════════════════════════════════════
 * Connection callbacks
 * ═══════════════════════════════════════════════════════════════════════════ */

static void connected(struct bt_conn *conn, uint8_t err)
{
        char addr_str[BT_ADDR_LE_STR_LEN];

        bt_addr_le_to_str(bt_conn_get_dst(conn), addr_str, sizeof(addr_str));

        if (err) {
                LOG_ERR("Connection failed (err %u)", err);
                return;
        }

        LOG_INF("Connected: %s", addr_str);

        /* Elevate security to L4 (authenticated LESC + bonding) after a
         * short delay so the link is fully established */
        k_sleep(K_SECONDS(2));

        err = bt_conn_set_security(conn, BT_SECURITY_L4);
        if (err) {
                LOG_ERR("Failed to set security L4 (err %d)", err);
        } else {
                LOG_INF("Requested security level L4");
        }
}

static void disconnected(struct bt_conn *conn, uint8_t reason)
{
        char addr_str[BT_ADDR_LE_STR_LEN];

        bt_addr_le_to_str(bt_conn_get_dst(conn), addr_str, sizeof(addr_str));
        LOG_INF("Disconnected: %s (reason %u)", addr_str, reason);

        /* Re-start advertising */
        int err = bt_le_adv_start(BT_LE_ADV_CONN, ad, ARRAY_SIZE(ad),
                                  NULL, 0);
        if (err) {
                LOG_ERR("Failed to restart advertising (err %d)", err);
        }
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Bond iteration callback — print bonded peer addresses
 * ═══════════════════════════════════════════════════════════════════════════ */

static void bond_info(const struct bt_bond_info *info, void *user_data)
{
        char addr_str[BT_ADDR_LE_STR_LEN];

        bt_addr_le_to_str(&info->addr, addr_str, sizeof(addr_str));
        LOG_INF("Bonded device: %s", addr_str);
}

static void list_bonds(void)
{
        LOG_INF("--- Bonded devices ---");
        bt_foreach_bond(BT_ID_DEFAULT, bond_info, NULL);
        LOG_INF("---");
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

        LOG_INF("=== BLE Security example (Chapter 7) ===");

        /* Hardware */
        err = led_init();
        if (err) return;

        /* ── Settings subsystem: load persisted bonds BEFORE bt_enable() ── */
        settings_subsys_init();
        err = settings_load();
        if (err) {
                LOG_WRN("Settings load failed (err %d) — bonds may be lost", err);
        }

        /* ── Register authentication callbacks ─────────────────────────── */
        bt_conn_cb_register(&conn_callbacks);
        bt_conn_auth_cb_register(&auth_callbacks);
        bt_conn_auth_info_cb_register(&auth_info_callbacks);

        /* ── Enable Bluetooth ──────────────────────────────────────────── */
        err = bt_enable(NULL);
        if (err) {
                LOG_ERR("bt_enable failed (err %d)", err);
                return;
        }
        LOG_INF("Bluetooth initialised (IO: Display Only)");

        /* ── Print bonded devices ──────────────────────────────────────── */
        list_bonds();

        /* ── Start advertising ─────────────────────────────────────────── */
        err = bt_le_adv_start(BT_LE_ADV_CONN, ad, ARRAY_SIZE(ad), NULL, 0);
        if (err) {
                LOG_ERR("Advertising start failed (err %d)", err);
                return;
        }
        LOG_INF("Advertising started as \"%s\"", DEVICE_NAME);
}
