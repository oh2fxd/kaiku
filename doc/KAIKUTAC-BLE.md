# KaikuTAC BLE KISS

Kaiku's LilyGo T-TWR 2.1 build exposes a BLE KISS peripheral for KaikuTAC.
The ESP32-S3 provides BLE; this interface does not use Bluetooth Classic SPP.

## GATT profile

The KISS service and data characteristics follow the BLE KISS API:

| Attribute | UUID | Properties | Direction |
| --- | --- | --- | --- |
| Service | `00000001-ba2a-46c9-ae49-01b0961f68bb` | Primary service | — |
| KISS TX | `00000002-ba2a-46c9-ae49-01b0961f68bb` | Write, Write Without Response | App to Kaiku |
| KISS RX | `00000003-ba2a-46c9-ae49-01b0961f68bb` | Notify | Kaiku to app |
| Kaiku role | `00000004-ba2a-46c9-ae49-01b0961f68bb` | Read, Notify | Kaiku to app |

KISS TX and RX carry a continuous byte stream. A KISS frame can be split across
multiple GATT operations, and a single operation can contain multiple frames.
Only port 0 data frames are passed to the AX.25 encoder. The KISS payload is raw
AX.25 without the radio HDLC FCS; Kaiku's HDLC encoder adds FCS for RF output.

### Authorization

Every connection requires authenticated, encrypted pairing. Connect a local USB
console and enter the fresh six-digit passkey printed there on the BLE client.
Unauthenticated writes are rejected and RX/role notifications are withheld.
There is no unattended “Just Works” pairing and no saved bond: reconnecting
requires another passkey. The HTTPS API key does not authorize BLE.

Clients must support passkey pairing before reading the role or sending KISS
data. Disconnecting discards partial KISS input and queued, unsent BLE frames.

The Kaiku role characteristic is one byte:

| Value | Meaning |
| ---: | --- |
| `0` | No active APRS role |
| `1` | Tracker |
| `2` | iGate |

KaikuTAC scans for the service UUID, subscribes to KISS RX and role updates, and
uses the role value to select tracker or iGate settings. A connected app can
send AX.25 frames to Kaiku through KISS TX. Radio reception is forwarded when
the Kaiku tracker or iGate profile has its receiver active.

## Firmware build

BLE is enabled through `sdkconfig.defaults` with NimBLE. Build the Kaiku
LilyGo T-TWR 2.1 target with the project's ESP-IDF environment:

```sh
idf.py build
```

This build is compile-tested. Verify BLE connection and KISS traffic on a
LilyGo T-TWR 2.1 after installing it; a successful firmware build alone does
not verify the radio or phone BLE link.
