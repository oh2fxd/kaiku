# Changelog

Notable changes to **Kaiku**, this fork's build of the Arctic Tracker firmware
for the LilyGo T-TWR Plus 2.1 (ESP32-S3). Versions match the firmware version
shown by the `version` command and the boot banner. Detailed engineering notes
on each deviation from upstream live in [doc/IMPROVEMENTS.md](doc/IMPROVEMENTS.md).

## v4.27

### Fixed

- iGate mode is now RF-transmit-disabled: the HDLC encoder discards all
  queued radio frames while iGate is active, including frames from non-tracker
  sources. Switching into iGate waits for any frame already in progress to
  finish; APRS-IS uploads remain enabled.

## v4.26

### Added

- The T-TWR display menu now shows and lets the operator adjust radio squelch
  from 0 to 8.

### Fixed

- Long-press menu activation now takes priority over coalesced rotary/button
  events, so the event dispatcher does not discard the menu action.

## v4.25

### Changed

- The browser OTA update now shows an animated wait indicator and tells the
  operator to keep the device powered on while the update runs.

## v4.24

### Fixed

- The browser OTA status now accepts matching installed and published versions
  and reports that Kaiku is already up to date.
- iGate coordinates are rounded to the form's supported precision before
  validation, avoiding float-rounding errors when saving settings.
- The iGate sends its first configured position report as soon as APRS-IS
  connects, then continues at the configured interval.
- BLE KISS pairing uses the default passkey `000000` without requiring a USB
  console.

## v4.23

### Added

- **Browser OTA update**: check the latest GitHub release and install the
  matching firmware and web UI from the Status page.

### Changed

- **Browser access no longer asks for an API key.** The REST API now accepts
  unauthenticated requests; use Kaiku only on a trusted network. Cross-origin
  browser access is restricted to the device's own origin, and the configurable
  origin allowlist was removed.

## v4.22

### Added

- **Browser OTA update**: check the latest GitHub release and install the
  matching firmware and web UI from the Status page.

## v4.21

### Added

- **Safer, more accessible web settings**: browser-side numeric constraints,
  selected-state announcements, visible keyboard focus and a horizontally
  scrollable Heard table on narrow screens.
- **Framed TX and RX panels on the display**: the `TX` tag with outgoing waves
  in a frame; and the `RX` tag with the station callsign, distance, compass
  direction and the frame's RSSI.
- **Date and time in the web UI Heard tab**, in the browser's local timezone.
- **BLE KISS** transport with authenticated, encrypted pairing, a USB-displayed
  passkey and no saved bonds.
- **Durable track uploads and station list**: batches are acknowledged only
  after a successful HTTP response, and a failed save keeps the previous list.
- **Journaled companion (web UI) updates** with a verified backup and
  automatic rollback, including recovery after a reset mid-update.

### Changed

- **OLED drawing is serialized across UI tasks**, preventing status, menu,
  message and packet panels from corrupting one another mid-frame.
- **FatFs uses code page CP437 instead of the dynamic code-page build.** This
  frees about 490 KiB of application space in the unchanged partition layout
  (roughly 24 % free instead of 1 %). UTF-8 long file names are unaffected.
- **Frame buffers are immutable once published**, so a concurrent reader can no
  longer corrupt a frame; frame assembly refuses to truncate silently.
- **AX.25 decoding accepts control-only frames** (15 bytes, no PID) as raw KISS
  clients send them, and treats both P/F bit variants of UI as UI.
- **TCP reads wait outside the socket lock** and carry a descriptor generation,
  so a quiet reader cannot stall writes and a stale session cannot read a
  reused descriptor.
- **Writable storage is formatted automatically only when the whole partition
  is erased**; a mount failure on existing data never erases it.
- **Console falls back to dumb mode correctly** when the terminal does not
  answer the escape-sequence probe, so basic serial clients can use the shell.

### Fixed

- OLED message rendering now handles allocation failure safely.
- The web UI identifies a failed second-stage iGate save after the first stage
  succeeded, so the resulting partial update is clear.
- iGate connection lifecycle no longer reconnects per filter change or leaves a
  second session behind.
- Web UI requests have a bounded timeout with an `AbortController` fallback and
  no leaked timer on older browsers.
- HTTP track uploads treat a transport error and a non-2xx response as failure.

## v4.20

- Avoid ESP32-S3 AES DMA allocation failures during OTA.

## v4.19

- Add BLE KISS support and publish OTA assets.

## v4.18

- Resolve matching GitHub OTA assets by default.

## v4.17

- Harden device setup, OTA and profile switching.

## v4.6 and earlier

- Fork of [ArcticTracker-ESP32](https://github.com/Hamlabs/ArcticTracker-ESP32)
  (upstream `v4.2`); see [doc/IMPROVEMENTS.md](doc/IMPROVEMENTS.md) for the
  local changes made before this file existed.
