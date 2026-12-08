#include "host/network.h"
#include "host/lwip/sockets.h"
#include <time.h>

static pthread_mutex_t coordination = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t progress = PTHREAD_COND_INITIALIZER;
static bool waiting, pause_ready, ready_paused, release_ready;

TickType_t xTaskGetTickCount(void)
{
    struct timespec now;
    assert(clock_gettime(CLOCK_MONOTONIC, &now) == 0);
    return (TickType_t)(now.tv_sec * 1000 + now.tv_nsec / 1000000);
}

static int host_select(int n, fd_set *r, fd_set *w, fd_set *e, struct timeval *timeout)
{
    mutex_lock(&coordination);
    waiting = true;
    assert(pthread_cond_broadcast(&progress) == 0);
    mutex_unlock(&coordination);
    int result = select(n, r, w, e, timeout);
    mutex_lock(&coordination);
    if (pause_ready && result > 0) {
        ready_paused = true;
        assert(pthread_cond_broadcast(&progress) == 0);
        while (!release_ready) assert(pthread_cond_wait(&progress, &coordination) == 0);
    }
    mutex_unlock(&coordination);
    return result;
}

#define select host_select
#include "../components/networking/tcpclient.c"
#undef select

static int read_result;
static char received[32];
static void *reader(void *unused)
{
    (void)unused;
    read_result = inet_read(received, sizeof(received));
    return NULL;
}

static void wait_for(bool *state)
{
    struct timespec limit;
    assert(clock_gettime(CLOCK_REALTIME, &limit) == 0);
    limit.tv_sec += 3;
    mutex_lock(&coordination);
    while (!*state) assert(pthread_cond_timedwait(&progress, &coordination, &limit) == 0);
    mutex_unlock(&coordination);
}

int main(void)
{
    inet_init();
    int pair[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    sock = pair[0];
    pthread_t thread;
    assert(pthread_create(&thread, NULL, reader, NULL) == 0);
    wait_for(&waiting);
    TickType_t start = xTaskGetTickCount();
    assert(inet_write("outbound", 8));
    assert(xTaskGetTickCount() - start < 500);
    char copy[32];
    assert(recv(pair[1], copy, sizeof(copy), MSG_DONTWAIT) == 8);
    assert(send(pair[1], "ack\r\n", 5, 0) == 5);
    assert(pthread_join(thread, NULL) == 0);
    assert(read_result == 3 && !strcmp(received, "ack"));

    waiting = false;
    pause_ready = true;
    assert(pthread_create(&thread, NULL, reader, NULL) == 0);
    wait_for(&waiting);
    assert(send(pair[1], "old", 3, 0) == 3);
    wait_for(&ready_paused);
    int old_fd = sock;
    inet_close();
    close(pair[1]);
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    assert(pair[0] == old_fd); /* The OS has reused the descriptor. */
    sock = pair[0];
    assert(send(pair[1], "new", 3, 0) == 3);
    mutex_lock(&coordination);
    release_ready = true;
    assert(pthread_cond_broadcast(&progress) == 0);
    mutex_unlock(&coordination);
    assert(pthread_join(thread, NULL) == 0 && read_result == -1);
    assert(inet_read(copy, sizeof(copy)) == 3 && !strcmp(copy, "new"));
    inet_close();
    close(pair[1]);
    puts("PASS TCP: idle reader does not block writes, reused fd cannot leak sessions");
}
