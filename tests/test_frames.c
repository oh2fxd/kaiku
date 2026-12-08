#include "host.h"
#include "fbuf.h"
#include "ax25.h"
#include "kaiku_ble_kiss.h"

static void check_bytes(FBUF *b, const char *bytes, size_t n)
{
    char copy[256];
    assert(n <= sizeof(copy) && b->length == n);
    assert(fbuf_read(b, n, copy) == n);
    assert(memcmp(bytes, copy, n) == 0);
}

static void boundaries(void)
{
    FBUF a, b;
    char bytes[96];
    for (unsigned i = 0; i < sizeof(bytes); i++) bytes[i] = (char)i;
    fbuf_new(&a, SRC_RX);
    assert(fbuf_eof(&a) && fbuf_getChar(&a) == 0);
    fbuf_write(&a, bytes, sizeof(bytes));
    b = fbuf_newRef(&a, SRC_DUPLICATE);
    for (unsigned i = 0; i <= sizeof(bytes); i++) {
        fbuf_rseek(&b, i);
        assert(i == sizeof(bytes) ? fbuf_eof(&b) : (uint8_t)fbuf_getChar(&b) == i);
    }
    fbuf_release(&a);
    check_bytes(&b, bytes, sizeof(bytes));
    FBUF prefix;
    fbuf_new(&prefix, SRC_RX);
    fbuf_putstr(&prefix, "hdr");
    assert(fbuf_connect(&prefix, &b, 32));
    char expected[67] = "hdr";
    memcpy(expected + 3, bytes + 32, 64);
    check_bytes(&prefix, expected, sizeof(expected));
    check_bytes(&b, bytes, sizeof(bytes));
    fbuf_release(&prefix);
    fbuf_new(&prefix, SRC_RX);
    fbuf_putstr(&prefix, "INSERT");
    fbuf_insert(&b, &prefix, 0);
    char inserted[102] = "INSERT";
    memcpy(inserted + 6, bytes, sizeof(bytes));
    check_bytes(&b, inserted, sizeof(inserted));
    fbuf_release(&prefix);
    fbuf_release(&b);

    fbuf_new(&a, SRC_RX);
    fbuf_write(&a, bytes, sizeof(bytes));
    for (unsigned i = sizeof(bytes); i; i--) {
        fbuf_removeLast(&a);
        assert(a.length == i - 1);
    }
    fbuf_release(&a);
    assert(fbuf_freeSlots() == FBUF_SLOTS);
}

static void malformed(void)
{
    for (unsigned len = 0; len < 80; len++) {
        FBUF b;
        fbuf_new(&b, SRC_USER);
        for (unsigned i = 0; i < len; i++) fbuf_putChar(&b, 0);
        addr_t from, to, digis[7];
        uint8_t ctrl, pid;
        assert(ax25_decode_header(&b, &from, &to, digis, &ctrl, &pid) == UINT8_MAX);
        fbuf_release(&b);
    }
    FBUF b;
    fbuf_new(&b, SRC_RX);
    char path[] = "WIDE1-1,WIDE2-2";
    ax25_aprs_header(&b, "N0CALL-15", "APRS", path);
    fbuf_putstr(&b, "!test");
    for (unsigned size = 1; size < 80; size++) {
        char out[81];
        memset(out, 0x7f, sizeof(out));
        int n = ax25_frame2str(out, size, &b);
        assert(n >= 0 && (unsigned)n < size && out[n] == 0 && out[size] == 0x7f);
    }
    fbuf_release(&b);
    assert(fbuf_freeSlots() == FBUF_SLOTS);
}

static void exhaustion(void)
{
    FBUF source, prefix, held[FBUF_SLOTS];
    fbuf_new(&source, SRC_RX);
    fbuf_putstr(&source, "payload");
    fbuf_new(&prefix, SRC_RX);
    fbuf_putstr(&prefix, "header");
    unsigned n = 0;
    while (fbuf_freeSlots()) fbuf_new(&held[n++], SRC_RX);
    assert(!fbuf_connect(&prefix, &source, 0));
    check_bytes(&prefix, "header", 6);
    check_bytes(&source, "payload", 7);
    while (n) fbuf_release(&held[--n]);
    fbuf_release(&prefix);
    fbuf_release(&source);
    fbuf_new(&source, SRC_RX);
    for (unsigned i = 0; i < UINT16_MAX; i++) fbuf_putChar(&source, 'x');
    assert(source.length == UINT16_MAX);
    fbuf_putChar(&source, 'y');
    assert(source.length == UINT16_MAX);
    fbuf_release(&source);
    assert(fbuf_freeSlots() == FBUF_SLOTS);
}

static void kiss_frames(void)
{
    const uint8_t controls[] = {0x01, 0x2f, 0x43, 0x03, 0x13, 0x00};
    addr_t from, to, digis[7], source, destination;
    str2addr(&source, "N0CALL", false);
    str2addr(&destination, "APRS", false);
    for (unsigned i = 0; i < sizeof(controls); i++) {
        FBUF b;
        uint8_t ctrl, pid;
        bool has_pid = (controls[i] & 1) == 0 || (controls[i] & 0xef) == 0x03;
        fbuf_new(&b, SRC_BLE);
        b.ble_generation = 42;
        ax25_encode_header(&b, &source, &destination, NULL, 0, controls[i], 0xf0);
        assert(b.length == (has_pid ? 16 : 15));
        assert(ax25_decode_header(&b, &from, &to, digis, &ctrl, &pid) == 0);
        assert(ctrl == controls[i] && pid == (has_pid ? 0xf0 : 0));
        assert(kaiku_ble_frame_current(&b, true, 42));
        assert(!kaiku_ble_frame_current(&b, false, 42));
        assert(!kaiku_ble_frame_current(&b, true, 43));
        FBUF ref = fbuf_newRef(&b, SRC_DUPLICATE);
        assert(ref.tag == SRC_BLE && ref.ble_generation == 42);
        assert(!kaiku_ble_frame_current(&ref, true, 43));
        fbuf_release(&ref);
        fbuf_release(&b);
        if (has_pid) {
            fbuf_new(&b, SRC_BLE);
            ax25_encode_header(&b, &source, &destination, NULL, 0, controls[i], 0xf0);
            fbuf_removeLast(&b);
            fbuf_reset(&b);
            assert(ax25_decode_header(&b, &from, &to, digis, &ctrl, &pid) == UINT8_MAX);
            fbuf_release(&b);
        }
    }
    assert(fbuf_freeSlots() == FBUF_SLOTS);
}

static FBQSW_t *bus;
static FBQ readers[3];
static void *consumer(void *arg)
{
    FBQ *q = arg;
    for (;;) {
        FBUF b = fbq_get(q);
        if (b.tag == SRC_SYSTEM) { fbuf_release(&b); break; }
        assert(b.length == 96);
        unsigned char first = fbuf_getChar(&b);
        while (!fbuf_eof(&b)) assert((unsigned char)fbuf_getChar(&b) == first);
        fbuf_release(&b);
    }
    return NULL;
}

static void *publisher(void *arg)
{
    unsigned seed = (uintptr_t)arg;
    for (unsigned i = 0; i < 10000; i++) {
        FBUF b;
        fbuf_new(&b, SRC_RX);
        for (unsigned j = 0; j < 96; j++) fbuf_putChar(&b, (char)(seed + i));
        if (!fbqsw_publish(bus, b)) fbuf_release(&b);
    }
    return NULL;
}

static void concurrency(void)
{
    bus = fbqsw_create(3);
    pthread_t consumers[3], producers[4];
    for (unsigned i = 0; i < 3; i++) {
        fbq_init(&readers[i], 4);
        assert(fbqsw_subscribe(bus, &readers[i]) == (int)i);
        assert(pthread_create(&consumers[i], NULL, consumer, &readers[i]) == 0);
    }
    for (unsigned i = 0; i < 4; i++)
        assert(pthread_create(&producers[i], NULL, publisher, (void *)(uintptr_t)i) == 0);
    for (unsigned i = 0; i < 4; i++) assert(pthread_join(producers[i], NULL) == 0);
    for (unsigned i = 0; i < 3; i++) {
        fbq_signal(&readers[i], SRC_SYSTEM);
        assert(pthread_join(consumers[i], NULL) == 0);
    }
    fbqsw_unsubscribe(bus, 1);
    assert(fbqsw_subscribe(bus, &readers[1]) == 1);
    FBUF b;
    fbuf_new(&b, SRC_RX);
    assert(fbqsw_publish(bus, b) == 3);
    for (unsigned i = 0; i < 3; i++) fbq_clear(&readers[i]);
    assert(fbuf_freeSlots() == FBUF_SLOTS);
}

int main(void)
{
    fbuf_init();
    boundaries();
    malformed();
    exhaustion();
    kiss_frames();
    concurrency();
    puts("PASS frames: bounds, immutable copies, AX.25, 40,000 concurrent publishes");
}
