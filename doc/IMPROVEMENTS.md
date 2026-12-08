# Local changes against upstream ArcticTracker-ESP32

Current Kaiku builds require an explicitly configured API key for web UI and REST access. The behavior described in the earlier change notes reflects the firmware at the time of each change. See [REST API and security](../README.md#rest-api-and-security) for provisioning and update instructions.

This firmware, **Kaiku**, is a fork of
[`Hamlabs/ArcticTracker-ESP32`](https://github.com/Hamlabs/ArcticTracker-ESP32)
by **Øyvind Hanssen, LA7ECA**, at commit `8bfe755` ("Authenticated messages",
2026-11-21), upstream version `v4.2`; this fork reports `v4.6`. All credit for
the original design, firmware and hardware belongs to him. See the "Credits and
lineage" section of the README.
It was developed and tested on two **LilyGo T-TWR REV2.1** boards (SKU H710,
SA868 VHF 134–174 MHz, AXP2101 PMU, SH1106 128×64 OLED), one running the iGate
profile and one the tracker profile. Station-specific values in the notes below
are replaced with `N0CALL`/`192.168.1.x`; the firmware itself starts unconfigured
(see "Building and first start" in the README).

Everything below is a deliberate deviation from upstream. Nothing has been
pushed back upstream.

---

## 1. Radio: nothing could ever transmit (CSMA blocked forever)

**Symptom.** `testpacket` reached the HDLC encoder and then stopped. The log
showed an endless `radio: Reply: RSSI=058/059/060`.

**Cause.** `sa8_wait_channel_ready()` in `components/radio/sa868.c` is a
carrier-sense loop: `while (_on && sa8_getRssi() >= RSSI_THRESHOLD) sleepMs(200);`
with upstream `#define RSSI_THRESHOLD 55`. The SA868 `AT+RSSI?` scale rises with
signal strength (datasheet V1.3), and the idle noise floor at this location is
**56–60**. Idle was permanently "busy", so the transmitter never keyed.

**Change.** `RSSI_THRESHOLD` 55 → **90** (a real signal measured 112–113).
Marked temporary in the comment; it should be re-measured at the final site.

*File:* `components/radio/sa868.c`

---

## 2. Receiver: AFSK decoding only starts on a squelch edge

**Symptom.** The iGate heard nothing (`Last heard a station directly: 16d ago`
on aprs.fi), while a manually keyed tone produced RSSI 112.

**Cause.** In `components/radio/afsk.c` reception is started by
`_squelch_handler()` → `afsk_rx_start()`, i.e. only when the SA868 squelch line
opens. At this noise floor the hardware squelch never opens, so the decoder was
never armed.

**Change (configuration, no code).** `squelch 0` on both boards. Zero selects
Arctic Tracker's software squelch (`hdl_squelch` → `afsk_setSquelchOff(true)`,
also applied by `afsk_init()` when `TRX_SQUELCH == 0`), and the sampler loop
`while (radio_getSquelch() || afsk_isSquelchOff())` then always runs.

**Verified** in both directions after cold reboots:

```
N0CALL-9 >APAR40:The lazy brown dog jumps over the quick fox 1234567890   (tracker → iGate)
N0CALL-10>APAR40:The lazy brown dog jumps over the quick fox 1234567890   (iGate → tracker)
```

---

## 3. GPS: configured position was ignored when a GNSS module exists

**Symptom.** The tracker only ever sent `>` status packets, never a position
report, although a static position was configured.

**Cause.** `gps_getstored()` (in `main/gps.c`) skipped the stored `pos`
parameter whenever `gps_is_present()` was true, even without a fix. Indoors the
receiver reports "module present, no fix", so the static position was dropped.

**Change.** Guard is now only `if (n == 0)`; a real fix still overrides the
stored position as soon as one arrives.

*File:* `main/gps.c`

---

## 4. WiFi: one failed join made the board unreachable for five minutes

**Cause.** In `components/networking/wifi.c` the autoconnect task suspended
WiFi after the *first* failed join, and the suspend lasts `AUTOCONNECT_PERIOD`
(300 s, `main/defines.h`). After a reboot it was easy to lose the device.

**Change.** Suspend only after **three** consecutive failures (`n > 2`).

*File:* `components/networking/wifi.c`

---

## 5. Display: boot splash hung on the status screen

**Cause.** `ui_init()` called `status_show()`, but `main.c` runs `ui_init()`
*before* `batt_init()`; the status screen reads the PMU over I2C, so the board
appeared stuck on the splash.

**Change.** `ui_init()` draws only the welcome screen; `main/main.c` now does
`ui_init(); batt_init(); sleepMs(3000); status_show();`.

*Files:* `components/ui/ui.c`, `main/main.c`

---

## 6. Display: status screen 1 rebuilt

Old layout: callsign top left, frequency with voltage at the right, path with
percentage at the right, role at the bottom.

New layout on 128×64:

```
┌──────────────────────────────────────────┐
│ APRS  g d F c            4.12V  ▮🔋      │  heading: screen name, flags,
│ 144.800 MHz                 WIDE1-1      │  voltage, battery icon
│                                          │
│              N0CALL-10                   │  centred, double height
│                                          │
│ 192.168.1.20                 iGate       │  network left, role right
└──────────────────────────────────────────┘
```

* Battery icon at the top right replaced the separate voltage/percentage text.
  The bolt is drawn **inside** the battery body while charging
  (`batt_charge()`, `batt_chgComplete()` or VBUS present); a bar along the
  bottom of the body still shows the level. Not charging: three fill bars
  (>80 %, >55 %, >30 %).
* Voltage sits to the **left of the icon**; the percentage is gone.
* **Callsign centred**, horizontally and in the middle of the screen area.
* **Frequency and path below the top separator**, path right-aligned.
* Bottom row: LAN IP (or `AP 192.168.4.1` when serving SoftAP, `no net`
  otherwise) on the left, role (`iGate` / `Tracker`) right-aligned.

New helpers: `disp_batt(x,y,lvl,charging)` and `disp_textWidth(str)` in
`components/ui/display.c` (the latter mirrors the advance arithmetic of
`disp_writeText`, so text can be centred).

*Files:* `components/ui/gui_status.c`, `components/ui/display.c`,
`components/ui/gui.h`

### Heading flags

| Flag | Meaning |
|---|---|
| `g` | WiFi connected **and** iGate mode enabled (APRS-IS uplink healthy) |
| `d` | Digipeater enabled |
| `F` | GNSS has a fix (capital F; a stored position does not set it) |
| `c` | Payload encryption enabled (`CRYPTO.on`) |

Only set flags are drawn — an empty slot means "off", not "unknown".

---

## 7. Display: welcome screen

Hand-drawn tower/walker icons were removed; the splash is now one centred bold
line `Arctic iGate` or `Arctic Tracker`, taken from the live `IGATE.on` setting
instead of a compile-time constant. The welcome screen is no longer part of the
screen rotation (`NSCREENS` 10 → 9).

*Files:* `components/ui/gui_menu.c`, `components/ui/gui_status.c`

---

## 8. Web UI replaced: 376 kB SPA → 20 kB vanilla

The upstream web UI is a single-page app built from jQuery, Mithril,
mithril-stream, localforage, a 36 kB minified settings bundle and 160 kB of
images — 376 kB in a FAT partition, all of it served over the ESP32's TLS
stack.

Replacement, served from the same `webapp` partition:

| File | Size | Purpose |
|---|---|---|
| `index.html` | 1.3 kB | shell, tab bar, unlock dialog |
| `app.css` | 3.7 kB | dark, mobile first, no fonts or images (now inlined into `index.html`, see §23) |
| `net.js` | 2.7 kB | HMAC client (WebCrypto) |
| `app.js` | 12 kB | Status / APRS / Digi / WiFi / Misc views |

No build step, no dependencies. The REST API and its authentication are
unchanged — `net.js` re-implements exactly what `security.c` verifies:

```
key = PBKDF2-HMAC-SHA256(API.KEY, SALT_APIKEY, 16384, 32 bytes)
msg = nonce(12 b64 chars) + base64(sha256(body))
sig = base64(HMAC-SHA256(key, msg))
    Authorization: Arctic-Hmac tracker;<nonce>;<sig>
```

The API key is entered once and kept in `localStorage`; every response is
checked, a rejected key re-opens the dialog. Saving a view GETs the current
object, merges the form values and PUTs the whole object, because the firmware
handlers overwrite every field they know about (missing JSON keys become `0`
or an empty string).



**Verified** against both boards: all four files return 200, every GET works,
a `misc` GET→PUT round-trip leaves the configuration unchanged, and a wrong API
key is rejected with 401.

---

## 9. Build environment

Upstream does not build as-is with a current toolchain. Required setup:

* **ESP-IDF v5.5.6** (`~/esp/esp-idf-5.5`), target `esp32s3`.
* **CMake 3.31.8** — `main/CMakeLists.txt` requires ≥ 3.30 and IDF 5.5 no longer
  bundles CMake; CMake 4.x is rejected (drops pre-3.5 compatibility).
* **XPowersLib pinned to v0.3.1** — upstream calls
  `PMU.fuelGaugeControl(true,true)`, removed in `85213b2` (2025-11-06).
* `idf.py add-dependency "espressif/led_strip^2.5.3"` and
  `"espressif/mdns^1.2.4"` (creates `main/idf_component.yml`); mDNS is no
  longer bundled in IDF.
* `components/networking/CMakeLists.txt`: `REQUIRES ... cjson` → `json` (the
  IDF component is still called `json`).
* `CONFIG_ESP_MAIN_TASK_STACK_SIZE` 4096 → **8192**: the first boot formatted
  the FAT `storage` partition and overflowed the main task stack.
* `CONFIG_I2C_SKIP_LEGACY_CONFLICT_CHECK=y`: `main/system.h` includes the
  legacy `driver/adc.h`, which links the legacy `driver` component next to the
  driver_ng I2C used by `pmu.cpp`. Without it the board aborts in
  `check_i2c_driver_conflict()` during global constructors.

*Files:* `sdkconfig.defaults`, Sdkconfig, `components/networking/CMakeLists.txt`

---

## 10. Example station configuration

What the two reference boards were given, for anyone repeating the setup. None
of this is in the firmware - the defaults are `NOCALL` and everything off.

* `mycall <CALL>-10` (iGate) / `mycall <CALL>-9` (tracker), symbol `/-` (house)
  and `/>` (car), path `WIDE1-1`
* WiFi via `wifi "<ssid>" "<pass>"`; the box is reached by IP address
* `squelch 0` (see §2), `volume 1`, `reportbeep off`
* iGate role: `igate on`, `rotate.aprs2.net:14580`, user `<CALL>`, the passcode
  derived from that callsign, filter `m/100`; digipeater off
* Tracker role: `igate off` (two iGates sharing one APRS-IS login would kick
  each other off), same server for the track log
* API key left at the firmware default `123456789` while commissioning, so the
  browser prompt is easy to answer. It should be changed from the **WiFi** tab
  or the shell (`apikey ...`) before the device is exposed; it is never stored
  in the repository.

---

## Known limitations / unverified

* `RSSI_THRESHOLD = 90` is a stop-gap based on one noise-floor measurement.
* The OLED status screen but not the TX/RX splash screens (see §11) has been
  seen on a real panel; the splash layouts are built and flashed, and were
  only checked as 128x64 renderings beforehand.
* Upstream describes the AFSK RX decoder as work in progress; real-traffic
  decoding has been proven with locally generated frames and with two boards
  hearing each other, not over long distances.
* Webapp OTA (`webapp-upgrade`) still runs from the serial shell only; the web
  UI can push firmware OTA but not the webapp.


---

## 11. TX/RX splash screens (`components/ui/gui_splash.c`)

*Upstream behaviour:* the rotating status screens only; `Transmitting..` exists
on the RXTX screen when that screen happens to be visible. Nothing marks a
received frame.

*Change:* a frame that is transmitted or received takes the display for a
moment and then the rotation resumes.

* TX splash (1.8 s): a framed panel holding only `TX` in the bold high font
  with three radiating arcs on each side (drawn pixel by pixel with
  `draw_wave()`) - no addresses, no payload, no path. The intent is a logo,
  not a report. Drawn from `hdlc_txencoder()` just before
  `hdlc_encode_frames()`; consuming the buffer there is safe because that
  function rewinds it.
* RX splash (10 s, restarted by each new frame): the same panel, with `RX` in
  the bold high font at y=6, a rule at y=24, the station's callsign in the
  bold high font at y=27, and at y=45 the distance (m below 1 km, one decimal
  below 10 km, whole km above) plus a 16-point compass name for the bearing
  from us to it (`12.4km NE`). The frame's RSSI is right-aligned at y=54 as
  `-93dBm` when the decoder reports one. No APRS symbol, no compass graphic,
  no payload, path, speed or time. `bearing_name()` maps degrees to
  N/NNE/NE/ENE/E/ESE/SE/SSE/S/SSW/SW/WSW/W/WNW/NW/NNW. The distance line
  needs our own position (`gps_get_pos()`); without one the callsign stays
  centred and the line is skipped. Displays shorter than 60 rows get a compact
  two-line layout without the frame.
* The GUI thread (`gui_thread()` in `gui_menu.c`) skips `status_show()` while
  `splash_active()`, so the splash is not overwritten by the rotation.
* Both splashes yield to the message popup (`msg_is_active()`), which wins.
* A splash wakes the panel (`disp_backlight()`), because otherwise the power
  timers leave it dimmed or off and the splash would be invisible. If the panel
  was asleep (`disp_isAsleep()`), `splash_active()` puts it back to sleep when
  the splash expires, so continuous traffic cannot hold the display on.

*Files:* `components/ui/gui_splash.c` (new), `components/ui/gui.h`,
`components/ui/CMakeLists.txt` (added `esp_timer`), `components/ui/gui_menu.c`,
`components/afsk/hdlc_encoder.c`, `main/main.c` (`splash_init()` after the HDLC
decoder exists).

*Location note:* the splash draws from its own task and takes a mutex, but it is
not synchronised with a `status_show()` that is already in progress, so in the
worst case one frame is garbled before the splash paints over it. The same
trade-off exists in upstream `msg_show()`.

---

## 12. RX history (`GET /api/rx` + web UI tab)

The RX subscriber that draws the splash also keeps a ring buffer of the last
**16** frames (`RX_HIST_MAX`), with time, RSSI and the TNC2 string. New endpoint
`GET /api/rx` (same HMAC auth as the rest of the API) returns them newest first:

```json
[{"t":1764168174,"rssi":112,"frame":"N0CALL-9>APAR40,WIDE1-1:!6513.50N/..."}]
```

The web UI's **RX** tab renders time, stations, path, payload and RSSI, and
refreshes every 5 s while visible.

*Files:* `components/ui/gui_splash.c`, `components/networking/api_rest.c`,
`webapp/{index.html,app.js,net.js}`.

*Cost:* ~16 x 96 B of static RAM plus one 3.4 kB task stack.

---

## 13. Web UI: five tabs, title follows the role

`/api/digi → igateOn` decides whether the page calls itself **Arctic iGate** or
**Arctic Tracker**, in both the browser tab and the header. The last known role
is cached in `localStorage` so a reload shows the right name immediately, and it
updates when the iGate switch is saved. The role only arrives with an
authenticated request, so on a brand-new browser the neutral title `Arctic` is
shown until the key is entered.

*Files:* `webapp/app.js`, `webapp/index.html`.


---

## 14. APRS position decoding (`components/ui/aprs_pos.c`)

The RX splash shows where the heard station is, so the information field has to
be decoded: uncompressed (`!DDMM.hhN/DDMhh.hhW>ddd/sss`) and compressed
(`/YYYYXXXX$csT`, base-91). Mic-E and objects are reported as "no position".

The decoder has no ESP-IDF dependencies so it can be tested on the workstation:

```
cc -I components/ui components/ui/aprs_pos.c \
   components/ui/test_aprs_pos.c -lm -o /tmp/test_aprs_pos
/tmp/test_aprs_pos
```

The test includes a frame captured on air during bring-up
(`!/6513.50N/02701.44E>088/012 Kaiku`) which decodes to 65.2250 N
027.0240 E, symbol `>`, course 88, and it passes.

*Files:* `components/ui/aprs_pos.{c,h}` (new), `components/ui/test_aprs_pos.c`
(host test, not built by `idf.py`), `components/ui/gui_splash.c`.

---

## 15. TX power in the web UI

The SA868 has a hardware power switch on GPIO40 (`RADIO_PIN_LOWPWR`), driven by
`sa8_setLowTxPower()`: **`txlow off` = 2 W (default), `txlow on` = 0.5 W**.
`/api/aprs` now carries `txlow` (GET and PUT, the PUT also calls `hdl_txlow()`),
and the APRS tab has a "Low TX power (0.5 W; off = 2 W)" checkbox.

Do not confuse this with `TXPOWER` (0..6): that is the LoRa PA setting in
`components/radio/lora1268.c` and does nothing on the VHF T-TWR.

*Files:* `components/networking/api_rest.c`, `webapp/app.js`.

---

## 16. Web UI reduced to what the role needs

Encryption is gone from the UI too: the "Encrypt payload" checkbox (Tracker tab)
and the "Payload crypto key" field (WiFi tab) were removed. Encryption stays
available from the shell (`crypto`, `cryptokey`) for anyone who wants it, but
it cannot be switched on by accident - an encrypted payload is unreadable on
APRS-IS.

Credentials were removed from the UI for the same reason: the API key and the
track-log server key are no longer editable from the browser (a mistyped key
locks the UI out of the device). Both are set from the serial shell (`apikey`,
`tracklog`). The WiFi tab is now networks and SoftAP only.

Tabs: **Status, RX, Tracker, iGate, WiFi**. The digipeater controls, the track
log settings and the OTA button were removed from the page (the firmware still
has them; they stay reachable from the shell: `digi on`, `wide1 on`, `trklog`,
`fw-upgrade`). The iGate tab holds APRS-IS only: on/off, gate own reports,
server, port, user, passcode, filter. The Tracker tab keeps callsign, symbol,
path, comment, TX frequency, low power, max/min pause, min distance, compressed
position and encryption.

Because the client does GET -> merge -> PUT, the fields that are no longer on
the page keep their stored values.

The iGate board is configured with `tracker off`, so it does not transmit its own
position reports - it only receives and gates. Turning reporting back on is
`tracker on` followed by a reboot (upstream `tracker_off()` is a no-op and the
task does not restart cleanly without a restart).

*Files:* `webapp/{index.html,app.js,net.js}`.

---

## 17. Static position in the web UI (map picker)

*Upstream behaviour:* the position can only be set from the serial shell
(`pos <lat> <lon>`), stored as the binary NVS parameter `pos` (`latlong_t`).

*Change:* `/api/aprs` now carries `poslat`/`poslon` (decimal degrees, 0/0 =
not set). GET reads the `pos` parameter, PUT writes it (or deletes it when both
are 0) and calls `gps_getstored()` immediately, so distance and bearing on the
RX splash work without a reboot. The **Tracker** tab gained a "Static
position" section with a Leaflet map (unpkg CDN, OpenStreetMap tiles) and two
coordinate inputs: clicking the map writes the coordinates into the inputs and
they are saved with the normal Save button. If the CDN cannot be reached the
map area shows a hint and the inputs still work.

`main/main.c` now calls `gps_getstored()` at boot for every role. Previously
only the tracker task loaded the stored position, so an iGate with
`tracker off` had no position at all and could not show distance/bearing.

## 18. Beacon rate: `MAXPAUSE` and `STATUSTIME` are 16-bit

*Upstream behaviour:* `MAXPAUSE` was a byte parameter (0..250 s), so the
slowest position beacon was about 4 minutes; `STATUSTIME` counted tracker loop
iterations (10 s each) in a byte, so the slowest status report was ~42 minutes.

*Change:* both use `get_u16_param`/`set_u16_param` and the shell setting macros
`CMD_U16_SETTING` with an upper limit of 3600 (`maxpause` seconds,
`statustime` loops of ~10 s). `/api/aprs` reads and writes `maxpause` as
16-bit. `TRACKER_SLEEP_TIME` in `main/defines.h` sets the loop period (the
tracker sleeps `TRACKER_SLEEP_TIME - GPS_FIX_TIME`, then spends `GPS_FIX_TIME`
waiting for a fix); it is 15 s here, so the shortest interval the tracker can
beacon at is 15 s and `maxpause` is counted in those loops.

Values used on this tracker: `maxpause 15` (a position report every 15 s while
testing reception) and `statustime 720` (status every ~3 h at the 15 s loop).
For normal operation `maxpause 3600` gives the hourly beacon. Note that 15 s
beacons are 240 packets per hour, which is far outside normal APRS practice -
rate-limit filters on APRS-IS and polite beaconing expect minutes, not seconds.
Old NVS entries were stored as bytes, so the two values had to be set again
from the shell after the firmware change (`get_u16_param` falls back to the
default when the stored type does not match).

## 19. Station symbol picker

The Tracker tab's symbol field is a `select` built from a table of common
APRS symbols (`/>` car, `/v` van, `/[` human, `/-` house, `/#` digipeater,
`/&` iGate, ...); the stored value is added as "Current (...)" when it is not in
the table, so an unusual symbol is never silently replaced. Typing the two
characters by hand is no longer possible in the UI - the shell (`symbol`) still
accepts any value matching `REGEX_APRSSYM`.

## 20. APRS-IS passcode calculator

The iGate tab fills in the APRS-IS passcode automatically: editing the "APRS-IS
user" field recomputes it with the standard hash (0x73e2 XOR each character
shifted by 8 on even positions, masked to 15 bits, SSID ignored,
case-insensitive). `N0CALL` → `13023`. The field stays editable, and it is only
filled at page load when the stored value is 0, so a passcode that was set on
purpose is never overwritten.

## 21. Renamed to Kaiku

The fork is not presented as "Arctic Tracker" so it cannot be confused with
upstream, but the lineage stays visible in the README and in every original
copyright header. The name is **Kaiku** - Finnish for *echo*: a position report
echoes outward through the digipeaters, which is what the device does. It is
deliberately not a place name and not a role: `iGate` and `Tracker` are the
two profiles of one firmware, and the digipeater is an independent function
that either profile can enable, so none of those words is part of the name.

Renamed: `FW_NAME` ("Kaiku", version `v4.5`), the boot welcome screen
(`Kaiku iGate` / `Kaiku Tracker`), the web UI title and header, the default APRS
comment, the default SoftAP SSID prefix (`Kaiku_<call>`), the mDNS hostname
(`kaiku-<call>.local`, instance `Kaiku: <call>`) and the certificate CN. The
CMake project is now `Kaiku`, so the build produces `build/Kaiku.bin`.

Deliberately **not** renamed, and why:

* Every file keeps its original copyright and GPL header - that is the
  attribution to the original author and removing it would break the licence.
* `Arctic-Hmac` in `components/networking/security.c` is the HTTP
  authentication scheme on the wire; upstream's web client and any script that
  talks to the API depend on it.
* `ARCTIC3`, `ARCTIC4`, `CONFIG_ARCTIC4` and the `DEVICE_STRING` values name the
  original hardware family, not this fork.
* The README still names upstream, the original documentation site and the
  original hardware.

## 22. Position source follows the role

*Upstream behaviour:* a static position (`pos`) was used as a fallback for the
tracker whenever the GNSS had no fix, on every role.

*Change:* the role decides where the position comes from.

* **iGate** (`IGATE.on` true at boot): only the static position from the web UI
  is used. `gps_get_pos()` returns the stored position and `gps_is_fixed()`
  reports it, so the RX splash has a distance and a bearing. A GNSS fix is
  ignored — an iGate is fixed to one spot by definition and must not move on
  the map if the antenna sees satellites.
* **Tracker**: only the GNSS fix is used. `gps_getstored()` is a no-op when the
  device is not in static mode, so a configured position is never transmitted
  and `gps_is_fixed()` is the real fix. Without a fix the tracker sends status
  packets (and objects) instead of a position report, exactly like upstream
  before the fallback was added.

`main/main.c` calls `gps_set_static_only(GET_BOOL_PARAM("IGATE.on", …))` once at
startup, right before `gps_getstored()`. Changing the role therefore needs a
reboot, which the iGate/tracker toggle already suggests.

The Tracker tab explains the rule in its "Static position" hint, so nobody
expects a static position to be transmitted by a tracker.

## 23. Stylesheet inlined

The device serves its files from a FAT partition over TLS, and a new TLS
handshake plus flash read takes 0.5–1.6 s per file. With the stylesheet as a
separate request the first paint could happen before it arrived, and the page
showed as unstyled HTML (seen twice in headless Chrome). The 7 kB stylesheet is
therefore inlined in a `<style>` block in `index.html`; the UI now paints styled
with a single request. `net.js` and `app.js` stay external - they do not block
rendering.

The map library (Leaflet) is loaded lazily from unpkg only when the Tracker tab
opens, so a device without internet loses nothing and the page never waits for
a CDN.

## 24. iGate uploads its own position to APRS-IS (no RF)

*Upstream behaviour:* the iGate only forwards packets it hears. Its own station
has no position on APRS-IS unless the tracker profile is running as well, and
the tracker profile transmits on the radio.

*Change:* an iGate now uploads its own position straight to the APRS-IS
connection, without touching the radio. `IGATE.BEACON` (minutes, default 30,
0 disables) controls the interval; shell `igate-beacon <minutes>`, REST field
`igateBeacon` in `/api/digi`, and the iGate tab.

Implementation: `igate_beacon_frame()` in `components/aprs/tracker.c` builds
the same position report as the tracker but with the `TCPIP*` path
(`send_header(packet, true)`) and returns it as a TNC2 line;
`igate_beacon()` in `components/aprs/igate.c` runs one minute at a time while
the connection is up and writes the line to the socket. The position is the
stored static position (`gps_get_pos()` on an iGate), so it works without a
GNSS fix. If no position is configured nothing is sent.

## 24. No API key, and the APRS identity says whose edition it is

*Change 1 — open API.* `rest_AUTH()` in `components/networking/restapi.c` now
returns `ESP_OK` and the JSON-input check no longer verifies the payload MAC.
The web UI dropped the unlock dialog, the HMAC code in `net.js` (now a plain
`fetch` wrapper) and the Lock button. `API.KEY` and `security.c` stay in the
tree for anyone who wants to re-enable it; nothing reads them. The device is
assumed to be on a trusted LAN, which is the only sensible model for a ham
appliance that has to be usable from a phone browser.

*Change 2 — APRS identity.* The APRS-IS login string is
`user <call> pass <passcode> vers Kaiku-EE-OH2FXD <version>` (one-word token,
as the protocol requires) and the over-the-air status packet now starts with
`FW=Kaiku Enhanced Edition OH2FXD <version> / VBATT=...`, so APRS clients and
aprs.fi show the fork and its maintainer instead of the original software name.
Those two strings live in `main/defines.h` as `FW_IDENT` and `FW_VERS`.

---

## 25. mDNS removed

*Upstream behaviour:* every box advertises `_https._tcp` with the instance name
`Arctic Tracker` and a `arctic-<call>.local` hostname, and `/api/trackers`
returns whatever else answers on the LAN; the web UI lists those peers.

*Why removed (operator request):* two boxes on the same LAN collided, so avahi
showed `Kaiku` and `Kaiku-2` with no way to tell which was which, and the
discovery query blocked/derailed the status page. The device is reached by its
IP address, which the web UI and `/api/info` already show.

*Change:* `components/networking/mdns.c` deleted; `espressif/mdns` dependency
dropped from `main/idf_component.yml` (and `dependencies.lock`); `mdns` removed
from the component `REQUIRES`/`SRCS`; `mdns_start()` call removed from the
WiFi got-IP handler; `/api/trackers` and its `trackers_handler` removed; the
`mdns` field removed from `/api/info`; the Status tab no longer has the
"Trackers on this network" list and `withTimeout()` went with it; the WiFi
status screen (`gui_status.c`) and the shell `sysinfo` no longer print a
hostname; the `mdns <type>` shell command is gone.

*Effect:* the app binary shrank from `0x1c7cd0` to `0x1bdc60` (~164 kB, 13 %
free in the 2 MB partition). The self-signed certificate still carries
`kaiku-<call>.local` as its CN — it is only a label, nothing resolves it.
