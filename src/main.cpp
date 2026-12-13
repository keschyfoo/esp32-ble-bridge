// ESP32 BLE bridge for iDotMatrix pixel displays.
//
// The ESP32 knows nothing about the display protocol. It only forwards raw GATT traffic between a
// WebSocket client (the web UI) and the display:
//   - WiFi is set up through a captive portal (WiFiManager), AP "PixelBridge-XXXX".
//   - WebSocket server on port 81, see README.md for the message format.
//   - Small HTTP status page on port 80.
//   - Hold the BOOT button for 5 s to forget the WiFi settings.
//   - Improv Wi-Fi over USB serial (115200), used by the web installer to set up WiFi right after flashing.
//   - USB serial (115200): "WIFI <ssid><TAB><password>" stores WiFi credentials, "STATUS" prints the state.
#include <Arduino.h>
#include <ArduinoJson.h>
#include <ESPmDNS.h>
#include <improv.h>
#include <NimBLEDevice.h>
#include <WebServer.h>
#include <WebSocketsServer.h>
#include <WiFi.h>
#include <WiFiManager.h>

// Release builds pass the version from the git tag: -DFW_VERSION=\"x.y.z\"
#ifndef FW_VERSION
#define FW_VERSION "0.8.0-dev"
#endif
#define WS_PORT 81
#define BOOT_PIN 0

// Binary frame types (first byte)
#define BIN_WRITE_NO_RESPONSE 0x01  // client -> ESP: [type][seq hi][seq lo][payload]
#define BIN_WRITE_RESPONSE 0x02     // client -> ESP: [type][seq hi][seq lo][payload]
#define BIN_NOTIFY 0x80             // ESP -> client: [type][payload]

static const NimBLEUUID SVC_DATA((uint16_t)0x00FA);
static const NimBLEUUID CHR_WRITE((uint16_t)0xFA02);
static const NimBLEUUID CHR_READ((uint16_t)0xFA03);
static const NimBLEUUID SVC_GAP((uint16_t)0x1800);
static const NimBLEUUID CHR_DEVICE_NAME((uint16_t)0x2A00);

static WebSocketsServer ws(WS_PORT);
static WebServer http(80);
static WiFiManager wm;
static String hostName;

static NimBLEClient* bleClient = nullptr;
static NimBLERemoteCharacteristic* chrWrite = nullptr;
static NimBLERemoteCharacteristic* chrRead = nullptr;
static String connectedAddr;
static String connectedName;
static volatile bool bleDropped = false;

// Notifications arrive on the NimBLE host task; they are queued and sent from loop().
struct NotifyMsg {
  uint16_t len;
  uint8_t data[514];
};
static QueueHandle_t notifyQueue;
static uint8_t notifyFrame[1 + sizeof(NotifyMsg::data)];

// ---------------------------------------------------------------------------------------------
// helpers

static void sendJson(int8_t num, JsonDocument& doc) {
  String out;
  serializeJson(doc, out);
  if (num < 0) {
    ws.broadcastTXT(out);
  } else {
    ws.sendTXT(num, out);
  }
}

static void sendError(int8_t num, const char* op, const String& msg) {
  JsonDocument doc;
  doc["ev"] = "error";
  doc["op"] = op;
  doc["msg"] = msg;
  sendJson(num, doc);
  Serial.printf("[error] %s: %s\n", op, msg.c_str());
}

static String toHex(const uint8_t* data, size_t len) {
  static const char* digits = "0123456789abcdef";
  String s;
  s.reserve(len * 2);
  for (size_t i = 0; i < len; i++) {
    s += digits[data[i] >> 4];
    s += digits[data[i] & 0x0F];
  }
  return s;
}

static bool bleConnected() { return bleClient != nullptr && bleClient->isConnected() && chrWrite != nullptr; }

static void fillStatus(JsonDocument& doc) {
  doc["ev"] = "status";
  doc["fw"] = FW_VERSION;
  doc["host"] = hostName;
  doc["ip"] = WiFi.localIP().toString();
  doc["wifi_rssi"] = WiFi.RSSI();
  doc["ble"] = bleConnected() ? "connected" : "disconnected";
  if (bleConnected()) {
    doc["addr"] = connectedAddr;
    doc["name"] = connectedName;
    doc["mtu"] = bleClient->getMTU();
    doc["interval_ms"] = bleClient->getConnInfo().getConnInterval() * 1.25f;
  }
  doc["heap"] = ESP.getFreeHeap();
  doc["uptime_s"] = millis() / 1000;
}

// ---------------------------------------------------------------------------------------------
// BLE

class ClientCallbacks : public NimBLEClientCallbacks {
  void onDisconnect(NimBLEClient* client) override {
    Serial.println("[ble] disconnected");
    bleDropped = true;
  }
};
static ClientCallbacks clientCallbacks;

static void onNotify(NimBLERemoteCharacteristic*, uint8_t* data, size_t len, bool) {
  NotifyMsg msg;
  msg.len = min(len, sizeof(msg.data));
  memcpy(msg.data, data, msg.len);
  static uint32_t count = 0;
  if (++count <= 5) Serial.printf("[ble] notify #%u, %u bytes\n", count, (unsigned)len);
  if (xQueueSend(notifyQueue, &msg, 0) != pdTRUE) {
    Serial.println("[ble] notify queue full, dropped");
  }
}

static void resetBleState() {
  chrWrite = nullptr;
  chrRead = nullptr;
  connectedAddr = "";
  connectedName = "";
}

static void bleDisconnect() {
  if (bleClient != nullptr && bleClient->isConnected()) {
    bleClient->disconnect();
    unsigned long start = millis();
    while (bleClient->isConnected() && millis() - start < 3000) delay(10);
  }
  resetBleState();
  bleDropped = false;
}

static bool isIdm(NimBLEAdvertisedDevice& d) {
  return String(d.getName().c_str()).startsWith("IDM-") || d.isAdvertisingService(SVC_DATA);
}

static void handleScan(int8_t num, uint32_t durationMs) {
  NimBLEScan* scan = NimBLEDevice::getScan();
  NimBLEScanResults results = scan->start(max<uint32_t>(1, durationMs / 1000), false);
  JsonDocument doc;
  doc["ev"] = "scan";
  JsonArray arr = doc["devices"].to<JsonArray>();
  for (int i = 0; i < results.getCount(); i++) {
    NimBLEAdvertisedDevice d = results.getDevice(i);
    if (!isIdm(d)) continue;
    JsonObject o = arr.add<JsonObject>();
    o["name"] = d.getName().c_str();
    o["addr"] = d.getAddress().toString().c_str();
    o["rssi"] = d.getRSSI();
  }
  scan->clearResults();
  sendJson(num, doc);
}

// Connects to `wanted` (an address), or to the iDotMatrix display with the best signal if empty.
static void handleConnect(int8_t num, String wanted) {
  wanted.toLowerCase();
  if (bleConnected() && (wanted.isEmpty() || wanted == connectedAddr)) {
    JsonDocument doc;
    fillStatus(doc);
    doc["ev"] = "connected";
    sendJson(num, doc);
    return;
  }
  bleDisconnect();

  Serial.printf("[ble] scanning for %s\n", wanted.isEmpty() ? "any IDM-*" : wanted.c_str());
  NimBLEScan* scan = NimBLEDevice::getScan();
  NimBLEScanResults results = scan->start(5, false);
  bool found = false;
  NimBLEAddress target;
  String targetName;
  int bestRssi = -1000;
  for (int i = 0; i < results.getCount(); i++) {
    NimBLEAdvertisedDevice d = results.getDevice(i);
    String addr = d.getAddress().toString().c_str();
    bool match = wanted.isEmpty() ? isIdm(d) : addr.equalsIgnoreCase(wanted);
    if (match && d.getRSSI() > bestRssi) {
      bestRssi = d.getRSSI();
      target = d.getAddress();
      targetName = d.getName().c_str();
      found = true;
    }
  }
  scan->clearResults();
  if (!found) {
    sendError(num, "connect", "no iDotMatrix display found");
    return;
  }

  if (bleClient == nullptr) {
    bleClient = NimBLEDevice::createClient();
    bleClient->setClientCallbacks(&clientCallbacks, false);
    bleClient->setConnectTimeout(10);
    // 15 ms interval: fast enough for GIF uploads
    bleClient->setConnectionParams(12, 12, 0, 400);
  }
  Serial.printf("[ble] connecting to %s (%s, rssi %d)\n", target.toString().c_str(), targetName.c_str(), bestRssi);
  if (!bleClient->connect(target)) {
    sendError(num, "connect", "connection failed");
    return;
  }
  NimBLERemoteService* svc = bleClient->getService(SVC_DATA);
  if (svc != nullptr) {
    chrWrite = svc->getCharacteristic(CHR_WRITE);
    chrRead = svc->getCharacteristic(CHR_READ);
  }
  if (chrWrite == nullptr || chrRead == nullptr) {
    bleDisconnect();
    sendError(num, "connect", "display service 0x00FA not found");
    return;
  }
  connectedAddr = target.toString().c_str();
  connectedName = targetName;
  bleDropped = false;
  // Larger link layer packets (data length extension) and a short connection interval: without them a
  // 512 byte write takes about 100 ms.
  bleClient->setDataLen(251);
  bleClient->updateConnParams(6, 12, 0, 400);
  delay(300);
  NimBLEConnInfo info = bleClient->getConnInfo();
  Serial.printf("[ble] connected, mtu %u, interval %.2f ms, latency %u\n", bleClient->getMTU(),
                info.getConnInterval() * 1.25f, info.getConnLatency());

  JsonDocument doc;
  fillStatus(doc);
  doc["ev"] = "connected";
  sendJson(-1, doc);
}

static void handleRead(int8_t num, const String& what, int id) {
  if (!bleConnected()) {
    sendError(num, "read", "not connected");
    return;
  }
  NimBLERemoteCharacteristic* chr = chrRead;
  if (what == "name") {
    NimBLERemoteService* gap = bleClient->getService(SVC_GAP);
    chr = gap != nullptr ? gap->getCharacteristic(CHR_DEVICE_NAME) : nullptr;
  }
  if (chr == nullptr) {
    sendError(num, "read", "characteristic not found");
    return;
  }
  NimBLEAttValue v = chr->readValue();
  JsonDocument doc;
  doc["ev"] = "read";
  doc["id"] = id;
  doc["hex"] = toHex(v.data(), v.length());
  sendJson(num, doc);
}

static void handleSubscribe(int8_t num) {
  if (!bleConnected()) {
    sendError(num, "subscribe", "not connected");
    return;
  }
  bool notify = chrRead->canNotify();
  bool indicate = chrRead->canIndicate();
  Serial.printf("[ble] fa03 props: notify=%d indicate=%d read=%d\n", notify, indicate, chrRead->canRead());
  if (!chrRead->subscribe(notify || !indicate, onNotify, true)) {
    sendError(num, "subscribe", "subscribe failed");
    return;
  }
  JsonDocument doc;
  doc["ev"] = "subscribed";
  doc["notify"] = notify;
  doc["indicate"] = indicate;
  sendJson(num, doc);
}

static void handleWrite(int8_t num, uint8_t* frame, size_t len) {
  if (len < 3) return;
  bool response = frame[0] == BIN_WRITE_RESPONSE;
  uint16_t seq = (frame[1] << 8) | frame[2];
  bool ok = false;
  uint32_t started = micros();
  if (bleConnected()) {
    // writes without response fail while the controller buffers are full: retry for a moment
    for (int attempt = 0; attempt < 50 && !ok; attempt++) {
      ok = chrWrite->writeValue(frame + 3, len - 3, response);
      if (!ok) {
        if (response || !bleConnected()) break;
        delay(5);
      }
    }
  }
  // acks are tiny fixed strings to keep the hot path cheap
  char ack[64];
  snprintf(ack, sizeof(ack), "{\"ev\":\"ack\",\"seq\":%u,\"ok\":%s,\"us\":%u}", seq, ok ? "true" : "false",
           (unsigned)(micros() - started));
  ws.sendTXT(num, ack);
}

// ---------------------------------------------------------------------------------------------
// WebSocket

static void onWsEvent(uint8_t num, WStype_t type, uint8_t* payload, size_t length) {
  switch (type) {
    case WStype_CONNECTED: {
      Serial.printf("[ws] client %u connected from %s\n", num, ws.remoteIP(num).toString().c_str());
      JsonDocument doc;
      fillStatus(doc);
      doc["ev"] = "hello";
      sendJson(num, doc);
      break;
    }
    case WStype_DISCONNECTED:
      Serial.printf("[ws] client %u disconnected\n", num);
      break;
    case WStype_BIN:
      if (length > 0 && (payload[0] == BIN_WRITE_NO_RESPONSE || payload[0] == BIN_WRITE_RESPONSE)) {
        handleWrite(num, payload, length);
      }
      break;
    case WStype_TEXT: {
      JsonDocument req;
      if (deserializeJson(req, payload, length)) {
        sendError(num, "parse", "invalid json");
        return;
      }
      String op = req["op"] | "";
      if (op == "status") {
        JsonDocument doc;
        fillStatus(doc);
        sendJson(num, doc);
      } else if (op == "scan") {
        handleScan(num, req["ms"] | 4000);
      } else if (op == "connect") {
        handleConnect(num, req["addr"] | "");
      } else if (op == "disconnect") {
        bleDisconnect();
        JsonDocument doc;
        doc["ev"] = "disconnected";
        sendJson(-1, doc);
      } else if (op == "read") {
        handleRead(num, req["what"] | "data", req["id"] | 0);
      } else if (op == "subscribe") {
        handleSubscribe(num);
      } else if (op == "ping") {
        ws.sendTXT(num, "{\"ev\":\"pong\"}");
      } else {
        sendError(num, "parse", "unknown op");
      }
      break;
    }
    default:
      break;
  }
}

// ---------------------------------------------------------------------------------------------
// setup / loop

static void handleHttpRoot() {
  JsonDocument doc;
  fillStatus(doc);
  String out;
  serializeJsonPretty(doc, out);
  http.send(200, "application/json", out);
}

static void checkBootButton() {
  static unsigned long pressedSince = 0;
  if (digitalRead(BOOT_PIN) == LOW) {
    if (pressedSince == 0) pressedSince = millis();
    if (millis() - pressedSince > 5000) {
      Serial.println("[wifi] BOOT held 5 s: forgetting WiFi settings");
      wm.resetSettings();
      delay(200);
      ESP.restart();
    }
  } else {
    pressedSince = 0;
  }
}

static String apName;
static bool servicesStarted = false;

static void startServices() {
  Serial.printf("[wifi] connected: %s  ip=%s  rssi=%d\n", WiFi.SSID().c_str(), WiFi.localIP().toString().c_str(),
                WiFi.RSSI());
  if (MDNS.begin(hostName.c_str())) {
    MDNS.addService("http", "tcp", 80);
    MDNS.addService("pixelbridge", "tcp", WS_PORT);
  }
  NimBLEDevice::init("");
  NimBLEDevice::setPower(ESP_PWR_LVL_P9);
  NimBLEDevice::setMTU(517);
  NimBLEScan* scan = NimBLEDevice::getScan();
  scan->setActiveScan(true);
  scan->setInterval(100);
  scan->setWindow(99);

  ws.begin();
  ws.onEvent(onWsEvent);
  ws.enableHeartbeat(15000, 5000, 2);
  http.on("/", handleHttpRoot);
  http.begin();
  servicesStarted = true;
  Serial.printf("[ready] ws://%s:%d  http://%s/\n", WiFi.localIP().toString().c_str(), WS_PORT,
                WiFi.localIP().toString().c_str());
}

// ---------------------------------------------------------------------------------------------
// Improv Wi-Fi (https://www.improv-wifi.com/serial/) and line commands over USB serial

static void improvSend(improv::ImprovSerialType type, const uint8_t* data, size_t len) {
  uint8_t header[9] = {'I', 'M', 'P', 'R', 'O', 'V', improv::IMPROV_SERIAL_VERSION, (uint8_t)type, (uint8_t)len};
  uint8_t checksum = 0;
  for (uint8_t b : header) checksum += b;
  for (size_t i = 0; i < len; i++) checksum += data[i];
  Serial.write(header, sizeof(header));
  if (len > 0) Serial.write(data, len);
  Serial.write(checksum);
  Serial.write('\n');
}

static void improvSendState(improv::State state) {
  uint8_t data = state;
  improvSend(improv::TYPE_CURRENT_STATE, &data, 1);
}

static void improvSendError(improv::Error error) {
  uint8_t data = error;
  improvSend(improv::TYPE_ERROR_STATE, &data, 1);
}

static void improvSendResponse(const std::vector<uint8_t>& response) {
  // build_rpc_response() appends a checksum byte that the serial framing does not use
  improvSend(improv::TYPE_RPC_RESPONSE, response.data(), response.size() - 1);
}

static String deviceUrl() { return "http://" + WiFi.localIP().toString() + "/"; }


// Connects to a new network and stores it. Returns true on success.
static bool provisionWifi(const String& ssid, const String& pass) {
  Serial.printf("[wifi] provisioning for \"%s\"\n", ssid.c_str());
  if (wm.getConfigPortalActive()) wm.stopConfigPortal();
  WiFi.mode(WIFI_STA);
  WiFi.persistent(true);
  WiFi.begin(ssid.c_str(), pass.c_str());
  WiFi.persistent(false);
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 20000) delay(100);
  bool ok = WiFi.status() == WL_CONNECTED;
  Serial.printf("[wifi] provisioning %s\n", ok ? "OK" : "FAILED");
  if (ok && !servicesStarted) startServices();
  return ok;
}

static bool onImprovCommand(improv::ImprovCommand cmd) {
  switch (cmd.command) {
    case improv::GET_CURRENT_STATE:
      if (WiFi.status() == WL_CONNECTED) {
        improvSendState(improv::STATE_PROVISIONED);
        improvSendResponse(improv::build_rpc_response(improv::GET_CURRENT_STATE, std::vector<String>{deviceUrl()}));
      } else {
        improvSendState(improv::STATE_AUTHORIZED);
      }
      break;
    case improv::GET_DEVICE_INFO:
      improvSendResponse(improv::build_rpc_response(
          improv::GET_DEVICE_INFO, std::vector<String>{"PixelBridge", FW_VERSION, "ESP32", hostName}));
      break;
    case improv::GET_WIFI_NETWORKS: {
      int n = WiFi.scanNetworks();
      for (int i = 0; i < n; i++) {
        improvSendResponse(improv::build_rpc_response(
            improv::GET_WIFI_NETWORKS,
            std::vector<String>{WiFi.SSID(i), String(WiFi.RSSI(i)),
                                WiFi.encryptionType(i) == WIFI_AUTH_OPEN ? "NO" : "YES"}));
      }
      WiFi.scanDelete();
      improvSendResponse(improv::build_rpc_response(improv::GET_WIFI_NETWORKS, std::vector<String>{}));
      break;
    }
    case improv::WIFI_SETTINGS: {
      if (cmd.ssid.empty()) {
        improvSendError(improv::ERROR_INVALID_RPC);
        break;
      }
      improvSendState(improv::STATE_PROVISIONING);
      if (provisionWifi(cmd.ssid.c_str(), cmd.password.c_str())) {
        improvSendState(improv::STATE_PROVISIONED);
        improvSendResponse(improv::build_rpc_response(improv::WIFI_SETTINGS, std::vector<String>{deviceUrl()}));
      } else {
        improvSendError(improv::ERROR_UNABLE_TO_CONNECT);
        improvSendState(improv::STATE_AUTHORIZED);
      }
      break;
    }
    default:
      improvSendError(improv::ERROR_UNKNOWN_RPC);
      break;
  }
  return false;  // packet handled, reset the parser
}

static void onImprovError(improv::Error error) { improvSendError(error); }

// Every byte goes to both parsers: Improv packets and text lines ("WIFI <ssid><TAB><password>", "STATUS").
static void checkSerial() {
  static uint8_t improvBuf[256];
  static size_t improvPos = 0;
  static String line;
  while (Serial.available()) {
    uint8_t b = Serial.read();
    if (improv::parse_improv_serial_byte(improvPos, b, improvBuf, onImprovCommand, onImprovError)) {
      improvBuf[improvPos++] = b;
      if (improvPos >= sizeof(improvBuf)) improvPos = 0;
    } else {
      improvPos = 0;
    }

    char c = (char)b;
    if (c == '\r') continue;
    if (c != '\n') {
      if (line.length() < 200) line += c;
      continue;
    }
    if (line.startsWith("WIFI ")) {
      int tab = line.indexOf('\t');
      if (tab > 5) provisionWifi(line.substring(5, tab), line.substring(tab + 1));
    } else if (line == "STATUS") {
      Serial.printf("[status] wifi=%d ip=%s ble=%s\n", WiFi.status(), WiFi.localIP().toString().c_str(),
                    bleConnected() ? connectedAddr.c_str() : "-");
    }
    line = "";
  }
}

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.printf("\n=== PixelBridge %s ===\n", FW_VERSION);
  pinMode(BOOT_PIN, INPUT_PULLUP);
  notifyQueue = xQueueCreate(16, sizeof(NotifyMsg));

  uint64_t mac = ESP.getEfuseMac();
  char suffix[5];
  snprintf(suffix, sizeof(suffix), "%04X", (uint16_t)((mac >> 32) & 0xFFFF));
  hostName = String("pixelbridge-") + suffix;
  hostName.toLowerCase();

  WiFi.mode(WIFI_STA);
  WiFi.setHostname(hostName.c_str());
  wm.setConfigPortalBlocking(false);
  wm.setConnectTimeout(20);
  apName = String("PixelBridge-") + suffix;
  Serial.printf("[wifi] connecting (setup portal: AP \"%s\", http://192.168.4.1)\n", apName.c_str());
  if (wm.autoConnect(apName.c_str())) {
    startServices();
  } else {
    Serial.println("[wifi] setup portal running");
  }
}

void loop() {
  checkSerial();
  checkBootButton();
  if (!servicesStarted) {
    wm.process();
    if (WiFi.status() == WL_CONNECTED) {
      if (wm.getConfigPortalActive()) wm.stopConfigPortal();
      startServices();
    }
    return;
  }

  ws.loop();
  http.handleClient();

  NotifyMsg msg;
  while (xQueueReceive(notifyQueue, &msg, 0) == pdTRUE) {
    notifyFrame[0] = BIN_NOTIFY;
    memcpy(notifyFrame + 1, msg.data, msg.len);
    ws.broadcastBIN(notifyFrame, msg.len + 1);
  }

  if (bleDropped) {
    resetBleState();
    bleDropped = false;
    ws.broadcastTXT("{\"ev\":\"disconnected\"}");
  }

  static unsigned long lastWifiCheck = 0;
  if (millis() - lastWifiCheck > 10000) {
    lastWifiCheck = millis();
    if (WiFi.status() != WL_CONNECTED) {
      Serial.println("[wifi] lost, reconnecting");
      WiFi.reconnect();
    }
  }
}
