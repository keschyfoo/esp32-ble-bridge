# WebSocket protocol

`ws://<bridge>:81/`. Text frames carry JSON control messages, binary frames carry GATT data.

## Connection

On connect the bridge sends a `hello` with its status:

```json
{"ev":"hello","fw":"0.8.0","host":"pixelbridge-1c08","ip":"192.168.1.50","wifi_rssi":-38,
 "ble":"disconnected","heap":124848,"uptime_s":7}
```

The bridge sends WebSocket pings every 15 s and drops a client after two missed pongs.

## Control messages (client → bridge)

### `status`
```json
{"op":"status"}
```
```json
{"ev":"status","fw":"0.8.0","host":"pixelbridge-1c08","ip":"192.168.1.50","wifi_rssi":-38,
 "ble":"connected","addr":"c8:2e:47:5a:31:d4","name":"IDM-5A31D4","mtu":517,"interval_ms":15,
 "heap":126912,"uptime_s":13}
```
`addr`, `name`, `mtu` and `interval_ms` are only present while a display is connected.

### `scan`
```json
{"op":"scan","ms":4000}
```
```json
{"ev":"scan","devices":[{"name":"IDM-5A31D4","addr":"c8:2e:47:5a:31:d4","rssi":-66}]}
```
Only iDotMatrix displays are listed (name `IDM-*` or service `0x00FA`). Blocks the bridge for the scan time.

### `connect`
```json
{"op":"connect","addr":""}
```
An empty `addr` picks the display with the strongest signal. Reply: `{"ev":"connected", ...status}`, broadcast to
all clients. Takes about 5.5 s (5 s scan). If already connected to that display, the reply comes right away.

### `disconnect`
```json
{"op":"disconnect"}
```
Reply (broadcast): `{"ev":"disconnected"}`.

### `subscribe`
```json
{"op":"subscribe"}
```
Enables notifications of `0xFA03`. Reply: `{"ev":"subscribed","notify":true,"indicate":false}`.

### `read`
```json
{"op":"read","what":"name","id":7}
```
`what` is `data` (`0xFA03`) or `name` (GAP device name `0x2A00`). Reply: `{"ev":"read","id":7,"hex":"49444d2d..."}`.

### `ping`
```json
{"op":"ping"}
```
Reply: `{"ev":"pong"}`.

### Errors
```json
{"ev":"error","op":"connect","msg":"no iDotMatrix display found"}
```
`op` is the failed operation, or `parse` for invalid JSON and unknown operations.

## Binary frames

### Write (client → bridge)

| Byte | Meaning |
|------|---------|
| 0 | `0x01` write without response, `0x02` write with response |
| 1–2 | sequence number, `uint16` big-endian, chosen by the client |
| 3… | payload for characteristic `0xFA02`, at most MTU − 3 (514) bytes |

Reply (text): `{"ev":"ack","seq":42,"ok":true,"us":51234}`. `us` is how long the BLE write took on the ESP32.

### Notification (bridge → client)

| Byte | Meaning |
|------|---------|
| 0 | `0x80` |
| 1… | payload of the `0xFA03` notification |

Notifications are broadcast to all clients.

## Events

| Event | When |
|-------|------|
| `{"ev":"disconnected"}` | The display link dropped, or a client sent `disconnect` |
| `{"ev":"connected",...}` | A client connected the display |

## Example session

```mermaid
sequenceDiagram
    participant C as Client
    participant B as Bridge
    participant D as Display
    C->>B: connect (WebSocket)
    B-->>C: {"ev":"hello",...}
    C->>B: {"op":"connect","addr":""}
    B->>D: scan, connect, discover 0x00FA
    B-->>C: {"ev":"connected","mtu":517,...}
    C->>B: {"op":"subscribe"}
    B->>D: write CCCD (with response)
    B-->>C: {"ev":"subscribed"}
    C->>B: [0x01][00 01][07 00 02 02 ff 00 00]
    B->>D: write 0xFA02
    B-->>C: {"ev":"ack","seq":1,"ok":true}
    D-->>B: notify 0xFA03: 05 00 02 02 01
    B-->>C: [0x80][05 00 02 02 01]
```

The payload `07 00 02 02 ff 00 00` is the iDotMatrix "fullscreen color" command (red); the display acknowledges it
with `05 00 02 02 01`. The bridge itself knows nothing about these commands.

## Python example

```python
import asyncio, json, websockets

async def main():
    async with websockets.connect("ws://192.168.1.50:81") as ws:
        print(await ws.recv())                              # hello
        await ws.send(json.dumps({"op": "connect"}))
        print(await ws.recv())                              # connected
        await ws.send(json.dumps({"op": "subscribe"}))
        print(await ws.recv())                              # subscribed
        await ws.send(bytes([0x01, 0, 1]) + bytes.fromhex("070002020000ff"))  # blue
        for _ in range(2):
            m = await ws.recv()
            print(m if isinstance(m, str) else "notify " + m[1:].hex())

asyncio.run(main())
```
