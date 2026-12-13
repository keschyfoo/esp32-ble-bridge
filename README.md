# esp32-ble-bridge

Firmware, die einen ESP32 zur WLAN↔Bluetooth-Brücke für iDotMatrix-Pixeldisplays macht.
Der ESP32 kennt das Display-Protokoll nicht: Er reicht nur GATT-Writes, Reads und Notifications zwischen
einem WebSocket-Client (z. B. [pixel-webui](../pixel-webui)) und dem Display durch.

```
Web-UI ──WebSocket/WLAN──> ESP32 ──BLE──> iDotMatrix (IDM-xxxxxx)
```

## Hardware

- ESP32 (getestet: ESP32-WROOM, ESP32-D0WDQ6 rev 1.0, CP2102)
- iDotMatrix-Display, getestet mit 64×64

## Bauen & Flashen

[PlatformIO](https://platformio.org/) installieren, dann:

```bash
pio run -t upload
pio device monitor
```

Die Plattform ist bewusst auf `espressif32 @ 6.9.0` (Arduino-Core 2.0.x) festgelegt: Neuere Plattformen
(Arduino-Core 4.x) starten auf ESP32-Chips der Revision 1.0 nicht.

## WLAN einrichten

1. Nach dem ersten Flashen öffnet der ESP32 den Access Point **`PixelBridge-XXXX`**.
2. Mit dem Handy verbinden, das Einrichtungsportal öffnet sich (sonst `http://192.168.4.1`).
3. WLAN auswählen und Passwort eingeben – der ESP32 startet neu und verbindet sich.

Alternativ über USB-Seriell (115200 Baud): eine Zeile `WIFI <ssid><TAB><passwort>` speichert die Zugangsdaten.
`STATUS` gibt den aktuellen Zustand aus.

**WLAN vergessen:** BOOT-Taste 5 Sekunden gedrückt halten.

Die IP steht im seriellen Log (`[ready] ws://10.0.0.151:81 …`), in der Geräteliste des Routers oder unter
`http://pixelbridge-xxxx.local/` (mDNS).

## Schnittstellen

| Port | Was |
|------|-----|
| 80   | `GET /` – Status als JSON |
| 81   | WebSocket – Steuerung |

### WebSocket-Protokoll

Beim Verbinden schickt der ESP32 `{"ev":"hello", ...status}`.

**Text-Nachrichten (JSON), Client → ESP32**

| Nachricht | Antwort |
|-----------|---------|
| `{"op":"status"}` | `{"ev":"status","fw","host","ip","wifi_rssi","ble","addr","name","mtu","interval_ms","heap","uptime_s"}` |
| `{"op":"scan","ms":4000}` | `{"ev":"scan","devices":[{"name","addr","rssi"}]}` |
| `{"op":"connect","addr":""}` | `{"ev":"connected",...status}` – leere `addr`: das `IDM-*`-Display mit dem besten Signal |
| `{"op":"disconnect"}` | `{"ev":"disconnected"}` |
| `{"op":"subscribe"}` | `{"ev":"subscribed"}` – Notifications von `0xFA03` werden weitergeleitet |
| `{"op":"read","what":"data"\|"name","id":1}` | `{"ev":"read","id":1,"hex":"..."}` |
| `{"op":"ping"}` | `{"ev":"pong"}` |

Fehler: `{"ev":"error","op":"<op>","msg":"..."}`. Verliert der ESP32 die Verbindung zum Display, schickt er
`{"ev":"disconnected"}` an alle Clients.

**Binär-Nachrichten**

| Richtung | Aufbau |
|----------|--------|
| Client → ESP32 | `[0x01 = write without response \| 0x02 = write with response][seq u16 big-endian][Nutzdaten]` an `0xFA02` |
| ESP32 → Client | `{"ev":"ack","seq":n,"ok":true,"us":t}` (Text) – `us`: Dauer des BLE-Writes in µs |
| ESP32 → Client | `[0x80][Nutzdaten]` – Notification des Displays |

Writes werden strikt in Reihenfolge ausgeführt; ein Client darf mehrere Writes senden, ohne auf die Acks zu
warten (Pipelining).

## Hinweise

- Laufen WLAN und Bluetooth gleichzeitig, muss der WLAN-Energiesparmodus aktiv bleiben (sonst bricht der
  ESP32 ab). Das kostet pro WLAN-Round-Trip 30–100 ms – deshalb das Pipelining.
- Es gibt keine Authentifizierung: Die Brücke ist für das Heimnetz gedacht.
- Durchsatz mit dem 64×64-Display: etwa 7–8 KB/s (ein 220-KB-GIF in ~30 s).
