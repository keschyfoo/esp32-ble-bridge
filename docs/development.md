# Development

## Toolchain

[PlatformIO Core](https://platformio.org/install/cli), for example in a virtualenv:

```bash
python3 -m venv ~/.venvs/pio && ~/.venvs/pio/bin/pip install platformio
```

The first build downloads the ESP32 toolchain and the libraries from `platformio.ini` (`lib_deps`).

## Build, flash, monitor

```bash
pio run                      # build
pio run -t upload            # build and flash (auto-detects the serial port)
pio device monitor           # serial log, 115200 baud
```

Add `--upload-port /dev/cu.usbserial-XXXX` if more than one serial device is connected.

Opening the serial port resets most ESP32 boards (DTR/RTS are wired to EN/IO0). Expect a reboot whenever a monitor
attaches or detaches.

## Serial commands

| Line | Effect |
|------|--------|
| `WIFI <ssid><TAB><password>` | Stores the WiFi credentials and restarts |
| `STATUS` | Prints WiFi state, IP and the connected display |

Example from a script (pyserial):

```python
import serial, time
s = serial.Serial("/dev/cu.usbserial-0001", 115200, timeout=1)
time.sleep(2)  # the port open reset the board
s.write(b"WIFI MyNetwork\tsecret\n")
```

## Serial log

```
=== PixelBridge 1.0.0 ===
[wifi] connected: MyNetwork  ip=192.168.1.50  rssi=-38
[ready] ws://192.168.1.50:81  http://192.168.1.50/
[ws] client 0 connected from 192.168.1.20
[ble] scanning for any IDM-*
[ble] connecting to b7:50:15:0b:69:39 (IDM-0B6939, rssi -66)
[ble] connected, mtu 517, interval 15.00 ms, latency 0
[ble] fa03 props: notify=1 indicate=0 read=0
[ble] notify #1, 5 bytes
```

`CORE_DEBUG_LEVEL=1` (errors only) is set in `platformio.ini`; raise it for ESP-IDF/Arduino core logs.

## Decoding a crash

A panic prints `Backtrace: 0x4008... 0x4009...`. Decode it against the ELF of the same build:

```bash
~/.platformio/packages/toolchain-xtensa-esp32/bin/xtensa-esp32-elf-addr2line -pfiaC \
  -e .pio/build/esp32/firmware.elf 0x40083805 0x400941fd ...
```

Or add `monitor_filters = esp32_exception_decoder` to `platformio.ini` and use `pio device monitor`.

## Testing

There are no automated tests. To check a change:

1. Flash and watch the serial log until `[ready]`.
2. `curl http://<ip>/` must return the status JSON.
3. Run the Python example from [protocol.md](protocol.md): `connected`, `subscribed`, an `ack` and a notification
   `05 00 02 02 01` must arrive, and the display must turn blue.
4. For throughput, send a GIF through [pixel-webui](https://github.com/keschyfoo/pixel-webui) and compare with about 7–8 KB/s.

## Partition table

`min_spiffs.csv`: 1.9 MB per app slot, room for OTA updates later. The firmware uses about 60 %.

## Changing the protocol

The protocol is shared with `pixel-webui` (`app/esp_transport.py`). Keep both in sync, keep the bridge
protocol-agnostic (no iDotMatrix commands in the firmware), and update [protocol.md](protocol.md).
