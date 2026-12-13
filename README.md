# esp32-ble-bridge

Firmware that turns an ESP32 into a WiFi ↔ Bluetooth bridge for iDotMatrix pixel displays.

```
Web UI ──WebSocket/WiFi──> ESP32 ──BLE──> iDotMatrix display (IDM-xxxxxx)
```

The bridge does not know the display protocol: it passes GATT writes, reads and notifications between WebSocket
clients and the display, strictly in order. The display logic lives in the client, for example
[pixel-webui](https://github.com/keschyfoo/pixel-webui).

## Features

- WiFi setup through a captive portal, or over USB serial
- Finds the display on its own (strongest `IDM-*` device) or connects to a given address
- WebSocket on port 81 with pipelined writes and forwarded notifications
- Status page on port 80, mDNS name `pixelbridge-xxxx.local`
- 517-byte MTU, about 7–8 KB/s to a 64×64 display

## Hardware

- ESP32 (tested: ESP32-WROOM, ESP32-D0WDQ6 rev 1.0, CP2102 USB serial)
- iDotMatrix display (tested: 64×64)

## Quick start

1. Install [PlatformIO](https://platformio.org/install/cli), connect the ESP32 by USB, then:

   ```bash
   pio run -t upload
   pio device monitor
   ```

2. Join the WiFi **`PixelBridge-XXXX`** with a phone. The setup portal opens (otherwise go to `http://192.168.4.1`).
   Pick your network and enter the password.
3. The ESP32 restarts and prints its address:

   ```
   [ready] ws://192.168.1.50:81  http://192.168.1.50/
   ```

4. Enter that address in pixel-webui.

To forget the WiFi, hold the BOOT button for 5 seconds.

## Interfaces

| Port | What |
|------|------|
| 80 | `GET /`: status as JSON |
| 81 | WebSocket: JSON control messages (`connect`, `subscribe`, `read`, …) and binary writes/notifications |

The full message format is in [docs/protocol.md](docs/protocol.md).

## Documentation

| Document | Content |
|----------|---------|
| [docs/protocol.md](docs/protocol.md) | WebSocket protocol, examples |
| [docs/architecture.md](docs/architecture.md) | Firmware structure, threading, BLE details, WiFi/BLE coexistence |
| [docs/development.md](docs/development.md) | Build, flash, serial commands, crash decoding, testing |
| [docs/troubleshooting.md](docs/troubleshooting.md) | Common problems and fixes |
| [AGENTS.md](AGENTS.md) | Instructions for coding agents |

## Notes

- The platform is pinned to `espressif32 @ 6.9.0`: newer platforms do not boot on ESP32 rev 1.0 chips.
- There is no authentication. The bridge is meant for a home network.
