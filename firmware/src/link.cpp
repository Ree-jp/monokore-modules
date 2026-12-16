#include "link.h"

#include <ArduinoJson.h>
#include <NimBLEDevice.h>
#include <WebSocketsClient.h>
#include <WiFi.h>
#include <WiFiUdp.h>

#include "outputs.h"
#include "sensors.h"

namespace link_ {

// server/public/ble.js と同じ番号
static constexpr const char* SERVICE = "6d6f6e6f-6b6f-7265-8000-000000000001";
static constexpr const char* CH_INFO = "6d6f6e6f-6b6f-7265-8000-000000000002";  // 読む: 本体の情報
static constexpr const char* CH_DATA = "6d6f6e6f-6b6f-7265-8000-000000000003";  // 通知: 値・エラー
static constexpr const char* CH_CMD = "6d6f6e6f-6b6f-7265-8000-000000000004";   // 書く: 命令

static WebSocketsClient     ws;
static WiFiUDP              udp;
static bool                 wsUp = false, wsStarted = false, udpOpen = false;
static volatile bool        bleUp = false;
static String               serverHost, authHeader;
static uint16_t             serverPort = 0;
static QueueHandle_t        inbox;  // Bluetoothの命令をループ側へわたす
static NimBLECharacteristic *chInfo, *chData;

// ---- 送る内容 ---------------------------------------------------------
static String infoJson(bool forPhone) {
  JsonDocument d;
  d["t"] = "hello";
  d["id"] = deviceId;
  d["name"] = config.name;
  d["board"] = boardName;
  d["role"] = sensors::role();
  d["want"] = config.role;
  d["outs"] = outputs::list();
  d["bright"] = config.bright;
  d["fw"] = FW_VERSION;
  if (*sensors::problem()) d["problem"] = sensors::problem();
  if (forPhone) {  // パスワードはどこにも返さない
    d["ssid"] = config.ssid;
    d["wifi"] = wifiUp();
    d["server"] = wsUp;
    d["host"] = config.host;
  }
  String s;
  serializeJson(d, s);
  return s;
}

static void refreshInfo() {
  if (chInfo) chInfo->setValue(infoJson(true));
}

void sendHello() {
  if (wsUp) {
    String s = infoJson(false);
    ws.sendTXT(s);
  }
  refreshInfo();
}

void sendValues() {
  Sensor* s = sensors::current();
  if (!s || (!wsUp && !bleUp)) return;
  JsonDocument d;
  d["t"] = "data";
  JsonObject v = d["v"].to<JsonObject>();
  for (uint8_t i = 0; i < s->count; ++i) {
    const float x = s->values[i].value;
    if (isfinite(x)) v[s->values[i].key] = serialized(String(x, 2));
    else v[s->values[i].key] = nullptr;
  }
  String out;
  serializeJson(d, out);
  if (wsUp) ws.sendTXT(out);
  if (bleUp) chData->notify(out);
}

void sendEvent(const char* name) {
  if (!wsUp) return;
  String s = String("{\"t\":\"event\",\"e\":\"") + name + "\"}";
  ws.sendTXT(s);
}

// ---- Wi-Fi とサーバー -------------------------------------------------
bool wifiUp() { return WiFi.status() == WL_CONNECTED; }
bool serverUp() { return wsUp; }
bool phoneUp() { return bleUp; }

void reconnectWifi() {
  WiFi.disconnect();
  if (config.ssid.length()) WiFi.begin(config.ssid.c_str(), config.pass.c_str());
}

// ESP32に入っている認証局の一覧。httpsのサーバーが本物かを確かめるのに使う
extern const uint8_t caStart[] asm("_binary_x509_crt_bundle_start");
extern const uint8_t caEnd[] asm("_binary_x509_crt_bundle_end");

static void connectTo(const String& host, uint16_t port, bool tls = false) {
  if (wsStarted && host == serverHost && port == serverPort) return;
  serverHost = host;
  serverPort = port;
  ws.disconnect();
  authHeader = config.key.isEmpty() ? "" : "Authorization: Bearer " + config.key;
  ws.setExtraHeaders(authHeader.c_str());
  if (tls) ws.beginSslWithBundle(host.c_str(), port, "/node", caStart, caEnd - caStart);
  else ws.begin(host.c_str(), port, "/node");
  wsStarted = true;
  Serial.printf("server: %s:%u\n", host.c_str(), port);
}

void reconnectServer() {
  ws.disconnect();
  wsStarted = false;
  wsUp = false;
}

static void findServer() {
  if (config.host.length()) {  // 手で決めてあるとき
    String     h = config.host;
    const bool tls = h.startsWith("https://");
    if (tls || h.startsWith("http://")) h = h.substring(h.indexOf("//") + 2);
    if (h.indexOf('/') >= 0) h = h.substring(0, h.indexOf('/'));
    const int c = h.lastIndexOf(':');
    connectTo(c < 0 ? h : h.substring(0, c), c < 0 ? (tls ? 443 : 8787) : h.substring(c + 1).toInt(), tls);
    return;
  }
  // サーバーが2秒ごとに流す "MONOKORE1 8787" を待つ
  if (!udpOpen) udpOpen = udp.begin(BEACON_PORT);
  if (udp.parsePacket() <= 0) return;
  char      buf[32] = {0};
  const int n = udp.read(buf, sizeof(buf) - 1);
  unsigned  port = 0;
  if (n > 0 && sscanf(buf, "MONOKORE1 %u", &port) == 1 && port > 0 && port < 65536)
    connectTo(udp.remoteIP().toString(), port);
}

static void onWs(WStype_t type, uint8_t* data, size_t len) {
  switch (type) {
    case WStype_CONNECTED:
      wsUp = true;
      Serial.printf("connected (free heap %u)\n", (unsigned)ESP.getFreeHeap());
      sendHello();
      break;
    case WStype_DISCONNECTED:
      wsUp = false;
      refreshInfo();
      break;
    case WStype_TEXT: {
      String s;
      s.concat((const char*)data, len);
      handleCommand(s, From::Server);
      break;
    }
    default: break;
  }
}

// ---- Bluetooth --------------------------------------------------------
class ServerEvents : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer*, NimBLEConnInfo&) override { bleUp = true; }
  void onDisconnect(NimBLEServer*, NimBLEConnInfo&, int) override { bleUp = false; }
};

class CommandEvents : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic* c, NimBLEConnInfo&) override {
    const NimBLEAttValue v = c->getValue();
    auto* s = new String((const char*)v.data(), v.length());
    if (xQueueSend(inbox, &s, 0) != pdTRUE) delete s;
  }
};

static void beginBle() {
  inbox = xQueueCreate(4, sizeof(String*));
  NimBLEDevice::init(deviceId.c_str());
  NimBLEDevice::setMTU(517);
  NimBLEServer* server = NimBLEDevice::createServer();
  server->setCallbacks(new ServerEvents);
  server->advertiseOnDisconnect(true);
  NimBLEService* svc = server->createService(SERVICE);
  chInfo = svc->createCharacteristic(CH_INFO, NIMBLE_PROPERTY::READ, 512);
  chData = svc->createCharacteristic(CH_DATA, NIMBLE_PROPERTY::NOTIFY, 512);
  svc->createCharacteristic(CH_CMD, NIMBLE_PROPERTY::WRITE, 512)->setCallbacks(new CommandEvents);
  refreshInfo();
  server->start();
  NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
  adv->enableScanResponse(true);
  adv->addServiceUUID(SERVICE);
  adv->setName(deviceId.c_str());
  adv->start();
}

// ---- まとめ -----------------------------------------------------------
void begin() {
  beginBle();
  WiFi.mode(WIFI_STA);
  WiFi.setHostname(deviceId.c_str());
  WiFi.setAutoReconnect(true);
  reconnectWifi();
  ws.onEvent(onWs);
  ws.setReconnectInterval(2000);
  ws.enableHeartbeat(10000, 3000, 2);
}

void tick() {
  String* cmd;
  while (xQueueReceive(inbox, &cmd, 0) == pdTRUE) {
    const String err = handleCommand(*cmd, From::Phone);
    delete cmd;
    JsonDocument d;
    d["t"] = "ack";
    d["ok"] = err.isEmpty();
    if (err.length()) d["err"] = err;
    String s;
    serializeJson(d, s);
    refreshInfo();
    chData->notify(s);
  }

  static bool wasUp = false;
  const bool  up = wifiUp();
  if (up != wasUp) {
    wasUp = up;
    Serial.println(up ? "wifi: " + WiFi.localIP().toString() : String("wifi: disconnected"));
    if (!up && udpOpen) {
      udp.stop();
      udpOpen = false;
    }
    refreshInfo();
  }
  if (!up) return;
  if (!wsUp) findServer();
  if (wsStarted) ws.loop();
}

}  // namespace link_
