#include "host/persistence.h"
esp_err_t fatfs_mount_webapp(void);
esp_err_t fatfs_unmount_webapp(void);
static FILE *test_fopen(const char *, const char *);
#define fopen test_fopen
#include "../main/ota_webapp.c"
#undef fopen

static esp_partition_t apps[] = {{.address = 0x30000}, {.address = 0x230000}};
static esp_partition_t ui = {.address = 0x430000, .size = 8192};
static unsigned running;
static uint8_t flash[8192], old[8192], image[8192];
static ui_journal_t saved_journal;
static bool pending, fail_flash, fail_mount, fail_nvs, fail_restore;
static unsigned erases;

static FILE *test_fopen(const char *path, const char *mode)
{
    if (strcmp(path, "/webapp/index.html")) return fopen(path, mode);
    if (flash[0] == 'M') return NULL; /* Mountable FAT without the entry point. */
    FILE *entry = fopen("entrypoint.html", "w+b");
    assert(entry && fputc('<', entry) != EOF && fseek(entry, 0, SEEK_SET) == 0);
    return entry;
}

const esp_partition_t *esp_ota_get_running_partition(void) { return &apps[running]; }
const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *p)
{
    (void)p;
    return &apps[1 - running];
}
const esp_partition_t *esp_partition_find_first(int type, int subtype, const char *label)
{
    assert(type == ESP_PARTITION_TYPE_DATA && subtype == ESP_PARTITION_SUBTYPE_DATA_FAT);
    assert(!strcmp(label, "webapp"));
    return &ui;
}
esp_err_t esp_partition_read(const esp_partition_t *p, size_t off, void *buf, size_t size)
{
    assert(p == &ui && off + size <= sizeof(flash));
    memcpy(buf, flash + off, size);
    return ESP_OK;
}
esp_err_t esp_partition_write(const esp_partition_t *p, size_t off, const void *buf, size_t size)
{
    assert(p == &ui && off + size <= sizeof(flash));
    if (fail_flash && off >= 4096) return ESP_FAIL;
    if (fail_restore && ((const uint8_t *)buf)[0] == 'O' && off >= 4096) return ESP_FAIL;
    memcpy(flash + off, buf, size);
    return ESP_OK;
}
esp_err_t esp_partition_erase_range(const esp_partition_t *p, size_t off, size_t size)
{
    assert(p == &ui && off == 0 && size == sizeof(flash));
    memset(flash, 0xff, size);
    erases++;
    return ESP_OK;
}
esp_err_t nvs_open(const char *ns, int mode, nvs_handle_t *handle)
{
    assert(!strcmp(ns, "ota-ui"));
    (void)mode;
    *handle = 1;
    return ESP_OK;
}
esp_err_t nvs_get_blob(nvs_handle_t h, const char *key, void *buf, size_t *size)
{
    (void)h;
    assert(!strcmp(key, "pending") && *size == sizeof(saved_journal));
    if (!pending) return ESP_ERR_NVS_NOT_FOUND;
    memcpy(buf, &saved_journal, *size);
    return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t h, const char *key, const void *buf, size_t size)
{
    (void)h; (void)key;
    if (fail_nvs) return ESP_FAIL;
    assert(size == sizeof(saved_journal));
    memcpy(&saved_journal, buf, size);
    pending = true;
    return ESP_OK;
}
esp_err_t nvs_erase_key(nvs_handle_t h, const char *key)
{
    (void)h; (void)key;
    if (fail_nvs) return ESP_FAIL;
    pending = false;
    return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t h) { (void)h; return fail_nvs ? ESP_FAIL : ESP_OK; }
void nvs_close(nvs_handle_t h) { (void)h; }
void vTaskDelay(unsigned ticks) { (void)ticks; }
esp_err_t fatfs_mount_webapp(void) { return fail_mount || flash[0] == 'X' ? ESP_FAIL : ESP_OK; }
esp_err_t fatfs_unmount_webapp(void) { return ESP_OK; }

int main(void)
{
    memset(old, 'O', sizeof(old));
    memset(image, 'N', sizeof(image));
    memcpy(flash, old, sizeof(old));
    assert(webapp_stage_image(image, sizeof(image)) == ESP_OK && pending);
    assert(webapp_recover_pending() == ESP_OK && pending && !erases);
    assert(!memcmp(flash, old, sizeof(old))); /* firmware download interrupted */
    running = 1; /* selected firmware now boots */
    fail_flash = true;
    assert(webapp_recover_pending() != ESP_OK && pending);
    assert(webapp_stage_image(image, sizeof(image)) == ESP_ERR_INVALID_STATE);
    assert(webapp_cancel_pending() == ESP_ERR_INVALID_STATE);
    fail_flash = false;
    fail_mount = true;
    assert(webapp_recover_pending() != ESP_OK && pending);
    fail_mount = false;
    assert(webapp_recover_pending() == ESP_OK && !pending);
    assert(!memcmp(flash, old, sizeof(old))); /* Failed mount restored old UI. */
    assert(webapp_stage_image(image, sizeof(image)) == ESP_OK && pending);
    running = 0;
    assert(webapp_recover_pending() == ESP_OK && !pending);
    assert(!memcmp(flash, image, sizeof(image)));
    /* A same-sized, checksummed but invalid FAT image must be replaceable.
     * A reset during rollback resumes the backup, not the rejected image. */
    assert(webapp_stage_image(old, sizeof(old)) == ESP_OK && pending);
    running = 1;
    assert(webapp_recover_pending() == ESP_OK && !pending);
    memset(image, 'X', sizeof(image));
    assert(webapp_stage_image(image, sizeof(image)) == ESP_OK && pending);
    running = 0;
    fail_restore = true;
    assert(webapp_recover_pending() != ESP_OK && pending && saved_journal.phase == UI_RESTORE);
    fail_restore = false;
    assert(webapp_recover_pending() == ESP_OK && !pending);
    assert(!memcmp(flash, old, sizeof(old)));
    assert(webapp_stage_image(old, sizeof(old)) == ESP_OK && pending);
    FILE *f = fopen(UI_STAGE, "r+b");
    assert(f && fputc('X', f) != EOF && fclose(f) == 0);
    unsigned before = erases;
    running = 1;
    assert(webapp_recover_pending() == ESP_OK && !pending && before < erases);
    assert(!memcmp(flash, old, sizeof(old)));
    memset(image, 'M', sizeof(image));
    assert(webapp_stage_image(image, sizeof(image)) == ESP_OK && pending);
    running = 0;
    assert(webapp_recover_pending() == ESP_OK && !pending);
    assert(!memcmp(flash, old, sizeof(old)));
    assert(webapp_stage_image(old, sizeof(old)) == ESP_OK && pending);
    assert(webapp_cancel_pending() == ESP_OK && !pending);
    fail_nvs = true;
    assert(webapp_stage_image(old, sizeof(old)) != ESP_OK);
    assert(!pending);
    puts("PASS OTA: interrupted flash/rollback, invalid FAT, missing index, corrupt staging, NVS failure");
}
