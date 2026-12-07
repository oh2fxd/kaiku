#include "defines.h"
#if defined(CONFIG_T_TWR_21) && !defined(ARCTIC4_UHF)

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "config.h"
#include "default_param.h"
#include "fbuf.h"
#include "aprs.h"
#include "radio.h"
#include "hdlc.h"

#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "host/ble_gap.h"
#include "host/ble_att.h"
#include "host/ble_gatt.h"
#include "host/ble_hs.h"
#include "host/ble_uuid.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "os/os_mbuf.h"

#define TAG "kaiku-ble"
#define KISS_FEND 0xc0
#define KISS_FESC 0xdb
#define KISS_TFEND 0xdc
#define KISS_TFESC 0xdd
#define KISS_DATA 0x00
#define KISS_FRAME_MAX 600
#define KISS_QUEUE_SIZE 4
#define BLE_MTU_PAYLOAD 180

/* Standard BLE KISS API UUIDs, byte-reversed for NimBLE's UUID initializer. */
static const ble_uuid128_t kiss_service_uuid = BLE_UUID128_INIT(
    0xbb,0x68,0x1f,0x96,0xb0,0x01,0x49,0xae,0xc9,0x46,0x2a,0xba,0x01,0x00,0x00,0x00);
static const ble_uuid128_t kiss_tx_uuid = BLE_UUID128_INIT(
    0xbb,0x68,0x1f,0x96,0xb0,0x01,0x49,0xae,0xc9,0x46,0x2a,0xba,0x02,0x00,0x00,0x00);
static const ble_uuid128_t kiss_rx_uuid = BLE_UUID128_INIT(
    0xbb,0x68,0x1f,0x96,0xb0,0x01,0x49,0xae,0xc9,0x46,0x2a,0xba,0x03,0x00,0x00,0x00);
/* Kaiku extension: readable/notifiable 0=off, 1=tracker, 2=iGate. */
static const ble_uuid128_t kaiku_role_uuid = BLE_UUID128_INIT(
    0xbb,0x68,0x1f,0x96,0xb0,0x01,0x49,0xae,0xc9,0x46,0x2a,0xba,0x04,0x00,0x00,0x00);

static uint16_t kiss_rx_handle;
static uint16_t role_handle;
static uint16_t connection_handle = BLE_HS_CONN_HANDLE_NONE;
static bool notifications_enabled;
static bool role_notifications_enabled;
static uint8_t rx_subscription = UINT8_MAX;
static FBQ tx_queue;
static uint8_t last_role = 0xff;
static uint8_t own_addr_type;

static uint8_t active_role(void)
{
    if (GET_BOOL_PARAM("IGATE.on", DFL_IGATE_ON)) return 2;
    if (GET_BOOL_PARAM("TRACKER.on", DFL_TRACKER_ON)) return 1;
    return 0;
}

static int access_cb(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn; (void)arg;
    if (attr == role_handle && ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        uint8_t role = active_role();
        return os_mbuf_append(ctxt->om, &role, sizeof(role)) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) return BLE_ATT_ERR_UNLIKELY;

    uint8_t bytes[KISS_FRAME_MAX];
    uint16_t len = OS_MBUF_PKTLEN(ctxt->om);
    if (len > sizeof(bytes) || os_mbuf_copydata(ctxt->om, 0, len, bytes) != 0)
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;

    /* Accept a continuous KISS stream split at arbitrary GATT write boundaries. */
    static uint8_t frame[KISS_FRAME_MAX];
    static size_t frame_len;
    static bool in_frame, escaped;
    for (uint16_t i = 0; i < len; ++i) {
        uint8_t b = bytes[i];
        if (b == KISS_FEND) {
            if (in_frame && frame_len > 1 && frame[0] == KISS_DATA) {
                FBUF packet;
                fbuf_new(&packet, SRC_USER);
                fbuf_write(&packet, (const char *)&frame[1], frame_len - 1);
                if (!fbq_try_put(&tx_queue, packet)) fbuf_release(&packet);
            }
            frame_len = 0; escaped = false; in_frame = true;
        } else if (in_frame) {
            if (escaped) {
                if (b == KISS_TFEND) b = KISS_FEND;
                else if (b == KISS_TFESC) b = KISS_FESC;
                escaped = false;
            } else if (b == KISS_FESC) {
                escaped = true;
                continue;
            }
            if (frame_len < sizeof(frame)) frame[frame_len++] = b;
            else { frame_len = 0; in_frame = false; }
        }
    }
    return 0;
}

static const struct ble_gatt_svc_def services[] = {{
    .type = BLE_GATT_SVC_TYPE_PRIMARY,
    .uuid = &kiss_service_uuid.u,
    .characteristics = (struct ble_gatt_chr_def[]){
        {.uuid=&kiss_tx_uuid.u, .access_cb=access_cb, .flags=BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP},
        {.uuid=&kiss_rx_uuid.u, .access_cb=access_cb, .val_handle=&kiss_rx_handle, .flags=BLE_GATT_CHR_F_NOTIFY},
        {.uuid=&kaiku_role_uuid.u, .access_cb=access_cb, .val_handle=&role_handle, .flags=BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY},
        {0}
    }
}, {0}};

static int gap_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            connection_handle = event->connect.conn_handle;
            notifications_enabled = false;
            ESP_LOGI(TAG, "BLE KISS client connected");
        } else {
            connection_handle = BLE_HS_CONN_HANDLE_NONE;
        }
        return 0;
    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "BLE KISS client disconnected");
        connection_handle = BLE_HS_CONN_HANDLE_NONE;
        notifications_enabled = false;
        ble_gap_adv_start(own_addr_type, NULL, BLE_HS_FOREVER,
                          &(struct ble_gap_adv_params){.conn_mode=BLE_GAP_CONN_MODE_UND,.disc_mode=BLE_GAP_DISC_MODE_GEN},
                          gap_event, NULL);
        return 0;
    case BLE_GAP_EVENT_SUBSCRIBE:
        if (event->subscribe.attr_handle == kiss_rx_handle)
            notifications_enabled = event->subscribe.cur_notify;
        if (event->subscribe.attr_handle == role_handle)
            role_notifications_enabled = event->subscribe.cur_notify;
        return 0;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        return 0;
    default:
        return 0;
    }
}

static void advertise(void)
{
    struct ble_hs_adv_fields fields = {0};
    const char *name = "Kaiku Tracker";
    fields.uuids128 = (ble_uuid128_t *)&kiss_service_uuid;
    fields.num_uuids128 = 1;
    fields.uuids128_is_complete = 1;
    ble_gap_adv_set_fields(&fields);
    /* Keep the 128-bit service UUID in the advertisement for service-filtered
     * discovery; place the longer name in the scan response to fit 31 bytes. */
    struct ble_hs_adv_fields response = {0};
    response.name = (const uint8_t *)name;
    response.name_len = strlen(name);
    response.name_is_complete = 1;
    ble_gap_adv_rsp_set_fields(&response);
    struct ble_gap_adv_params params = {0};
    params.conn_mode = BLE_GAP_CONN_MODE_UND;
    params.disc_mode = BLE_GAP_DISC_MODE_GEN;
    int rc = ble_gap_adv_start(BLE_OWN_ADDR_PUBLIC, NULL, BLE_HS_FOREVER, &params, gap_event, NULL);
    if (rc) ESP_LOGE(TAG, "BLE advertising failed: %d", rc);
}

static void on_sync(void)
{
    if (ble_hs_id_infer_auto(0, &own_addr_type) == 0) advertise();
}

static void host_task(void *arg)
{
    (void)arg;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

static void tx_task(void *arg)
{
    (void)arg;
    for (;;) {
        FBUF packet = fbq_get(&tx_queue);
        radio_require();
        if (fbq_try_put(APRS_GET_ENCODER_QUEUE(), packet)) {
            hdlc_wait_idle();
            radio_release();
        } else {
            radio_release();
            fbuf_release(&packet);
        }
    }
}

static void rx_task(void *arg)
{
    (void)arg;
    FBQ packets;
    fbq_init(&packets, 8);
    rx_subscription = APRS_SUBSCRIBE_RX(&packets);
    for (;;) {
        FBUF packet = fbq_get(&packets);
        if (connection_handle != BLE_HS_CONN_HANDLE_NONE && notifications_enabled) {
            uint8_t kiss[KISS_FRAME_MAX * 2];
            size_t used = 0;
            kiss[used++] = KISS_FEND; kiss[used++] = KISS_DATA;
            char byte;
            while (!fbuf_eof(&packet) && used + 2 < sizeof(kiss)) {
                byte = fbuf_getChar(&packet);
                uint8_t b = (uint8_t)byte;
                if (b == KISS_FEND) { kiss[used++]=KISS_FESC; kiss[used++]=KISS_TFEND; }
                else if (b == KISS_FESC) { kiss[used++]=KISS_FESC; kiss[used++]=KISS_TFESC; }
                else kiss[used++] = b;
            }
            kiss[used++] = KISS_FEND;
            uint16_t mtu = ble_att_mtu(connection_handle);
            size_t chunk_size = mtu > 3 ? mtu - 3 : 20;
            if (chunk_size > BLE_MTU_PAYLOAD) chunk_size = BLE_MTU_PAYLOAD;
            for (size_t off = 0; off < used; off += chunk_size) {
                size_t n = used - off;
                if (n > chunk_size) n = chunk_size;
                struct os_mbuf *om = ble_hs_mbuf_from_flat(kiss + off, n);
                if (!om || ble_gatts_notify_custom(connection_handle, kiss_rx_handle, om) != 0) break;
            }
        }
        fbuf_release(&packet);
    }
}

static void role_task(void *arg)
{
    (void)arg;
    for (;;) {
        uint8_t role = active_role();
        if (role != last_role) {
            last_role = role;
            if (role_notifications_enabled && role_handle && connection_handle != BLE_HS_CONN_HANDLE_NONE)
                ble_gatts_chr_updated(role_handle);
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

void kaiku_ble_kiss_start(void)
{
    fbq_init(&tx_queue, KISS_QUEUE_SIZE);
    ESP_ERROR_CHECK(nimble_port_init());
    ble_hs_cfg.sync_cb = on_sync;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    ESP_ERROR_CHECK(ble_gatts_count_cfg(services));
    ESP_ERROR_CHECK(ble_gatts_add_svcs(services));
    ESP_ERROR_CHECK(ble_svc_gap_device_name_set("Kaiku Tracker"));
    nimble_port_freertos_init(host_task);
    xTaskCreate(tx_task, "ble-kiss-tx", 4096, NULL, NORMALPRIO, NULL);
    xTaskCreate(rx_task, "ble-kiss-rx", 4096, NULL, NORMALPRIO, NULL);
    xTaskCreate(role_task, "ble-role", 2048, NULL, NORMALPRIO, NULL);
    ESP_LOGI(TAG, "BLE KISS peripheral started");
}

#endif
