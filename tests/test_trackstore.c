#include "host/persistence.h"
#include "../components/aprs/trackstore.c"

static ts_meta_t durable;
static bool saved, fail_write;
esp_err_t set_bin_param(const char *key, const void *value, size_t size)
{
    assert(!strcmp(key, "tracks.META") && size == sizeof(durable));
    if (fail_write) return ESP_FAIL;
    memcpy(&durable, value, size);
    saved = true;
    return ESP_OK;
}
esp_err_t commit_param(void) { return fail_write ? ESP_FAIL : ESP_OK; }
int get_bin_param(const char *key, void *value, size_t size, const void *fallback)
{
    (void)key; (void)fallback;
    if (saved) memcpy(value, &durable, size);
    return saved ? (int)size : 0;
}

int main(void)
{
    trackstore_start();
    posdata_t p = {.latitude = 60, .longitude = 25, .timestamp = 10000};
    for (unsigned i = 0; i < 300; i++, p.timestamp += 61) trackstore_put(&p);
    assert(trackstore_nEntries() == 300);
    posentry_t entries[128];
    trackstore_batch_t batch;
    assert(trackstore_peek_batch(entries, 128, &batch) == 128);
    assert(entries[0].time == 10000 && entries[127].time == 10000 + 127 * 61);
    /* A failed HTTP call does not call ack: repeated peek returns same head. */
    trackstore_batch_t retry;
    assert(trackstore_peek_batch(entries, 128, &retry) == 128);
    assert(!memcmp(&batch, &retry, sizeof(batch)));
    assert(trackstore_nEntries() == 300);
    fail_write = true;
    assert(!trackstore_ack_batch(&batch) && trackstore_nEntries() == 300);
    fail_write = false;
    assert(trackstore_ack_batch(&batch) && trackstore_nEntries() == 172);
    assert(!trackstore_ack_batch(&batch)); /* replay */
    assert(trackstore_peek_batch(entries, 128, &batch) == 128);
    posentry_t removed;
    assert(trackstore_getEnt(&removed)); /* TTL / overflow changes head */
    assert(!trackstore_ack_batch(&batch));
    assert(trackstore_peek_batch(entries, 128, &batch) == 127);
    assert(trackstore_ack_batch(&batch));
    assert(trackstore_peek_batch(entries, 128, &batch) == 44);
    trackstore_stop();
    /* Simulate reboot with metadata reloaded from persistent NVS. */
    trackstore_start();
    assert(trackstore_peek_batch(entries, 128, &batch) == 44);
    assert(entries[0].time == 10000 + 256 * 61);
    assert(trackstore_ack_batch(&batch));
    assert(trackstore_nEntries() == 0);
    trackstore_put(&p);
    assert(trackstore_peek_batch(entries, 128, &batch) == 1);
    assert(entries[0].time == (uint32_t)p.timestamp);
    trackstore_stop();
    assert(!trackstore_peek(entries)); /* stopped handles cannot be reused */
    puts("PASS trackstore: failed upload/write, stale/replayed ack, block transition, reboot");
}
