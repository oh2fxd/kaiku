/* 
 * Copyright (C) 2026 Øyvind Hanssen, LA7ECA
 * 
 * Arctic Tracker - REST API implementation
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


#include "defines.h"
#include <string.h>
#include <stdio.h>
#include <fcntl.h>
#include "esp_http_server.h"
#include "esp_system.h"
#include "esp_log.h"
#include "cJSON.h"
#include "system.h"
#include "networking.h"
#include "config.h"
#include "esp_flash.h"
#include "restapi.h"
#include "aprs.h"
#include "digipeater.h"
#include "igate.h"
#include "tracker.h"
#include "tracklogger.h"
#include "encryption.h"
#include "gui.h"
#include "stations.h"
#include "gps.h"
#include "radio.h"
#include "settings_validate.h"

#define JSON_FLOAT(root, id) ((float) JSON_GETITEM(root, id, double, 0))

/* Radio settings handled by components/aprs/cmd_aprs.c */
extern void hdl_txlow(bool on);


#define TAG "rest"

static bool validate_settings(httpd_req_t *req, cJSON *root, settings_group_t group)
{
    char error[96];
    if (!settings_validate(root, group, AP_MAX_ALTERNATIVES, error, sizeof(error))) {
        cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, error);
        return false;
    }
    config_clear_error();
    return true;
}

static esp_err_t settings_saved(httpd_req_t *req, cJSON *root, const char *message)
{
    cJSON_Delete(root);
    commit_param();
    if (config_write_error() != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                            "Settings could not be persisted");
        return ESP_FAIL;
    }
    return httpd_resp_sendstr(req, message);
}



/******************************************************************
 *  GET handler for system status info 
 ******************************************************************/

static esp_err_t system_info_handler(httpd_req_t *req)
{
    char buf[32];
    rest_cors_enable(req); 
    httpd_resp_set_type(req, "application/json");
    CHECK_AUTH(req);
     
    uint32_t size_flash;
    esp_flash_get_size(NULL, &size_flash);
   
    cJSON *root = cJSON_CreateObject();
    cJSON_AddNumberToObject(root, "heap", esp_get_free_heap_size());
    cJSON_AddNumberToObject(root, "flash", size_flash );
    cJSON_AddNumberToObject(root, "sizefs", fatfs_size() );
    cJSON_AddNumberToObject(root, "freefs", fatfs_free() );
    cJSON_AddStringToObject(root, "ap", wifi_getConnectedAp(buf));
    cJSON_AddStringToObject(root, "ipaddr", wifi_getIpAddr(buf));
    cJSON_AddBoolToObject(root, "softap", wifi_softAp_isEnabled());
    
    int16_t vbatt = batt_voltage();
    int16_t pbatt = batt_percent();
    sprintf(buf, "%1.02f", ((double) vbatt) / 1000);
    cJSON_AddStringToObject(root, "vbatt",  buf);       
    cJSON_AddNumberToObject(root, "vpercent", pbatt);    
    cJSON_AddBoolToObject(root, "charging", batt_charge());
    
    uint8_t mac[6];
    ESP_ERROR_CHECK(esp_wifi_get_mac(WIFI_IF_STA, mac));
    sprintf(buf, "%s", mac2str(mac));
    cJSON_AddStringToObject(root, "macaddr", buf);
    
    char st1[16]; 
    char st2[16];
    batt_status(st1, st2);
    sprintf(buf, "%s %s", st1, st2);
    cJSON_AddStringToObject(root, "battstatus", buf);
    cJSON_AddStringToObject(root, "device", DEVICE_STRING);
    cJSON_AddStringToObject(root, "version", VERSION_STRING);
    
    char sno[11];
    get_device_serial(sno, 11);
    cJSON_AddStringToObject(root, "serialno", sno);
    
    return rest_JSON_send(req, root);
}



/******************************************************************
 *  GET handler for setting related to APRS tracking
 ******************************************************************/

static esp_err_t aprs_get_handler(httpd_req_t *req)
{
    char buf[70];
    rest_cors_enable(req); 
    httpd_resp_set_type(req, "application/json");
    CHECK_AUTH(req);
    
    cJSON *root = cJSON_CreateObject();
    get_str_param("MYCALL", buf, 10, DFL_MYCALL);
    cJSON_AddStringToObject(root, "mycall", buf );
    
    get_str_param("SYMBOL", buf, 64, DFL_SYMBOL);
    cJSON_AddStringToObject(root, "symbol", buf);
    
    get_str_param("DIGIPATH", buf, sizeof(buf), DFL_DIGIPATH);
    cJSON_AddStringToObject(root, "path", buf );
    
    get_str_param("REP.COMMENT", buf, 64, DFL_REP_COMMENT);
    cJSON_AddStringToObject(root, "comment", buf);
    
    /* Static position (the same binary param the "pos" shell command sets).
     * 0/0 means "not configured". */
    {
        latlong_t pos;
        if (get_bin_param("pos", &pos, sizeof(latlong_t), NULL) == 0) {
            pos.latitude = 0;
            pos.longitude = 0;
        }
        cJSON_AddNumberToObject(root, "poslat", pos.latitude);
        cJSON_AddNumberToObject(root, "poslon", pos.longitude);
    }
    
    cJSON_AddNumberToObject(root, "maxpause",  get_u16_param("MAXPAUSE", DFL_MAXPAUSE) );
    cJSON_AddNumberToObject(root, "minpause",  get_byte_param("MINPAUSE", DFL_MINPAUSE) );
    cJSON_AddNumberToObject(root, "mindist",   get_byte_param("MINDIST", DFL_MINDIST));
    cJSON_AddNumberToObject(root, "repeat",    get_byte_param("REPEAT", DFL_REPEAT));
    cJSON_AddNumberToObject(root, "turnlimit", get_u16_param("TURNLIMIT", DFL_TURNLIMIT));
   
    cJSON_AddNumberToObject(root, "crypto",  GET_BOOL_PARAM("CRYPTO.on", DFL_CRYPTO_ON) );
    cJSON_AddBoolToObject(root, "timestamp", GET_BOOL_PARAM("TIMESTAMP.on", DFL_TIMESTAMP_ON));
    cJSON_AddBoolToObject(root, "compress",  GET_BOOL_PARAM("COMPRESS.on", DFL_COMPRESS_ON));
    cJSON_AddBoolToObject(root, "altitude",  GET_BOOL_PARAM("ALTITUDE.on", DFL_ALTITUDE_ON));
    cJSON_AddBoolToObject(root, "extraturn", GET_BOOL_PARAM("EXTRATURN.on", DFL_EXTRATURN_ON));
   
#if defined(ARCTIC4_UHF)
    cJSON_AddNumberToObject(root, "lora_sf",     get_byte_param("LORA_SF", DFL_LORA_SF));
    cJSON_AddNumberToObject(root, "lora_cr",     get_byte_param("LORA_CR", DFL_LORA_CR));
    cJSON_AddNumberToObject(root, "lora_alt_sf", get_byte_param("LORA_ALT_SF", DFL_LORA_ALT_SF));
    cJSON_AddNumberToObject(root, "lora_alt_cr", get_byte_param("LORA_ALT_CR", DFL_LORA_ALT_CR));
    
    cJSON_AddNumberToObject(root, "txpower",   get_byte_param("TXPOWER", DFL_TXPOWER));
    cJSON_AddNumberToObject(root, "freq",      get_i32_param("FREQ", DFL_FREQ));
#else
    cJSON_AddNumberToObject(root, "txfreq",    get_i32_param("TXFREQ", DFL_TXFREQ));
    cJSON_AddNumberToObject(root, "rxfreq",    get_i32_param("RXFREQ", DFL_RXFREQ));
    cJSON_AddBoolToObject(root,   "txlow",     GET_BOOL_PARAM("TXLOW.on", DFL_TXLOW_ON));
#endif
    
    return rest_JSON_send(req, root);
}



/******************************************************************
 *  PUT handler for setting related to APRS tracking
 ******************************************************************/
extern void hdl_lora_sfcr(uint8_t sfcr);
extern void hdl_freq(int32_t f);
extern void hdl_txpower(uint8_t po);

static esp_err_t aprs_put_handler(httpd_req_t *req) 
{
    char buf[70];
    ESP_LOGI(TAG, "aprs_put_handler");
    cJSON *root;   
    rest_cors_enable(req); 
    CHECK_JSON_INPUT(req, root);
#if defined(ARCTIC4_UHF)
    if (!validate_settings(req, root, SETTINGS_APRS_LORA)) return ESP_FAIL;
#else
    if (!validate_settings(req, root, SETTINGS_APRS_VHF)) return ESP_FAIL;
#endif
    
    strncpy(buf, JSON_STR(root, "mycall"), sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    strupr(buf);
    set_str_param("MYCALL",  buf);
    
    strncpy(buf, JSON_STR(root, "path"), sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    strupr(buf);
    set_str_param("DIGIPATH", buf);
    
    set_str_param("SYMBOL",   JSON_STR(root, "symbol"));
    /* Remember the pair for the profile that is active right now. */
    profile_identity_sync();
    set_str_param("REP.COMMENT",  JSON_STR(root, "comment"));
    /* Static position: apply immediately so distance/bearing on the RX
     * splash works without a reboot. 0/0 clears it. */
    {
        latlong_t pos;
        pos.latitude  = JSON_FLOAT(root, "poslat");
        pos.longitude = JSON_FLOAT(root, "poslon");
        if (pos.latitude != 0 || pos.longitude != 0) {
            set_bin_param("pos", &pos, sizeof(latlong_t));
            gps_getstored();
        }
        else {
            delete_param("pos");
            gps_getstored();
        }
    }
    
    set_u16_param("MAXPAUSE", JSON_U16(root, "maxpause"));
    set_byte_param("MINPAUSE", JSON_BYTE(root, "minpause"));
    set_byte_param("MINDIST",  JSON_BYTE(root, "mindist"));
    set_byte_param("REPEAT",   JSON_BYTE(root, "repeat"));
    
    set_byte_param("CRYPTO.on",    JSON_BOOL(root, "crypto"));
    set_byte_param("TIMESTAMP.on", JSON_BOOL(root, "timestamp"));
    set_byte_param("COMPRESS.on",  JSON_BOOL(root, "compress"));
    set_byte_param("ALTITUDE.on",  JSON_BOOL(root, "altitude"));
    set_byte_param("EXTRATURN.on", JSON_BOOL(root, "extraturn"));
    set_u16_param ("TURNLIMIT",    JSON_U16(root,  "turnlimit"));
    
#if defined(ARCTIC4_UHF)
    set_byte_param("LORA_SF",     JSON_BYTE(root, "lora_sf"));
    set_byte_param("LORA_CR",     JSON_BYTE(root, "lora_cr"));  
    set_byte_param("LORA_ALT_SF", JSON_BYTE(root, "lora_alt_sf"));
    set_byte_param("LORA_ALT_CR", JSON_BYTE(root, "lora_alt_cr"));  
    set_byte_param("TXPOWER", JSON_BYTE(root, "txpower")); 
    set_i32_param("FREQ",     JSON_INT(root, "freq"));
    
    hdl_lora_sfcr(0);
    hdl_freq(0);
    hdl_txpower(0);
#else
    set_i32_param("TXFREQ",    JSON_INT(root, "txfreq"));
    set_i32_param("RXFREQ",    JSON_INT(root, "rxfreq"));
    set_byte_param("TXLOW.on", JSON_BOOL(root, "txlow"));
    bool tuned = radio_setFreq(JSON_INT(root, "txfreq"), JSON_INT(root, "rxfreq"));
    hdl_txlow(JSON_BOOL(root, "txlow"));
    if (!tuned && radio_is_on()) {
        cJSON_Delete(root);
        commit_param();
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                            "Settings saved, but radio tuning failed");
        return ESP_FAIL;
    }
#endif
    
    return settings_saved(req, root, "APRS settings saved");
}



/******************************************************************
 *  GET handler for setting related to digipeater/igate 
 ******************************************************************/

static esp_err_t digi_get_handler(httpd_req_t *req)
{
    char buf[64];
    rest_cors_enable(req); 
    httpd_resp_set_type(req, "application/json");
    CHECK_AUTH(req);
    
    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "digiOn", GET_BOOL_PARAM("DIGIPEATER.on", DFL_DIGIPEATER_ON));
    cJSON_AddBoolToObject(root, "wide1", GET_BOOL_PARAM("DIGI.WIDE1.on", DFL_DIGI_WIDE1_ON));
    cJSON_AddBoolToObject(root, "wide2", GET_BOOL_PARAM("DIGI.WIDE2.on", DFL_DIGI_WIDE2_ON));
    cJSON_AddBoolToObject(root, "sar", GET_BOOL_PARAM("DIGI.SAR.on", DFL_DIGI_SAR_ON));
    cJSON_AddBoolToObject(root, "igateOn", GET_BOOL_PARAM("IGATE.on", DFL_IGATE_ON));
    cJSON_AddBoolToObject(root, "igtrackOn", GET_BOOL_PARAM("IGATE.TRACK.on", DFL_IGATE_TRACK_ON));
    cJSON_AddNumberToObject(root, "igateBeacon", get_u16_param("IGATE.BEACON", DFL_IGATE_BEACON));
    cJSON_AddNumberToObject(root, "port", get_u16_param("IGATE.PORT", DFL_IGATE_PORT));
    cJSON_AddNumberToObject(root, "passcode", get_u16_param("IGATE.PASS", 0));
     
    get_str_param("IGATE.HOST", buf, 64, DFL_IGATE_HOST);
    cJSON_AddStringToObject(root, "server", buf);
    
    get_str_param("IGATE.USER", buf, 32, DFL_IGATE_USER);
    cJSON_AddStringToObject(root, "user", buf);
    
    get_str_param("IGATE.FILTER", buf, 32, DFL_IGATE_FILTER);
    cJSON_AddStringToObject(root, "filter", buf);

#if defined(ARCTIC4_UHF)
    cJSON_AddBoolToObject(root, "dualOn", GET_BOOL_PARAM("LORA_ALT.on", DFL_LORA_ALT_ON));
    cJSON_AddBoolToObject(root, "digimeta", GET_BOOL_PARAM("DIGI.META.on", DFL_DIGI_META_ON));
#endif
    return rest_JSON_send(req, root);
}



/******************************************************************
 *  PUT handler for setting related to digipeater/igate 
 ******************************************************************/

static esp_err_t digi_put_handler(httpd_req_t *req) 
{
    cJSON *root;    
    rest_cors_enable(req); 
    CHECK_JSON_INPUT(req, root);
#if defined(ARCTIC4_UHF)
    if (!validate_settings(req, root, SETTINGS_DIGI_LORA)) return ESP_FAIL;
#else
    if (!validate_settings(req, root, SETTINGS_DIGI_VHF)) return ESP_FAIL;
#endif

    set_byte_param("DIGI.WIDE1.on", JSON_BOOL(root, "wide1"));
    set_byte_param("DIGI.WIDE2.on", JSON_BOOL(root, "wide2"));
    set_byte_param("DIGI.SAR.on",   JSON_BOOL(root, "sar"));
    set_u16_param("IGATE.PORT",     JSON_U16(root, "port"));
    set_u16_param("IGATE.PASS",     JSON_U16(root, "passcode"));
    set_str_param("IGATE.HOST",     JSON_STR(root, "server"));
    set_str_param("IGATE.USER",     JSON_STR(root, "user"));
    set_str_param("IGATE.FILTER",   JSON_STR(root, "filter"));
    
#if defined(ARCTIC4_UHF)   
    bool dualOn = JSON_BOOL(root, "dualOn");
    set_byte_param("LORA_ALT.on", dualOn);
    set_byte_param("DIGI.META.on",  JSON_BOOL(root, "digimeta"));
#endif
    bool igtrackOn = JSON_BOOL(root, "igtrackOn");
    set_byte_param("IGATE.TRACK.on", igtrackOn);
    set_u16_param("IGATE.BEACON", JSON_U16(root, "igateBeacon"));
    
    bool digiOn = JSON_BOOL(root, "digiOn");
    set_byte_param("DIGIPEATER.on", digiOn);
    digipeater_activate(digiOn);
    
    if (JSON_BOOL(root, "igateOn"))
        hdl_igate(true);
    else
        hdl_tracker(true);

    return settings_saved(req, root, "Digipeater/iGate settings saved");
}




/******************************************************************
 *  GET handler for setting related to WIFI 
 ******************************************************************/

static esp_err_t wifi_get_handler(httpd_req_t *req) 
{
    char buf[64];
    rest_cors_enable(req); 
    httpd_resp_set_type(req, "application/json");
    CHECK_AUTH(req);
    
    cJSON *root = cJSON_CreateObject();
    strcpy(buf, default_ssid);
    cJSON_AddStringToObject(root, "apssid", buf);
    
    
    /* Don't show the server key */
    cJSON_AddStringToObject(root, "key", "");
    /* Don't show the API key */
    cJSON_AddStringToObject(root, "apikey", "");
    /* Don't show the crypto key */
    cJSON_AddStringToObject(root, "cryptokey", "");
    
    
    /* Show if keys are set or not */
    bool kset = false;
    get_str_param("TRKLOG.KEY", buf, 64, DFL_TRKLOG_KEY);
    kset = (strlen(buf) > 3 && strncmp(buf, "12345678", 8) != 0);
    cJSON_AddBoolToObject(root, "serverkey_set", kset); 
    
    cJSON_AddBoolToObject(root, "apikey_set", true);
        
    get_str_param("CRYPTO.KEY", buf, 64, DFL_CRYPTO_KEY);
    kset = (strlen(buf) > 3 && strncmp(buf, "12345678", 8) != 0);
    cJSON_AddBoolToObject(root, "cryptokey_set", kset); 
    
    
    for (int i = 0; i < AP_MAX_ALTERNATIVES; i++) {
        wifiAp_t ap = {0};
        char field[16];
        wifi_getApAlt(i, &ap);
        snprintf(field, sizeof(field), "ap_%d_ssid", i);
        cJSON_AddStringToObject(root, field, ap.ssid);
    }

    return rest_JSON_send(req, root);
}




/******************************************************************
 *  PUT handler for setting keys or stuff related to WIFI
 ******************************************************************/

static esp_err_t wifi_put_handler(httpd_req_t *req) 
{
    cJSON *root;  
    rest_cors_enable(req);
    CHECK_JSON_INPUT(req, root);
    if (!validate_settings(req, root, SETTINGS_WIFI)) return ESP_FAIL;
 
    const char *api_key = JSON_STR(root, "apikey");
    if (*api_key && !rest_valid_api_key(api_key)) {
        cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, REST_API_KEY_RULE);
        return ESP_FAIL;
    }

    const char *softap_password = JSON_STR(root, "appass");
    if (*softap_password)
        set_str_param("SOFTAP.AUTH", softap_password);
        
    if (strlen(JSON_STR(root, "key"))>3)
        set_str_param ("TRKLOG.KEY", JSON_STR(root, "key"));
        
    /* API key is updated if it is non-empty */
    if (*api_key)
        set_str_param("API.KEY", api_key);
    
    /* Crypto key is updated if it is non-empty */
    if (strlen(JSON_STR(root, "cryptokey"))>3)
        set_str_param("CRYPTO.KEY", JSON_STR(root, "cryptokey"));
    
    for (int i = 0; i < AP_MAX_ALTERNATIVES; i++) {
        char field[16];
        snprintf(field, sizeof(field), "ap_%d_ssid", i);
        const char *ssid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, field));
        if (ssid == NULL)
            continue;

        wifiAp_t ap = {0};
        bool exists = wifi_getApAlt(i, &ap);
        if (!*ssid) {
            if (exists)
                wifi_deleteApAlt(i);
            continue;
        }

        bool same_ssid = exists && strcmp(ssid, ap.ssid) == 0;
        snprintf(ap.ssid, sizeof(ap.ssid), "%s", ssid);
        snprintf(field, sizeof(field), "ap_%d_pw", i);
        const cJSON *password_field = cJSON_GetObjectItemCaseSensitive(root, field);
        const char *password = cJSON_GetStringValue(password_field);
        if (password && *password)
            snprintf(ap.passwd, sizeof(ap.passwd), "%s", password);
        else if (!same_ssid || cJSON_IsNull(password_field))
            ap.passwd[0] = '\0';
        if (!same_ssid || (password && *password) || cJSON_IsNull(password_field))
            wifi_setApAlt(i, &ap);
    }

    esp_err_t result = settings_saved(req, root, "WiFi/key settings saved");
    sec_init();
    return result;
}    
    
    
    
/******************************************************************
 *  GET handler for setting related to track logging
 ******************************************************************/

static esp_err_t misc_get_handler(httpd_req_t *req)
{
    char buf[256];
    rest_cors_enable(req); 
    httpd_resp_set_type(req, "application/json");
    CHECK_AUTH(req);
    
    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "trklog_on", GET_BOOL_PARAM("TRKLOG.on", DFL_TRKLOG_ON));
    cJSON_AddBoolToObject(root, "trkpost_on", GET_BOOL_PARAM("TRKLOG.POST.on", DFL_TRKLOG_POST_ON));
    cJSON_AddNumberToObject(root, "interv", get_byte_param("TRKLOG.INT", DFL_TRKLOG_INT));
    cJSON_AddNumberToObject(root, "ttl", get_byte_param("TRKLOG.TTL", DFL_TRKLOG_TTL));

    get_str_param("TRKLOG.URL", buf, 64, DFL_TRKLOG_URL);
    cJSON_AddStringToObject(root, "url", buf);

    get_str_param("FW.URL", buf, 256, "");
    cJSON_AddStringToObject(root, "fwurl", buf);
    
    get_str_param("FW.WEBAPP.URL", buf, 256, "");
    cJSON_AddStringToObject(root, "fwwurl", buf);
    
    return rest_JSON_send(req, root);
}



/******************************************************************
 *   PUT handler for setting related to track logging
 ******************************************************************/

static esp_err_t misc_put_handler(httpd_req_t *req)
{
    cJSON *root;    
    rest_cors_enable(req); 
    CHECK_JSON_INPUT(req, root);
    if (!validate_settings(req, root, SETTINGS_MISC)) return ESP_FAIL;

    
    set_byte_param("TRKLOG.on", JSON_BOOL(root, "trklog_on"));
    if (GET_BOOL_PARAM("TRKLOG.on", DFL_TRKLOG_ON))
        tracklog_on();
    else
        tracklog_off();
    
    set_byte_param("TRKLOG.POST.on", JSON_BOOL(root, "trkpost_on"));
    if (GET_BOOL_PARAM("TRKLOG.POST.on", DFL_TRKLOG_POST_ON))
        tracklog_post_start();
    else
        tracklog_post_stop();
        
    set_byte_param("TRKLOG.INT", JSON_BYTE(root, "interv"));
    set_byte_param("TRKLOG.TTL", JSON_BYTE(root, "ttl"));
    set_str_param ("TRKLOG.URL", JSON_STR(root, "url"));

    
    set_str_param("FW.URL",      JSON_STR(root,   "fwurl"));
    set_str_param("FW.WEBAPP.URL", JSON_STR(root, "fwwurl"));
    
    return settings_saved(req, root, "Misc settings saved");
} 



/******************************************************************
 *   GET handler for recent received packets (RX history)
 *
 *   "stations" is the heard-station list (one row per callsign,
 *   newest first, persisted on the storage partition). "frames" is
 *   the raw ring buffer of the last received frames.
 ******************************************************************/

static esp_err_t rxhist_handler(httpd_req_t *req) {   
    rest_cors_enable(req);
    CHECK_AUTH(req);
  
    cJSON *root = cJSON_CreateObject();

    /* Static, not stack: two of these arrays are larger than the HTTP task
     * stack. The server serialises handler calls, so this is safe. */
    static station_rec_t st[STATIONS_MAX];
    int ns = stations_get(st, STATIONS_MAX);
    bool fixed = gps_is_fixed();
    posdata_t own;
    if (fixed)
        own = *gps_get_pos();

    cJSON *stations = cJSON_AddArrayToObject(root, "stations");
    for (int i = 0; i < ns; i++) {
        cJSON *obj = cJSON_CreateObject();
        cJSON_AddStringToObject(obj, "call", st[i].call);
        cJSON_AddNumberToObject(obj, "t", (double) st[i].t);
        cJSON_AddNumberToObject(obj, "rssi", st[i].rssi);
        cJSON_AddNumberToObject(obj, "count", st[i].count);
        if (st[i].has_pos) {
            posdata_t there;
            memset(&there, 0, sizeof(there));
            there.latitude = st[i].lat;
            there.longitude = st[i].lon;
            cJSON_AddNumberToObject(obj, "lat", st[i].lat);
            cJSON_AddNumberToObject(obj, "lon", st[i].lon);
            if (fixed) {
                cJSON_AddNumberToObject(obj, "dist", gps_distance(&own, &there));
                cJSON_AddNumberToObject(obj, "brg", gps_bearing(&own, &there));
            }
        }
        cJSON_AddItemToArray(stations, obj);
    }

    cJSON *frames = cJSON_AddArrayToObject(root, "frames");
    static rx_rec_t rec[RX_HIST_MAX];
    int n = rxhist_get(rec, RX_HIST_MAX);
    for (int i = 0; i < n; i++) {
        cJSON *obj = cJSON_CreateObject();
        cJSON_AddNumberToObject(obj, "t", (double) rec[i].t);
        cJSON_AddNumberToObject(obj, "rssi", rec[i].rssi);
        cJSON_AddStringToObject(obj, "frame", rec[i].frame);
        cJSON_AddItemToArray(frames, obj);
    }
    return rest_JSON_send(req, root);
}



/******************************************************************
 *   PUT handler for OTA firmware upgrade
 ******************************************************************/

static esp_err_t fwupgrade_put_handler(httpd_req_t *req) {
    cJSON *root;    
    rest_cors_enable(req); 
    CHECK_JSON_INPUT(req, root);
    
    cJSON_Delete(root);
    bool installed;
    if (firmware_upgrade(&installed) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "FW upgrade failed");
        return ESP_FAIL;
    }
    if (!installed)
        return httpd_resp_sendstr(req, "Kaiku is already current");
    httpd_resp_sendstr(req, "FW upgrade success");
    sleepMs(2000);
    esp_restart();
    return ESP_OK;
}

extern httpd_handle_t http_server;
extern esp_err_t register_file_server(httpd_handle_t *server, const char *path);


/******************************************************************
 *  Register handlers for uri/methods
 ******************************************************************/

void register_api_rest() 
{    
    REGISTER_GET("/api/info",        system_info_handler);
    REGISTER_OPTIONS("/api/info",    rest_options_handler);
    
    
    REGISTER_GET("/api/rx",          rxhist_handler);
    REGISTER_OPTIONS("/api/rx",      rest_options_handler);
    
    REGISTER_GET("/api/digi",        digi_get_handler);
    REGISTER_PUT("/api/digi",        digi_put_handler);
    REGISTER_OPTIONS("/api/digi",    rest_options_handler);

    REGISTER_GET("/api/aprs",        aprs_get_handler);
    REGISTER_PUT("/api/aprs",        aprs_put_handler);
    REGISTER_OPTIONS("/api/aprs",    rest_options_handler);    
    
    REGISTER_GET("/api/wifi",        wifi_get_handler);
    REGISTER_PUT("/api/wifi",        wifi_put_handler);
    REGISTER_OPTIONS("/api/wifi",    rest_options_handler);
    
    REGISTER_GET("/api/misc",        misc_get_handler);
    REGISTER_PUT("/api/misc",        misc_put_handler);
    REGISTER_OPTIONS("/api/misc",    rest_options_handler);
    
    REGISTER_PUT("/api/fwupgrade",    fwupgrade_put_handler);
    REGISTER_OPTIONS("/api/fwupgrade",rest_options_handler);
    
    /* Static file access */
    register_file_server(http_server, "/webapp");
}
