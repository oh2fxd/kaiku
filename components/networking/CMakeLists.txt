idf_component_register (
    SRCS "cmd_networking.c" "tcpclient.c" "tcpserver.c" "netmon.c" "logmon.c" "wifi.c" "restapi.c" "api_rest.c" "settings_validate.c" "fileserver.c" "security.c" "cuckoo_filter.c" "cert.c" "dupcheck.c"
    
    INCLUDE_DIRS "." "../../main" 
    REQUIRES console ui esp_http_client json esp_https_server mbedtls
    
)
