/* 
 * Copyright (C) 2026 Øyvind Hanssen, LA7ECA
 *
 * Arctic Tracker - Blocking queue for frame-buffers. 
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
#include "fbuf.h"
#include <string.h>
#include "esp_log.h"


struct fbqsw {
    int size;
    mutex_t lock;
    FBQ *mq[1];
}; 





/* 
 *  Distribution of packets through a publish and subscribe service. 
 *  Multiple receivers may subscribe and packets will be copied to each of them.
 */   


/****************************************************************************
 * Create a pub-sub service
 ****************************************************************************/

FBQSW_t* fbqsw_create(int capacity) {
    
    configASSERT(capacity > 0 && capacity <= UINT8_MAX);
    FBQSW_t* sw = calloc(1, sizeof(struct fbqsw) + sizeof(FBQ*) * (capacity-1));
    configASSERT(sw);
    sw->size = capacity;
    sw->lock = mutex_create();
    configASSERT(sw->lock);
    return sw;
}


/****************************************************************************
 * Subscribe a FBQ
 ****************************************************************************/

int fbqsw_subscribe(FBQSW_t* sw, FBQ * mq) {
    int index = -1;
    mutex_lock(sw->lock);
    for (int i = 0; i < sw->size; i++)
        if (sw->mq[i] == NULL) {
            sw->mq[i] = mq;
            index = i;
            break;
        }
    mutex_unlock(sw->lock);
    return index;
}

/****************************************************************************
 * Cancel a subscription identified by index returned from subscribe func
 ****************************************************************************/

void fbqsw_unsubscribe(FBQSW_t* sw, int index) {
    if (index < 0 || index >= sw->size)
        return;
    mutex_lock(sw->lock);
    sw->mq[index] = NULL;
    mutex_unlock(sw->lock);
}


/****************************************************************************
 * Distribute (publish) a packet to subscribers
 ****************************************************************************/

uint8_t fbqsw_publish(FBQSW_t* sw, FBUF buf) {
    uint8_t n = 0;
    mutex_lock(sw->lock);
    /* Keep the original alive until every consumer owns its reference.
     * A slow subscriber must not block the decoder or unsubscribe. */
    for (int i=0; i<sw->size; i++)
        if (sw->mq[i] != NULL) {
            FBUF ref = fbuf_newRef(&buf, SRC_DUPLICATE);
            if (fbq_try_put(sw->mq[i], ref))
                n++;
            else
                fbuf_release(&ref);
        }
    mutex_unlock(sw->lock);
    /* Preserve the caller's ownership when nobody accepted the packet. */
    if (n > 0)
        fbuf_release(&buf);
    return n;
}


/* 
 *  FBQ: QUEUE OF BUFFER-CHAINS
 */   


/*******************************************************
 *    initialise a queue
 *******************************************************/

void fbq_init(FBQ* q, const uint16_t sz)
{
    q->queue = xQueueCreate(sz, sizeof(FBUF));
    configASSERT(q->queue);
}


/**************************************************************************** 
 * Drain the current backlog without invalidating blocked producers/consumers.
 ****************************************************************************/
void fbq_clear(FBQ* q)
{
    FBUF b;
    UBaseType_t count = uxQueueMessagesWaiting(q->queue);
    while (count-- && xQueueReceive(q->queue, &b, 0) == pdTRUE)
        fbuf_release(&b);
}



/********************************************************
 *   put a buffer chain into the queue
 ********************************************************/

static bool put_with_timeout(FBQ *q, FBUF b, TickType_t timeout)
{
    return xQueueSend(q->queue, &b, timeout) == pdTRUE;
}

void fbq_put(FBQ *q, FBUF b)
{
    if (!put_with_timeout(q, b, portMAX_DELAY))
        fbuf_release(&b);
}

bool fbq_try_put(FBQ *q, FBUF b)
{
    return put_with_timeout(q, b, 0);
}



/*********************************************************
 *   get a buffer chain from the queue (block if empty)
 *********************************************************/

FBUF fbq_get(FBQ* q)
{
    FBUF x;
    BaseType_t received = xQueueReceive(q->queue, &x, portMAX_DELAY);
    configASSERT(received == pdTRUE);
    if (received != pdTRUE) fbuf_new(&x, SRC_UNKNOWN);
    return x;
}




/**********************************************************
 * put an empty buffer onto the queue. 
 **********************************************************/
 
void fbq_signal(FBQ* q, uint8_t tag)
{
   FBUF b; 
   fbuf_new(&b, tag);
   fbq_put(q, b);
}




