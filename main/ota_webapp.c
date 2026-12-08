/* Durable companion-image transaction. The running firmware's UI is never
 * erased by an OTA download. Only the newly selected application applies the
 * staged image, and its boot recovery can repeat the operation after a reset. */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "system.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_heap_caps.h"
#include "mbedtls/sha256.h"
#include "nvs.h"

#define TAG "ota-ui"
#define UI_STAGE FATFS_PATH "/ota-ui.bin"
#define UI_BACKUP FATFS_PATH "/ota-ui-backup.bin"
#define UI_MAGIC 0x4b554932u

typedef enum { UI_APPLY, UI_RESTORE } ui_phase_t;

typedef struct {
    uint32_t magic, target, size, phase;
    uint8_t digest[32], backup_digest[32];
} ui_journal_t;

static esp_err_t read_journal(ui_journal_t *journal)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("ota-ui", NVS_READONLY, &nvs);
    if (err != ESP_OK) return err;
    size_t size = sizeof(*journal);
    err = nvs_get_blob(nvs, "pending", journal, &size);
    nvs_close(nvs);
    if (err == ESP_OK && (size != sizeof(*journal) || journal->magic != UI_MAGIC ||
        journal->phase > UI_RESTORE))
        return ESP_ERR_INVALID_STATE;
    return err;
}

static esp_err_t write_journal(const ui_journal_t *journal)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("ota-ui", NVS_READWRITE, &nvs);
    if (err != ESP_OK) return err;
    err = journal ? nvs_set_blob(nvs, "pending", journal, sizeof(*journal))
                  : nvs_erase_key(nvs, "pending");
    if (err == ESP_ERR_NVS_NOT_FOUND && !journal) err = ESP_OK;
    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
    return err;
}

static esp_err_t read_image(const char *path, uint8_t *image, size_t size, const uint8_t expected[32])
{
    FILE *f = fopen(path, "rb");
    if (!f) return ESP_FAIL;
    bool ok = fread(image, 1, size, f) == size &&
              fgetc(f) == EOF && !ferror(f);
    if (fclose(f) != 0) ok = false;
    uint8_t digest[32];
    if (!ok || mbedtls_sha256(image, size, digest, 0) != 0 ||
        memcmp(digest, expected, sizeof(digest)) != 0)
        return ESP_ERR_INVALID_CRC;
    return ESP_OK;
}

static esp_err_t save_image(const char *path, const uint8_t *image, size_t size)
{
    FILE *f = fopen(path, "wb");
    if (!f) return ESP_FAIL;
    bool ok = fwrite(image, 1, size, f) == size && fflush(f) == 0 &&
              fsync(fileno(f)) == 0;
    if (fclose(f) != 0) ok = false;
    return ok ? ESP_OK : ESP_FAIL;
}

esp_err_t webapp_cancel_pending(void)
{
    ui_journal_t journal;
    esp_err_t err = read_journal(&journal);
    if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (err != ESP_OK) return err;
    if (journal.target == esp_ota_get_running_partition()->address)
        return ESP_ERR_INVALID_STATE;
    return write_journal(NULL);
}

esp_err_t webapp_stage_image(const uint8_t *image, size_t size)
{
    const esp_partition_t *target = esp_ota_get_next_update_partition(NULL);
    const esp_partition_t *part = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_FAT, "webapp");
    if (!target || !part || !image || !size || size != part->size)
        return ESP_ERR_INVALID_SIZE;
    ui_journal_t old;
    esp_err_t err = read_journal(&old);
    if (err == ESP_OK && old.target == esp_ota_get_running_partition()->address)
        return ESP_ERR_INVALID_STATE; /* Finish boot recovery before another update. */
    if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) return err;
    /* No destructive UI write has happened for the old, unselected target. */
    err = write_journal(NULL);
    if (err != ESP_OK) return err;

    ui_journal_t journal = {.magic = UI_MAGIC, .target = target->address, .size = size};
    if (mbedtls_sha256(image, size, journal.digest, 0) != 0) return ESP_FAIL;
    err = save_image(UI_STAGE, image, size);
    if (err != ESP_OK) return err;
    uint8_t *verify = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!verify) return ESP_ERR_NO_MEM;
    err = read_image(UI_STAGE, verify, size, journal.digest);
    /* Keep a durable, verified copy of the live UI. A checksum on the download
     * alone cannot prove that the companion is a mountable FAT filesystem. */
    if (err == ESP_OK) err = esp_partition_read(part, 0, verify, size);
    if (err == ESP_OK && mbedtls_sha256(verify, size, journal.backup_digest, 0) != 0)
        err = ESP_FAIL;
    if (err == ESP_OK) err = save_image(UI_BACKUP, verify, size);
    if (err == ESP_OK) err = read_image(UI_BACKUP, verify, size, journal.backup_digest);
    free(verify);
    if (err == ESP_OK) err = write_journal(&journal);
    return err;
}

static esp_err_t install_image(const esp_partition_t *part, uint8_t *image,
                              const uint8_t expected[32])
{
    esp_err_t err = fatfs_unmount_webapp();
    if (err == ESP_OK) err = esp_partition_erase_range(part, 0, part->size);
    for (size_t offset = 0; err == ESP_OK && offset < part->size; offset += 4096) {
        size_t n = part->size - offset;
        if (n > 4096) n = 4096;
        err = esp_partition_write(part, offset, image + offset, n);
        vTaskDelay(1);
    }
    if (err == ESP_OK) err = esp_partition_read(part, 0, image, part->size);
    uint8_t digest[32];
    if (err == ESP_OK && (mbedtls_sha256(image, part->size, digest, 0) != 0 ||
        memcmp(digest, expected, sizeof(digest)) != 0))
        err = ESP_ERR_INVALID_CRC;
    return err;
}

static esp_err_t mount_image(void)
{
    esp_err_t err = fatfs_mount_webapp();
    if (err != ESP_OK) return err;
    FILE *entry = fopen("/webapp/index.html", "rb");
    if (!entry) return ESP_FAIL;
    bool readable = fgetc(entry) != EOF && !ferror(entry);
    if (fclose(entry) != 0) readable = false;
    return readable ? ESP_OK : ESP_FAIL;
}

esp_err_t webapp_recover_pending(void)
{
    ui_journal_t journal;
    esp_err_t err = read_journal(&journal);
    if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (err != ESP_OK) return err;
    if (journal.target != esp_ota_get_running_partition()->address)
        return ESP_OK; /* Interrupted/failed firmware download: old UI is intact. */
    const esp_partition_t *part = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_FAT, "webapp");
    if (!part || journal.size != part->size) return ESP_ERR_INVALID_SIZE;
    uint8_t *image = heap_caps_malloc(part->size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!image) return ESP_ERR_NO_MEM;
    const uint8_t *digest = journal.phase == UI_RESTORE ? journal.backup_digest : journal.digest;
    err = read_image(journal.phase == UI_RESTORE ? UI_BACKUP : UI_STAGE,
                     image, part->size, digest);
    if (err == ESP_OK) err = install_image(part, image, digest);
    if (err == ESP_OK) err = mount_image();
    if (err != ESP_OK && journal.phase == UI_APPLY) {
        /* Missing/corrupt staging, interrupted writes, invalid FAT and a
         * missing UI entry point all resolve through the verified backup.
         * Persist the decision first so reset recovery resumes restoration. */
        journal.phase = UI_RESTORE;
        err = write_journal(&journal);
        if (err == ESP_OK)
            err = read_image(UI_BACKUP, image, part->size, journal.backup_digest);
        if (err == ESP_OK) err = install_image(part, image, journal.backup_digest);
        if (err == ESP_OK) err = mount_image();
        if (err == ESP_OK)
            ESP_LOGW(TAG, "Rejected companion image; restored previous UI");
    }
    if (err == ESP_OK) err = write_journal(NULL);
    free(image);
    /* Keep the staged file: deleting it is unnecessary for correctness, and a
     * later update safely overwrites it only after retiring the old journal. */
    if (err != ESP_OK)
        ESP_LOGE(TAG, "UI recovery pending: %s", esp_err_to_name(err));
    return err;
}
