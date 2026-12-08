# Kaiku (ESP32-S3)

[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)
[![ESP-IDF](https://img.shields.io/badge/ESP--IDF-5.5.x-red.svg)](https://docs.espressif.com/projects/esp-idf/)
[![Hardware](https://img.shields.io/badge/hardware-LilyGo%20T--TWR%20REV2.1-green.svg)](https://www.lilygo.cc/)
[![APRS](https://img.shields.io/badge/APRS-AFSK%201200%20baud-orange.svg)](https://www.aprs.org/)

**Kaiku** is this fork's name for an APRS platform built on the ESP32-S3, a
GNSS receiver, a small display and a VHF/UHF radio module. The same firmware
runs in one of two **profiles** - `iGate` or `Tracker` - and can use WiFi and
the internet when available. The role is the only mode: one profile at a time,
switchable from the panel menu or the web UI.

"Kaiku" is Finnish for *echo*: a beacon is your position echoing outward. It is
not a place, a region or a role - the profile decides what the device does.

KaikuTAC can connect to the LilyGo T-TWR 2.1 over BLE KISS. The GATT data
profile and role status characteristic are documented in
[`doc/KAIKUTAC-BLE.md`](doc/KAIKUTAC-BLE.md).

## Kaiku device identity

Kaiku is intended for use by other operators as well as OH2FXD. It runs on the
LilyGo T-TWR 2.1 and supports both Tracker and iGate profiles. Proposed APRS
device-identification details:

| Field | Value |
| --- | --- |
| Vendor/author | OH2FXD |
| Model | Kaiku |
| Class | tracker |
| OS | embedded |
| Preferred TOCALL | `APKA?` (requested; allocation pending) |

`APKA?` is a proposal, not the current default. The default destination will
change only after the APRS device-identification maintainers allocate a TOCALL.

## Repository and releases

Kaiku source, firmware releases, and OTA assets are published to
[`oh2fxd/kaiku`](https://github.com/oh2fxd/kaiku). The Arctic Tracker repository
is upstream lineage and remains read-only for this project: do not push Kaiku
changes or releases there. Release-level changes are listed in
[CHANGELOG.md](CHANGELOG.md); the engineering notes behind them are in
[doc/IMPROVEMENTS.md](doc/IMPROVEMENTS.md).

## Building and first start

```sh
# 1. this firmware
git clone https://github.com/oh2fxd/kaiku.git
cd kaiku

# 2. ESP-IDF 5.5.x and CMake 3.30 or newer
git clone -b v5.5.6 --recursive https://github.com/espressif/esp-idf.git ~/esp/esp-idf-5.5
~/esp/esp-idf-5.5/install.sh esp32s3

# 3. one-time: XPowersLib v0.3.1 (the PMU library) as a sibling checkout
git clone https://github.com/lewisxhe/XPowersLib ../esp32/XPowersLib
git -C ../esp32/XPowersLib checkout 94e9f40   # v0.3.1

. ~/esp/esp-idf-5.5/export.sh       # ESP-IDF 5.5.x
idf.py set-target esp32s3          # already set in sdkconfig.defaults
idf.py build
idf.py -p /dev/ttyACM0 flash
```

The `../esp32/XPowersLib` path is relative to the firmware checkout; if the
two are not siblings, use an absolute path.

If XPowersLib lives somewhere else, export `KAIKU_XPOWERSLIB=/path/to/XPowersLib`
before building. The library is pinned older than current `master` because
this firmware calls `fuelGaugeControl()`, which upstream removed in 2025-11.

The firmware starts with **no station configured**: the callsign is `NOCALL`,
the iGate is off, WiFi is off and there is no APRS-IS login. The tracker
profile is the one thing that is on by default, so a fresh device beacons as
soon as it has a GNSS fix - set `tracker off` first if you only want an iGate.

After first boot, set an API key in the serial shell. Then open
`https://<device>/` and sign in with that key. The web UI saves changes
when you press Save. You can also configure the device in the serial shell. The console only starts when a
host is attached before power-up; commands end with CR:

```sh
api-key <your-key>        # 9–127 printable non-space ASCII characters
mycall N0CALL-9          # callsign and SSID
symbol />                # station symbol (or pick one in the web UI)
pos 60.1700 25.0000      # static position, used by the iGate profile
ap 0 "MyNetwork" "secret"  # WiFi network slot 0
wifi on
igate on                 # iGate profile
igate-user N0CALL        # APRS-IS login
igate-pass 13023         # your passcode, see the iGate tab
tracker on | tracker off # tracker profile
squelch 0                # software squelch; required for RX on the SA868
```

The APRS-IS passcode is derived from your callsign and can be filled in
automatically in the iGate tab.

## ☕ Support & Sponsorship

If this project is useful to you:

[![GitHub Sponsors](https://img.shields.io/badge/Sponsor-GitHub-ea4aaa?style=flat&logo=github)](https://github.com/sponsors/oh2fxd)
[![Donate via PayPal](https://img.shields.io/badge/Donate-PayPal-00457C?style=flat&logo=paypal)](https://www.paypal.com/paypalme/dxdroid)

- **GitHub Sponsors**: [github.com/sponsors/oh2fxd](https://github.com/sponsors/oh2fxd)
- **PayPal**: [paypal.me/dxdroid](https://www.paypal.com/paypalme/dxdroid) — 73 de OH2FXD

Sponsorship is for this fork only. The upstream project is maintained by
Øyvind Hanssen, LA7ECA and has its own channels.

## Licence

GNU GPL v3, the same licence as upstream - see `LICENSE`. Because this is a
derivative work, it stays under the GPL; if you distribute a binary you must
make the source available under the same terms.

## Credits and lineage

This project is a fork of **[Arctic Tracker](https://github.com/Hamlabs/ArcticTracker-ESP32)**
by **Øyvind Hanssen, LA7ECA** (Hamlabs), used under the GNU GPL v3. The
hardware designs, the firmware architecture, the Arduino-era ESP32APRS work and
the original name belong to him - all credit for the foundation is his. See
also the [Polaric Server project](https://github.com/PolaricServer).

The name was changed to "Kaiku" so this fork is not confused with upstream,
while keeping its northern lineage visible in the documentation. Files keep
their original copyright headers.

What this fork changed, and why, is listed in
[`doc/IMPROVEMENTS.md`](doc/IMPROVEMENTS.md).

[Upstream documentation](https://doc.arctictracker.no) is still the best
reference for the hardware and for the parts of the firmware that are
unchanged.


## Supported hardware

* [_LilyGo T-TWR-plus 2.0_](https://www.lilygo.cc/products/t-twr-plus?variant=42911934185653).
* [_LilyGo T-TWR-plus 2.1_](https://lilygo.cc/products/t-twr-rev2-1).
* Arctic Tracker 4 
* Arctic Tracker 4 UHF (LoRa APRS)

The LilyGo radios and the VHF version use the SA868 and the UHF version currently uses the Lora1268F30-Mini (from NiceRF). 

## Implemented features

This project is about the firmware. It is implemented in C and based on the ESP-IDF which again is based on FreeRTOS. 
Many features are fairly complete now. The following features are implemented:

* Command shell running on a serial port (USB). This allows settings of various parameters, using persistent storage (flash).
* Internetworking using WIFI. Automatically connect to access points available. User can set up 
  an ordered list of APs to try. It can also function as its own access point.
* Webserver/REST API for web-apps. Secured using TLS and an API key.
* Automatic generation of certificate (self-signed and CSR). 
* OLED display, status screens and a rotary-encoder menu that switches between
  the iGate and tracker profiles. Use the knob and its push button to operate.
* Sending and receiving of APRS packets. Tracking, smart beaconing.
* Strong encryption of APRS packets (optional).
* Add highly compressed earlier position reports to packets. This can improve trails significantly.
  See [how this is done here](http://idl.iscram.org/files/oyvindhanssen/2021/2350_OyvindHanssen2021.pdf). 
* iGate and tracker profiles, one at a time.
* TX and RX splash screens on the display, and a persistent heard-station list
  (time, callsign, distance, RSSI, packet count) in the web UI.
* A small built-in web UI (plain HTML/JS, ~20 kB) served from the device.
* Automatic management and information on battery and charging.
* Track logging. Store positions in flash memory e.g. every 5 seconds and upload to a REST
  API on a *Polaric Server* when network is available. Can improve trails on maps significantly.
* LoRa APRS (on supported hardware)
* Firmware upgrades over the air (OTA)

## The OLED display

The 128x64 display rotates through a set of status screens. The first one shows
frequency and digipeater path, the callsign, the IP address and the role:

```
APRS   g d F c             4.12V  [battery]
144.800 MHz                WIDE1-1

           N0CALL-10

192.168.1.20                 iGate
```

The small letters and the big `F` in the top row are indicators. Only the ones
that are active are drawn:

| flag | meaning |
|------|---------|
| `g`  | WiFi is connected **and** the APRS-IS iGate is enabled |
| `F`  | the GNSS has a fix. A stored/static position does **not** light it |
| `c`  | payload encryption is enabled (a crypto key is set) |

The battery symbol sits at the top right with the voltage to its left. It shows
three level bars, or a bolt drawn inside the battery while charging; the level
stays visible as a bar along the bottom. The panel dims after 2 minutes and
turns off after 4 more; any button press wakes it. A packet that is sent or
received also wakes it for the splash, and if the panel had been off it is
switched off again as soon as the splash ends, so a busy channel does not keep
the display lit.

### TX and RX splash screens

A frame that is sent or received briefly takes over the display, then the
rotating screens resume:

* **TX**, about 1.8 s: a framed panel with `TX` in the large bold font and
  three radio waves on each side, centred. Nothing else.
* **RX**, 10 s: the same frame with `RX` in the large bold font under the top
  edge and a rule below it, then the heard station's callsign in the large
  bold font, and under it the distance and the compass direction to it as text
  (`12.4km NE`). The frame's signal level is shown bottom right as `-93dBm`.
  No APRS symbol, no compass graphic, no path, no payload. The distance line
  needs the device's own position and is omitted without one; each new frame
  restarts the 10 s window.

The splash gives way to the incoming-message popup, which always wins.

### All of it at once

[![The panel: boot screen, the nine status screens, TX and RX splashes, and the menu](doc/img/panel-mosaic.png)](doc/img/panel-mosaic.png)

*Boot, the nine status screens, the TX and RX splashes, and the menu. Produced by
running the firmware's own display code on a workstation - the same drawing code,
fonts and layout, with stand-in values for position, battery and heard stations.*

### Menu

A long press on the encoder opens the menu; turn to move, press to select.
Every row shows its current state on the right, so the menu always says what
the device is doing:

| row | shows | action |
|-----|-------|--------|
| `Role` | `iGate` or `Tracker` | switches to the other profile; one is always on |
| `Send pos` | - | sends a position report now |
| `Track log` | `on` / `off` | toggles track logging |
| `WiFi` | `on` / `off` | toggles WiFi |
| `Restart` | - | reboots |
| `FW upgrade` | - | runs the OTA update |
| `Shut down` | - | powers the board off (PMU); PWR starts it again |

### Heard stations in the web UI

The **iGate** tab fills in the APRS-IS passcode from the user callsign (the
standard 15-bit hash, SSID ignored), so it does not have to be looked up by
hand. The field remains editable.

The **Heard** tab of the built-in web UI lists the last 50 stations heard, one
row per callsign, newest first: time of the last packet, callsign, distance and
bearing from the current GPS fix, RSSI and how many packets were heard from
that station. Hearing a station again updates its row in place instead of
adding a duplicate; distance is blank when either side has no position. The
list is stored on the storage partition as `stations.csv` and survives reboot,
OTA and webapp flashes. It refreshes every 5 seconds, and the data comes from
`GET /api/rx`, which returns the station list together with the raw ring of
the last received frames.

## REST API and security
The HTTPS REST API lets clients read device status and update settings. Clients send the configured API key in the `Authorization: Bearer <key>` header.

The [web-client source code is here](https://github.com/Hamlabs/ArcticTracker-Webapp): It is contained in the tracker itself to allow configuration using the softAP mode. A smartphone app is under way. 

This tree ships its own small web app in `webapp/` instead of that one. It is plain HTML, CSS and Javascript with no framework and no build step (about 20 kB), it deliberately leaves out the OTA and track-log settings (those remain in the shell), it covers Status, Heard, Tracker, iGate and WiFi, and `idf.py build` packs it into the *webapp* partition, so `idf.py flash` updates firmware and UI together. API clients need the device’s configured API key.

The profile is a switch in the page header, not a dropdown buried in a form: `Tracker` or `iGate`, with the inactive one greyed out and its settings tab not shown at all — the only way to reach the other profile's settings is to switch profiles, from the header or from the panel menu, and the page follows a change made on the handheld. Pressing the inactive side selects that profile on the box — the change is applied at once, without a reboot — and opens its tab. Each profile keeps its own callsign and station symbol (`TRACKER.CALL`, `TRACKER.SYMBOL`, `IGATE.CALL`, `IGATE.SYMBOL` in the parameter store), so a box that gates as `OH2FXD-10` and tracks as `OH2FXD-9` moves between the two without either identity leaking into the other. A profile that has never been given its own pair inherits `MYCALL`/`SYMBOL` until it is set.

Set a unique API key with `api-key <your-key>` in the USB console before using the web UI. Use 12 or more characters for new keys. The API remains locked on devices with no configured key. Running `api-key` without an argument reports whether a key is configured.

For a USB update, flash the firmware and its matching web UI image together. The standard flash command preserves NVS settings, including the selected Tracker or iGate profile and any saved credentials. Wi-Fi passwords are write-only. Leave a password blank to keep it for an existing SSID. For saved networks, an API client can send JSON `null` in the password field to clear it.

The webserver uses HTTPS (SSL/TLS) with a self-signed certificate. This means that you will need to accept an exception for this certificate in the browser the first time you access the tracker. The certificate is automatically generated by the firmware and based on elliptic curves which is more secure and more efficient. It contains the device's id, callsign and a **.local** domain name. It is self-signed by default, but the tracker may also be able to use a REST API to have it signed by a CA. This is still a bit experimental. See [Polaric-CertAuth](https://github.com/PolaricServer/Polaric-Certauth).

## Flashing a prebuilt image

[GitHub releases](https://github.com/oh2fxd/kaiku/releases) publish our
matching `Kaiku.bin` and `webapp.bin` images for the LilyGo T-TWR Plus 2.1
(ESP32-S3, 16 MB flash). Use both assets from the same release.

### GitHub OTA

Starting with Kaiku v4.18, connect the device to Wi-Fi and run `fw-upgrade`.
With both manual URL settings blank, Kaiku reads
[`fw/current.json`](fw/current.json) once and uses the two assets from that
release. If the device is already on that version or newer, it skips the
update. The update starts only when triggered. New Kaiku releases update this
manifest and publish matching `Kaiku.bin` and `webapp.bin` assets in
`oh2fxd/kaiku`.

Devices on v4.17 must set both URLs explicitly to update to v4.20; v4.17 does
not read the GitHub manifest. Users who want to select a specific release can
also set both URLs explicitly:

```text
fw-url https://github.com/oh2fxd/kaiku/releases/download/v4.20/Kaiku.bin
fw-webapp-url https://github.com/oh2fxd/kaiku/releases/download/v4.20/webapp.bin
fw-upgrade
```

On v4.18 and later, run `fw-url reset` and `fw-webapp-url reset` to restore the
default GitHub source on the LilyGo T-TWR Plus 2.1. Other board configurations
use explicit URLs for their own builds. If an older build cannot download both
images, use USB. Build with `idf.py build` and run `idf.py -p <port> flash`
to install the bootloader, partition table, firmware and web UI together.

On a T-TWR Plus 2.1 Tracker, the v4.20 release was verified by upgrading
over Wi-Fi from a USB test build that already included the memory fixes.
The device used the public manifest, installed both images, rebooted into its
second OTA slot, and reported v4.20 in the web UI API. On v4.18, an
`esp-aes: Failed to allocate memory` message during OTA can prevent the
device from downloading the fix. In that case, install v4.20 over USB first.

For future releases, test on one board with the previous version installed.
Run `fw-url reset`, `fw-webapp-url reset`, then `fw-upgrade` with Wi-Fi
connected. After reboot, confirm the new version and role through the LAN API,
load the web UI, and run `fw-upgrade` again to check that it reports
`already current`. A successful build alone does not exercise this path.

### USB update and verification

For a LilyGo T-TWR Plus 2.1, build the Kaiku source revision you intend to
install. Use a `/dev/serial/by-id/` path so reconnecting USB devices cannot
silently swap `/dev/ttyACM0` and `/dev/ttyACM1`:

```sh
. ~/esp/esp-idf-5.5/export.sh
idf.py build
ls -l /dev/serial/by-id/
```

Copy the chosen full path from that listing, then confirm the chip MAC before
flashing. Match it to the device you intend to update using your LAN/device
inventory; do not select a board by tty number alone.

```sh
read -rp 'Full Kaiku USB serial path: ' KAIKU_SERIAL_PORT
python3 -m esptool --chip esp32s3 -p "$KAIKU_SERIAL_PORT" read-mac
idf.py -p "$KAIKU_SERIAL_PORT" flash
```

The flash writes the bootloader, partition table, OTA slot marker, Kaiku app,
and web UI from the same build. It does not erase NVS settings or the FAT
filesystem. Do not run `erase-flash` for a routine update. Wait for the board
to reboot before unplugging it.

After boot, verify the HTTPS API on the LAN. Confirm `/api/info` reports the
expected version and LilyGo T-TWR Plus 2.1 board, `/api/digi` reports the
expected tracker or iGate role, and the iGate `/api/rx` history shows a fresh
packet from the tracker. The device uses a self-signed TLS certificate and
requires the configured API key for these endpoints. First verify the device
IP/MAC pairing on your LAN. The following GET requests use `--insecure` because
the device certificate is self-signed; use them only after checking that MAC
pairing, and never put the API key directly in the command line:

```sh
read -rp 'Tracker IP: ' KAIKU_TRACKER_IP
read -rp 'iGate IP: ' KAIKU_IGATE_IP
read -rsp 'Kaiku API key: ' KAIKU_API_KEY; echo
ip -4 neigh show to "$KAIKU_TRACKER_IP"
ip -4 neigh show to "$KAIKU_IGATE_IP"
for KAIKU_DEVICE_IP in "$KAIKU_TRACKER_IP" "$KAIKU_IGATE_IP"; do
  curl --silent --show-error --insecure -H "Authorization: Bearer $KAIKU_API_KEY" "https://$KAIKU_DEVICE_IP/api/info"
  curl --silent --show-error --insecure -H "Authorization: Bearer $KAIKU_API_KEY" "https://$KAIKU_DEVICE_IP/api/digi"
done
curl --silent --show-error --insecure -H "Authorization: Bearer $KAIKU_API_KEY" "https://$KAIKU_IGATE_IP/api/rx"
unset KAIKU_API_KEY KAIKU_TRACKER_IP KAIKU_IGATE_IP KAIKU_DEVICE_IP
```

`/api/rx` includes precise station coordinates, so inspect its output locally
and do not paste it into public logs. Check the timestamp of the tracker's
entry or frame: a saved station entry alone does not prove a fresh packet.

For a direct `esptool` flash, use the same build directory and offsets as
`idf.py flash`:

```sh
KAIKU_BUILD_DIR="$PWD/build"
python3 -m esptool --chip esp32s3 -p "$KAIKU_SERIAL_PORT" -b 460800 \
  --before default-reset --after hard-reset --no-stub write-flash \
  --flash-mode dio --flash-size 16MB --flash-freq 80m \
  0x0 "$KAIKU_BUILD_DIR/bootloader/bootloader.bin" \
  0x8000 "$KAIKU_BUILD_DIR/partition_table/partition-table.bin" \
  0x1e000 "$KAIKU_BUILD_DIR/ota_data_initial.bin" \
  0x30000 "$KAIKU_BUILD_DIR/Kaiku.bin" \
  0x430000 "$KAIKU_BUILD_DIR/webapp.bin"
```

Only use these offsets and images for the LilyGo T-TWR Plus 2.1 build. A
different board or partition layout needs its matching Kaiku build and flash
map; routine updates between compatible Kaiku releases preserve settings.

## The command shell

Plug in a USB cable and open the serial port (on Linux usually
`/dev/ttyACM0`, 115200 baud, CR line endings). The console only starts if a
host is attached while the device boots, so open the port first and then reset
the board. `help` lists every command; the ones used most are:

| command | meaning |
|---|---|
| `mycall <call>` | callsign and SSID |
| `pos <lat> <lon>` / `pos delete` | static position used by the iGate profile |
| `tracker on|off` | tracker profile (takes effect after a reboot when re-enabling) |
| `igate on|off` | iGate profile |
| `igate-beacon <min>` | upload the iGate's own position to APRS-IS every N minutes, 0 = off |
| `squelch 0` | software squelch - required for AFSK reception on the SA868 |
| `ap <slot> <ssid> <pass>` | store a WiFi network, then `wifi on` |
| `api-key <key>` | key for the REST API and the web UI |
| `volume 1` | speaker volume (1 is the quietest the module offers) |

## Status

Working on the reference hardware: AFSK transmit and receive, smart beaconing,
APRS-IS gating, the OLED status screen and splash screens, the web UI, battery
and charging information, WiFi, and firmware OTA.

Not proven: AFSK reception over long distances (the decoder is upstream's work
in progress, and squelch behaviour differs between SA868 modules), the exact
CSMA threshold on a busy channel, and the splash layouts on a real panel.
Details and the reason for every deviation from upstream are in
[`doc/IMPROVEMENTS.md`](doc/IMPROVEMENTS.md).

Bugs that come from upstream are best reported to the
[original project](https://github.com/Hamlabs/ArcticTracker-ESP32/issues);
issues in this fork's own code belong here.

## Screenshots

The web UI is served from the box itself. In these captures every value the
firmware's own API would report — callsign, LAN address, MAC, serial, SSID and
position — is replaced by the documentation placeholders (`N0CALL`,
`192.168.1.50`, `example`, 60.17 N 25.00 E).

**Tracker profile** — status, heard stations, station settings and WiFi:

| Status | Heard |
| :---: | :---: |
| [![Status tab: firmware version, battery, heap, filesystem and MAC](doc/img/web-tracker-status.png)](doc/img/web-tracker-status.png) | [![Heard tab: the 50 stations heard last, with distance, RSSI and packet count](doc/img/web-tracker-rx.png)](doc/img/web-tracker-rx.png) |
| **Tracker** | **WiFi** |
| [![Tracker tab: callsign, station symbol, path and beacon timing](doc/img/web-tracker-aprs.png)](doc/img/web-tracker-aprs.png) | [![WiFi tab: soft-AP settings and stored networks](doc/img/web-tracker-wifi.png)](doc/img/web-tracker-wifi.png) |

**iGate profile** — the same firmware with gating enabled. The header switch
shows which profile is live and greys the other one out; the iGate has its own
callsign and symbol. The static position is only beaconed to APRS-IS (no RF),
and it is picked on the map:

| Light | Dark |
| :---: | :---: |
| [![iGate tab: its own callsign and symbol, APRS-IS server, passcode and the map picker](doc/img/web-igate-igate.jpg)](doc/img/web-igate-igate.jpg) | [![The same page with the dark colour scheme](doc/img/web-igate-dark.jpg)](doc/img/web-igate-dark.jpg) |

The layout follows `prefers-color-scheme` and collapses to a single column on
phone-width screens:

| Dark, status | Phone width |
| :---: | :---: |
| [![Status tab in dark mode](doc/img/web-status-dark.png)](doc/img/web-status-dark.png) | [![Status tab at 390 px width](doc/img/web-mobile-status.png)](doc/img/web-mobile-status.png) |

**Hardware** — a LilyGo T-TWR REV2.1, shown here as the tracker and as the
unit that runs the iGate profile. The callsign and LAN address on the panels
are redacted:

| Tracker | iGate, in its case |
| :---: | :---: |
| [![T-TWR running the tracker profile: 144.800 MHz, v4.10, WIDE1-1 path](doc/img/hardware-tracker.jpg)](doc/img/hardware-tracker.jpg) | [![The second T-TWR in a case with its antenna feed, running the iGate profile](doc/img/hardware-igate.jpg)](doc/img/hardware-igate.jpg) |
