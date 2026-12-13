# esp32-ble-bridge

Firmware that turns an ESP32 into a WiFi ↔ Bluetooth bridge for iDotMatrix pixel displays.
The ESP32 does not know the display protocol: it only passes GATT writes, reads and notifications between a
WebSocket client (for example [pixel-webui](../pixel-webui)) and the display.

```
Web UI ──WebSocket/WiFi──> ESP32 ──BLE──> iDotMatrix display (IDM-xxxxxx)
```

## Hardware

- ESP32 (tested: ESP32-WROOM, ESP32-D0WDQ6 rev 1.0 with a CP2102 USB serial chip)
- iDotMatrix display (tested: 64×64)

## Build & flash

Install [PlatformIO](https://platformio.org/), then:

```bash
pio run -t upload
pio device monitor
```

The platform is pinned to `espressif32 @ 6.9.0` (Arduino core 2.0.x) on purpose: newer platforms
(Arduino core 4.x) do not boot on ESP32 chips of revision 1.0.

## WiFi setup

1. After the first flash the ESP32 opens the access point **`PixelBridge-XXXX`**.
2. Connect to it with a phone; the setup portal opens (otherwise go to `http://192.168.4.1`).
3. Pick your WiFi and enter the password. The ESP32 restarts and joins the network.

Alternatively over USB serial (115200 baud): the line `WIFI <ssid><TAB><password>` stores the credentials.
`STATUS` prints the current state.

**Forget WiFi:** hold the BOOT button for 5 seconds.

The IP address is printed in the serial log (`[ready] ws://192.168.1.50:81 …`), shown in your router, and
reachable as `http://pixelbridge-xxxx.local/` (mDNS).

## Interfaces

| Port | What |
|------|------|
| 80   | `GET /`: status as JSON |
| 81   | WebSocket: control |

### WebSocket protocol

On connect the ESP32 sends `{"ev":"hello", ...status}`.

**Text messages (JSON), client → ESP32**

| Message | Reply |
|---------|-------|
| `{"op":"status"}` | `{"ev":"status","fw","host","ip","wifi_rssi","ble","addr","name","mtu","interval_ms","heap","uptime_s"}` |
| `{"op":"scan","ms":4000}` | `{"ev":"scan","devices":[{"name","addr","rssi"}]}` |
| `{"op":"connect","addr":""}` | `{"ev":"connected",...status}`. An empty `addr` picks the `IDM-*` display with the strongest signal. |
| `{"op":"disconnect"}` | `{"ev":"disconnected"}` |
| `{"op":"subscribe"}` | `{"ev":"subscribed"}`. Notifications of `0xFA03` are forwarded from now on. |
| `{"op":"read","what":"data"\|"name","id":1}` | `{"ev":"read","id":1,"hex":"..."}` |
| `{"op":"ping"}` | `{"ev":"pong"}` |

Errors: `{"ev":"error","op":"<op>","msg":"..."}`. When the ESP32 loses the display, it sends
`{"ev":"disconnected"}` to all clients.

**Binary messages**

| Direction | Layout |
|-----------|--------|
| client → ESP32 | `[0x01 = write without response \| 0x02 = write with response][seq u16 big-endian][payload]`, written to `0xFA02` |
| ESP32 → client | `{"ev":"ack","seq":n,"ok":true,"us":t}` (text). `us` is the duration of the BLE write in µs. |
| ESP32 → client | `[0x80][payload]`: a notification of the display |

Writes are performed strictly in order. A client may send several writes without waiting for their acks
(pipelining).

## Notes

- While WiFi and Bluetooth run at the same time, WiFi power saving has to stay on (otherwise the ESP32 aborts).
  That adds 30–100 ms to every WiFi round trip, which is why clients should pipeline writes.
- There is no authentication: the bridge is meant for a home network.
- Throughput with a 64×64 display: about 7–8 KB/s (a 220 KB GIF in about 30 s).
