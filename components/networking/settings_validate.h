#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "cJSON.h"

typedef enum {
    SETTINGS_APRS_VHF, SETTINGS_APRS_LORA, SETTINGS_DIGI_VHF,
    SETTINGS_DIGI_LORA, SETTINGS_WIFI, SETTINGS_MISC
} settings_group_t;

bool settings_validate(const cJSON *root, settings_group_t group, int ap_slots,
                       char *error, size_t error_size);
