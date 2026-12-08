/* 
 * Copyright (C) 2026 Øyvind Hanssen, LA7ECA
 *
 * Arctic Tracker - Store track-logs using file system.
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


#include <unistd.h>
#include <string.h>
#include <inttypes.h>
#include "system.h"
#include "gps.h"
#include "config.h"
#include "trackstore.h"
#include "errno.h"
#include <sys/stat.h>
 
static mutex_t mutex;
static ts_meta_t meta;
static posentry_t prev;
static FILE *lastfile=NULL, *firstfile=NULL;
static uint32_t head_generation;

static bool check_rblock();
static FILE* open_block(blkno_t blk, char* perm);
static void delete_block(blkno_t blk);
static bool write_entry(posentry_t* entr, FILE* f);
static bool read_entry(posentry_t* entr, FILE* f, uint16_t pos);

#define TAG "trackstore"



/******************************************************
 * start service
 ******************************************************/

void trackstore_start() {
    mutex = mutex_create();
    
    mutex_lock(mutex); 
    meta.first = meta.last = 0; 
    meta.lastblk = meta.firstblk = 0;
    meta.nblocks = 1;
    prev.time = prev.lat = prev.lng = prev.altitude = 0;
    
    /* Get metadata from nvs */
    get_bin_param("tracks.META", &meta, sizeof(ts_meta_t), NULL);
    ESP_LOGD(TAG, "start: first=%d, last=%d, firstblk=%d, lastblk=%d, nblocks=%d" , 
             meta.first, meta.last, meta.firstblk, meta.lastblk, meta.nblocks);
    
    /* Create directory if necessary */
    if (mkdir(FATFS_PATH "/trklog", 0755) != 0 && errno != EEXIST)
        ESP_LOGW(TAG, "Cannot create track directory: %s", strerror(errno));
    
    /* Open file(s) */
    firstfile = open_block(meta.firstblk, "a+");
    if (firstfile == NULL) {
        ESP_LOGE(TAG, "Failed to open first block file");
        mutex_unlock(mutex);
        return;
    }
    if (meta.firstblk == meta.lastblk)
        lastfile = firstfile;
    else {
        lastfile = open_block(meta.lastblk, "a+");
        if (lastfile == NULL) {
            ESP_LOGE(TAG, "Failed to open last block file");
            fclose(firstfile);
            firstfile = NULL;
            mutex_unlock(mutex);
            return;
        }
    }
    mutex_unlock(mutex);
}



/******************************************************
 * cleanup
 ******************************************************/

void trackstore_reset() {
    mutex_lock(mutex); 
    head_generation++;
    if (lastfile && lastfile != firstfile) fclose(lastfile);
    if (firstfile) fclose(firstfile);
    firstfile = lastfile = NULL;
    /* Remove all files */
    uint16_t i = meta.firstblk;
    while (i != meta.lastblk) {
        delete_block(i);
        i = (i+1)%MAX_UINT16;
    }
    delete_block(i);
    
    /* Reset metainfo */
    meta.first = meta.last = 0; 
    meta.lastblk = meta.firstblk = 0;
    meta.nblocks = 1;
    lastfile = firstfile = open_block(meta.lastblk, "a+");
    if (lastfile == NULL) {
        ESP_LOGE(TAG, "Failed to open block file after reset");
    }
    set_bin_param("tracks.META", &meta, sizeof(ts_meta_t));
    mutex_unlock(mutex);
}



/******************************************************
 * stop service
 ******************************************************/

void trackstore_stop() {
    mutex_lock(mutex); 
    if (lastfile && lastfile != firstfile) fclose(lastfile);
    if (firstfile) fclose(firstfile);
    firstfile = lastfile = NULL;
    head_generation++;
    mutex_unlock(mutex); 
}



/******************************************************
 * number of entries
 ******************************************************/

int trackstore_nEntries() {
    mutex_lock(mutex);
    int n = (meta.nblocks-1) * BLOCK_SIZE + meta.last - meta.first;
    mutex_unlock(mutex);
    return n;
}




/******************************************************
 * Add a posdata record
 ******************************************************/

void trackstore_put(posdata_t *x) {
    posentry_t entry; 
    posentry_t old;

    /* 
     * How to be sure that the timestamp is correctly 
     * represented as a unsigned 32 bit number?
     */
    entry.time = (uint32_t) x->timestamp;
    entry.lat = x->latitude * POS_RESOLUTION;
    entry.lng = x->longitude * POS_RESOLUTION;
    entry.altitude = x->altitude;
    
    mutex_lock(mutex);
    /* Drop it if no change in position within the last 60 seconds */
    if (entry.lat == prev.lat && entry.lng == prev.lng && 
        entry.time < prev.time+60)
        { mutex_unlock(mutex); return; }
    if (!lastfile || !firstfile) { mutex_unlock(mutex); return; }
    
    ESP_LOGD(TAG, "put - first=%d, last=%d, firstblk=%d, lastblk=%d, nblocks=%d ",
             meta.first, meta.last, meta.firstblk, meta.lastblk, meta.nblocks );
     
    /* if block is full, add a new one */
    if (meta.last >= BLOCK_SIZE) {
        ESP_LOGD(TAG, "put - switch block");
        blkno_t next = (meta.lastblk + 1) % MAX_UINT16;
        FILE *file = open_block(next, "a+");
        if (file == NULL) {
            ESP_LOGE(TAG, "Failed to open new block file");
            mutex_unlock(mutex);
            return;
        }
        if (lastfile != firstfile) fclose(lastfile);
        lastfile = file;
        meta.lastblk = next;
        meta.nblocks++;
        meta.last = 0;
    } 
    
    /* Append the entry to the file */
    if (!write_entry(&entry, lastfile)) {
        mutex_unlock(mutex);
        return;
    }
    meta.last++;
    prev = entry;
    set_bin_param("tracks.META", &meta, sizeof(ts_meta_t));
    commit_param();
    
    if (meta.nblocks >= MAX_BLOCKS && meta.last >= 1) {
        ESP_LOGW(TAG, "put - store is full, removing oldest");
        mutex_unlock(mutex);
        trackstore_getEnt(&old);
    }
    else
        mutex_unlock(mutex); 
}



/****************************************************** 
 * Get and remove a record from the store 
 ******************************************************/

posentry_t* trackstore_getEnt(posentry_t* pbuf) {
    ESP_LOGD(TAG, "get - first=%d, last=%d, firstblk=%d, lastblk=%d ", 
             meta.first, meta.last, meta.firstblk, meta.lastblk  );
    
    mutex_lock(mutex); 
    /* If empty */
    if (meta.firstblk == meta.lastblk &&
        meta.first == meta.last ) 
        { mutex_unlock(mutex); return NULL; }
    
    if (!firstfile || !check_rblock())
        { mutex_unlock(mutex); return NULL; }
        
    bool readok = read_entry(pbuf, firstfile, meta.first);
    if (readok) {
        meta.first++;
        head_generation++;
        set_bin_param("tracks.META", &meta, sizeof(ts_meta_t));
        commit_param();
    }
    mutex_unlock(mutex); 
    return (readok? pbuf : NULL);
}


/****************************************************** 
 * Get and remove a record from the store. 
 * Convert it to a posdata_t datatype. 
 ******************************************************/

posdata_t* trackstore_get(posdata_t* pbuf) {
    posentry_t entry;
    if (trackstore_getEnt(&entry) == NULL)
        return NULL;
    
    /* 
     * time_t is a signed number and with a 32 bit timestamp, we have a Y2K38 problem. 
     * We should therefore consider using a 64 bit number. The posentry_t use a unsigned 
     * 32 bit number to save space. 
     */
    pbuf->timestamp = (time_t) entry.time; 
    pbuf->latitude = (float) entry.lat / POS_RESOLUTION;
    pbuf->longitude = (float) entry.lng / POS_RESOLUTION;
    pbuf->altitude = entry.altitude;
    return pbuf;
}



/************************************************************ 
 * Get the next record from the store without removing it 
 ************************************************************/

posentry_t* trackstore_peek(posentry_t* pbuf) {    
    mutex_lock(mutex);
    
    /* If empty */
    if (!firstfile || (meta.firstblk == meta.lastblk &&
         meta.first == meta.last ) || (!check_rblock())) 
        { mutex_unlock(mutex); return NULL; }

    if (!read_entry(pbuf, firstfile, meta.first))
        { mutex_unlock(mutex); return NULL; }
    mutex_unlock(mutex);
    return pbuf;
}

/* Snapshot at most one block. Appends may continue while HTTP is in flight.
 * A concurrent TTL/overflow/manual removal invalidates the acknowledgement,
 * so a stale upload can never consume newer records. Delivery is at-least-once. */
size_t trackstore_peek_batch(posentry_t *entries, size_t capacity, trackstore_batch_t *batch)
{
    mutex_lock(mutex);
    size_t n = 0;
    if (firstfile && !(meta.firstblk == meta.lastblk && meta.first == meta.last) &&
        check_rblock()) {
        uint16_t end = meta.firstblk == meta.lastblk ? meta.last : BLOCK_SIZE;
        while (n < capacity && meta.first + n < end &&
               read_entry(&entries[n], firstfile, meta.first + n))
            n++;
    }
    *batch = (trackstore_batch_t){head_generation, meta.firstblk, meta.first, n};
    mutex_unlock(mutex);
    return n;
}

bool trackstore_ack_batch(const trackstore_batch_t *batch)
{
    mutex_lock(mutex);
    uint16_t end = meta.firstblk == meta.lastblk ? meta.last : BLOCK_SIZE;
    bool ok = batch->count > 0 && batch->generation == head_generation &&
        batch->block == meta.firstblk && batch->first == meta.first &&
        meta.first + batch->count <= end;
    if (ok) {
        ts_meta_t next = meta;
        next.first += batch->count;
        ok = set_bin_param("tracks.META", &next, sizeof(next)) == ESP_OK &&
            commit_param() == ESP_OK;
        if (ok) {
            meta = next;
            head_generation++;
        }
    }
    mutex_unlock(mutex);
    return ok;
}



/******************************************************
 * If we are at the end of the block reading, move
 * to next block. Return false if empty.  
 ******************************************************/

static bool check_rblock() {
    if (meta.first >= BLOCK_SIZE) {
        if (meta.firstblk == meta.lastblk)
            return false;
        
        /* Move to a newer block */
        ESP_LOGD(TAG, "read - switch block");
        ts_meta_t next = meta;
        next.nblocks--;
        next.firstblk = (meta.firstblk + 1) % MAX_UINT16;
        next.first = 0;
        FILE *file = next.firstblk == meta.lastblk ? lastfile : open_block(next.firstblk, "r+b");
        if (!file) return false;
        /* Commit the new head before deleting its predecessor. Otherwise a
         * reset could restore metadata pointing at a deleted block. */
        if (set_bin_param("tracks.META", &next, sizeof(next)) != ESP_OK ||
            commit_param() != ESP_OK) {
            if (file != lastfile) fclose(file);
            ESP_LOGE(TAG, "Cannot persist track block transition");
            return false;
        }
        blkno_t old = meta.firstblk;
        fclose(firstfile);
        firstfile = file;
        meta = next;
        head_generation++;
        delete_block(old);
    }
    return true; 
}
    

/******************************************************
 * If store is empty, we can call this to reset the
 * whole thing..
 ******************************************************/


/******************************************************
 * Open file
 ******************************************************/

static FILE* open_block(blkno_t blk, char* perm) {
    char fname[64];
    sprintf(fname, FATFS_PATH "/trklog/tracks_blk%u.bin", blk);
    FILE* f = fopen(fname, strcmp(perm, "a+") == 0 ? "r+b" : perm);
    if (f == NULL && errno == ENOENT && strcmp(perm, "a+") == 0)
        f = fopen(fname, "w+b");
    if (f==NULL)
        ESP_LOGW(TAG, "Couldn't open file %s: %s", fname, strerror(errno));
    return f;
}



/******************************************************
 * Remove file
 ******************************************************/

static void delete_block(blkno_t blk) {
    char fname[64];
    sprintf(fname, FATFS_PATH "/trklog/tracks_blk%u.bin", blk);
    ESP_LOGI(TAG, "Deleting file: %s", fname);
    unlink(fname);
}



/******************************************************
 * Write new entry to the end of a file
 ******************************************************/

static bool write_entry(posentry_t* entr, FILE* f) {
    if (f==NULL || entr==NULL) {
        ESP_LOGW(TAG, "Cannot write entry to file");
        return false;
    }
    bool ok = fseek(f, meta.last * sizeof(*entr), SEEK_SET) == 0 &&
        fwrite(entr, sizeof(*entr), 1, f) == 1 && fflush(f) == 0 && fsync(fileno(f)) == 0;
    if (!ok) ESP_LOGE(TAG, "Cannot persist track record: %s", strerror(errno));
    return ok;
}



/******************************************************
 * Read entry from file at specified position
 ******************************************************/

static bool read_entry(posentry_t* entr, FILE* f, uint16_t pos) {
    memset(entr, 0, sizeof(posentry_t));
    if (!f || fseek(f, pos*sizeof(posentry_t), SEEK_SET) != 0) {
        ESP_LOGE(TAG, "read_entry - file seek error: pos=%d. %s", pos, strerror(errno));
        return false;
    }
    return fread(entr, sizeof(posentry_t), 1, f) == 1;
}

