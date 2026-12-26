#include "link.h"

#include <ArduinoJson.h>
#include <M5Unified.h>
#include <NimBLEDevice.h>
#include <WebSocketsClient.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <esp_wifi.h>
#include <mkcore.h>

#include "eap.h"
#include "outputs.h"
#include "sensors.h"

namespace link_ {

// server/public/ble.js と同じ番号
static constexpr const char* SERVICE = "6d6f6e6f-6b6f-7265-8000-000000000001";
static constexpr const char* CH_INFO = "6d6f6e6f-6b6f-7265-8000-000000000002";  // 読む: 本体の情報
static constexpr const char* CH_DATA = "6d6f6e6f-6b6f-7265-8000-000000000003";  // 通知: 値・エラー
static constexpr const char* CH_CMD = "6d6f6e6f-6b6f-7265-8000-000000000004";   // 書く: 命令
static constexpr const char* CH_NETS = "6d6f6e6f-6b6f-7265-8000-000000000006";  // 読む: 覚えているWi-Fi
static constexpr const char* CH_CERT = "6d6f6e6f-6b6f-7265-8000-000000000005";  // 読む: 信頼を待つ証明書

static WebSocketsClient     ws;
static WiFiUDP              udp;
static bool                 wsUp = false, wsStarted = false, udpOpen = false;
static volatile uint8_t     bleCount = 0;  // Bluetoothでつながっている相手の数(スマホ・親機)
static String               serverHost, authHeader;
static uint16_t             serverPort = 0;
static QueueHandle_t        inbox;  // Bluetoothの命令をループ側へわたす
static NimBLECharacteristic *chInfo, *chData, *chCert, *chNets;

// Core2の親機。つながっている間は親機の表示を優先し、Wi-Fiは休む(電波をゆずる)
static volatile uint16_t    masterConn = BLE_HS_CONN_HANDLE_NONE;
static volatile bool        masterDropped = false;  // 親機が切れた(Bluetooth側のタスクが書く)
static String               masterName_;
static uint32_t             masterGoneAt = 0;       // 切れた時刻。しばらく待ってからWi-Fiにもどる
static bool                 wifiPaused = false;

struct Inbound {  // Bluetoothで届いた命令と、送ってきた相手
  String*  text;
  uint16_t conn;
};

// Wi-Fi。番号は config.nets と states で共通
static std::vector<mk::NetState> states;
static int               current = -1;     // つないでいる・つなごうとしている番号
static int               loaded = -1;      // 設定がWi-Fiの部品に入っている番号(同じなら入れ直さない)
static int               forced = -1;      // 人に言われたので、検索せずにすぐつなぐ番号
static bool              trying = false;   // つなぎ始めて、結果を待っている
static bool              scanning = false;
static uint32_t          since = 0;        // trying / scanning を始めた時刻
static uint32_t          resumeAt = 0;     // 次に動く時刻
static volatile uint8_t  dropReason = 0;   // Wi-Fiが切れた理由(Wi-Fi側のタスクが書く)

static eap::Cert         pending;          // 信頼してよいか、人の返事を待っている証明書
static String            pendingSsid;      // どのWi-Fiの証明書か
static uint32_t          trustUntil = 0;   // この時刻までに本体のボタンを押すと信頼する(0=待っていない)

static const WifiNet* currentNet() { return current >= 0 ? &config.nets[current] : nullptr; }
// たまたま1回断られることもあるので、2回続いたら失敗とみなす
static bool loginFailed() { return current >= 0 && states[current].rejected >= 2; }
static int findNet(const String& ssid) {
  for (size_t i = 0; i < config.nets.size(); ++i)
    if (config.nets[i].ssid == ssid) return (int)i;
  return -1;
}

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
  d["quiet"] = config.quiet;
  d["fw"] = FW_VERSION;
  if (*sensors::problem()) d["problem"] = sensors::problem();
  if (masterUp()) d["master"] = masterName_;
  if (forPhone) {  // パスワードはどこにも返さない
    d["ssid"] = currentNet() ? currentNet()->ssid : "";
    d["wifi"] = wifiUp();
    d["server"] = wsUp;
    d["host"] = config.host;
    if (pending.sha.length()) d["why"] = "cert";
    else if (!wifiUp() && loginFailed()) d["why"] = "auth";
  }
  String s;
  serializeJson(d, s);
  return s;
}

static String netsJson() {  // [名前, 大学用か, 信頼した証明書の数] の並び
  JsonDocument d;
  d.to<JsonArray>();
  for (const WifiNet& n : config.nets) {
    JsonArray a = d.add<JsonArray>();
    a.add(n.ssid);
    a.add(n.uni() ? 1 : 0);
    a.add(n.certs.size());
  }
  String s;
  serializeJson(d, s);
  return s;
}

static void refreshInfo() {
  if (!chInfo) return;
  chInfo->setValue(infoJson(true));
  chNets->setValue(netsJson());
}

// 広告に役割と「親機とつながっているか」を入れる。親機はつながる前に一覧で見分けられる
static void updateAdvert() {
  NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
  if (!adv) return;
  NimBLEAdvertisementData a, r;
  a.setFlags(BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP);
  a.addServiceUUID(SERVICE);
  const uint8_t m[] = {0xFF, 0xFF, ADV_MAGIC, ADV_VERSION, (uint8_t)roleIndex(sensors::role()),
                       (uint8_t)(masterUp() ? ADV_HAS_MASTER : 0)};
  a.setManufacturerData(m, sizeof(m));
  r.setName(deviceId.c_str());
  adv->enableScanResponse(true);
  adv->setAdvertisementData(a);
  adv->setScanResponseData(r);
}

void sendHello() {
  String s = infoJson(false);
  if (wsUp) ws.sendTXT(s);
  if (masterUp()) chData->notify(s, masterConn);
  updateAdvert();
  refreshInfo();
}

static void sendReadings(const Reading* r, size_t n) {
  if (!n || (!wsUp && !bleCount)) return;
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
  if (bleCount) chData->notify(out);
}

void sendValues() {
  if (Sensor* s = sensors::current()) sendReadings(s->values, s->count);
}

void sendBoard() { sendReadings(sensors::board().data(), sensors::board().size()); }

void sendEvent(const char* name) {
  String s = String("{\"t\":\"event\",\"e\":\"") + name + "\"}";
  if (wsUp) ws.sendTXT(s);
  if (masterUp()) chData->notify(s, masterConn);
}

// ---- Wi-Fi とサーバー -------------------------------------------------
bool wifiUp() { return WiFi.status() == WL_CONNECTED; }
bool serverUp() { return wsUp; }
bool masterUp() { return masterConn != BLE_HS_CONN_HANDLE_NONE; }
bool phoneUp() { return bleCount > (masterUp() ? 1 : 0); }
String masterName() { return masterName_; }
bool linked() { return wsUp || masterUp(); }

static String certJson() {
  JsonDocument d;
  if (pending.sha.length()) {
    d["ssid"] = pendingSsid;
    d["sha"] = pending.sha;
    d["name"] = pending.name;
    d["issuer"] = pending.issuer;
    d["until"] = pending.until;
  }
  String s;
  serializeJson(d, s);
  return s;
}

static void setPending(const eap::Cert& c, const String& ssid) {
  pending = c;
  pendingSsid = ssid;
  trustUntil = 0;
  if (chCert) chCert->setValue(certJson());
}

// いまの接続や検索をやめて、少しあとに i 番へつなぐ(-1 なら選び直す)
static void switchTo(int i) {
  WiFi.disconnect();
  if (scanning) {
    esp_wifi_scan_stop();
    WiFi.scanDelete();
  }
  trying = scanning = false;
  forced = i;
  loaded = -1;
  resumeAt = millis() + 500;  // 切れるのを待たないと、新しい設定が入らない
}

String remember(const WifiNet& n, bool now) {
  int i = findNet(n.ssid);
  if (i < 0) {
    if (config.nets.size() >= MAX_NETWORKS) return "覚えられるWi-Fiは8個までです。使わないものを消してください";
    config.nets.push_back(n);
    states.emplace_back();
    i = (int)config.nets.size() - 1;
  } else {
    WifiNet& old = config.nets[i];
    const auto certs = old.user == n.user ? old.certs : std::vector<String>();  // 同じ人なら信頼はそのまま
    old = n;
    old.certs = certs;
    states[i] = {};
    if (loaded == i) loaded = -1;
  }
  if (pendingSsid == n.ssid) setPending({}, "");
  if (!config.saveNets()) return "本体に保存できませんでした";
  if (now) switchTo(i);
  return "";
}

String forget(const String& ssid) {
  const int i = findNet(ssid);
  if (i < 0) return "そのWi-Fiは覚えていません";
  config.nets.erase(config.nets.begin() + i);
  states.erase(states.begin() + i);
  if (pendingSsid == ssid) setPending({}, "");
  const bool inUse = current == i;
  if (current >= i) current = inUse ? -1 : current - 1;
  if (inUse) switchTo(-1);
  loaded = forced = -1;  // 番号がずれたので忘れる
  return config.saveNets() ? "" : "本体に保存できませんでした";
}

static void acceptPending() {
  const int i = findNet(pendingSsid);
  if (i >= 0) {
    auto& certs = config.nets[i].certs;
    if (certs.size() >= MAX_CERTS) certs.erase(certs.begin());  // いっぱいなら一番古いものを忘れる
    certs.push_back(pending.sha);
    config.saveNets();
    states[i] = {};
    if (loaded == i) loaded = -1;
    if (!wifiUp()) switchTo(i);
  }
  setPending({}, "");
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

static void startTry(int i, uint32_t now) {
  const WifiNet& n = config.nets[i];
  Serial.printf("wifi: trying %s\n", n.ssid.c_str());
  const bool same = loaded == i;
  current = loaded = i;
  trying = true;
  since = now;
  dropReason = 0;
  if (same) {
    esp_wifi_connect();  // 設定は入ったままなので、つなぐだけでよい
  } else if (n.uni()) {
    eap::connect(n);
  } else {
    eap::off();
    WiFi.begin(n.ssid.c_str(), n.pass.c_str());
  }
  refreshInfo();
}

// つなぐ係。大学のWi-Fiはログインの返事に20秒以上かかることがあるので、
// 結果(つながった/切れた)が出るまでは途中で切らずに待つ。
static void tickWifi() {
  const uint32_t now = millis();
  const uint8_t  reason = dropReason;
  dropReason = 0;

  eap::Cert c;
  if (currentNet() && currentNet()->uni() && eap::takeUnknown(c) && c.sha != pending.sha) {
    setPending(c, currentNet()->ssid);
    Serial.println("cert: " + certJson());
    refreshInfo();
  }

  if (wifiUp() && current >= 0 && forced < 0) {
    if (pending.sha.length() && pendingSsid == currentNet()->ssid) {
      setPending({}, "");
      refreshInfo();
    }
    states[current].fails = states[current].rejected = 0;
    trying = false;
    resumeAt = now + 1000;
    return;
  }

  if (trying) {
    mk::NetState& st = states[current];
    const bool    uni = config.nets[current].uni();
    // Arduinoは起動後いちばん最初の失敗だけ、自分ですぐにつなぎ直す。じゃまをしないで待つ
    static bool firstDrop = true;
    if (reason && reason != WIFI_REASON_ASSOC_LEAVE && firstDrop) {
      firstDrop = false;
      since = now;
      return;
    }
    const bool dropped = reason && reason != WIFI_REASON_ASSOC_LEAVE;  // ASSOC_LEAVE は自分で切ったとき
    if (!dropped && now - since < (uni ? 90000 : 30000)) return;
    trying = false;
    if (st.fails < 255) ++st.fails;
    const bool waiting = pending.sha.length() && pendingSsid == config.nets[current].ssid;
    if (!dropped) {
      Serial.println("wifi: no answer");
      WiFi.disconnect();
    } else if (uni && !waiting && (reason == WIFI_REASON_802_1X_AUTH_FAILED || reason == WIFI_REASON_AUTH_FAIL)) {
      if (st.rejected < 255) ++st.rejected;
      if (loginFailed()) Serial.println("wifi: rejected " + config.nets[current].ssid);
    }
    // まちがったパスワードをくり返し送ると、大学のIDがロックされることがある
    st.notBefore = now + (waiting ? 60000 : st.rejected >= 2 ? 600000 : st.fails > 10 ? 30000 : 3000);
    resumeAt = now + 1000;
    refreshInfo();
    return;
  }

  if ((int32_t)(now - resumeAt) < 0 || config.nets.empty()) return;
  if (forced >= 0) {
    const int i = forced;
    forced = -1;
    startTry(i, now);
    return;
  }
  if (!scanning) {
    bool ready = false;
    for (const auto& st : states) ready |= (int32_t)(now - st.notBefore) >= 0;
    if (!ready) return;
    if (states.size() == 1) {  // 1つだけなら検索しなくてよい
      startTry(0, now);
      return;
    }
    scanning = WiFi.scanNetworks(true) != WIFI_SCAN_FAILED;
    since = now;
    if (!scanning) resumeAt = now + 2000;
    return;
  }
  const int found = WiFi.scanComplete();
  if (found == WIFI_SCAN_RUNNING && now - since < 15000) return;
  scanning = false;
  for (auto& st : states) st.visible = false, st.rssi = -127;
  for (int k = 0; k < found; ++k) {
    const int i = findNet(WiFi.SSID(k));
    if (i < 0) continue;
    states[i].visible = true;
    states[i].rssi = max((int)states[i].rssi, (int)WiFi.RSSI(k));
  }
  WiFi.scanDelete();
  const int i = mk::pickNetwork(states.data(), states.size(), now);
  if (i >= 0) startTry(i, now);
  else resumeAt = now + 5000;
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
  void onConnect(NimBLEServer*, NimBLEConnInfo&) override {
    bleCount = bleCount + 1;
    // 親機とスマホが同時につなげるよう、空きがあれば広告を続ける
    if (bleCount < CONFIG_BT_NIMBLE_MAX_CONNECTIONS) NimBLEDevice::startAdvertising();
  }
  void onDisconnect(NimBLEServer*, NimBLEConnInfo& info, int) override {
    if (bleCount) bleCount = bleCount - 1;
    if (info.getConnHandle() == masterConn) {
      masterConn = BLE_HS_CONN_HANDLE_NONE;
      masterDropped = true;
    }
  }
};

class CommandEvents : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic* c, NimBLEConnInfo& info) override {
    const NimBLEAttValue v = c->getValue();
    Inbound in{new String((const char*)v.data(), v.length()), info.getConnHandle()};
    if (xQueueSend(inbox, &in, 0) != pdTRUE) delete in.text;
  }
};

static void beginBle() {
  inbox = xQueueCreate(6, sizeof(Inbound));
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
  // 覚えているWi-Fiの名前から行動が分かってしまうので、これも暗号化した接続だけ
  chNets = svc->createCharacteristic(CH_NETS, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::READ_ENC, 512);
  // パスワードが通るので、命令は暗号化した接続からだけ受けつける。親機は返事なしの書き込みで表示を送る
  svc->createCharacteristic(CH_CMD, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR | NIMBLE_PROPERTY::WRITE_ENC, 512)
      ->setCallbacks(new CommandEvents);
  refreshInfo();
  server->start();
  updateAdvert();
  NimBLEDevice::getAdvertising()->start();
}

// StickS3は電池が小さく、Wi-Fiの送信とhttpsの計算が重なると電圧が下がって再起動する(Brownout)。
// USBにつないでいても電池を通して動くので、送信の強さを少し下げて電流の山を小さくする
static void tunePower() {
  if (M5.getBoard() == m5::board_t::board_M5StickS3) WiFi.setTxPower(WIFI_POWER_15dBm);
}

// ---- 親機 -------------------------------------------------------------
static void pauseWifi() {
  if (wifiPaused) return;
  wifiPaused = true;
  Serial.println("wifi: paused (master)");
  reconnectServer();
  if (scanning) {
    esp_wifi_scan_stop();
    WiFi.scanDelete();
  }
  trying = scanning = false;
  WiFi.disconnect();
  WiFi.mode(WIFI_OFF);
  loaded = forced = -1;
  if (udpOpen) {
    udp.stop();
    udpOpen = false;
  }
}

static void resumeWifi() {
  wifiPaused = false;
  Serial.println("wifi: resumed");
  WiFi.mode(WIFI_STA);
  tunePower();
  loaded = forced = -1;
  resumeAt = millis() + 500;
}

static String claimMaster(uint16_t conn, String name) {
  if (masterUp() && masterConn != conn) return "ほかの親機「" + masterName_ + "」とつながっています";
  name.trim();
  if (name.length() > 48) name = name.substring(0, 48);
  masterConn = conn;
  masterName_ = name.length() ? name : String("親機");
  masterGoneAt = 0;
  Serial.println("master: " + masterName_);
  outputs::clear();  // サーバーから届いていた表示は消す
  pauseWifi();
  sendHello();
  return "";
}

static void tickMaster() {
  if (masterDropped) {
    masterDropped = false;
    Serial.println("master: gone");
    masterName_ = "";
    masterGoneAt = millis() | 1;
    updateAdvert();
    refreshInfo();
  }
  // 親機の入れなおしなどで少し切れただけなら、Wi-Fiにはもどらない
  if (wifiPaused && !masterUp() && masterGoneAt && millis() - masterGoneAt > 20000) {
    masterGoneAt = 0;
    resumeWifi();
  }
}

// ---- まとめ -----------------------------------------------------------
void begin() {
  states.resize(config.nets.size());
  beginBle();
  WiFi.mode(WIFI_STA);
  tunePower();
  WiFi.setHostname(deviceId.c_str());
  WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t info) {
    dropReason = info.wifi_sta_disconnected.reason;
    Serial.printf("wifi: dropped (reason %u)\n", info.wifi_sta_disconnected.reason);
  },
               ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  // Wi-Fiは動き出すたびに送信の強さが元にもどる(大学のWi-Fiの設定でもやり直される)ので、そのたびにかけ直す
  WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t) { tunePower(); }, ARDUINO_EVENT_WIFI_STA_START);
  WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t) { tunePower(); }, ARDUINO_EVENT_WIFI_STA_CONNECTED);
  WiFi.setAutoReconnect(false);  // つなぎ直しは tickWifi() がする
  ws.onEvent(onWs);
  ws.setReconnectInterval(2000);
  ws.enableHeartbeat(10000, 3000, 2);
}

void tick() {
  Inbound in;
  while (xQueueReceive(inbox, &in, 0) == pdTRUE) {
    JsonDocument cmd;
    deserializeJson(cmd, *in.text);  // 読めなければ handleCommand が理由を返す
    const char* c = cmd["c"] | "";
    const bool  fromMaster = masterUp() && in.conn == masterConn;
    String      err;
    if (!strcmp(c, "master")) err = claimMaster(in.conn, cmd["name"] | "");
    else err = handleCommand(*in.text, fromMaster ? From::Master : From::Phone);
    delete in.text;
    refreshInfo();
    if (fromMaster && !strcmp(c, "show") && err.isEmpty()) continue;  // 表示はしょっちゅう届くので返事しない
    JsonDocument d;
    d["t"] = "ack";
    d["ok"] = err.isEmpty();
    if (err.length()) d["err"] = err;
    String s;
    serializeJson(d, s);
    chData->notify(s, in.conn);  // 返事は送ってきた相手にだけ
  }

  tickMaster();
  if (wifiPaused) return;
  tickWifi();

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
    Serial.printf("server: waiting (free heap %u, largest %u, ble %u)\n", (unsigned)ESP.getFreeHeap(),
                  (unsigned)ESP.getMaxAllocHeap(), (unsigned)bleCount);
  }
}

}  // namespace link_
