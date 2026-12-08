/*
 * Definitions for wifi and internetworking. 
 * By LA7ECA, ohanssen@acm.org
 */ 

#ifndef _NETWORKING_H_
#define _NETWORKING_H_

#include "esp_wifi.h"
#include "fbuf.h"
#include "esp_netif.h"


#define AP_MAX_PASSWD_LEN 64
#define AP_MAX_ALTERNATIVES 6


typedef struct {
    char ssid[32];
    char passwd[AP_MAX_PASSWD_LEN];
} wifiAp_t; 

extern char default_ssid[];

typedef struct _serverinfo ServerInfo_t;
typedef struct sockaddr sockaddr_t;



/* WIFI functions */
bool   wifi_isEnabled(void);
bool   wifi_softAp_isEnabled();
int    wifi_softAp_clients(void);
bool   wifi_isConnected(void);
void   wifi_waitConnected(void);
void   wifi_suspend(bool susp);
bool   wifi_isSuspended();
void   wifi_endPause();
void   wifi_init(void);
void   wifi_enable(bool);
void   wifi_enable_softAp(bool);
bool   wifi_startScan(void);
char*  wifi_getStatus(void);
char*  wifi_authMode(int); 
int    wifi_getApCount(void);
void   wifi_waitScan(void);
char*  wifi_getConnectedAp(char*);
bool   wifi_getApAlt(int n, wifiAp_t* res);
void   wifi_setApAlt(int n, wifiAp_t* ap);
void   wifi_deleteApAlt(int n);
bool   wifi_inScanList(char* ssid);
char*  wifi_getIpAddr(char* buf);
char*  wifi_getApSsid(char* buf);
char*  wifi_getApIp(char* buf);


esp_netif_ip_info_t wifi_getIpInfo(void);
wifi_ap_record_t * wifi_getApList(void);

/* Web server */
void   httpd_enable(bool);

/* Utilities */
char* mac2str(uint8_t *x);
void  str2ip(esp_ip4_addr_t *ip, char* str);
char* sockaddr2ip(sockaddr_t *sa, char *buf);

/* TCP server, netmon */
ServerInfo_t * tcpserver_start(int port, TaskFunction_t worker, int stack, char* name);
void tcpserver_stop(ServerInfo_t *srv);
void netmon_start();
void netmon_stop();
void netmon_init();

/* UDP logger, logmon */
void logmon_start();
void logmon_stop();
void logmon_init();


/* TCP client */
void inet_init(void);
int  inet_open(char* host, int port);
void inet_close(void);
int  inet_read(char* buf, int size);
/* -2 means an idle read (or a blank line), 0 means EOF. size includes NUL. */
#define INET_READ_IDLE (-2)
bool inet_write(char* data, int len);
bool inet_isConnected(void);
int  http_post(char* uri, char* ctype, char* data, int dlen);

#endif
