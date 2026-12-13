# Architecture

The firmware is a single file, [src/main.cpp](../src/main.cpp). It has one job: move bytes between WebSocket
clients and the GATT characteristics of an iDotMatrix display, in order, without interpreting them.

```mermaid
flowchart LR
    C[WebSocket client<br/>e.g. pixel-webui] -- "JSON ops<br/>binary writes" --> WS[WebSocketsServer :81]
    WS --> L[loop&#40;&#41;]
    L -- "writeValue()" --> W[0xFA02 write]
    R[0xFA03 notify] -- "onNotify()<br/>NimBLE host task" --> Q[(notifyQueue)]
    Q --> L
    L -- "[0x80][payload]" --> C
    H[WebServer :80] --> S[status JSON]
```

## Components

| Part | Library | Role |
|------|---------|------|
| WiFi setup | WiFiManager (tzapu) | Captive portal `PixelBridge-XXXX`, non-blocking (`wm.process()` in `loop()`) |
| WebSocket server | arduinoWebSockets (links2004) | Port 81, control and data channel |
| HTTP server | `WebServer` (core) | Port 80, `GET /` returns the status JSON |
| mDNS | `ESPmDNS` (core) | `pixelbridge-xxxx.local`, services `_http._tcp` and `_pixelbridge._tcp` |
| Bluetooth | NimBLE-Arduino 1.4 | GATT client (central role only) |
| JSON | ArduinoJson 7 | Control messages |

## Startup

1. `setup()` derives the host name from the last two bytes of the eFuse MAC (`pixelbridge-1c08`).
2. WiFiManager tries the stored credentials. If that fails, it starts the setup portal and `setup()` returns.
3. `loop()` keeps calling `wm.process()` until WiFi is connected, then calls `startServices()` once:
   mDNS, NimBLE, WebSocket server, HTTP server.

WiFi credentials can also arrive over USB serial (`checkSerial()`), either as Improv Wi-Fi packets (web installer)
or as a `WIFI` line. `provisionWifi()` stops the portal, connects, stores the credentials with
`WiFi.persistent(true)` and calls `startServices()` if needed; no restart.

## Threading

Everything except the notification callback runs in the Arduino `loop()` task:

- WebSocket events call `handleConnect`, `handleWrite`, … directly. BLE operations block `loop()` while they
  run; that is what keeps writes strictly ordered.
- `onNotify()` runs on the NimBLE host task. It must not touch the WebSocket server (not thread safe), so it copies
  the payload into `notifyQueue` (16 × 516 bytes). `loop()` drains the queue and broadcasts each item.
- `ClientCallbacks::onDisconnect` only sets `bleDropped`; `loop()` clears the BLE state and broadcasts
  `{"ev":"disconnected"}`.

## BLE connection

`handleConnect()`:

1. Returns the current status if already connected to the wanted display.
2. Scans for 5 s and picks the wanted address, or the `IDM-*` device (or one advertising service `0x00FA`) with the
   strongest RSSI.
3. Connects (10 s timeout), looks up service `0x00FA` with characteristics `0xFA02` (write) and `0xFA03` (notify).
4. Requests the data length extension (251 bytes) and a 7.5–15 ms connection interval. The 64×64 display keeps
   15 ms.
5. The ATT MTU is requested as 517 at init; the display accepts it (514 bytes per write).

`handleSubscribe()` writes the CCCD **with response**. Without the response the display ignored the subscription
and never sent notifications.

## Writes

Binary frames: `[type][seq hi][seq lo][payload]`. `handleWrite()` writes the payload to `0xFA02`, with or without
response as requested. A write without response that fails (controller buffers full) is retried every 5 ms, up to
50 times. Each write is answered with `{"ev":"ack","seq":n,"ok":bool,"us":t}`.

The ESP32 never reorders or drops writes. Clients may pipeline: send many frames, then collect the acks.

## WiFi and Bluetooth coexistence

The ESP32 has one radio. While both WiFi and Bluetooth are enabled, ESP-IDF requires WiFi modem sleep; disabling it
(`WiFi.setSleep(false)`) aborts in `coex_core_enable` when NimBLE starts. Modem sleep means incoming WiFi packets
wait for the next beacon (about 100 ms). Measured: WebSocket ping 15–100 ms, BLE write with response to the display
about 50–60 ms. That is why clients pipeline writes.

## Limits

- Up to 5 WebSocket clients (library default). All events are broadcast; replies go to the requesting client.
- One display connection at a time.
- No authentication or TLS.
