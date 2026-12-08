/* 
 * Copyright (C) 2026 Øyvind Hanssen, LA7ECA
 * 
 * Arctic Tracker - TCP client stuff. Open connection, read, write, HTTP post.
 *
 * Arctic Tracker is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This software is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details: 
 * <https://www.gnu.org/licenses/>.
 */

#include <string.h>
#include <stdatomic.h>
#include <fcntl.h>
#include "lwip/dns.h"
#include "lwip/tcpip.h"
#include "defines.h" 
#include "system.h"
#include "lwip/err.h"
#include "lwip/sockets.h"
#include "lwip/sys.h"
#include <lwip/netdb.h>
#include "networking.h"

#include "esp_http_client.h"
#include "esp_crt_bundle.h"


/* Return name/ip of connected host */
char* inet_chost(void);

#define TAG "tcp-cli"

static int sock = -1;
static unsigned socket_generation;
static mutex_t socket_lock;

void inet_init(void)
{
    socket_lock = mutex_create();
    configASSERT(socket_lock);
}

/* DNS owns a reference until its callback finishes, even if the caller times
 * out. Never hand a callback a pointer into a caller's stack. */
typedef struct {
    char host[64];
    ip_addr_t address;
    semaphore_t done;
    atomic_int refs;
    bool found;
} lookup_t;

static void lookup_release(lookup_t *q)
{
    if (atomic_fetch_sub(&q->refs, 1) == 1) {
        sem_delete(q->done);
        free(q);
    }
}

static void lookup_done(const char *name, const ip_addr_t *address, void *arg)
{
    (void)name;
    lookup_t *q = arg;
    q->found = address != NULL && IP_IS_V4(address);
    if (q->found) q->address = *address;
    sem_up(q->done);
    lookup_release(q);
}

static void lookup_start(void *arg)
{
    lookup_t *q = arg;
    ip_addr_t address;
    err_t err = dns_gethostbyname_addrtype(q->host, &address, lookup_done, q,
                                          LWIP_DNS_ADDRTYPE_IPV4);
    if (err != ERR_INPROGRESS)
        lookup_done(q->host, err == ERR_OK ? &address : NULL, q);
}

static int resolve_host(const char *host, struct in_addr *address)
{
    if (!host || strlen(host) >= 64) return EINVAL;
    lookup_t *q = calloc(1, sizeof(*q));
    if (!q) return ENOMEM;
    strcpy(q->host, host);
    q->done = sem_createBin();
    if (!q->done) { free(q); return ENOMEM; }
    atomic_init(&q->refs, 2);
    int result = ETIMEDOUT;
    if (tcpip_try_callback(lookup_start, q) != ERR_OK) {
        lookup_release(q);
        result = EAGAIN;
    } else if (xSemaphoreTake(q->done, pdMS_TO_TICKS(5000)) == pdTRUE) {
        result = q->found ? 0 : EHOSTUNREACH;
        if (q->found) address->s_addr = ip4_addr_get_u32(ip_2_ip4(&q->address));
    }
    lookup_release(q);
    return result;
}

static void close_locked(void)
{
    if (sock >= 0) {
        shutdown(sock, SHUT_RDWR);
        close(sock);
        sock = -1;
        socket_generation++;
    }
}


/**************************************************************************
 *  Open internet connection 
 **************************************************************************/

int  inet_open(char* host, int port) 
{   
    mutex_lock(socket_lock);
    close_locked();
    struct sockaddr_in dest_addr = {.sin_family = AF_INET, .sin_port = htons(port)};
    int err = port > 0 && port <= UINT16_MAX
        ? resolve_host(host, &dest_addr.sin_addr) : EINVAL;
    if (err) goto done;
    sock = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
    if (sock < 0) { err = errno; goto done; }
    if (fcntl(sock, F_SETFL, O_NONBLOCK) < 0) { err = errno; goto done; }
    if (connect(sock, (struct sockaddr *)&dest_addr, sizeof(dest_addr)) != 0) {
        if (errno != EINPROGRESS) { err = errno; goto done; }
        fd_set writefds;
        FD_ZERO(&writefds);
        FD_SET(sock, &writefds);
        struct timeval timeout = {.tv_sec = 10};
        int ready = select(sock + 1, NULL, &writefds, NULL, &timeout);
        if (ready <= 0) { err = ready == 0 ? ETIMEDOUT : errno; goto done; }
        socklen_t len = sizeof(err);
        if (getsockopt(sock, SOL_SOCKET, SO_ERROR, &err, &len) != 0)
            err = errno;
        if (err) goto done;
    }
    struct timeval rx_timeout = {.tv_sec = 1}, tx_timeout = {.tv_sec = 5};
    if (fcntl(sock, F_SETFL, 0) < 0 ||
        setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &rx_timeout, sizeof(rx_timeout)) < 0 ||
        setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tx_timeout, sizeof(tx_timeout)) < 0)
        err = errno;
done:
    if (err) {
        close_locked();
        ESP_LOGW(TAG, "Connect failed: %d", err);
    }
    mutex_unlock(socket_lock);
    return err;
}        
        
        
/***************************************************************************
 *  Close internet connection 
 ***************************************************************************/

void inet_close(void) 
{
    mutex_lock(socket_lock);
    close_locked();
    mutex_unlock(socket_lock);
}



bool inet_isConnected(void)
{
    mutex_lock(socket_lock);
    bool connected = sock >= 0;
    mutex_unlock(socket_lock);
    return connected;
}





/***************************************************************************
 *  Read data from connection 
 ***************************************************************************/

int inet_read(char* buf, int size) 
{
    if (!buf || size < 2) return -1;
    buf[0] = '\0';
    mutex_lock(socket_lock);
    int fd = sock;
    unsigned session = socket_generation;
    mutex_unlock(socket_lock);
    if (fd < 0) return -1;
    /* A quiet reader must not monopolize the serialized writer/close lock. */
    fd_set readers;
    FD_ZERO(&readers);
    FD_SET(fd, &readers);
    struct timeval timeout = {.tv_sec = 1};
    int ready = select(fd + 1, &readers, NULL, NULL, &timeout);
    int select_error = errno;
    mutex_lock(socket_lock);
    if (sock != fd || session != socket_generation) {
        mutex_unlock(socket_lock);
        return -1;
    }
    if (ready == 0 || (ready < 0 && select_error == EINTR)) {
        mutex_unlock(socket_lock);
        return INET_READ_IDLE;
    }
    /* Readiness is only a hint; never block while holding socket_lock. */
    int len = ready < 0 ? -1 : recv(sock, buf, size - 1, MSG_DONTWAIT);
    if (ready > 0 && len < 0 &&
        (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
        len = INET_READ_IDLE;
    else if (len <= 0)
        close_locked();
    if (len > 0) {
        while (len > 0 && (buf[len-1] == '\n' || buf[len-1] == '\r')) len--;
        buf[len] = '\0';
        if (len == 0) len = INET_READ_IDLE;
    }
    mutex_unlock(socket_lock);
    return len;
}




/***************************************************************************
 * Write data to connection 
 ***************************************************************************/

bool inet_write(char* data, int len)
{
    if (!data || len < 0) return false;
    mutex_lock(socket_lock);
    int sent = 0;
    TickType_t start = xTaskGetTickCount();
    while (sock >= 0 && sent < len &&
           xTaskGetTickCount() - start < pdMS_TO_TICKS(5000)) {
        int n = send(sock, data + sent, len - sent, 0);
        if (n <= 0) break;
        sent += n;
    }
    bool ok = sock >= 0 && sent == len;
    if (!ok) {
        ESP_LOGW(TAG, "Incomplete APRS-IS write (%d/%d)", sent, len);
        close_locked();
    }
    mutex_unlock(socket_lock);
    return ok;
}




/***************************************************************************
 * HTTP post 
 *  - URL, content-type, data, length-of-data
 ***************************************************************************/

int http_post(char* uri, char* ctype, char* data, int dlen) 
{
     esp_http_client_config_t config = {
        .url = uri,
        .method = HTTP_METHOD_POST, 
        .timeout_ms = 20000,
        
        /* We may configure this? See OTA */
        .cert_pem = NULL,
        .crt_bundle_attach = esp_crt_bundle_attach
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (client == NULL) {
        ESP_LOGE(TAG, "Failed to initialize HTTP client");
        return -1;
    }
    
    esp_http_client_set_header(client, "Content-Type", ctype);
    esp_http_client_set_post_field(client, data, dlen);
    esp_err_t err = esp_http_client_perform(client);

    int status = esp_http_client_get_status_code(client);
    if (err != ESP_OK) 
        ESP_LOGW(TAG,  "HTTP post failed. Status = %d", status);
        
    esp_http_client_cleanup(client);
    return err == ESP_OK ? status : -1;
}
