#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
out=$(mktemp -d /tmp/opencode/kaiku-tests-XXXXXX)
idf=${IDF_PATH:-/home/oh2fxd/esp/esp-idf-5.5}
json="$idf/components/json/cJSON"
flags=(-std=c11 -D_DEFAULT_SOURCE -g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-omit-frame-pointer)
cc "${flags[@]}" -pthread -include tests/host/host.h -I tests/host -I main -I components/aprs \
    tests/host/queue.c main/fbuf.c main/fbq.c components/aprs/ax25.c tests/test_frames.c \
    -o "$out/frames"
# Platform queues live for the lifetime of the firmware; focus ASan on invalid accesses.
ASAN_OPTIONS=detect_leaks=0 "$out/frames"
cc "${flags[@]}" -I "$json" -I components/networking \
    components/networking/settings_validate.c "$json/cJSON.c" tests/test_settings.c \
    -lm -o "$out/settings"
"$out/settings"
cc "${flags[@]}" -pthread -include tests/host/host.h -I tests/host -I main \
    tests/test_storage.c -o "$out/storage"
"$out/storage"
fat="$idf/components/fatfs/src"
cc "${flags[@]}" -pthread -DportTICK_PERIOD_MS=1 -I tests/host -I build-review/config -I "$fat" \
    tests/test_fatfs.c "$fat/ff.c" "$fat/ffunicode.c" -o "$out/fatfs"
"$out/fatfs"
cc "${flags[@]}" -pthread -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -include tests/host/network.h -I tests/host -I main \
    tests/test_tcp.c -o "$out/tcp"
ASAN_OPTIONS=detect_leaks=0 "$out/tcp"
cc "${flags[@]}" -pthread -include tests/host/persistence.h -I tests/host -I main \
    tests/test_trackstore.c -o "$out/trackstore"
(cd "$out" && ASAN_OPTIONS=detect_leaks=0 ./trackstore)
tls="$idf/components/mbedtls/mbedtls"
cc "${flags[@]}" -pthread -include tests/host/persistence.h -I tests/host -I main \
    -I "$tls/include" -I "$tls/library" -DMBEDTLS_CONFIG_FILE='"test_mbedtls_config.h"' \
    tests/test_ota.c "$tls/library/sha256.c" "$tls/library/platform_util.c" -o "$out/ota"
(cd "$out" && ./ota)
cc "${flags[@]}" -pthread -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -include tests/host/persistence.h -I tests/host -I main -I components/ui \
    tests/test_stations.c -lm -o "$out/stations"
(cd "$out" && ./stations)
cc "${flags[@]}" -I components/ui components/ui/aprs_pos.c components/ui/test_aprs_pos.c \
    -lm -o "$out/aprs-pos"
"$out/aprs-pos"
cc "${flags[@]}" -I components/ui tests/test_ui_events.c -o "$out/ui-events"
"$out/ui-events"
node --check webapp/app.js
node --check webapp/net.js
node tests/test_web.js
printf 'Host checks passed; binaries: %s\n' "$out"
