/*
 * Chapter 8: OpenThread + CoAP Server & Client
 * nRF52840 DK — Zephyr Thread Networking Example
 *
 * Demonstrates:
 *  - Initialising the networking subsystem with OpenThread
 *  - Configuring a Thread dataset (channel, PAN ID, network key, mesh prefix)
 *  - Starting the Thread role (Full Thread Device)
 *  - Monitoring Thread state transitions (detached → child → router)
 *  - CoAP server endpoints:
 *      GET  /temp   — returns simulated temperature as JSON
 *      PUT  /led    — accepts {"led":0} or {"led":1} to control LED1
 *  - Periodic CoAP client: GET /temp from a configurable peer
 *  - LED1 controlled via CoAP PUT
 *
 *  Build:  west build -b nrf52840dk_nrf52840
 *  Errata: Requires a Thread-capable border router or a second board
 *          running the same firmware on the same channel.
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/coap.h>
#include <zephyr/net/openthread.h>
#include <zephyr/net/socket.h>
#include <zephyr/drivers/gpio.h>

#include <openthread/thread.h>
#include <openthread/instance.h>
#include <openthread/dataset.h>
#include <openthread/ip6.h>
#include <openthread/link.h>

LOG_MODULE_REGISTER(thread_coap, LOG_LEVEL_INF);

/* ── Hardware ────────────────────────────────────────────────────────────── */

#define LED0_NODE   DT_ALIAS(led0)
static const struct gpio_dt_spec led = GPIO_DT_SPEC_GET(LED0_NODE, gpios);

/* ── Thread configuration ────────────────────────────────────────────────── */

#define THREAD_CHANNEL       15
#define THREAD_PANID         0x1234
#define THREAD_NETWORK_KEY   { 0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, \
                               0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff }
#define THREAD_MESH_PREFIX   "fd11:22::/64"

/* CoAP configuration */
#define COAP_PORT             5683
#define COAP_PEER_PORT        5683

/* LED state */
static uint8_t led_state;

/* CoAP server socket fd */
static int coap_sock = -1;

/* CoAP request counter for matching replies */
static uint16_t coap_msg_id;

/* ── Forward declarations ────────────────────────────────────────────────── */

static struct otInstance *thread_instance;

/* ═══════════════════════════════════════════════════════════════════════════
 * Thread state callback — log transitions of the Thread role
 * ═══════════════════════════════════════════════════════════════════════════ */

static void thread_state_changed(uint32_t flags, void *context)
{
        struct otInstance *ot = openthread_get_default_instance();

        otDeviceRole role = otThreadGetDeviceRole(ot);

        switch (role) {
        case OT_DEVICE_ROLE_DISABLED:
                LOG_INF("Thread state: DISABLED");
                break;
        case OT_DEVICE_ROLE_DETACHED:
                LOG_INF("Thread state: DETACHED");
                break;
        case OT_DEVICE_ROLE_CHILD:
                LOG_INF("Thread state: CHILD");
                /* Print mesh-local address once attached */
                {
                        const otNetifAddress *addr =
                                otIp6GetUnicastAddresses(ot);
                        for (; addr; addr = addr->mNext) {
                                if (addr->mMeshLocal ||
                                    addr->mOrigin == OT_ADDRESS_ORIGIN_THREAD) {
                                        char buf[INET6_ADDRSTRLEN];
                                        otIp6AddressToString(&addr->mAddress,
                                                             buf, sizeof(buf));
                                        LOG_INF("  Mesh-local addr: %s", buf);
                                }
                        }
                }
                break;
        case OT_DEVICE_ROLE_ROUTER:
                LOG_INF("Thread state: ROUTER");
                break;
        case OT_DEVICE_ROLE_LEADER:
                LOG_INF("Thread state: LEADER");
                break;
        default:
                LOG_INF("Thread state: UNKNOWN (%d)", role);
                break;
        }
}

static struct openthread_state_changed_cb ot_state_cb = {
        .state_changed = thread_state_changed,
};

/* ═══════════════════════════════════════════════════════════════════════════
 * Thread initialisation
 * ═══════════════════════════════════════════════════════════════════════════ */

static int thread_init(void)
{
        otInstance *ot;
        otOperationalDataset ds;
        otError oterr;

        ot = openthread_get_default_instance();
        if (!ot) {
                LOG_ERR("Failed to get OpenThread instance");
                return -EIO;
        }
        thread_instance = ot;

        /* Register state-change callback */
        openthread_state_changed_cb_register(ot, &ot_state_cb);

        /* Disable thread while configuring */
        oterr = otThreadSetEnabled(ot, false);
        if (oterr != OT_ERROR_NONE) {
                LOG_ERR("Failed to disable Thread (err %d)", oterr);
        }

        /* Build the operational dataset */
        memset(&ds, 0, sizeof(ds));
        ds.mActiveTimestamp.mSeconds       = 1;
        ds.mActiveTimestamp.mTicks         = 0;
        ds.mActiveTimestamp.mAuthoritative = false;
        ds.mChannel                        = THREAD_CHANNEL;
        ds.mPanId                          = THREAD_PANID;
        ds.mChannelMask                    = 0x01 << THREAD_CHANNEL;
        ds.mMasterKey.mLength              = 16;
        ds.mNetworkName.m8[0]              = 'Z';
        ds.mNetworkName.m8[1]              = 'e';
        ds.mNetworkName.m8[2]              = 'p';
        ds.mNetworkName.m8[3]              = 'h';
        ds.mNetworkName.m8[4]              = 'y';
        ds.mNetworkName.m8[5]              = 'r';
        ds.mNetworkName.m8[6]              = 'T';
        ds.mNetworkName.m8[7]              = 'D';

        uint8_t key[] = THREAD_NETWORK_KEY;
        memcpy(ds.mMasterKey.m8, key, sizeof(key));

        oterr = otDatasetSetActive(ot, &ds);
        if (oterr != OT_ERROR_NONE) {
                LOG_ERR("Failed to set active dataset (err %d)", oterr);
                return -EIO;
        }

        /* Set mesh-local prefix */
        otIp6Prefix mesh_prefix;
        memset(&mesh_prefix, 0, sizeof(mesh_prefix));
        oterr = otIp6PrefixFromString(THREAD_MESH_PREFIX, &mesh_prefix);
        if (oterr == OT_ERROR_NONE) {
                otMeshLocalPrefixSet(ot, mesh_prefix.mPrefix.mFields.m8);
                LOG_INF("Mesh-local prefix set: %s", THREAD_MESH_PREFIX);
        }

        /* Set interface up */
        oterr = otIp6SetEnabled(ot, true);
        if (oterr != OT_ERROR_NONE) {
                LOG_ERR("Failed to enable IPv6 (err %d)", oterr);
        }

        /* Start Thread */
        oterr = otThreadSetEnabled(ot, true);
        if (oterr != OT_ERROR_NONE) {
                LOG_ERR("Failed to start Thread (err %d)", oterr);
                return -EIO;
        }

        LOG_INF("Thread started (channel %u, PAN 0x%04x)",
                THREAD_CHANNEL, THREAD_PANID);

        return 0;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * CoAP server — resource handlers
 * ═══════════════════════════════════════════════════════════════════════════ */

/*
 * GET /temp — returns simulated temperature JSON
 */
static int coap_get_temp(struct coap_resource *resource,
                         struct coap_packet *request,
                         struct sockaddr *addr, socklen_t addr_len)
{
        static char payload[64];
        int temp = 23 + (k_uptime_get() % 5);  /* simulate 23-27 deg C */

        int len = snprintf(payload, sizeof(payload),
                           "{\"temp\":%d.%d}", temp, 5);
        struct coap_packet response;
        uint8_t *pkt_buf;
        int pkt_len;

        pkt_buf = coap_packet_get_payload(resource, request, &pkt_len,
                                          (const struct coap_reply *)0);

        int r = coap_packet_init(&response, pkt_buf, pkt_len,
                                 1, COAP_TYPE_ACK,
                                 COAP_TOKEN_MAX_LEN, coap_header_get_token(request,
                                         coap_header_get_token_len(request)),
                                 COAP_RESPONSE_CODE_CONTENT,
                                 coap_header_get_id(request));
        if (r < 0) {
                LOG_ERR("Failed to init CoAP response");
                return -EIO;
        }

        r = coap_packet_append_payload_marker(&response);
        if (r < 0) {
                LOG_ERR("Failed to append payload marker");
                return -EIO;
        }

        r = coap_packet_append_payload(&response, (uint8_t *)payload, len);
        if (r < 0) {
                LOG_ERR("Failed to append payload");
                return -EIO;
        }

        r = sendto(coap_sock, response.data, response.offset, 0,
                   addr, addr_len);
        if (r < 0) {
                LOG_ERR("Failed to send CoAP response (err %d)", errno);
                return -EIO;
        }

        LOG_INF("CoAP GET /temp -> %s", payload);
        return 0;
}

/*
 * PUT /led — accepts {"led":0} or {"led":1}
 */
static int coap_put_led(struct coap_resource *resource,
                        struct coap_packet *request,
                        struct sockaddr *addr, socklen_t addr_len)
{
        const uint8_t *payload;
        uint16_t payload_len;

        payload = coap_packet_get_payload(request, &payload_len);

        if (payload && payload_len > 0) {
                /* Simple parsing: look for "1" or "0" in payload */
                for (int i = 0; i < payload_len; i++) {
                        if (payload[i] == '1') {
                                led_state = 1;
                                gpio_pin_set_dt(&led, 1);
                                LOG_INF("CoAP PUT /led -> ON");
                                break;
                        } else if (payload[i] == '0') {
                                led_state = 0;
                                gpio_pin_set_dt(&led, 0);
                                LOG_INF("CoAP PUT /led -> OFF");
                                break;
                        }
                }
        }

        /* Send ACK */
        struct coap_packet response;
        uint8_t pkt_buf[128];

        int r = coap_packet_init(&response, pkt_buf, sizeof(pkt_buf),
                                 1, COAP_TYPE_ACK,
                                 COAP_TOKEN_MAX_LEN, coap_header_get_token(request,
                                         coap_header_get_token_len(request)),
                                 COAP_RESPONSE_CODE_CHANGED,
                                 coap_header_get_id(request));
        if (r < 0) return -EIO;

        sendto(coap_sock, response.data, response.offset, 0, addr, addr_len);
        return 0;
}

/* CoAP resources definition */
static struct coap_resource coap_resources[] = {
        COAP_WELL_KNOWN_CORE_RESOURCE,
        {
                .get = coap_get_temp,
                .post = NULL,
                .put  = NULL,
                .path = COAP_STRING_PATH("temp"),
        },
        {
                .get = NULL,
                .put = coap_put_led,
                .path = COAP_STRING_PATH("led"),
        },
        {},
};

static int coap_server_start(void)
{
        struct sockaddr_in6 addr6;
        int err;

        /* Create UDP socket for CoAP */
        coap_sock = socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
        if (coap_sock < 0) {
                LOG_ERR("Failed to create CoAP socket (errno %d)", errno);
                return -errno;
        }

        memset(&addr6, 0, sizeof(addr6));
        addr6.sin6_family = AF_INET6;
        addr6.sin6_port   = htons(COAP_PORT);
        addr6.sin6_addr   = in6addr_any;

        err = bind(coap_sock, (struct sockaddr *)&addr6, sizeof(addr6));
        if (err < 0) {
                LOG_ERR("Failed to bind CoAP socket (errno %d)", errno);
                close(coap_sock);
                coap_sock = -1;
                return -errno;
        }

        LOG_INF("CoAP server listening on port %u", COAP_PORT);
        return 0;
}

static int coap_server_process(void)
{
        uint8_t buf[512];
        struct sockaddr_in6 client_addr;
        socklen_t addr_len = sizeof(client_addr);
        int ret;

        ret = recvfrom(coap_sock, buf, sizeof(buf), 0,
                        (struct sockaddr *)&client_addr, &addr_len);
        if (ret < 0) {
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                        return 0;
                }
                LOG_ERR("recvfrom failed (errno %d)", errno);
                return -errno;
        }
        if (ret == 0) {
                return 0;
        }

        struct coap_packet request;
        int r = coap_packet_parse(&request, buf, ret, NULL, 0);
        if (r < 0) {
                LOG_ERR("Failed to parse CoAP packet");
                return -EIO;
        }

        char addr_str[INET6_ADDRSTRLEN];
        inet_ntop(AF_INET6, &client_addr.sin6_addr, addr_str, sizeof(addr_str));
        LOG_INF("CoAP request from [%s]:%u", addr_str,
                ntohs(client_addr.sin6_port));

        coap_handle_request(&request, coap_resources,
                            (struct sockaddr *)&client_addr, addr_len);
        return 0;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * CoAP client — periodic GET /temp
 * ═══════════════════════════════════════════════════════════════════════════ */

static int coap_client_get_temp(void)
{
        struct sockaddr_in6 addr6;
        uint8_t pkt_buf[256];
        struct coap_packet request;
        int err;

        /* Configure peer address (use mesh-local multicast or unicast) */
        memset(&addr6, 0, sizeof(addr6));
        addr6.sin6_family = AF_INET6;
        addr6.sin6_port   = htons(COAP_PEER_PORT);

        /* Use link-local all-nodes multicast as a fallback example;
         * in practice replace with a known Routable address. */
        inet_pton(AF_INET6, "ff02::1", &addr6.sin6_addr);

        coap_msg_id++;

        err = coap_packet_init(&request, pkt_buf, sizeof(pkt_buf),
                               1, COAP_TYPE_CON, COAP_TOKEN_MAX_LEN,
                               coap_next_token(),
                               COAP_REQUEST_GET, coap_msg_id);
        if (err < 0) {
                LOG_ERR("Failed to init CoAP request");
                return err;
        }

        err = coap_packet_append_option(&request, COAP_OPTION_URI_PATH,
                                        (uint8_t *)"temp", strlen("temp"));
        if (err < 0) {
                LOG_ERR("Failed to append URI path");
                return err;
        }

        err = sendto(coap_sock, request.data, request.offset, 0,
                     (struct sockaddr *)&addr6, sizeof(addr6));
        if (err < 0) {
                LOG_ERR("Failed to send CoAP GET /temp (errno %d)", errno);
                return -errno;
        }

        LOG_INF("CoAP client: sent GET /temp");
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
        led_state = 0;
        LOG_INF("LED initialized");
        return 0;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Main
 * ═══════════════════════════════════════════════════════════════════════════ */

void main(void)
{
        int err;
        uint32_t next_client_time = 0;

        LOG_INF("=== Thread + CoAP example (Chapter 8) ===");

        /* Hardware */
        err = led_init();
        if (err) return;

        /* Initialise Thread */
        err = thread_init();
        if (err) {
                LOG_ERR("Thread initialisation failed");
                return;
        }

        /* Wait for Thread network attachment */
        LOG_INF("Waiting for Thread network...");
        while (otThreadGetDeviceRole(thread_instance) < OT_DEVICE_ROLE_CHILD) {
                k_sleep(K_SECONDS(2));
        }
        LOG_INF("Thread network joined!");

        /* Start CoAP server */
        err = coap_server_start();
        if (err) {
                LOG_ERR("CoAP server start failed");
                return;
        }

        /* Main loop — poll for incoming CoAP requests & run periodic client */
        while (1) {
                coap_server_process();

                if (k_uptime_get() > next_client_time) {
                        coap_client_get_temp();
                        next_client_time = k_uptime_get() + K_SECONDS(10);
                }

                k_sleep(K_MSEC(500));
        }
}
