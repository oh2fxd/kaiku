#pragma once
/* Only platform dependencies are replaced; tests compile production sources. */
#define __DEF_SYSTEM_H__
#define _DEFINES_H_
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#define FBUF_SLOTS 2048
#define FBUF_SLOTSIZE 32
#define FBUF_STATIC_MEM
#define configASSERT assert
typedef unsigned TickType_t;
typedef unsigned UBaseType_t;
typedef int BaseType_t;
#define pdTRUE 1
#define portMAX_DELAY UINT32_MAX
typedef pthread_mutex_t portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED PTHREAD_MUTEX_INITIALIZER
#define taskENTER_CRITICAL(m) assert(pthread_mutex_lock(m) == 0)
#define taskEXIT_CRITICAL(m) assert(pthread_mutex_unlock(m) == 0)
typedef pthread_mutex_t *mutex_t;
static inline mutex_t mutex_create(void)
{
    mutex_t m = malloc(sizeof(*m));
    assert(m && pthread_mutex_init(m, NULL) == 0);
    return m;
}
#define mutex_lock taskENTER_CRITICAL
#define mutex_unlock taskEXIT_CRITICAL
uint8_t tokenize(char *buf, char *tokens[], uint8_t capacity, char *delimiters, bool merge);
