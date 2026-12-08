#pragma once
#include "host.h"
#include "esp_log.h"
#define _NETWORKING_H_
#define INET_READ_IDLE (-2)
#define pdMS_TO_TICKS(x) (x)
typedef void *semaphore_t;
semaphore_t sem_createBin(void);
void sem_delete(semaphore_t);
void sem_up(semaphore_t);
int xSemaphoreTake(semaphore_t, unsigned);
TickType_t xTaskGetTickCount(void);
bool inet_isConnected(void);
