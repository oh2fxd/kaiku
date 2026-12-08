/* 
 * Copyright (C) 2026 Øyvind Hanssen, LA7ECA
 *
 * Arctic Tracker - Buffers for frames of data. 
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



/********************************************************************
 * Storage for packet buffer chains. Works as a kind of memory pool.
 * For each buffer slot we have 
 *    - reference count.
 *    - Length of content in bytes
 *    - Index of next buffer in chain (NILPTR if this is the last)
 *    - Storage for actual content
 *
 *********************************************************************/



typedef struct _slot {
   uint16_t  refcnt;
   uint8_t   length; 
   fbindex_t next; 
   char      buf[FBUF_SLOTSIZE]; 
} fbslot_t; 



#if defined(FBUF_STATIC_MEM)
static fbslot_t _pool[FBUF_SLOTS]; 
#else
fbslot_t *_pool; 
#endif



static fbindex_t _free_slots = FBUF_SLOTS; 
static portMUX_TYPE pool_lock = portMUX_INITIALIZER_UNLOCKED;

static void(*memFullError)(void) = NULL;

static fbindex_t _fbuf_newslot (void);
static void _fbuf_releaseslot(fbindex_t i);


char* fbuf_showtag(char* buf, FBUF *b) {
    switch (b->tag) {
        case SRC_RX: strcpy(buf, "RX"); break;
        case SRC_TX: strcpy(buf, "TX"); break;
        case SRC_TRACKER:
        case SRC_TRACKER_ALT: strcpy(buf, "TRACKER"); break;
        case SRC_DIGIPEATER: strcpy(buf, "DIGIPEATER"); break;
        case SRC_IGATE: strcpy(buf, "IGATE"); break;
        case SRC_USER: strcpy(buf, "USER"); break;
        case SRC_BLE: strcpy(buf, "BLE"); break;
        case SRC_SYSTEM: strcpy(buf, "SYSTEM"); break;
        default: strcpy(buf, "UNKNOWN");
    }
    return buf;
}


fbindex_t fbuf_freeSlots()
{
    taskENTER_CRITICAL(&pool_lock);
    fbindex_t n = _free_slots;
    taskEXIT_CRITICAL(&pool_lock);
    return n;
}

fbindex_t fbuf_usedSlots()
   { return FBUF_SLOTS - fbuf_freeSlots(); }
   
uint32_t fbuf_freeMem()
   { return (uint32_t) fbuf_freeSlots() * FBUF_SLOTSIZE; }
   
   
   
/*
 * Note: We assume that FBUF objects are not shared between 
 * ISRs/threads. 
 * 
 * We also assume that FBUF objects are not accessed from interrupt handlers. 
 * Slot ownership is protected across cores. Published/shared chains are
 * immutable; each reader owns its own cursor. Connect/insert copy data
 * instead of splitting links underneath other readers.
 */


void fbuf_errorHandler( void(*f)(void) ) 
  { memFullError = f; }




/******************************************************
    Internal: Allocate a new buffer slot 
 ******************************************************/
 
static fbindex_t _fbuf_newslot ()
{
    taskENTER_CRITICAL(&pool_lock);
    fbindex_t i;
    for (i=0; i<FBUF_SLOTS; i++)
       if (_pool[i].refcnt == 0) 
       {
           _pool[i].refcnt = 1;
           _pool[i].length = 0;
           _pool[i].next = NILPTR; 
           _free_slots--;
           taskEXIT_CRITICAL(&pool_lock);
           return i;
       }
    taskEXIT_CRITICAL(&pool_lock);
    return NILPTR;
}



/******************************************************
    Internal: Release a buffer slot 
 ******************************************************/

static void _fbuf_releaseslot(fbindex_t i) {
    taskENTER_CRITICAL(&pool_lock);
    if (_pool[i].refcnt > 0) {
        _pool[i].refcnt--;
        if (_pool[i].refcnt == 0)
            _free_slots++;
    }
    taskEXIT_CRITICAL(&pool_lock);
}


void fbuf_init() {
#if !defined(FBUF_STATIC_MEM)
    _pool = malloc(sizeof(fbslot_t) * FBUF_SLOTS);
    if (_pool == NULL) {
        ESP_LOGE("fbuf", "Failed to allocate memory for buffer pool");
        return;
    }
#endif
    for (int i=0; i<FBUF_SLOTS; i++)
    {
        _pool[i].refcnt = 0;
        _pool[i].length = 0;
        _pool[i].next = NILPTR;
    }
}



/*******************************************************
    get the tag of the buffer
 *******************************************************/

uint8_t fbuf_getTag(FBUF* bb) {
    return bb->tag;
}



/*******************************************************
    set the tag of the buffer
 *******************************************************/

void fbuf_setTag(FBUF* bb, uint8_t tag) {
    bb->tag = tag;
}



/*******************************************************
    initialise a buffer chain
 *******************************************************/
 
void fbuf_new (FBUF* bb, uint8_t tag)
{
    bb->head = bb->wslot = bb->rslot = _fbuf_newslot();
    bb->rslot = NILPTR;
    bb->rpos = 0;
    bb->length = 0;
    bb->tag = tag;
    bb->meta = NULL;
    bb->tracker_generation = 0;
    bb->ble_generation = 0;
}



/*******************************************************
    dispose the content of a buffer chain
 *******************************************************/

void fbuf_release(FBUF* bb)
{
    fbindex_t b = bb->head;
    while (b != NILPTR) {
       /* Read next before the last reference makes this slot reusable. */
       fbindex_t next = _pool[b].next;
       _fbuf_releaseslot(b);
       b = next;
    } 
    bb->head = bb->wslot = bb->rslot = NILPTR;
    bb->rpos = bb->length = 0;
}



/*******************************************************
 *   Create a new reference to a buffer chain
 *******************************************************/

FBUF fbuf_newRef(FBUF* bb, uint8_t tag)
{
    FBUF newb;
    taskENTER_CRITICAL(&pool_lock);
    fbindex_t b = bb->head;
    while (b != NILPTR) 
    {
        configASSERT(_pool[b].refcnt > 0 && _pool[b].refcnt < UINT16_MAX);
        _pool[b].refcnt++;
        b = _pool[b].next; 
    } 
    newb.head = bb->head; 
    newb.length = bb->length; 
    fbuf_reset(&newb);
    newb.wslot = bb->wslot = NILPTR;
    newb.tag = (tag==SRC_DUPLICATE ? bb->tag : tag);
    newb.meta = bb->meta;
    newb.tracker_generation = bb->tracker_generation;
    newb.ble_generation = bb->ble_generation;
    taskEXIT_CRITICAL(&pool_lock);
    return newb;
}


/*******************************************************
    reset  or set read position of a buffer chain
 *******************************************************/
 
void fbuf_reset(FBUF* b)
{
    b->rslot = b->length == 0 ? NILPTR : b->head;
    b->rpos = 0;
}

void fbuf_rseek(FBUF* b, const uint16_t pos)
{
   uint16_t i=pos;
   if (pos > b->length)
       return;
   fbuf_reset(b);
   while (b->rslot != NILPTR && i >= _pool[b->rslot].length) {
        i -= _pool[b->rslot].length;
        b->rslot = _pool[b->rslot].next;
   }
   b->rpos = i;
}




/*******************************************************
    Add a byte to a buffer chain. 
    Add new slots to it if necessary
 *******************************************************/
 
void fbuf_putChar (FBUF* b, const char c)
{
    if (b->length == UINT16_MAX) return;
    /* if wslot is NIL it means that writing is not allowed */
    if (b->wslot == NILPTR) {
        printf("-no write-\n");
       return;
    }
    
    uint8_t pos = _pool[b->wslot].length; 
    if (pos == FBUF_SLOTSIZE || b->head == NILPTR)
    {
        pos = 0; 
        fbindex_t newslot = _fbuf_newslot();
        if (newslot == NILPTR) {
            if (memFullError != NULL)
               (*memFullError)();
           return;
        }  
        b->wslot = _pool[b->wslot].next = newslot; 
        if (b->head == NILPTR)
            b->rslot = b->head = newslot;
    }
    if (b->length == 0) b->rslot = b->head;
    _pool[b->wslot].buf [pos] =  c;
    _pool[b->wslot].length++; 
    b->length++;
}


    

/*******************************************************
 * Insert a buffer chain x into another buffer chain b 
 * at position pos
 * 
 * Note: After calling this, writing into the buffers
 * are disallowed.
 *******************************************************/
 
void fbuf_insert(FBUF* b, FBUF* x, uint16_t pos)
{
    if (pos > b->length) return;
    FBUF result, src = *b, extra = *x;
    fbuf_new(&result, b->tag);
    result.meta = b->meta;
    result.tracker_generation = b->tracker_generation;
    result.ble_generation = b->ble_generation;
    fbuf_reset(&src);
    fbuf_reset(&extra);
    for (uint16_t i = 0; i < pos; i++)
        fbuf_putChar(&result, fbuf_getChar(&src));
    while (!fbuf_eof(&extra))
        fbuf_putChar(&result, fbuf_getChar(&extra));
    while (!fbuf_eof(&src))
        fbuf_putChar(&result, fbuf_getChar(&src));
    if (result.length != b->length + x->length) {
        fbuf_release(&result);
        return;
    }
    fbuf_release(b);
    *b = result;
    b->wslot = NILPTR;
}




/*****************************************************
 * Connect b buffer to x, at position pos. In practice
 * the payload is copied so shared source chains stay immutable.
 * 
 * Note: After calling this, writing into the buffers
 * is not allowed. 
 *****************************************************/

bool fbuf_connect(FBUF* b, FBUF* x, uint16_t pos)
{
    if (b == x || pos > x->length ||
        (uint32_t)b->length + x->length - pos > UINT16_MAX) return false;
    FBUF result, prefix = *b, src = *x;
    fbuf_new(&result, b->tag);
    if (result.head == NILPTR) return false;
    result.meta = b->meta;
    result.tracker_generation = b->tracker_generation;
    result.ble_generation = b->ble_generation;
    fbuf_reset(&prefix);
    while (!fbuf_eof(&prefix))
        fbuf_putChar(&result, fbuf_getChar(&prefix));
    fbuf_rseek(&src, pos);
    while (!fbuf_eof(&src))
        fbuf_putChar(&result, fbuf_getChar(&src));
    if (result.length != b->length + x->length - pos) {
        fbuf_release(&result);
        return false;
    }
    fbuf_release(b);
    *b = result;
    b->wslot = NILPTR;
    return true;
}




/*******************************************************
    Write a string to a buffer chain
 *******************************************************/
 
void fbuf_write (FBUF* b, const char* data, const uint16_t size)
{
    uint16_t i; 
    for (i=0; i<size; i++)
        fbuf_putChar(b, data[i]);
}



/*******************************************************
    Write a null terminated string to a buffer chain
 *******************************************************/
 
void fbuf_putstr(FBUF* b, const char *data)
{ 
    while (*data != 0)
        fbuf_putChar(b, *(data++));
}




/*******************************************************
    Read a byte from a buffer chain. 
    (this will increment the read-position)
 *******************************************************/
 
char fbuf_getChar(FBUF* b)
{
    if (b->rslot == NILPTR || _pool[b->rslot].length == 0)
        return 0;
    char x = _pool[b->rslot].buf[b->rpos]; 
    if (b->rpos == _pool[b->rslot].length-1)
    {
        b->rslot = _pool[b->rslot].next;
        b->rpos = 0;
    }
    else
        b->rpos++; 
    return x;          
}


/*********************************************************
 * Remove slots from a chain that are read. 
 *********************************************************/

void fbuf_cleanFront(FBUF* b)
{
    while (b->head != b->rslot) {
        fbindex_t hd = b->head;
        uint8_t length = _pool[hd].length;
        b->head = _pool[hd].next;
        _fbuf_releaseslot(hd);
        b->rpos = 0;
        b->length -= length;
    }
}



/********************************************************
    Print a buffer chain to a stream.
 ********************************************************/ 

void fbuf_print(FILE* os, FBUF* b) 
{
    fbuf_reset(b);
    for (int i=0; i < b->length; i++)
        fputc(fbuf_getChar(b), os);
}
  
   
  
/**************************************************************
  Read up to size bytes from buffer chain into a string. 
  if 'size' == 0, it will try to read the rest of the buffer 
  chain.    
 **************************************************************/
 
uint16_t fbuf_read (FBUF* b, uint16_t size, char *buf)
{
    uint16_t n; 
    fbindex_t bb, r=0;
    
    if (b->length < size || size == 0)
       size = b->length; 
    bb = b->head; 
    while ( bb != NILPTR )
    {
       n = size - r; 
       if (n > _pool[bb].length) 
           n = _pool[bb].length;
            
       memcpy(buf+r, _pool[bb].buf, n);
       r += n; 
       bb = _pool[bb].next;
       if (r >= size ) 
           break;
    }
    // buf[r] = '\0';
    // Should not null terminate. Return number of read characters. 
    
    return r; 
}


/*******************************************************
  Remove the last byte of a buffer chain.
 *******************************************************/

void fbuf_removeLast(FBUF* x)
{
  if (x->length == 0 || x->wslot == NILPTR) return;
  register fbindex_t xlast = x->head;
  register fbindex_t prev = xlast;
  
  while (_pool[xlast].next != NILPTR) {
    prev = xlast;
    xlast = _pool[xlast].next;
  }
  
  _pool[xlast].length--;
  if (_pool[xlast].length == 0 && prev != xlast) {
    _fbuf_releaseslot(xlast);
    _pool[prev].next = NILPTR;
    x->wslot = prev;
  }
  x->length--;
}
