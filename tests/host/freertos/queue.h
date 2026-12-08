#pragma once
typedef struct host_queue *QueueHandle_t;
QueueHandle_t xQueueCreate(unsigned count, unsigned size);
int xQueueSend(QueueHandle_t q, const void *item, unsigned timeout);
int xQueueReceive(QueueHandle_t q, void *item, unsigned timeout);
unsigned uxQueueMessagesWaiting(QueueHandle_t q);
unsigned uxQueueSpacesAvailable(QueueHandle_t q);
