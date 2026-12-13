# AGENTS.md: esp32-ble-bridge

Instructions for coding agents working on this repository.

## What this is

ESP32 firmware (PlatformIO, Arduino framework) that bridges WiFi/WebSocket to Bluetooth LE for iDotMatrix pixel
displays. The bridge is **protocol-agnostic**: it forwards raw GATT writes, reads and notifications and never
interprets iDotMatrix commands. Its main client is the sibling project `pixel-webui`
(`app/esp_transport.py` in [pixel-webui](https://github.com/keschyfoo/pixel-webui), usually checked out next to this repo as `../pixel-webui`).

All code lives in `src/main.cpp`. Read [docs/architecture.md](docs/architecture.md) before changing it, and
[docs/protocol.md](docs/protocol.md) for the wire format.

## Commands

```bash
pio run                  # build
pio run -t upload        # flash (add --upload-port /dev/cu.usbserial-XXXX if needed)
pio device monitor       # serial log, 115200 baud
scripts/build-release.sh 0.8.0   # release files in dist/ (factory image at 0x0, app image at 0x10000)
```

Releases are built by `.github/workflows/build.yml` when a tag `v*` is pushed: GitHub release plus the web
installer on GitHub Pages (`installer/index.html`). See [docs/development.md](docs/development.md#release-builds).

PlatformIO may live in a virtualenv (e.g. `~/.venvs/pio/bin/pio`); use whichever `pio` is on the machine.

## Hard constraints (each one was learned the hard way)

- **Keep `platform = espressif32 @ 6.9.0`.** Arduino core 4.x (platform 9.x) builds but does not boot on ESP32
  rev 1.0 chips: the log stops after `entry 0x...`. The classic NimBLE-Arduino 1.4 API depends on core 2.0.x.
- **Never call `WiFi.setSleep(false)`.** With WiFi and Bluetooth both active, ESP-IDF aborts in
  `coex_core_enable`.
- **Subscribe with response:** `chrRead->subscribe(notify, onNotify, true)`. Without the response the display
  ignores the CCCD write and never sends notifications.
- **Do not touch the WebSocket server from NimBLE callbacks.** They run on the NimBLE host task; queue data
  (`notifyQueue`) or set flags (`bleDropped`) and handle them in `loop()`.
- **Writes must stay in order.** BLE operations run synchronously in `loop()`; do not move them to other tasks.
- **Serial is shared:** log output, Improv packets and line commands use the same port. Improv clients skip
  non-packet bytes, so keep logging, but never print binary data there.
- **Keep the bridge generic.** No iDotMatrix commands in the firmware. Display logic belongs in the client.

## Protocol changes

The protocol is a contract with `pixel-webui`. When you change it:

1. Stay backward compatible where possible (add fields and ops rather than changing them).
2. Update [docs/protocol.md](docs/protocol.md) and the summary in [README.md](README.md).
3. Update `EspTransport` in `../pixel-webui/app/esp_transport.py` in the same change if needed.
4. Release a new version (tag `vX.Y.Z`); the tag sets `FW_VERSION`. Bump the `0.8.0-dev` default in
   `src/main.cpp` when the minor version changes.

## Verifying a change

There are no automated tests. After flashing:

1. The serial log reaches `[ready] ws://<ip>:81`.
2. `curl http://<ip>/` returns the status JSON.
3. The Python example in [docs/protocol.md](docs/protocol.md) gets `connected`, `subscribed`, an `ack` and a
   notification `05 00 02 02 01`, and the display changes color.
4. Throughput through pixel-webui stays around 7–8 KB/s for a large GIF.

Opening the serial port resets the board; allow a few seconds before connecting over WiFi.

## Style

- C++ in the Arduino style already used: `static` file-level functions, `camelCase`, 2-space indent.
- Comments and log messages in English. Log lines start with a tag: `[wifi]`, `[ble]`, `[ws]`, `[ready]`.
- Keep hot paths cheap (`handleWrite` builds its ack with `snprintf`, not ArduinoJson).

## Security

The bridge has no authentication and is meant for a home network. Never commit WiFi credentials; they are
entered through the web installer (Improv), the setup portal or USB serial.
