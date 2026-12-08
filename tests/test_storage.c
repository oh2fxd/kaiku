#include "host.h"
#include "storage_blank.h"

static uint8_t flash[1031];
static bool fail_read;
esp_err_t esp_partition_read_raw(const esp_partition_t *part, size_t off, void *buf, size_t size)
{
    assert(off + size <= part->size && part->size == sizeof(flash));
    if (fail_read) return ESP_FAIL;
    memcpy(buf, flash + off, size);
    return ESP_OK;
}

int main(void)
{
    esp_partition_t part = {.size = sizeof(flash)};
    memset(flash, 0xff, sizeof(flash));
    assert(storage_partition_is_blank(&part));
    assert(!storage_partition_is_blank(NULL));
    flash[sizeof(flash) - 1] = 0xfe; /* Never format even one existing byte. */
    assert(!storage_partition_is_blank(&part));
    memset(flash, 0xff, sizeof(flash));
    fail_read = true;
    assert(!storage_partition_is_blank(&part));
    puts("PASS storage: initialize only erased flash, retain existing/corrupt data, read failure");
}
