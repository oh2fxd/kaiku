#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_partition.h"

/* A mount failure is not permission to erase user data. Only an entirely
 * erased partition may be initialized automatically on first boot. */
static inline bool storage_partition_is_blank(const esp_partition_t *part)
{
    if (!part || !part->size) return false;
    uint8_t bytes[256];
    for (size_t offset = 0; offset < part->size; offset += sizeof(bytes)) {
        size_t n = part->size - offset;
        if (n > sizeof(bytes)) n = sizeof(bytes);
        if (esp_partition_read_raw(part, offset, bytes, n) != ESP_OK) return false;
        for (size_t i = 0; i < n; i++)
            if (bytes[i] != 0xff) return false;
    }
    return true;
}
