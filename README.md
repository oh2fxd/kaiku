![Kaiku on LilyGo T-TWR](trackers.jpg)
# Kaiku (ESP32-S3)

**Kaiku** is this fork's name for an APRS platform built on the ESP32-S3, a
GNSS receiver, a small display and a VHF/UHF radio module. The same firmware
runs in one of three **profiles** - `iGate`, `Tracker` or digipeater - and can
use WiFi and the internet when available.

"Kaiku" is Finnish for *echo*: a beacon is your position echoing outward, and
the digipeaters echo it further. It is not a place, a region or a role - the
profile decides what the device does.

## Building and first start

```sh
# one-time: XPowersLib v0.3.1 (the PMU library) as a sibling checkout
git clone https://github.com/lewisxhe/XPowersLib ../esp32/XPowersLib
git -C ../esp32/XPowersLib checkout 94e9f40   # v0.3.1

. ~/esp/esp-idf-5.5/export.sh       # ESP-IDF 5.5.x
idf.py set-target esp32s3          # already set in sdkconfig.defaults
idf.py build
idf.py -p /dev/ttyACM0 flash
```

If XPowersLib lives somewhere else, export `KAIKU_XPOWERSLIB=/path/to/XPowersLib`
before building. The library is pinned older than current `master` because
this firmware calls `fuelGaugeControl()`, which upstream removed in 2025-11.

The firmware starts with **no station configured**: the callsign is `NOCALL`,
the iGate is off, WiFi is off and there is no APRS-IS login. The tracker
profile is the one thing that is on by default, so a fresh device beacons as
soon as it has a GNSS fix - set `tracker off` first if you only want an iGate.

Everything is set after the first boot, either from the web UI (open
`https://<device>/`, the API key defaults to `123456789`, and nothing is saved
until you press Save) or from the serial shell. The console only starts when a
host is attached before power-up; commands end with CR:

```sh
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

The API key defaults to `123456789` (upstream behaviour) and every REST call
except `/api/trackers` needs it; change it on the **WiFi** tab. The APRS-IS
passcode is derived from your callsign and can be filled in automatically in
the iGate tab.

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
their original copyright headers, and the HTTP authentication scheme is still
called `Arctic-Hmac` on the wire so clients written for upstream keep working.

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
* Webserver/REST API for web-apps. Secured using TLS and HMAC based authentication.
* Automatic generation of certificate (self-signed and CSR). 
* OLED display, status screens and menu. Use buttons to operate.
* Sending and receiving of APRS packets. Tracking, smart beaconing.
* Strong encryption of APRS packets (optional).
* Add highly compressed earlier position reports to packets. This can improve trails significantly.
  See [how this is done here](http://idl.iscram.org/files/oyvindhanssen/2021/2350_OyvindHanssen2021.pdf). 
* Digipeater and igate. 
* TX and RX splash screens on the display, and an RX history in the web UI.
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
| `d`  | digipeater is enabled |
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

* **TX**, about 1.8 s: nothing but `TX` in the large bold font with three
  radio waves on each side, centred.
* **RX**, 5 s: two centred lines and nothing else - the heard station's
  callsign in the large bold font, and under it the distance and the compass
  direction to it as text (`12.4km NE`). No APRS symbol, no compass graphic,
  no path, no payload, no RSSI. The second line needs the device's own
  position and is omitted without one.

The splash gives way to the incoming-message popup, which always wins.

### RX history in the web UI

The **iGate** tab fills in the APRS-IS passcode from the user callsign (the
standard 15-bit hash, SSID ignored), so it does not have to be looked up by
hand. The field remains editable.

The **RX** tab of the built-in web UI lists the last 16 frames that were
received: time, stations, digipeater path, payload and RSSI. It refreshes every
5 seconds. The data comes from `GET /api/rx`, which uses the same HMAC
authentication as the rest of the API.

## REST API and security
A REST API is provided for external apps (typically). It mainly has methods for reading and updating settings. A strong authentication scheme based on SHA256 HMAC is used. A web-browser-based client is also under development and the tracker support CORS to allow clients have origins other than the tracker itself. The tracker supports mDNS which allows discovering trackers that are on the same LAN.

The [web-client source code is here](https://github.com/Hamlabs/ArcticTracker-Webapp): It is contained in the tracker itself to allow configuration using the softAP mode. A smartphone app is under way. 

This tree ships its own small web app in `webapp/` instead of that one. It is plain HTML, CSS and Javascript with no framework and no build step (about 20 kB), it deliberately leaves out the digipeater and the OTA/track-log settings (those remain in the shell), it covers Status, RX, Tracker, iGate and WiFi, and `idf.py build` packs it into the *webapp* partition, so `idf.py flash` updates firmware and UI together. The upstream Hamlabs client still works against the same REST API.

The API is protected by an HMAC key that is stored on the device in `API.KEY`. It can be set from the command shell (`apikey ...`) or from the **WiFi** tab of the web UI. The factory default is `123456789`, which is fine on a trusted LAN; set your own before exposing the tracker beyond it.

The webserver uses HTTPS (SSL/TLS) with a self-signed certificate. This means that you will need to accept an exception for this certificate in the browser the first time you access the tracker. The certificate is automatically generated by the firmware and based on elliptic curves which is more secure and more efficient. It contains the device's id, callsign and a **.local** domain name. It is self-signed by default, but the tracker may also be able to use a REST API to have it signed by a CA. This is still a bit experimental. See [Polaric-CertAuth](https://github.com/PolaricServer/Polaric-Certauth).

## Building the firmware
It can be built with *esp-idf* (version 5.5.x) and the *idf.py* tool. Follow the instructions to install the *esp-idf* and run the necessary scripts there first to set it up. Download or clone the *Arctic Tracker* repository in another directory. cd to this directory and run the following commands to add external components.: 
  ```
  idf.py add-dependency "espressif/mdns^1.2.4" 
  idf.py add-dependency "espressif/led_strip^2.5.3" 
  ```
The *led_strip* component is for the LilyGo T-TWR plus (neopixel LED). You will also need to download *XPowersLib* and edit the EXTRA_COMPONENT_DIRS setting in CMakeLists.txt (in the top level directory) to the location where you installed it. 

You may start menuconfig and go to the *Arctic Tracker Config* and check if the right target device is selected. More settings are in *main/defines.h*.
  ```
  idf.py menuconfig
  ```
  
In the *Arctic Tracker* section select the hardware you want to use. To build the firmware, run
  ```
  idf.py build
  ```
This will build everything. You may flash the firmware directly from idf.py this way. Note that this writes everything to the flash: Including the partition table, a bootloader and the webapp. 
  ```
  idf.py flash
  ```

## Flashing a binary
It is my intention to post pre-compiled binaries with each release and are also available [here](https://arctictracker.no/download/). The complicating factor is that there are more than one way to do it and that the firmware consists of multiple parts: The bootloader, the partition table, the webapp, etc.. The most flexible option is probably to use *esptool* or a similar program, but you will need to know some technical details. It is also possible to convert the binary to the UF2 format using *uf2conv* and use a uf2 bootloader.

Download the proper *ArcticTracker_xx.zip* file and unpack it in a directory. Go to that directory and use *esptool* or a similar tool (on Windows, we may use the [*flash download tool*](https://www.espressif.com/en/support/download/other-tools) from Expressif). The *flash_all.sh* script shows how to use *esptool*. The same parameters can be used in the Windows *flash download tool*. On a Linux system the *flash_all.sh* script may be used to flash everything. 

It is also my intention to post binaries for OTA installation of the latest releases. 


## Setup of the tracker - the command shell
Plug a USB cable into the tracker and your computer. A serial interface will appear. Start a (serial) terminal program and connect to the serial interface (on Linux it is /dev/ttyACM0). Alternatively, the monitor command of the idf.py may be used. It may be necessary to reset the tracker to get the command prompt (cmd:). 

The command-shell let you configure everything and is useful in developing and debugging the software. Be sure to set the *callsign*. The *'help'* command shows the available commands. The *'tracker on'* command turns on the tracking (on by default). *'radio on'* command turns on the radio (on by default). The *'wifi on'* command turns on the WIFI. The *'ap'* command lets you set up a list of WIFI access points. The tracker will try to connect to these in order if they are in range. Also, for access from the webapp, the *'api-key'* can be used to change a secret key to be used for the webapp to authenticate. If things are working as expected, you should to be able to get to the most important settings with a web-browser. 

The tracker is also able to function as its own access point (menu or *'softap'* command). Info about ip-address, etc. is shown on the display so you can connect your browser to it. The password can be set using the command shell or the web-app. 

The api-key and the softap key is '123456789' by default. Please change it at your first convenience.

## Issues and work in progress
When working with a version 4 tracker we have also moved on to exploring LoRa APRS (and possibly FSK modes) on 70 cm. For example HAMs in Norway can use up to 200 Khz bandwith from 433.600 to 434 MHz, so an Arctic Tracker 4 UHF PCB (with a LoRa module) has been tested for a while now and the results are promising. A version 4 for VHF/plain old APRS is still being worked on but more limited maybe since (frankly speaking) LoRa APRS is a more effective mode. Also, security and encryption of packets is being developed. In some countries (including Norway) encryption is allowed for HAM-radio when used for emergency traffic.

Receiving AFSK APRS packets is more complicated than transmitting and involve some DSP work and sampling from the ADC. This seems to work reasonably well, though it still somewhat work-in-progress. It can work without the squelch signal (using a *softsquelch* feature). At least in my setup it seems the SA-868 need a rather strong signal to open the squelch even at the lowest setting (it may be better outside my shack where there is less computer noise). 

The SA868 comes with a programmable version and I wonder if it could used and maybe optimized a bit for APRS? 

*I am open for ideas and contributions :)*
 

<a href="https://www.buymeacoffee.com/la7eca" target="_blank"><img src="https://cdn.buymeacoffee.com/buttons/v2/default-violet.png" alt="Buy Me A Coffee" style="height: 40px !important;width: 150px !important;" ></a>
