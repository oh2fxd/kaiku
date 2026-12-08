#pragma once
#include <stdint.h>
typedef int err_t;
typedef struct { uint32_t addr; } ip_addr_t;
#define IP_IS_V4(a) ((a) != NULL)
#define ip_2_ip4(a) (a)
#define ip4_addr_get_u32(a) ((a)->addr)
#define LWIP_DNS_ADDRTYPE_IPV4 0
#define ERR_OK 0
#define ERR_INPROGRESS (-5)
err_t dns_gethostbyname_addrtype(const char *, ip_addr_t *,
    void (*)(const char *, const ip_addr_t *, void *), void *, unsigned);
