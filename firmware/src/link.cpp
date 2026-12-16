#include "link.h"

#include <ArduinoJson.h>
#include <NimBLEDevice.h>
#include <WebSocketsClient.h>
#include <WiFi.h>
#include <WiFiUdp.h>

#include "eap.h"
#include "outputs.h"
#include "sensors.h"

namespace link_ {

// server/public/ble.js と同じ番号
static constexpr const char* SERVICE = "6d6f6e6f-6b6f-7265-8000-000000000001";
static constexpr const char* CH_INFO = "6d6f6e6f-6b6f-7265-8000-000000000002";  // 読む: 本体の情報
static constexpr const char* CH_DATA = "6d6f6e6f-6b6f-7265-8000-000000000003";  // 通知: 値・エラー
static constexpr const char* CH_CMD = "6d6f6e6f-6b6f-7265-8000-000000000004";   // 書く: 命令
static constexpr const char* CH_CERT = "6d6f6e6f-6b6f-7265-8000-000000000005";  // 読む: 信頼を待つ証明書

static WebSocketsClient     ws;
static WiFiUDP              udp;
static bool                 wsUp = false, wsStarted = false, udpOpen = false;
static volatile bool        bleUp = false;
static String               serverHost, authHeader;
static uint16_t             serverPort = 0;
static QueueHandle_t        inbox;  // Bluetoothの命令をループ側へわたす
static NimBLECharacteristic *chInfo, *chData, *chCert;

// 大学のWi-Fi
static eap::Cert        pending;           // 信頼してよいか、人の返事を待っている証明書
static uint32_t         trustUntil = 0;    // この時刻までに本体のボタンを押すと信頼する(0=待っていない)
static uint32_t         nextTry = 0;       // 次につなぎ直す時刻
static bool             proven = false;    // 今の設定で一度はつながった
static uint8_t          dropped = 0;       // 理由がはっきりしないまま切れた回数
static uint8_t          rejected = 0;      // IDやパスワードを続けて断られた回数
static volatile uint8_t dropReason = 0;    // Wi-Fiが切れた理由(Wi-Fi側のタスクが書く)
// つなぎ始めの1回は、正しい設定でも切れることがあるので数えるだけにする
static bool loginFailed() { return rejected >= 2 || dropped >= 3; }
static bool isUni() { return config.user.length() > 0; }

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
    if (isUni()) d["uni"] = true;
    if (pending.sha.length()) d["why"] = "cert";
    else if (loginFailed()) d["why"] = "auth";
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

static void sendReadings(const Reading* r, size_t n) {
  if (!n || (!wsUp && !bleUp)) return;
  JsonDocument d;
  d["t"] = "data";
  JsonObject v = d["v"].to<JsonObject>();
  for (size_t i = 0; i < n; ++i) {
    if (isfinite(r[i].value)) v[r[i].key] = serialized(String(r[i].value, 2));
    else v[r[i].key] = nullptr;
  }
  String out;
  serializeJson(d, out);
  if (wsUp) ws.sendTXT(out);
  if (bleUp) chData->notify(out);
}

void sendValues() {
  if (Sensor* s = sensors::current()) sendReadings(s->values, s->count);
}

void sendBoard() { sendReadings(sensors::board().data(), sensors::board().size()); }

void sendEvent(const char* name) {
  if (!wsUp) return;
  String s = String("{\"t\":\"event\",\"e\":\"") + name + "\"}";
  ws.sendTXT(s);
}

// ---- Wi-Fi とサーバー -------------------------------------------------
bool wifiUp() { return WiFi.status() == WL_CONNECTED; }
bool serverUp() { return wsUp; }
bool phoneUp() { return bleUp; }

static String certJson() {
  JsonDocument d;
  if (pending.sha.length()) {
    d["sha"] = pending.sha;
    d["name"] = pending.name;
    d["issuer"] = pending.issuer;
    d["until"] = pending.until;
  }
  String s;
  serializeJson(d, s);
  return s;
}

static void setPending(const eap::Cert& c) {
  pending = c;
  trustUntil = 0;
  if (chCert) chCert->setValue(certJson());
}

void reconnectWifi() {
  WiFi.disconnect();
  setPending({});
  rejected = dropped = 0;
  proven = false;
  dropReason = 0;
  nextTry = millis() + 20000;
  WiFi.setAutoReconnect(!isUni());  // 大学のWi-Fiは tickUni() が間をあけてつなぎ直す
  if (config.ssid.isEmpty()) return;
  if (isUni()) {
    eap::connect();
  } else {
    eap::off();
    WiFi.begin(config.ssid.c_str(), config.pass.c_str());
  }
}

static void acceptPending() {
  config.cert = pending.sha;
  config.save();
  reconnectWifi();
  refreshInfo();
}

String trust(const String& sha, From from) {
  if (pending.sha.isEmpty() || sha != pending.sha) return "証明書が変わりました。もう一度たしかめてください";
  if (from == From::Usb) {
    acceptPending();
  } else {
    // Bluetoothは近くの人ならだれでもつなげる。本体を持っている人だけが決められるようにする
    trustUntil = (millis() + 30000) | 1;
    outputs::identify();
  }
  return "";
}

bool confirmTrust() {
  if (!trustUntil) return false;
  const bool inTime = (int32_t)(trustUntil - millis()) > 0;
  trustUntil = 0;
  if (!inTime || pending.sha.isEmpty()) return false;
  acceptPending();
  return true;
}

static void tickUni() {
  eap::Cert c;
  if (eap::takeUnknown(c) && c.sha != pending.sha) {
    setPending(c);
    Serial.println("cert: " + certJson());
    refreshInfo();
  }
  if (wifiUp()) {
    if (pending.sha.length() || rejected || dropped) {
      setPending({});
      rejected = dropped = 0;
      refreshInfo();
    }
    proven = true;
    dropReason = 0;
    nextTry = millis() + 5000;
    return;
  }
  if (const uint8_t r = dropReason) {
    dropReason = 0;
    const bool refused = r == WIFI_REASON_802_1X_AUTH_FAILED || r == WIFI_REASON_AUTH_FAIL;
    const bool absent = r == WIFI_REASON_NO_AP_FOUND || r == WIFI_REASON_BEACON_TIMEOUT || r == WIFI_REASON_ASSOC_LEAVE;
    // 断り方はアクセスポイントしだいなので、まだ一度もつながっていないうちは広めに「断られた」とみなす
    if (pending.sha.isEmpty() && (refused || (!proven && !absent))) {
      uint8_t& n = refused ? rejected : dropped;
      if (n < 255) ++n;
      if (loginFailed()) Serial.println("wifi: rejected");
      refreshInfo();
    }
  }
  if ((int32_t)(millis() - nextTry) < 0) return;
  // まちがったパスワードをくり返し送ると、大学のIDがロックされることがある
  nextTry = millis() + (pending.sha.length() ? 60000 : rejected >= 2 ? 600000 : loginFailed() ? 300000 : 20000);
  eap::connect();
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
      if (wsUp) Serial.println("server: disconnected");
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
  NimBLEDevice::setSecurityAuth(true, false, true);  // ペアリングを覚える / 番号の入力なし / 新しい方式
  NimBLEDevice::setSecurityInitKey(BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID);
  NimBLEDevice::setSecurityRespKey(BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID);
  NimBLEServer* server = NimBLEDevice::createServer();
  server->setCallbacks(new ServerEvents);
  server->advertiseOnDisconnect(true);
  NimBLEService* svc = server->createService(SERVICE);
  chInfo = svc->createCharacteristic(CH_INFO, NIMBLE_PROPERTY::READ, 512);
  chData = svc->createCharacteristic(CH_DATA, NIMBLE_PROPERTY::NOTIFY, 512);
  chCert = svc->createCharacteristic(CH_CERT, NIMBLE_PROPERTY::READ, 512);
  chCert->setValue("{}");
  // パスワードが通るので、命令は暗号化した接続からだけ受けつける
  svc->createCharacteristic(CH_CMD, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_ENC, 512)
      ->setCallbacks(new CommandEvents);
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
  WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t info) {
    dropReason = info.wifi_sta_disconnected.reason;
    Serial.printf("wifi: dropped (reason %u)\n", info.wifi_sta_disconnected.reason);
  },
               ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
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

  if (isUni() && config.ssid.length()) tickUni();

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

  // サーバーにつながらないときの手がかり
  static uint32_t lastNote = 0;
  if (!wsUp && millis() - lastNote >= 10000) {
    lastNote = millis();
    Serial.printf("server: waiting (free heap %u, largest %u, phone %d)\n", (unsigned)ESP.getFreeHeap(),
                  (unsigned)ESP.getMaxAllocHeap(), bleUp);
  }
}

}  // namespace link_
