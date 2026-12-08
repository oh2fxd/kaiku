#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ff.h"
#include "diskio.h"

/* Run the firmware's actual FatFs and generated configuration on RAM media. */
static BYTE disk[512 * FF_MAX_SS];
static pthread_mutex_t locks[FF_VOLUMES + 1];
PARTITION VolToPart[FF_VOLUMES] = {{0, 0}};
DSTATUS disk_initialize(BYTE drive) { assert(drive == 0); return 0; }
DSTATUS disk_status(BYTE drive) { assert(drive == 0); return 0; }
DRESULT disk_read(BYTE drive, BYTE *buf, LBA_t sector, UINT count)
{
    assert(drive == 0 && sector + count <= 512);
    memcpy(buf, disk + sector * FF_MAX_SS, count * FF_MAX_SS);
    return RES_OK;
}
DRESULT disk_write(BYTE drive, const BYTE *buf, LBA_t sector, UINT count)
{
    assert(drive == 0 && sector + count <= 512);
    memcpy(disk + sector * FF_MAX_SS, buf, count * FF_MAX_SS);
    return RES_OK;
}
DRESULT disk_ioctl(BYTE drive, BYTE command, void *buf)
{
    assert(drive == 0);
    switch (command) {
    case CTRL_SYNC: return RES_OK;
    case GET_SECTOR_COUNT: *(LBA_t *)buf = 512; return RES_OK;
    case GET_SECTOR_SIZE: *(WORD *)buf = FF_MAX_SS; return RES_OK;
    case GET_BLOCK_SIZE: *(DWORD *)buf = 1; return RES_OK;
    default: return RES_PARERR;
    }
}
DWORD get_fattime(void) { return (2026 - 1980) << 25 | 12 << 21 | 8 << 16; }
void *ff_memalloc(UINT size) { return malloc(size); }
void ff_memfree(void *p) { free(p); }
int ff_mutex_create(int volume) { return pthread_mutex_init(&locks[volume], NULL) == 0; }
void ff_mutex_delete(int volume) { assert(pthread_mutex_destroy(&locks[volume]) == 0); }
int ff_mutex_take(int volume) { return pthread_mutex_lock(&locks[volume]) == 0; }
void ff_mutex_give(int volume) { assert(pthread_mutex_unlock(&locks[volume]) == 0); }

int main(void)
{
    assert(FF_CODE_PAGE == 437 && FF_USE_LFN && FF_LFN_UNICODE == 2);
    FATFS fs;
    BYTE work[FF_MAX_SS];
    MKFS_PARM options = {.fmt = FM_FAT | FM_SFD, .au_size = FF_MAX_SS};
    assert(f_mount(&fs, "0:", 0) == FR_OK);
    assert(f_mkfs("0:", &options, work, sizeof(work)) == FR_OK);
    assert(f_mount(&fs, "0:", 1) == FR_OK);
    const char *names[] = {"tracks_blk0.bin", "heard-stations.bin", "Ääkköset-Åbo.txt", "日本語.txt"};
    for (unsigned i = 0; i < sizeof(names) / sizeof(*names); i++) {
        FIL file;
        UINT size;
        assert(f_open(&file, names[i], FA_CREATE_ALWAYS | FA_WRITE) == FR_OK);
        assert(f_write(&file, "payload", 7, &size) == FR_OK && size == 7);
        assert(f_close(&file) == FR_OK);
    }
    assert(f_mount(NULL, "0:", 0) == FR_OK);
    assert(f_mount(&fs, "0:", 1) == FR_OK);
    for (unsigned i = 0; i < sizeof(names) / sizeof(*names); i++) {
        FIL file;
        UINT size;
        char data[8] = "";
        assert(f_open(&file, names[i], FA_READ) == FR_OK);
        assert(f_read(&file, data, 7, &size) == FR_OK && size == 7 && !strcmp(data, "payload"));
        assert(f_close(&file) == FR_OK);
        FILINFO info;
        assert(f_stat(names[i], &info) == FR_OK && !strcmp(info.fname, names[i]));
    }
    assert(f_mount(NULL, "0:", 0) == FR_OK);
    puts("PASS FatFs CP437: ASCII, Nordic and Japanese UTF-8 long filenames survive remount");
}
