/* 
 * Copyright (C) 2026 Øyvind Hanssen, LA7ECA
 *
 * Arctic Tracker - Misc. system related stuff. Time, battery, OTA, logging, etc.. 
 *
 * Arctic Tracker is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This software is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details: 
 * <https://www.gnu.org/licenses/>.
 */

#include <time.h>
#include <sys/time.h>
#include <string.h>
#include "cJSON.h"
#include "defines.h" 
#include "esp_wifi.h"
#include "system.h"
#include "networking.h"
#include "config.h"
#include "esp_sntp.h"
#include "esp_http_client.h"
#include "esp_https_ota.h" 
#include "esp_partition.h"
#include "esp_heap_caps.h"
#include "esp_vfs_fat.h"
#include "esp_sleep.h"
#include "ui.h"
#include "gui.h"
#include "afsk.h"
#include "radio.h"
#include "gps.h"
#include "esp_crt_bundle.h"
#include "tracker.h"
#if defined USE_PMU
#include "pmu.h"
#endif


static void initialize_sntp(void);
static void batt_monitor(void* arg);

#define TAG "system"




/************************************************************************************************
 * Get the device serial number from eFuse, or from MAC address if eFuse is not set. 
 ************************************************************************************************/

static bool is_valid_serial_format(const char *str) {
    if (strncmp(str, "AT-", 3) != 0) 
        return false;
    
    // Check length of the variable part (xxx)
    size_t len = strlen(str + 3);
    if (len < 3 || len > 4) 
        return false;
    
    /* Ensure all characters after "AT-" are valid hex digits (0-9, a-f, A-F) */
    for (size_t i = 3; str[i] != '\0'; i++) {
        if (!isxdigit((unsigned char) str[i])) 
            return false;
    }
    return true;
}




void get_device_serial(char *out_serial, size_t max_len) {
    if (out_serial == NULL) 
        return; 

    memset(out_serial, 0, max_len);
    char efuse_buf[33] = {0};
    
    /*
     * Read the maximum possible bits for a user block (256 bits = 32 bytes)
     * Note: If on original ESP32, you can lower this to 192 bits (24 bytes)
     */
    esp_err_t err = esp_efuse_read_field_blob(ESP_EFUSE_USER_DATA, efuse_buf, 256);
    
    /* Validate the eFuse data if the read succeeded */
    if (err == ESP_OK && efuse_buf[0] != '\0' && is_valid_serial_format(efuse_buf)) {
        strncpy(out_serial, efuse_buf, max_len - 1);
        ESP_LOGD(TAG, "Successfully loaded from eFuse: %s", out_serial);
        return;
    }

    /* Fallback: Generate serial from the last 3 bytes of the Factory MAC address */
    uint8_t mac[6] = {0};
    esp_err_t mac_err = esp_read_mac(mac, ESP_MAC_WIFI_STA);
    
    if (mac_err == ESP_OK) {
        /* Formats the last 3 bytes as uppercase Hex */
        snprintf(out_serial, max_len, "%02X%02X%02X", mac[3], mac[4], mac[5]);
        ESP_LOGD(TAG, "eFuse invalid/unset. Generated fallback from MAC: %s", out_serial);
    } else {
        /* Absolute worst-case safety fallback */
        strncpy(out_serial, "ERROR", max_len - 1);
        ESP_LOGE(TAG, "Error: Could not read eFuse or MAC address!");
    }
}




/******************************************************************
 * Event handling
 ******************************************************************/

 BaseType_t _cond_setBitsI(cond_t cond, BaseType_t bits) {
     BaseType_t hptw = pdFALSE;
     return xEventGroupSetBitsFromISR(cond, bits, &hptw);
 }

 
 
static esp_err_t _http_event_handler(esp_http_client_event_t *evt)
{
    switch (evt->event_id) {
    case HTTP_EVENT_ERROR:
        ESP_LOGD(TAG, "HTTP_EVENT_ERROR");
        break;
    case HTTP_EVENT_ON_CONNECTED:
        ESP_LOGD(TAG, "HTTP_EVENT_ON_CONNECTED");
        break;
    case HTTP_EVENT_HEADER_SENT:
        ESP_LOGD(TAG, "HTTP_EVENT_HEADER_SENT");
        break;
    case HTTP_EVENT_ON_HEADER:
        ESP_LOGD(TAG, "HTTP_EVENT_ON_HEADER, key=%s, value=%s", evt->header_key, evt->header_value);
        break;
    case HTTP_EVENT_ON_DATA:
        ESP_LOGD(TAG, "HTTP_EVENT_ON_DATA, len=%d", evt->data_len);
        break;
    case HTTP_EVENT_ON_FINISH:
        ESP_LOGD(TAG, "HTTP_EVENT_ON_FINISH");
        break;
    case HTTP_EVENT_DISCONNECTED:
        ESP_LOGD(TAG, "HTTP_EVENT_DISCONNECTED");
        break;
    case HTTP_EVENT_REDIRECT:
        ESP_LOGD(TAG, "HTTP_EVENT_REDIRECT");
    }
    return ESP_OK;
}

/******************************************************************************
 * Download binary from URL and write it to a named flash partition.
 * Used for webapp OTA update.
 ******************************************************************************/

#define WEBAPP_PARTITION_LABEL "webapp"
#define OTA_URL_SIZE 256

typedef struct {
    char firmware[OTA_URL_SIZE];
    char webapp[OTA_URL_SIZE];
} ota_urls_t;

typedef struct {
    uint8_t *image;
    size_t capacity;
    size_t received;
    bool overflow;
} ota_download_t;

static esp_err_t ota_download_event(esp_http_client_event_t *event)
{
    if (event->event_id != HTTP_EVENT_ON_DATA ||
        esp_http_client_get_status_code(event->client) != 200)
        return ESP_OK;

    ota_download_t *download = event->user_data;
    size_t length = event->data_len;
    if (download->overflow || length > download->capacity - download->received) {
        download->overflow = true;
        return ESP_FAIL;
    }

    memcpy(download->image + download->received, event->data, length);
    download->received += length;
    return ESP_OK;
}

static esp_err_t download_ota_url(const char *url, const char *cert_pem,
                                  ota_download_t *download)
{
    if (strncmp(url, "https://", 8) != 0)
        return ESP_ERR_INVALID_ARG;

    esp_http_client_config_t config = {
        .url = url,
        .event_handler = ota_download_event,
        .user_data = download,
        .buffer_size = 4096,
        .buffer_size_tx = 8192,
        .max_redirection_count = 5,
        .timeout_ms = 20000,
    };
    if (!cert_pem)
        config.crt_bundle_attach = esp_crt_bundle_attach;
    else
        config.cert_pem = cert_pem;

    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client)
        return ESP_ERR_NO_MEM;

    esp_err_t err = esp_http_client_perform(client);
    if (err == ESP_OK &&
        (esp_http_client_get_status_code(client) != 200 ||
         esp_http_client_get_transport_type(client) != HTTP_TRANSPORT_OVER_SSL ||
         !esp_http_client_is_complete_data_received(client) ||
         download->overflow))
        err = ESP_ERR_INVALID_SIZE;
    esp_http_client_cleanup(client);
    return err;
}

#if defined(CONFIG_T_TWR_21)
#define KAIKU_OTA_MANIFEST "https://raw.githubusercontent.com/oh2fxd/kaiku/master/fw/current.json"
#define KAIKU_OTA_RELEASES "https://github.com/oh2fxd/kaiku/releases/download/"
#define KAIKU_OTA_BOARD "lilygo-t-twr-plus-2.1"
#define MANIFEST_MAX_SIZE 512

static bool parse_release_version(const char *version, unsigned parts[3])
{
    if (!version || *version++ != 'v')
        return false;
    for (size_t i = 0; i < 3; i++) {
        size_t digits = strspn(version, "0123456789");
        if (digits == 0 || digits > 4 || (digits > 1 && *version == '0'))
            return false;
        parts[i] = strtoul(version, NULL, 10);
        version += digits;
        if (*version == '\0')
            return i > 0;
        if (*version++ != '.')
            return false;
    }
    return false;
}

static esp_err_t parse_ota_manifest(const char *body, size_t size, ota_urls_t *urls,
                                    bool *current)
{
    cJSON *root = cJSON_ParseWithLengthOpts(body, size + 1, NULL, true);
    if (!cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return ESP_ERR_INVALID_RESPONSE;
    }

    const char *board = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "board"));
    const char *tag = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "version"));
    const char *firmware = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "firmware"));
    const char *webapp = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "webapp"));
    unsigned installed[3] = {0}, available[3] = {0};
    esp_err_t err = ESP_ERR_INVALID_RESPONSE;

    if (board && strcmp(board, KAIKU_OTA_BOARD) == 0 && firmware && webapp &&
        parse_release_version(tag, available) &&
        parse_release_version(VERSION_STRING, installed)) {
        snprintf(urls->firmware, sizeof(urls->firmware), KAIKU_OTA_RELEASES "%s/Kaiku.bin", tag);
        snprintf(urls->webapp, sizeof(urls->webapp), KAIKU_OTA_RELEASES "%s/webapp.bin", tag);
        if (strcmp(urls->firmware, firmware) == 0 && strcmp(urls->webapp, webapp) == 0) {
            /* Compare the first differing version component. Never downgrade by default. */
            size_t i = 0;
            while (i < 3 && installed[i] == available[i])
                i++;
            *current = i == 3 || installed[i] > available[i];
            err = ESP_OK;
        }
    }

    cJSON_Delete(root);
    return err;
}

static esp_err_t resolve_ota_manifest(ota_urls_t *urls, bool *current)
{
    uint8_t *body = malloc(MANIFEST_MAX_SIZE + 1);
    if (!body)
        return ESP_ERR_NO_MEM;

    ota_download_t download = { .image = body, .capacity = MANIFEST_MAX_SIZE };
    esp_err_t err = download_ota_url(KAIKU_OTA_MANIFEST, NULL, &download);
    if (err == ESP_OK) {
        body[download.received] = '\0';
        err = parse_ota_manifest((const char *)body, download.received, urls, current);
    }
    free(body);
    return err;
}
#endif

static esp_err_t resolve_ota_urls(ota_urls_t *urls, bool *current, bool *use_manifest)
{
    get_str_param("FW.URL", urls->firmware, sizeof(urls->firmware), DFL_FW_URL);
    get_str_param("FW.WEBAPP.URL", urls->webapp, sizeof(urls->webapp), DFL_FW_WEBAPP_URL);
#if defined(CONFIG_T_TWR_21)
    if (!urls->firmware[0] && !urls->webapp[0]) {
        *use_manifest = true;
        return resolve_ota_manifest(urls, current);
    }
#endif
    return urls->firmware[0] ? ESP_OK : ESP_ERR_INVALID_STATE;
}

static esp_err_t write_webapp_image(const esp_partition_t *part, const uint8_t *image)
{
    esp_err_t err = esp_partition_erase_range(part, 0, part->size);
    if (err == ESP_OK)
        err = esp_partition_write(part, 0, image, part->size);
    return err;
}

typedef struct {
    const esp_partition_t *part;
    uint8_t *image;
} webapp_backup_t;

static void restore_webapp(const webapp_backup_t *backup)
{
    if (!backup->image)
        return;

    esp_err_t err = fatfs_unmount_webapp();
    if (err == ESP_OK)
        err = write_webapp_image(backup->part, backup->image);
    if (err == ESP_OK)
        err = fatfs_mount_webapp();
    if (err != ESP_OK)
        ESP_LOGE(TAG, "Webapp restore failed: %s", esp_err_to_name(err));
}

static esp_err_t replace_webapp(const esp_partition_t *part, const uint8_t *image,
                                webapp_backup_t *backup)
{
    uint8_t *previous = heap_caps_malloc(part->size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!previous)
        return ESP_ERR_NO_MEM;

    esp_err_t err = esp_partition_read(part, 0, previous, part->size);
    if (err == ESP_OK)
        err = fatfs_unmount_webapp();
    if (err == ESP_OK) {
        *backup = (webapp_backup_t){ .part = part, .image = previous };
        err = write_webapp_image(part, image);
        if (err == ESP_OK)
            err = fatfs_mount_webapp();
        if (err == ESP_OK)
            return ESP_OK;
        restore_webapp(backup);
        backup->image = NULL;
    }

    free(previous);
    return err;
}

/******************************************************************************
 * Upgrade webapp over HTTPS.
 * Runs when the chosen release or explicit configuration provides a web UI.
 ******************************************************************************/

static esp_err_t webapp_upgrade(const char *url, const char *cert, webapp_backup_t *backup)
{
    if (!url[0])
        return ESP_OK;

    const esp_partition_t *part = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_FAT, WEBAPP_PARTITION_LABEL);
    if (!part)
        return ESP_ERR_NOT_FOUND;

    ota_download_t download = {
        .image = heap_caps_malloc(part->size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT),
        .capacity = part->size,
    };
    if (!download.image)
        return ESP_ERR_NO_MEM;

    esp_err_t err = download_ota_url(url, cert, &download);
    if (err == ESP_OK)
        err = download.received == part->size ? replace_webapp(part, download.image, backup)
                                             : ESP_ERR_INVALID_SIZE;
    free(download.image);
    return err;
}

/******************************************************************************
 * Upgrade firmware over HTTPS
 ******************************************************************************/

/* The upgrade stops the decoder and switches the radio off before it touches
 * the network. Nothing else turns them back on if the download fails: the box
 * keeps answering HTTPS and keeps its APRS-IS session, so it looks healthy
 * while it hears nobody and gates nothing. Put the receiver back instead of
 * leaving a deaf iGate behind. */
static void fw_restore_radio()
{
#if !defined(ARCTIC4_UHF)
    radio_on(true);
#endif
}


static esp_err_t perform_firmware_upgrade(bool *installed)
{
    if (!wifi_isConnected()) {
        ESP_LOGW(TAG, "Wi-Fi disconnected; cannot update");
        return ESP_ERR_INVALID_STATE;
    }

    ota_urls_t *urls = malloc(sizeof(*urls));
    if (!urls)
        return ESP_ERR_NO_MEM;

    bool current = false, use_manifest = false;
    esp_err_t err = resolve_ota_urls(urls, &current, &use_manifest);
    if (err != ESP_OK || current) {
        free(urls);
        if (err != ESP_OK)
            ESP_LOGE(TAG, "Cannot resolve OTA update: %s", esp_err_to_name(err));
        return err;
    }

    char *custom_cert = NULL;
    if (!use_manifest) {
        custom_cert = malloc(BBUF_SIZE + 1);
        if (!custom_cert) {
            free(urls);
            return ESP_ERR_NO_MEM;
        }
        get_str_param("FW.CERT", custom_cert, BBUF_SIZE + 1, NULL);
    }
    const char *cert = custom_cert && custom_cert[0] ? custom_cert : NULL;
    if (cert && strlen(cert) < 10) {
        ESP_LOGE(TAG, "OTA custom certificate is invalid");
        free(custom_cert);
        free(urls);
        return ESP_ERR_INVALID_ARG;
    }

#if !defined(ARCTIC4_UHF)
    afsk_rx_stop();
    afsk_tx_stop();
    radio_on(false);
#endif
    gui_fwupgrade();
    sleepMs(500);
    beeps("..-. .--");
    sleepMs(500);

    webapp_backup_t backup = {0};
    err = webapp_upgrade(urls->webapp, cert, &backup);
    if (err == ESP_OK) {
        esp_http_client_config_t config = {
            .url = urls->firmware,
            .cert_pem = cert,
            .crt_bundle_attach = cert ? NULL : esp_crt_bundle_attach,
            .event_handler = _http_event_handler,
            .keep_alive_enable = true,
            .max_redirection_count = 5,
            .buffer_size = 4096,
            .buffer_size_tx = 8192,
            .timeout_ms = 20000,
        };
        esp_https_ota_config_t ota_config = { .http_config = &config };

        BLINK_FWUPGRADE;
        err = esp_https_ota(&ota_config);
    }
    if (err == ESP_OK) {
        *installed = true;
        ESP_LOGW(TAG, "Firmware upgrade succeeded");
        gui_fwsuccess();
        sleepMs(500);
        beeps("--- -.-");
    } else {
        ESP_LOGE(TAG, "OTA failed: %s", esp_err_to_name(err));
        restore_webapp(&backup);
        fw_restore_radio();
    }

    free(backup.image);
    free(custom_cert);
    free(urls);
    return err;
}

esp_err_t firmware_upgrade(bool *installed)
{
    static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
    static bool upgrading;

    *installed = false;
    portENTER_CRITICAL(&lock);
    if (upgrading) {
        portEXIT_CRITICAL(&lock);
        return ESP_ERR_INVALID_STATE;
    }
    upgrading = true;
    portEXIT_CRITICAL(&lock);

    esp_err_t err = perform_firmware_upgrade(installed);
    if (!*installed)
        gui_fwcheck_result(err == ESP_OK);

    portENTER_CRITICAL(&lock);
    upgrading = *installed;
    portEXIT_CRITICAL(&lock);
    return err;
}


/******************************************************************************
 * Battery management
 * FIXME: Consider moving this part to the pmu component
 ******************************************************************************/

void batt_init(void)
{
#if defined USE_PMU
    pmu_init();
    pmu_power_setup();
    pmu_batt_setup();
    xTaskCreatePinnedToCore(&batt_monitor, "Battery monitor", 
        STACK_BATTMON, NULL, NORMALPRIO, NULL, CORE_BATTMON);    
    ESP_LOGI(TAG, "Power/battery management enabled - Arctic-4 or T-TWR board used");
#else
    ESP_LOGI(TAG, "No power managment. Old board used");
    gpio_set_direction(BATT_CHG_TEST, GPIO_MODE_INPUT);    
    gpio_set_pull_mode(BATT_CHG_TEST, GPIO_FLOATING);
#endif
}



/* Return true if battery is charging */

bool batt_charge(void)
{
#if defined USE_PMU
    return pmu_isCharging();
#else
    return (gpio_get_level(BATT_CHG_TEST) == 1);
#endif
}



/* Battery status */

int16_t batt_voltage(void) 
{
#if defined USE_PMU
    return pmu_getBattVoltage();
#else
    return 0;
    // FIXME: ADC reading required - see earlier versions
#endif
}



#if !defined USE_PMU
/* Charging profile for 2S LiPo battery */
static const uint16_t volt2s[] = 
{ 8400, 8300, 8220, 8160, 8050, 7970, 7910, 7830, 7750, 7710, 7670, 
  7630, 7590, 7570, 7530, 7490, 7450, 7410, 7370, 7220, 6550 };
#endif
  
  
int16_t batt_percent(void) 
{
#if defined USE_PMU
    return pmu_getBattPercent();
#else
    uint8_t p = 100;
    uint8_t chg = (batt_charge() ? 90 : 0);
    int16_t vbatt = batt_voltage();
    
    for (int i=0; i<21; i++)
        if (vbatt < volt2s[i]+chg)
            p -= 5;
        else
            break;
    return p;
#endif
}



/*************************************************************************
 * Textual description of battery status
 *************************************************************************/

int16_t batt_status(char* line1, char* line2)
{    
    int16_t pbatt = batt_percent();
    int16_t vbatt = batt_voltage();
    if (line2)
        sprintf(line2, " ");
    
    if (pbatt > 90) {
        if (line1) sprintf(line1, "Max (charged)");
    }
    else if (pbatt > 70) { 
        if (line1) sprintf(line1, "Full.");
    }
    else if (pbatt > 25) {
        if (line1) sprintf(line1, "Ok.");
    }
    else if (pbatt > 8) {
        if (line1) sprintf(line1, "Low.");  
        if (line2 && !batt_charge()) sprintf(line2, "Need charging");
    }
    else {
        if (line1) sprintf(line1, "Empty.");
        if (line2 && !batt_charge()) sprintf(line2, "Charge ASAP!");
    } 
    return vbatt;
}



static bool chg_complete = false; 

bool batt_chgComplete() {
    return chg_complete; 
}

static void batt_monitor(void* arg)  {
    bool chg = batt_charge();
    bool lowchg = false; 
    
    while (true) {
        sleepMs(15000);
        uint8_t max = get_byte_param("MAXCHARGE", DFL_MAXCHARGE);
        chg = batt_charge();
        
        if (batt_percent() > 0 && batt_percent() < MINCHARGE && !pmu_isCharging()) {
            ESP_LOGW(TAG, "Charging below minimum. System shutdown");
            beeps(" -...  ");
            systemShutdown();
        }
        else if (batt_percent() > 0 && batt_percent() < (MINCHARGE+1) && !pmu_isCharging()) {
            ESP_LOGW(TAG, "Battery low warning");
            beeps(" -... ");
        }
        else if (chg && batt_percent() >= max) {
            pmu_disableCharge();
            chg_complete = true;
            ESP_LOGI(TAG, "Charging reached maximum. Disabled");
        }
        else if (!chg && batt_percent() < max-5) {
            pmu_enableCharge(true);            
            chg_complete = false;
            ESP_LOGI(TAG, "Charging enabled");
        }
        
        if (!lowchg && pmu_getVbusVoltage() < 4750) {
            pmu_disableCharge();
            sleepMs(1000);
            pmu_enableCharge(false);
            lowchg = true;
            ESP_LOGI(TAG, "Low charge current");
        }
        if (lowchg && pmu_getVbusVoltage() > 4750) {
            pmu_disableCharge();
            sleepMs(1000);
            pmu_enableCharge(true);
            lowchg = false;
            ESP_LOGI(TAG, "High charge current");
        }
    }
}




/******************************************************************************
 * Shutdown - go to deep sleep mode and turn off radio, etc.
 * to use as little battery as possible. 
 ******************************************************************************/

void systemShutdown(void)
{   
    sleepMs(500);
    disp_sleepmode(true);
    sleepMs(1000);
    blipDown();
    sleepMs(50);
    radio_on(false); 
#if defined USE_PMU
    pmu_shutdown();
#else
    esp_deep_sleep_start();
#endif
}



/*******************************************************************************
 * TIME MANAGEMENT
 *******************************************************************************/

static bool sntp_initialized = false; 
static mutex_t time_mutex;



/******************************************************************************
 * Get time from NTP
 ******************************************************************************/

static void initialize_sntp(void)
{
    esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "pool.ntp.org");
    esp_sntp_init();
}



/*******************************************************************************
 * Set the real time clock from GPS or from SNTP (if WIFI is connected)
 *******************************************************************************/

static void set_time(time_t t) {
    struct timeval tv; 
    tv.tv_sec = t; 
    tv.tv_usec = 0;
    settimeofday(&tv, NULL);
}


void time_init() 
{
    time_mutex = mutex_create();
    set_time(0);
}


void time_update()
{    
    mutex_lock(time_mutex);
    char tz[64];
    get_str_param("TIMEZONE", tz, 64, DFL_TIMEZONE);
    setenv("TZ", tz, 1);
    tzset();
    
    if (gps_is_present() && gps_is_fixed()) {
        ESP_LOGI(TAG, "Getting time from fixed GNSS.");
        set_time(gps_get_time());
    }
    else if (wifi_isConnected() && !sntp_initialized) {
        ESP_LOGI(TAG, "Getting time over SNTP.");
        initialize_sntp(); 
        sntp_initialized = true;
    }
    else if (gps_is_present()) {
        /* if time not set by other means, use GNSS even if not in fix */
        ESP_LOGI(TAG, "Getting time from GNSS.");
        time_t t = gps_get_time();
        if (getTime() <= 1000000000 && t != 0) 
            set_time(t);
    }
    mutex_unlock(time_mutex);
}


/*************************************************************
 * Convert time-struct to calendar time.
 * Make sure we interpret it as UTC (GMT) time by setting the 
 * time zone. 
 *************************************************************/

time_t timegm(struct tm *tm)
{
    mutex_lock(time_mutex);

    int year = tm->tm_year + 1900;
    int month = tm->tm_mon + 1; 
    int day = tm->tm_mday;
    int mp = month + (month > 2 ? -3 : 9);

    year -= month <= 2;

    /* Convert civil date to days since 1970-01-01 in UTC. */
    int era = (year >= 0 ? year : year - 399) / 400;
    unsigned yoe = year - era * 400;
    unsigned doy = (153 * mp + 2) / 5 + day - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    long long days = (long long) era * 146097LL + doe - 719468LL;
    
    // Convert everything down to absolute seconds
    time_t t = (time_t)(days * 86400LL + 
                             tm->tm_hour * 3600 + 
                             tm->tm_min * 60 + 
                             tm->tm_sec);
    
    mutex_unlock(time_mutex);
    return t;
}



/*******************************************************************************
 * Get time. Return -1 if time is not set
 *******************************************************************************/

time_t getTime() {
    time_t now;
    if (gps_is_present() && gps_is_fixed()) 
        now = gps_get_time();
    else 
        time(&now);
    return now;
}




/*******************************************************************************
 * Get UTC time. Return true if time is set
 *******************************************************************************/

bool getUTC(struct tm *timeinfo)
{
    time_t now = getTime();
    if (now < 3000000)
        return false; 
    mutex_lock(time_mutex);
    gmtime_r(&now, timeinfo);
    mutex_unlock(time_mutex);
    return true; 
}

bool getLocaltime(struct tm *timeinfo)
{
    time_t now = getTime();
    if (now < 3000000)
        return false; 
    mutex_lock(time_mutex);
    localtime_r(&now, timeinfo);
    mutex_unlock(time_mutex);
    return true; 
}




/********************************************************************************
 * Time formatting
 ********************************************************************************/

char* datetime2str(char* buf, time_t time, bool local)
{
    mutex_lock(time_mutex);
    struct tm *tm = (local? localtime(&time) : gmtime(&time));
    mutex_unlock(time_mutex);
    switch (tm->tm_mon+1) {
        case  1: sprintf(buf, "Jan"); break;
        case  2: sprintf(buf, "Feb"); break;
        case  3: sprintf(buf, "Mar"); break;
        case  4: sprintf(buf, "Apr"); break;
        case  5: sprintf(buf, "May"); break;
        case  6: sprintf(buf, "Jun"); break;
        case  7: sprintf(buf, "Jul"); break;
        case  8: sprintf(buf, "Aug"); break;
        case  9: sprintf(buf, "Sep"); break;
        case 10: sprintf(buf, "Oct"); break;
        case 11: sprintf(buf, "Nov"); break;
        case 12: sprintf(buf, "Dec"); break;
        default:  sprintf(buf, "???"); ;
    }
    sprintf(buf+3, " %02u %02u:%02u %s", tm->tm_mday, 
        (uint8_t) tm->tm_hour, (uint8_t) tm->tm_min, (local? "" : " UTC"));
    return buf;
}


char* datetime2str_iso(char* buf, time_t time) 
{
    mutex_lock(time_mutex);
    struct tm *tm = gmtime(&time);
    mutex_unlock(time_mutex);
    strftime(buf, 20, "%FT%TZ", tm);
    return buf;
}


char* time2str(char* buf, time_t time, bool local)
{
    mutex_lock(time_mutex);
    struct tm *tm = (local? localtime(&time) : gmtime(&time));
    mutex_unlock(time_mutex);
    sprintf(buf, "%02u:%02u:%02u", 
      (uint8_t) tm->tm_hour, (uint8_t) tm->tm_min, (uint8_t) tm->tm_sec );
    return buf;
}


char* time2str_hm(char* buf, time_t time, bool local)
{
    mutex_lock(time_mutex);
    struct tm *tm = (local? localtime(&time) : gmtime(&time));
    mutex_unlock(time_mutex);
    sprintf(buf, "%02u:%02u", 
      (uint8_t) tm->tm_hour, (uint8_t) tm->tm_min );
    return buf;
}

 
char* date2str(char* buf, time_t time, bool local)
{
    mutex_lock(time_mutex);
    struct tm *tm = (local? localtime(&time) : gmtime(&time));
    mutex_unlock(time_mutex);
    sprintf(buf, "%02hu-%02hu-%4hu", (uint8_t) tm->tm_mday, (uint8_t) tm->tm_mon+1, (uint16_t) tm->tm_year+1900);
    return buf;
}




/********************************************************************************
 * Set loglevels from flash config
 ********************************************************************************/

/* 
 * Managed log-tags. If you want to control logging of a component, add
 * its tag(s) to this list.
 */

static char* logtags[] = {
#if defined(ARCTIC4_UHF)   
    "system", "main", "wifi", "wifix", "config", "httpd", "shell", "tracker",
    "esp-tls", "radio", "ui", "gps", "digi", "igate", "tcp-cli", "trackstore", 
    "tracklog", "mbedtls", "rest", "adc", "httpd_txrx", "httpd_uri", "httpd_parse", 
    "gptimer", "lora", "lora-aprs", "spi", "tcpserver", "monitor", "cert", "messaging"
#else
    "system", "main", "wifi", "wifix", "config", "httpd", "shell", "tracker",
    "esp-tls", "radio", "ui", "afsk-rx", "hdlc-enc", "hdlc-dec", "gps", "digi", "igate",
    "tcp-cli", "trackstore", "tracklog", "mbedtls", "rest", "adc", "httpd_txrx", 
    "httpd_uri", "httpd_parse", "gptimer", "tcpserver", "monitor", "cert", "messaging"
#endif
};
#define NLOGTAGS (sizeof(logtags) / sizeof(logtags[0]))

    

uint8_t lglv_dfl = ESP_LOG_NONE;



static char* paramName(char* buf, char* param, int max) {
    snprintf(buf, max, "LGLV.%s", param);
    buf[max-1] = '\0';
    return buf;
}


void print_logtags() {
    int nchars = 0; 
    for (size_t i = 0; i < NLOGTAGS; i++) {
        nchars += printf("%s", logtags[i]);
        if (nchars >= 78 || i>=NLOGTAGS-1) {
            printf("\n"); 
            nchars=0;
        }
        else 
            nchars += printf(", ");
    }
}


/* 
 * Restore loglevel for tag, from NVS
 */
void logLevel_restore(char* param, esp_log_level_t dfl) {
    char buf[16];
    paramName(buf, param, 16); 
    esp_log_level_t lvl = get_byte_param(buf, dfl);
    ESP_LOGD(TAG, "Restore log level for %s = %s", param, loglevel2str(lvl));
    esp_log_level_set(param, lvl);
}


/*
 * Set loglevel for tag and store it in NVS
 */
void logLevel_set(char* param, uint8_t level) {
    char buf[16];   
    paramName(buf, param, 16); 
    set_byte_param(buf, level); 
    esp_log_level_set(param, level);
}


/*
 * Get loglevel setting for tag, from NVS. 
 * If not set, return default.
 */
int logLevel_get(char* param) {
    char buf[16];  
    paramName(buf, param, 16); 
    return get_byte_param(buf, lglv_dfl);
}


/*
 * Remove loglevel setting for tag, in NVS. 
 */
void logLevel_delete(char* param) {
    char buf[16];  
    paramName(buf, param,16); 
    delete_param(buf); 
    esp_log_level_set(param, lglv_dfl);
}



void logLevel_init() {
    lglv_dfl = get_byte_param("LGLV.ALL", ESP_LOG_WARN) ; 
    esp_log_level_set("*", lglv_dfl);
    
    for (size_t i = 0; i < NLOGTAGS; i++)
        logLevel_restore(logtags[i], lglv_dfl);
}


bool logLevel_hasTag(char* tag) {
    if (strcmp(tag, "*") == 0)
        return true;
    for (size_t i = 0; i < NLOGTAGS; i++)
        if (strcmp(tag, logtags[i]) == 0)
            return true;
    return false; 
}




/********************************************************************************
 * Convert log level to string
 *******************************************************************************/

char* loglevel2str(esp_log_level_t lvl) {
    switch (lvl) {
        case ESP_LOG_NONE: return "NONE"; 
        case ESP_LOG_ERROR: return "ERROR";     
        case ESP_LOG_WARN: return "WARN";   
        case ESP_LOG_INFO: return "INFO";     
        case ESP_LOG_DEBUG: return "DEBUG";     
        case ESP_LOG_VERBOSE: return "VERBOSE";
        case ESP_LOG_MAX: return "MAX"; 
    }
    return "UNKNOWN";
}



/********************************************************************************
 * Convert string to log level
 ********************************************************************************/

esp_log_level_t str2loglevel(char* str) 
{
    if (strcasecmp(str, "NONE")==0) return ESP_LOG_NONE; 
    else if (strcasecmp(str, "ERROR")==0) return ESP_LOG_ERROR;
    else if (strcasecmp(str, "WARN")==0) return ESP_LOG_WARN;
    else if (strcasecmp(str, "INFO")==0) return ESP_LOG_INFO;
    else if (strcasecmp(str, "DEBUG")==0) return ESP_LOG_DEBUG;
    else if (strcasecmp(str, "VERBOSE")==0) return ESP_LOG_VERBOSE;    
    else if (strcasecmp(str, "MAX")==0) return ESP_LOG_MAX;
    ESP_LOGW(TAG, "No corresponding log level for string '%s'", str);
    return ESP_LOG_NONE;
}


int __characters = 0;

/****************************************************************************
 * read line from serial input 
 * Typing ctrl-C will immediately return false
 ****************************************************************************/

bool readline(uart_port_t cbp, char* buf, const uint16_t max) 
{
  char x, xx;
  uint16_t i=0; 
  __characters = 0;
  
  for (i=0; i<max-1; i++) {
    uart_read_bytes(cbp, (uint8_t*) &x, 1, portMAX_DELAY);     
    if (x == 0x03)     /* CTRL-C */
      return false;
    if (x == '\r') {
      /* Get LINEFEED */
      uart_read_bytes(cbp, (uint8_t*) &xx, 1, portMAX_DELAY);
      break; 
    }
    if (x == '\n')
      break;
    buf[i]=x;
  }
  buf[i] = '\0';
  __characters = i;
  return true;
}



bool freadline(FILE* f, char* buf, const uint16_t max) 
{
  char x;
  uint16_t i=0; 
  
  for (i=0; i<max-1; i++) {
    x = fgetc(f);     
    if (x == 0x03)     /* CTRL-C */
      return false;
    if (x == '\r') {
      /* Get LINEFEED */
      fgetc(f);
      break; 
    }
    if (x == '\n')
      break;
    buf[i]=x;
  }
  buf[i] = '\0';
  return true;
}




/****************************************************************************
 * split input string into tokens - returns number of tokens found
 *
 * ARGUMENTS: 
 *   buf       - text buffer to tokenize
 *   tokens    - array in which to store pointers to tokens
 *   maxtokens - maximum number of tokens to scan for
 *   delim     - characters which can be used as delimiters between tokens
 *   merge     - if true, merge empty tokens
 ****************************************************************************/
 
uint8_t tokenize(char* buf, char* tokens[], uint8_t maxtokens, char *delim, bool merge)
{ 
     uint8_t ntokens = 0;
     while (ntokens<maxtokens)
     {    
        tokens[ntokens] = strsep(&buf, delim);
        if ( buf == NULL)
            break;
        if (!merge || *tokens[ntokens] != '\0') 
            ntokens++;
     }
     return (merge && *tokens[ntokens] == '\0' ? ntokens : ntokens+1);
}
