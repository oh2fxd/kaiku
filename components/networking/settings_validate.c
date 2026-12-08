#include "settings_validate.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>

typedef enum { TEXT, INTEGER, NUMBER, BOOLEAN } kind_t;
typedef struct { const char *name; kind_t kind; double min, max; } rule_t;

static const rule_t aprs[] = {
    {"mycall", TEXT, 1, 9}, {"path", TEXT, 0, 69}, {"symbol", TEXT, 2, 2},
    {"comment", TEXT, 0, 39}, {"poslat", NUMBER, -90, 90},
    {"poslon", NUMBER, -180, 180}, {"maxpause", INTEGER, 0, 3600},
    {"minpause", INTEGER, 0, 250}, {"mindist", INTEGER, 0, 250},
    {"repeat", INTEGER, 0, 4}, {"turnlimit", INTEGER, 0, 360},
    {"crypto", BOOLEAN, 0, 0}, {"timestamp", BOOLEAN, 0, 0},
    {"compress", BOOLEAN, 0, 0}, {"altitude", BOOLEAN, 0, 0},
    {"extraturn", BOOLEAN, 0, 0}
};
static const rule_t vhf[] = {
    {"txfreq", INTEGER, 1440000, 1460000}, {"rxfreq", INTEGER, 1440000, 1460000},
    {"txlow", BOOLEAN, 0, 0}
};
static const rule_t lora[] = {
    {"lora_sf", INTEGER, 5, 12}, {"lora_cr", INTEGER, 5, 8},
    {"lora_alt_sf", INTEGER, 5, 12}, {"lora_alt_cr", INTEGER, 5, 8},
    {"txpower", INTEGER, 0, 6}, {"freq", INTEGER, 433000000, 436000000}
};
static const rule_t digi[] = {
    {"digiOn", BOOLEAN, 0, 0}, {"wide1", BOOLEAN, 0, 0},
    {"wide2", BOOLEAN, 0, 0}, {"sar", BOOLEAN, 0, 0},
    {"igateOn", BOOLEAN, 0, 0}, {"igtrackOn", BOOLEAN, 0, 0},
    {"igateBeacon", INTEGER, 0, 1440}, {"port", INTEGER, 1, 65535},
    {"passcode", INTEGER, 0, 65535}, {"server", TEXT, 1, 63},
    {"user", TEXT, 1, 9}, {"filter", TEXT, 0, 31}
};
static const rule_t digi_lora[] = {
    {"dualOn", BOOLEAN, 0, 0}, {"digimeta", BOOLEAN, 0, 0}
};
static const rule_t wifi[] = {
    {"appass", TEXT, 0, 63}, {"key", TEXT, 0, 63},
    {"apikey", TEXT, 0, 127}, {"cryptokey", TEXT, 0, 63}
};
static const rule_t misc[] = {
    {"trklog_on", BOOLEAN, 0, 0}, {"trkpost_on", BOOLEAN, 0, 0},
    {"interv", INTEGER, 0, 60}, {"ttl", INTEGER, 0, 250},
    {"url", TEXT, 1, 63}, {"fwurl", TEXT, 0, 255}, {"fwwurl", TEXT, 0, 255}
};

static bool printable(const char *s)
{
    for (; *s; s++)
        if ((unsigned char)*s < 32 || (unsigned char)*s == 127) return false;
    return true;
}

static const char *check_rules(const cJSON *root, const rule_t *rules, size_t n, bool optional)
{
    for (size_t i = 0; i < n; i++) {
        const rule_t *r = &rules[i];
        const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, r->name);
        if (!item && optional) continue;
        if (!item) return r->name;
        if (r->kind == BOOLEAN) {
            if (!cJSON_IsBool(item) && !(cJSON_IsNumber(item) &&
                (item->valuedouble == 0 || item->valuedouble == 1))) return r->name;
        } else if (r->kind == TEXT) {
            if (!cJSON_IsString(item) || !item->valuestring) return r->name;
            size_t len = strlen(item->valuestring);
            if (len < r->min || len > r->max || !printable(item->valuestring)) return r->name;
        } else {
            double x = item->valuedouble;
            if (!cJSON_IsNumber(item) || !isfinite(x) || x < r->min || x > r->max ||
                (r->kind == INTEGER && trunc(x) != x)) return r->name;
        }
    }
    return NULL;
}

static bool callsign_n(const char *s, size_t len)
{
    size_t i = 0;
    while (i < len && isalnum((unsigned char)s[i]) && (unsigned char)s[i] < 128) i++;
    if (i == 0 || i > 6) return false;
    if (i == len) return true;
    if (s[i++] != '-' || i == len || len - i > 2) return false;
    unsigned ssid = 0;
    while (i < len) {
        if (s[i] < '0' || s[i] > '9') return false;
        ssid = ssid * 10 + s[i++] - '0';
    }
    return ssid <= 15;
}

static bool path_valid(const char *path)
{
    unsigned count = 0;
    while (*path) {
        const char *end = strchr(path, ',');
        size_t len = end ? (size_t)(end - path) : strlen(path);
        if (++count > 7 || !callsign_n(path, len)) return false;
        if (!end) break;
        path = end + 1;
        if (!*path) return false;
    }
    return true;
}

static const char *text(const cJSON *root, const char *name)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, name);
    return cJSON_IsString(item) ? item->valuestring : "";
}

static bool url_valid(const char *s, bool https_only, bool empty_ok)
{
    if (!*s) return empty_ok;
    const char *host = NULL;
    if (!strncmp(s, "https://", 8)) host = s + 8;
    else if (!https_only && !strncmp(s, "http://", 7)) host = s + 7;
    if (!host || !*host || *host == '/') return false;
    return strpbrk(s, " \t\r\n") == NULL;
}

#define CHECK_TABLE(table, optional) \
    do { bad = check_rules(root, table, sizeof(table) / sizeof(table[0]), optional); \
         if (bad) goto invalid; } while (0)

bool settings_validate(const cJSON *root, settings_group_t group, int ap_slots,
                       char *error, size_t error_size)
{
    const char *bad = "object";
    if (!cJSON_IsObject(root)) goto invalid;
    /* Reject ambiguous documents rather than depending on first-key wins. */
    for (const cJSON *a = root->child; a; a = a->next)
        for (const cJSON *b = a->next; b; b = b->next)
            if (!strcmp(a->string, b->string)) { bad = a->string; goto invalid; }
    if (group == SETTINGS_APRS_VHF || group == SETTINGS_APRS_LORA) {
        CHECK_TABLE(aprs, false);
        if (group == SETTINGS_APRS_VHF) { CHECK_TABLE(vhf, false); }
        else { CHECK_TABLE(lora, false); }
        bad = "mycall";
        const char *call = text(root, bad);
        if (!callsign_n(call, strlen(call))) goto invalid;
        bad = "path";
        if (!path_valid(text(root, bad))) goto invalid;
        bad = "symbol";
        const char *symbol = text(root, bad);
        if (!(symbol[0] == '/' || symbol[0] == '\\' ||
              (symbol[0] >= '0' && symbol[0] <= '9') ||
              (symbol[0] >= 'A' && symbol[0] <= 'Z')) ||
            symbol[1] < '!' || symbol[1] > '~') goto invalid;
    } else if (group == SETTINGS_DIGI_VHF || group == SETTINGS_DIGI_LORA) {
        CHECK_TABLE(digi, false);
        if (group == SETTINGS_DIGI_LORA) { CHECK_TABLE(digi_lora, false); }
        bad = "user";
        const char *call = text(root, bad);
        if (!callsign_n(call, strlen(call))) goto invalid;
        bad = "server";
        const char *server = text(root, bad);
        if (strspn(server, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") !=
            strlen(server)) goto invalid;
    } else if (group == SETTINGS_WIFI) {
        CHECK_TABLE(wifi, true);
        bad = "appass";
        if (*text(root, bad) && strlen(text(root, bad)) < 8) goto invalid;
        for (int i = 0; i < ap_slots; i++) {
            char ssid[24], pw[24];
            snprintf(ssid, sizeof(ssid), "ap_%d_ssid", i);
            snprintf(pw, sizeof(pw), "ap_%d_pw", i);
            rule_t rule = {ssid, TEXT, 0, 31};
            bad = check_rules(root, &rule, 1, true);
            if (bad) { snprintf(error, error_size, "Invalid WiFi SSID in slot %d", i); return false; }
            const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, pw);
            if (item && !cJSON_IsNull(item)) {
                rule = (rule_t){pw, TEXT, 0, 63};
                bad = check_rules(root, &rule, 1, false);
                if (bad || (*text(root, pw) && strlen(text(root, pw)) < 8)) {
                    snprintf(error, error_size, "Invalid WiFi password in slot %d", i);
                    return false;
                }
            }
            if (item && !cJSON_GetObjectItemCaseSensitive(root, ssid)) {
                snprintf(error, error_size, "Password requires SSID in slot %d", i);
                return false;
            }
        }
    } else if (group == SETTINGS_MISC) {
        CHECK_TABLE(misc, false);
        bad = "url";
        if (!url_valid(text(root, bad), false, false)) goto invalid;
        bad = "fwurl";
        if (!url_valid(text(root, bad), true, true)) goto invalid;
        bad = "fwwurl";
        if (!url_valid(text(root, bad), true, true)) goto invalid;
        if (*text(root, bad) && !*text(root, "fwurl")) goto invalid;
    } else goto invalid;
    return true;
invalid:
    snprintf(error, error_size, "Invalid or missing setting: %s", bad);
    return false;
}
