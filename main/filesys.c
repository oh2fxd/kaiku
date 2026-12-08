/* 
 * Copyright (C) 2026 Øyvind Hanssen, LA7ECA
 *
 * Arctic Tracker - File system setup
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
#include "system.h"
#include "esp_flash.h"
#include "esp_spiffs.h"
#include "esp_vfs.h"
#include "esp_vfs_fat.h"
#include "esp_system.h"
#include "esp_vfs_dev.h"
#include "wear_levelling.h"
#include "storage_blank.h"
#include <string.h>
#include <dirent.h>
       
#define TAG "system"
 
 
  
 
/**************************************************
 *  FATFS FILESYSTEM 
 **************************************************/

#define FATFS_LABEL  "storage"
#define FATFS_LABEL2 "webapp"

#define FATFS_PATH2 "/webapp"    /* FATFS_PATH comes from system.h */

static char workingdir[263];
wl_handle_t whandle = WL_INVALID_HANDLE;
wl_handle_t whandle2 = WL_INVALID_HANDLE;
static bool webapp_mounted;



esp_vfs_fat_mount_config_t fatconf = {
        .max_files = 8,
        .format_if_mount_failed = false,
        .allocation_unit_size = CONFIG_WL_SECTOR_SIZE,
    };
    
    
/**************************************************
 *  Mount filesystems: Main fs and webapp
 **************************************************/
    
void fatfs_init() {    
    strcpy(workingdir, FATFS_PATH);
    
    uint64_t total, free;
    esp_vfs_fat_mount_config_t storage_conf = fatconf;
    const esp_partition_t *storage = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_FAT, FATFS_LABEL);
    storage_conf.format_if_mount_failed = storage_partition_is_blank(storage);
    esp_err_t err = esp_vfs_fat_spiflash_mount_rw_wl(FATFS_PATH, FATFS_LABEL, &storage_conf, &whandle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to mount FATFS '%s' (%s)", FATFS_LABEL, esp_err_to_name(err));
    } else {
        err = esp_vfs_fat_info(FATFS_PATH, &total, &free);
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "FAT fs: '%s' mounted at '%s', %lld bytes, %lld free", FATFS_LABEL, FATFS_PATH, total, free);
        } else {
            ESP_LOGE(TAG, "Failed to get info for FATFS '%s' (%s)", FATFS_LABEL, esp_err_to_name(err));
        }
    }
    
    /* A failed recovery must not serve a partially written companion image.
     * REST and the console can still provide diagnostics/recovery. */
    if (webapp_recover_pending() == ESP_OK && fatfs_mount_webapp() == ESP_OK) {
        err = esp_vfs_fat_info(FATFS_PATH2, &total, &free);
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "FAT fs: '%s' mounted at '%s', %lld bytes, %lld free", FATFS_LABEL2, FATFS_PATH2, total, free);
        } else {
            ESP_LOGE(TAG, "Failed to get info for FATFS '%s' (%s)", FATFS_LABEL2, esp_err_to_name(err));
        }
    }
}


/**************************************************
 *  Unmount webapp fs (before OTA update)
 **************************************************/

esp_err_t fatfs_unmount_webapp() {
    if (!webapp_mounted)
        return ESP_OK;
    esp_err_t err = esp_vfs_fat_spiflash_unmount_ro(FATFS_PATH2, FATFS_LABEL2);
    if (err != ESP_OK)
        ESP_LOGW(TAG, "Failed to unmount FATFS '%s': %s", FATFS_LABEL2, esp_err_to_name(err));
    else {
        webapp_mounted = false;
        ESP_LOGI(TAG, "FATFS '%s' unmounted", FATFS_LABEL2);
    }
    return err;
}


/**************************************************
 *  (Re)mount webapp fs after an OTA write
 **************************************************/

esp_err_t fatfs_mount_webapp() {
    if (webapp_mounted) return ESP_OK;
    esp_err_t err = esp_vfs_fat_spiflash_mount_ro(FATFS_PATH2, FATFS_LABEL2, &fatconf);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to mount FATFS '%s' (%s)", FATFS_LABEL2, esp_err_to_name(err));
        return err;
    }
    webapp_mounted = true;
    ESP_LOGI(TAG, "FATFS '%s' mounted at '%s'", FATFS_LABEL2, FATFS_PATH2);
    return ESP_OK;
}


/**************************************************
 *  Reformat main fs
 **************************************************/

void fatfs_format() {
   esp_err_t  err = esp_vfs_fat_spiflash_format_rw_wl(FATFS_PATH, FATFS_LABEL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to format FATFS '%s' (%s)", FATFS_LABEL, esp_err_to_name(err));
        return;
    }
    ESP_LOGI(TAG, "FATFS '%s' formatted successfully", FATFS_LABEL);
}
    
    
/**************************************************
 *  Get the size of main fs
 **************************************************/

size_t fatfs_size() {
    uint64_t total, free;
    esp_err_t err = esp_vfs_fat_info(FATFS_PATH, &total, &free);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to get FATFS size (%s)", esp_err_to_name(err));
        return 0;
    }
    return (size_t) total;
}


/**************************************************
 *  Get the free space of main fs
 **************************************************/

size_t fatfs_free() {
    uint64_t total, free;
    esp_err_t err = esp_vfs_fat_info(FATFS_PATH, &total, &free);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to get FATFS free space (%s)", esp_err_to_name(err));
        return 0;
    }
    return (size_t) free;
}
    
    
/**************************************************
 *  Change the working directory
 **************************************************/
    
bool changeWD(char* wd) {
    char newwd[263];
    strcpy(newwd, workingdir);    
    if (wd == NULL || strcmp(wd, "/")==0)
        strcpy(newwd, FATFS_PATH);
    else if (strcmp(wd, "..")==0 && strlen(newwd) > strlen(FATFS_PATH) ) {
        int i;
        for (i = strlen(workingdir); workingdir[i-1] != '/'; i--)
            newwd[i-1] = '\0';
        if (newwd[i-2] == '/')
            newwd[i-2] = '\0';
    }
    else if (wd[0] == '/')
        strcpy(newwd, wd);
    else
        sprintf(newwd+strlen(newwd),"/%s", wd);
    
    DIR *dp = opendir(newwd);
    if (dp==NULL) {
        return false;
    }
    (void) closedir (dp);
    strcpy(workingdir, newwd);
    return true;
    
}


/**************************************************
 *  Get the full path for a file
 **************************************************/

void getPath(char* path, char* fname, bool allowroot) {
    if (allowroot && *fname == '/')
        sprintf(path, "%s", fname);
    else if (strncmp(fname, FATFS_PATH, strlen(FATFS_PATH)) == 0)
        snprintf(path, 263, "%s", fname);
    else
        sprintf(path, "%s/%s", workingdir, fname);
}
