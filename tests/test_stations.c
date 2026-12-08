#include "host/persistence.h"
#include <errno.h>
static bool fail_sync, fail_replace;
static int real_rename(const char *a, const char *b) { return rename(a, b); }
static int test_rename(const char *a, const char *b)
{
    if (fail_replace && strstr(a, ".tmp")) { errno = EIO; return -1; }
    return real_rename(a, b);
}
static int test_fsync(int fd) { (void)fd; return fail_sync ? -1 : 0; }
#define rename test_rename
#define fsync test_fsync
#include "../components/ui/stations.c"
#undef rename
#undef fsync

int main(void)
{
    count = 1;
    strcpy(list[0].call, "N0CALL");
    list[0].count = 1;
    assert(save());
    list[0].count = 2;
    fail_sync = true;
    assert(!save());
    fail_sync = false;
    count = 0;
    load();
    assert(count == 1 && list[0].count == 1);
    list[0].count = 3;
    fail_replace = true;
    assert(!save());
    fail_replace = false;
    count = 0;
    load();
    assert(count == 1 && list[0].count == 1);
    /* Power cut after old generation is renamed, before new is installed. */
    assert(real_rename(STATIONS_FILE, STATIONS_BAK) == 0);
    count = 0;
    load();
    assert(count == 1 && list[0].count == 1);
    list[0].count = 4;
    assert(save());
    count = 0;
    load();
    assert(count == 1 && list[0].count == 4);
    puts("PASS stations: failed sync/rename retains old list, boot backup recovery");
}
