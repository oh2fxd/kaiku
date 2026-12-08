/* 
 * Copyright (C) 2026 Øyvind Hanssen, LA7ECA
 *
 * Arctic Tracker - Track logger. 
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

#include <stdio.h>
#include <stdatomic.h>
#include <inttypes.h>
#include "system.h"
#include "config.h"
#include "gps.h"
#include "trackstore.h"
#include "tracker.h"
#include "networking.h"
#include "tracklogger.h"
#include "restapi.h"


#define TAG "tracklog"


static TaskHandle_t tracklogt = NULL; 
static TaskHandle_t trackpostt = NULL; 
typedef enum { WORKER_STOPPED, WORKER_WAITING, WORKER_RUNNING } worker_state_t;
static atomic_bool log_enabled, post_enabled;
static atomic_int log_state = WORKER_STOPPED, post_state = WORKER_STOPPED;
static mutex_t post_lock;
static char statusmsg[32];
static int  posted=0;

static void tracklog(void* arg);
static void post_loop(void *arg);
static void remove_old();



/********************************************************
 *  Init tracklogger
 ********************************************************/

void tracklog_init()
{
    post_lock = mutex_create();
    configASSERT(post_lock);
    log_enabled = GET_BOOL_PARAM("TRKLOG.on", DFL_TRKLOG_ON);
    post_enabled = GET_BOOL_PARAM("TRKLOG.POST.on", DFL_TRKLOG_POST_ON);
    BaseType_t created = xTaskCreatePinnedToCore(tracklog, "Track logger", STACK_TRACKLOG,
        NULL, NORMALPRIO, &tracklogt, CORE_TRACKLOG);
    configASSERT(created == pdPASS);
    created = xTaskCreatePinnedToCore(post_loop, "Trklog POSTer", STACK_TRACKLOGPOST,
        NULL, NORMALPRIO, &trackpostt, CORE_TRACKLOGPOST);
    configASSERT(created == pdPASS);
}



/********************************************************
 *  Turn on or off tracklogger 
 ********************************************************/

void tracklog_on() {
    log_enabled = true;
    if (tracklogt) xTaskNotifyGive(tracklogt);
}


void tracklog_off() {
    log_enabled = false;
    if (tracklogt) xTaskNotifyGive(tracklogt);
}



/********************************************************
 *  short status text (for display)
 ********************************************************/

char* tracklog_status() {
    return statusmsg;
}


int tracklog_nPosted() {
    return posted;
}


/********************************************************
 *  Start or stop task for automatic posting
 ********************************************************/

void tracklog_post_start() 
{  
    post_enabled = GET_BOOL_PARAM("TRKLOG.POST.on", DFL_TRKLOG_POST_ON);
    if (trackpostt) xTaskNotifyGive(trackpostt);
}


 
void tracklog_post_stop() 
{
    post_enabled = false;
    if (trackpostt) xTaskNotifyGive(trackpostt);
}




/********************************************************
 *  Main thread of tracklogger. 
 *  It saves GPS position at the given interval. 
 ********************************************************/

static void tracklog(void* arg) {
    (void)arg;
    for (;;) {
        log_state = WORKER_STOPPED;
        while (!log_enabled) ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        log_state = WORKER_RUNNING;
        gps_on();
        while (log_enabled) {
            uint8_t interv = get_byte_param("TRKLOG.INT", DFL_TRKLOG_INT);
            if (interv == 0) interv = 10;
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(interv * 1000));
            if (!log_enabled) break;
            if (gps_is_fixed()) trackstore_put(&gps_current_pos);
            remove_old();
        }
        gps_off();
    }
}




/***********************************************************
 *  Remove old entries. 
 *  Removes the oldest entry if it is older than TRKLOG.TTL 
 *  which is the max storage time in hours. 
 ***********************************************************/

static void remove_old() {
    posentry_t entry; 
    uint32_t now = (uint32_t) getTime();
    if (now==0)
        return;
    uint32_t ttl = get_byte_param("TRKLOG.TTL", DFL_TRKLOG_TTL);
    uint32_t tdiff = ttl * 60 * 60;
    
    if (trackstore_peek(&entry) != NULL) 
        if ((entry.time + tdiff) < now) {
            ESP_LOGI(TAG, "Removing oldest entry");
            trackstore_getEnt(&entry);
        }
}


/********************************************************
 *  Send positions to server using a HTTP POST call
 *  and JSON.
 ********************************************************/

int tracklog_post() {
    if (!post_lock) return 0;
    mutex_lock(post_lock);
    char call[10];
    const int bufsize = JS_CHUNK_SIZE * JS_RECORD_SIZE + JS_HEAD + 50;
    char* buf = malloc(bufsize);
    char url[64]; 
    int len = 0, i=0;
    posentry_t *entries = malloc(sizeof(*entries) * JS_CHUNK_SIZE);
    trackstore_batch_t batch;

    /* Check malloc result */
    if (buf == NULL || entries == NULL) {
        ESP_LOGE(TAG, "Failed to allocate memory for tracklog buffer");
        goto failed;
    }

    /* If empty, just return */
    size_t count = trackstore_peek_batch(entries, JS_CHUNK_SIZE, &batch);
    if (count == 0) goto failed;
    
    /* Get settings */
    get_str_param("MYCALL", call, 10, DFL_MYCALL);
    get_str_param("TRKLOG.URL", url, 64, DFL_TRKLOG_URL);

    /* 
     * Serialise as JSON: 
     *   (call, list-of (call, time, lat, lng))
     */
    int n = snprintf(buf+len, bufsize-len, "{\"call\":\"%s\", \"pos\":[\n", call);
    if (n < 0 || n >= bufsize-len) {
        ESP_LOGE(TAG, "Buffer overflow in tracklog_post header");
        goto failed;
    }
    len += n;
    for (i = 0; i < count; i++) {
        posentry_t pd = entries[i];
        n = snprintf(buf+len, bufsize-len,
                     "%s{\"time\":%" PRIu32 ", \"lat\":%" PRIu32 ", \"lng\":%" PRIu32 "}",
                     i ? ",\n" : "", pd.time, pd.lat, pd.lng);
        if (n < 0 || n >= bufsize-len) {
            ESP_LOGE(TAG, "Buffer overflow in tracklog_post record");
            goto failed;
        }
        len += n;
    }
    n = snprintf(buf+len, bufsize-len, "]}");
    if (n >= 0 && n < bufsize-len) {
        len += n;
    } else goto failed;
    
    
    
    /* Post it */
    {
        int status = rest_post(url, "arctic", buf, len, "TRKLOG.KEY");
        if (status == 200 && trackstore_ack_batch(&batch)) {
            ESP_LOGI(TAG, "Posted track-log (%d bytes/%d entries) to %s", len, i, url);
            sprintf(statusmsg, "Posted %d reports OK", i);
            posted += i;
            free(entries);
            free(buf);
            mutex_unlock(post_lock);
            return i;
        }
        else {
            ESP_LOGW(TAG, "Post of track-log failed. Status=%d", status);
            sprintf(statusmsg, "Post failed. code=%d", status);
        }
    }
failed:
    free(entries);
    free(buf);
    mutex_unlock(post_lock);
    return 0;
}




/*********************************************************
 * Thread that posts tracklog items
 *********************************************************/

static void post_loop(void *arg)
{       
    (void)arg;
    for (;;) {
        post_state = WORKER_STOPPED;
        while (!post_enabled) ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        post_state = WORKER_WAITING;
        if (!wifi_isConnected()) {
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
            continue;
        }
        post_state = WORKER_RUNNING;
        int n = tracklog_post();
        post_state = WORKER_WAITING;
        if (post_enabled)
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000 * (n == 0 ? 240 : n < 24 ? 90 : 20)));
    }
}
