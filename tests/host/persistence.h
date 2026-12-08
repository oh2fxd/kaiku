#pragma once
#include "host.h"
#include "esp_err.h"
#include "esp_log.h"
#include <time.h>
#define __CONFIG_H__
#define __DEF_NMEA_H__
#define FATFS_PATH "."
typedef struct {
    float latitude, longitude, speed, altitude;
    uint16_t course;
    time_t timestamp;
} posdata_t;
esp_err_t set_bin_param(const char *, const void *, size_t);
esp_err_t commit_param(void);
int get_bin_param(const char *, void *, size_t, const void *);
typedef void *TaskHandle_t;
#define NORMALPRIO 1
#define pdMS_TO_TICKS(x) (x)
void vTaskDelay(unsigned ticks);
void sleepMs(unsigned ms);
int xTaskCreate(void (*fn)(void *), const char *, unsigned, void *, int, TaskHandle_t *);
time_t getTime(void);
