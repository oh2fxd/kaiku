#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "settings_validate.h"

static void check(const char *json, settings_group_t group, bool valid, const char *field)
{
    cJSON *root = cJSON_Parse(json);
    assert(root);
    char error[96] = "";
    bool result = settings_validate(root, group, 6, error, sizeof(error));
    if (result != valid) fprintf(stderr, "Unexpected validation: %s (%s)\n", json, error);
    assert(result == valid);
    if (field) assert(strstr(error, field));
    cJSON_Delete(root);
}

int main(void)
{
    check("{}", SETTINGS_WIFI, true, NULL);
    check("{\"appass\":\"tiny\"}", SETTINGS_WIFI, false, "appass");
    check("{\"ap_0_ssid\":\"test\",\"ap_0_pw\":null}", SETTINGS_WIFI, true, NULL);
    check("{\"ap_0_ssid\":\"test\",\"ap_0_pw\":\"\"}", SETTINGS_WIFI, true, NULL);
    check("{\"ap_0_pw\":\"12345678\"}", SETTINGS_WIFI, false, "SSID");
    check("{\"appass\":true}", SETTINGS_WIFI, false, "appass");
    check("{\"key\":\"a\",\"key\":\"b\"}", SETTINGS_WIFI, false, "key");
    const char *valid = "{\"digiOn\":0,\"wide1\":false,\"wide2\":true,\"sar\":1,"
        "\"igateOn\":1,\"igtrackOn\":true,\"igateBeacon\":30,\"port\":14580,"
        "\"passcode\":0,\"server\":\"example.invalid\",\"user\":\"N0CALL-15\",\"filter\":\"m/10\"}";
    check(valid, SETTINGS_DIGI_VHF, true, NULL);
    cJSON *root = cJSON_Parse(valid);
    assert(root);
    char error[96];
    cJSON_ReplaceItemInObjectCaseSensitive(root, "port", cJSON_CreateNumber(65536));
    assert(!settings_validate(root, SETTINGS_DIGI_VHF, 6, error, sizeof(error)));
    cJSON_ReplaceItemInObjectCaseSensitive(root, "port", cJSON_CreateNumber(14580.5));
    assert(!settings_validate(root, SETTINGS_DIGI_VHF, 6, error, sizeof(error)));
    cJSON_Delete(root);
    check("{\"trklog_on\":true,\"trkpost_on\":0,\"interv\":10,\"ttl\":24,"
          "\"url\":\"https://example.invalid/log\",\"fwurl\":\"\",\"fwwurl\":\"\"}",
          SETTINGS_MISC, true, NULL);
    check("{}", SETTINGS_APRS_VHF, false, "mycall");
    check("{\"trklog_on\":2}", SETTINGS_MISC, false, "trklog_on");
    puts("PASS settings: types, ranges, duplicates, passwords, legacy Boolean encoding");
}
