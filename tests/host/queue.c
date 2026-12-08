#include "host.h"
#include "freertos/queue.h"

uint8_t tokenize(char *buf, char *tokens[], uint8_t capacity, char *delimiters, bool merge)
{
    uint8_t n = 0;
    while (buf && n < capacity) {
        char *end = strpbrk(buf, delimiters);
        if (end) *end++ = '\0';
        if (!merge || *buf) tokens[n++] = buf;
        buf = end;
    }
    return n;
}

struct host_queue {
    pthread_mutex_t lock;
    pthread_cond_t readable, writable;
    unsigned size, capacity, head, count;
    unsigned char data[];
};

QueueHandle_t xQueueCreate(unsigned capacity, unsigned size)
{
    QueueHandle_t q = calloc(1, sizeof(*q) + capacity * size);
    assert(q);
    q->size = size;
    q->capacity = capacity;
    assert(pthread_mutex_init(&q->lock, NULL) == 0);
    assert(pthread_cond_init(&q->readable, NULL) == 0);
    assert(pthread_cond_init(&q->writable, NULL) == 0);
    return q;
}

int xQueueSend(QueueHandle_t q, const void *item, unsigned timeout)
{
    mutex_lock(&q->lock);
    while (q->count == q->capacity) {
        if (!timeout) { mutex_unlock(&q->lock); return 0; }
        assert(pthread_cond_wait(&q->writable, &q->lock) == 0);
    }
    memcpy(q->data + ((q->head + q->count) % q->capacity) * q->size, item, q->size);
    q->count++;
    assert(pthread_cond_signal(&q->readable) == 0);
    mutex_unlock(&q->lock);
    return pdTRUE;
}

int xQueueReceive(QueueHandle_t q, void *item, unsigned timeout)
{
    mutex_lock(&q->lock);
    while (!q->count) {
        if (!timeout) { mutex_unlock(&q->lock); return 0; }
        assert(pthread_cond_wait(&q->readable, &q->lock) == 0);
    }
    memcpy(item, q->data + q->head * q->size, q->size);
    q->head = (q->head + 1) % q->capacity;
    q->count--;
    assert(pthread_cond_signal(&q->writable) == 0);
    mutex_unlock(&q->lock);
    return pdTRUE;
}

unsigned uxQueueMessagesWaiting(QueueHandle_t q)
{
    mutex_lock(&q->lock);
    unsigned n = q->count;
    mutex_unlock(&q->lock);
    return n;
}

unsigned uxQueueSpacesAvailable(QueueHandle_t q)
{
    return q->capacity - uxQueueMessagesWaiting(q);
}
