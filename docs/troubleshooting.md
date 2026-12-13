# Troubleshooting

## The board is not detected over USB

- Use a data cable; many USB cables only charge. The board must show up in the USB device list
  (`system_profiler SPUSBDataType` on macOS, `lsusb` on Linux) even without a driver.
- CP2102 and CH340 boards need the vendor driver on some systems. Once detected, the port is
  `/dev/cu.usbserial-*` (macOS) or `/dev/ttyUSB*` (Linux).

## Nothing after `entry 0x400805...` in the serial log

The app does not start. Seen with platform `espressif32` 9.x (Arduino core 4.x) on an ESP32 rev 1.0. Keep
`platform = espressif32 @ 6.9.0`.

## `abort()` in `coex_core_enable` after WiFi connected

WiFi modem sleep was disabled. With WiFi and Bluetooth active at the same time it must stay on: do not call
`WiFi.setSleep(false)`.

## The web installer does not find the board or cannot install

- Use Chrome or Edge on a desktop computer; Firefox and Safari have no Web Serial.
- Close every other program that has the serial port open (`pio device monitor`, Arduino IDE, another tab).
- Some boards need the BOOT button held while the installer connects.
- On Linux, add your user to the `dialout` group.

## The installer asks for WiFi but never finishes

- The ESP32 only supports 2.4 GHz networks.
- Check the password. A wrong one ends with "Unable to connect"; try again or skip and use the setup portal.

## The setup portal does not appear

- The access point only opens when no stored WiFi works. Hold BOOT for 5 s to forget the stored WiFi.
- Some phones stay on mobile data in a network without internet: open `http://192.168.4.1` manually.

## `connect` fails with "no iDotMatrix display found"

- The display must be powered and not connected to another device (the iDotMatrix app, another bridge). It only
  advertises while no central is connected.
- Range: check the RSSI with `{"op":"scan"}`; below about −90 dBm connections fail.

## Writes are acknowledged, but the display never sends notifications

The CCCD must be written with response (`subscribe(..., true)`); this is already the case. If it happens again,
check the `[ble] fa03 props` line in the log.

## Transfers are slow

Expected: about 7–8 KB/s. Each write with response takes about 50 ms on the display side, and each WiFi round trip
adds 15–100 ms because of modem sleep. Clients must pipeline writes; waiting for every ack halves the speed. The
`us` field of each ack shows the pure BLE time.

## The bridge reboots when a serial monitor opens

Normal for boards with auto-reset. Open the monitor before you start a test, or use the HTTP status page.
