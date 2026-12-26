// monokore モジュール共通ファーム
//
//   Groveにセンサーをさすと、その種類のモジュールになる。値はサーバーへ送り、
//   サーバーから届いた「ほかのモジュールとの差」などを画面・LED・7セグに出す。
//   Wi-Fiの設定や名前の変更は、スマホのBluetoothかUSBシリアルから行う。
//
//   ボタン: 短く押す = 次の項目 / 1秒長押し = ゼロあわせ
//
//   Core2だけは「親機モード」にもなれる(master.cpp / ui.cpp)。Wi-Fiもサーバーも使わず、
//   Bluetoothでなかまのモジュールとつながり、タッチ画面でつなぎ方を決める。
//   切りかえ: 初めての起動で選ぶ / 右下のボタン(C)を2秒長押し / {"c":"mode","v":"master"|"wifi"}

#include <ArduinoJson.h>
#include <M5Unified.h>
#include <Preferences.h>
#include <WiFi.h>
#include <mkcore.h>

#include "link.h"
#include "master.h"
#include "outputs.h"
#include "sensors.h"
#include "ui.h"

Config config;
String deviceId, boardName;

SET_LOOP_TASK_STACK_SIZE(16 * 1024);  // httpsの接続処理には標準の8KBだと余裕がない

static uint32_t restartAt = 0;
static void     printPower();
static bool     masterMode = false;  // Core2の親機モードで動いている

static bool canBeMaster() { return M5.getBoard() == m5::board_t::board_M5StackCore2; }

// どちらで使うかをきいて、変わったら起動し直す
static void askMode(bool cancelable) {
  const String m = ui::chooseMode(cancelable);
  if (m.isEmpty() || m == config.mode) return;
  config.mode = m;
  config.save();
  if (cancelable) ESP.restart();
}

// ---- 設定の保存 -------------------------------------------------------
static String netKey(size_t i) { return "net" + String(i); }

void Config::load() {
  Preferences p;
  p.begin("monokore", false);
  name = p.getString("name", boardName + "-" + deviceId.substring(deviceId.length() - 4));
  nets.clear();
  for (size_t i = 0; i < MAX_NETWORKS; ++i) {
    JsonDocument d;
    if (!p.isKey(netKey(i).c_str()) || deserializeJson(d, p.getString(netKey(i).c_str(), ""))) break;
    WifiNet n;
    n.ssid = d["ssid"] | "", n.pass = d["pass"] | "", n.user = d["user"] | "";
    n.anon = d["anon"] | "", n.eap = d["eap"] | "peap";
    for (JsonVariantConst c : d["certs"].as<JsonArrayConst>()) n.certs.push_back(c.as<const char*>());
    nets.push_back(n);
  }
  const bool old = p.isKey("ssid");  // 1.1.0 までは1つだけ、ばらばらに保存していた
  if (old && nets.empty() && p.getString("ssid", "").length()) {
    WifiNet n;
    n.ssid = p.getString("ssid", ""), n.pass = p.getString("pass", ""), n.user = p.getString("user", "");
    n.anon = p.getString("anon", ""), n.eap = p.getString("eap", "peap");
    if (p.getString("cert", "").length()) n.certs.push_back(p.getString("cert", ""));
    nets.push_back(n);
  }
  host = p.getString("host", "");
  key = p.getString("key", "");
  role = p.getString("role", "auto");
  bright = p.getUChar("bright", 50);
  quiet = p.getBool("quiet", false);
  mode = p.getString("mode", "");
  p.end();
  if (old && saveNets()) {
    p.begin("monokore", false);
    for (const char* k : {"ssid", "pass", "user", "anon", "eap", "cert"}) p.remove(k);
    p.end();
  }
}

bool Config::saveNets() const {
  Preferences p;
  p.begin("monokore", false);
  bool ok = true;
  for (size_t i = 0; i < MAX_NETWORKS; ++i) {
    if (i >= nets.size()) {
      if (p.isKey(netKey(i).c_str())) p.remove(netKey(i).c_str());
      continue;
    }
    const WifiNet& n = nets[i];
    JsonDocument   d;
    d["ssid"] = n.ssid, d["pass"] = n.pass;
    if (n.uni()) {
      d["user"] = n.user, d["anon"] = n.anon, d["eap"] = n.eap;
      for (const String& c : n.certs) d["certs"].add(c);
    }
    String out;
    serializeJson(d, out);
    ok &= p.putString(netKey(i).c_str(), out) == out.length();
  }
  p.end();
  return ok;
}

void Config::save() const {
  Preferences p;
  p.begin("monokore", false);
  p.putString("name", name);
  p.putString("host", host);
  p.putString("key", key);
  p.putString("role", role);
  p.putUChar("bright", bright);
  p.putBool("quiet", quiet);
  p.putString("mode", mode);
  p.end();
}

// ---- 命令 -------------------------------------------------------------
static void showItems(JsonObjectConst d) {
  std::vector<Item> list;
  for (JsonObjectConst o : d["items"].as<JsonArrayConst>()) {
    if (list.size() >= 6) break;
    Item it;
    it.value = o["v"].is<float>() ? o["v"].as<float>() : NAN;
    it.pos = o["p"].is<float>() ? o["p"].as<float>() : NAN;
    it.label = o["l"] | "";
    it.unit = o["u"] | "";
    it.segUnit = (o["s"] | "")[0];
    it.dec = constrain(o["d"] | 1, 0, 3);
    it.alert = o["a"] | false;
    list.push_back(it);
  }
  outputs::show(std::move(list), constrain(d["hold"] | 10, 0, 3600) * 1000UL);
}

String handleCommand(const String& json, link_::From from) {
  JsonDocument doc;
  if (deserializeJson(doc, json)) return "JSONとして読めませんでした";
  JsonObjectConst d = doc.as<JsonObjectConst>();
  const String    c = d["c"] | "";

  if (c == "show") {
    if (from == link_::From::Server && link_::masterUp()) return "";  // 親機の表示を優先する
    showItems(d);
  } else if (c == "identify") {
    outputs::identify();
  } else if (c == "zero") {
    Sensor* s = sensors::current();
    if (!s || !s->zero()) return "このモジュールにはゼロあわせがありません";
  } else if (c == "bright") {
    config.bright = constrain(d["v"] | 50, 0, 100);
    config.save();
    outputs::applyBrightness();
    link_::sendHello();
  } else if (c == "quiet") {
    config.quiet = d["v"] | false;
    config.save();
    if (config.quiet) M5.Speaker.stop();
    link_::sendHello();
  } else if (c == "name") {
    String n = d["name"] | "";
    n.trim();
    if (n.isEmpty() || n.length() > 48) return "名前は1〜16文字にしてください";
    config.name = n;
    config.save();
    link_::sendHello();
  } else if (c == "role") {
    const String r = d["role"] | "";
    if (r != "auto" && r != "hall" && r != "mic" && r != "imu" && r != "display")
      return "知らない種類です";
    config.role = r;
    config.save();
    restartAt = millis() + 500;  // ピンの使い方が変わるので起動し直す
  } else if (c == "bench") {
    if (!masterMode) return "親機モードのときだけ使えます";
    ui::bench();
  } else if (c == "power") {
    printPower();
  } else if (c == "mode") {
    // Core2だけ: Wi-Fi(サーバー)で使うか、Bluetoothの親機として使うか
    if (from == link_::From::Server) return "この設定はBluetoothから変えてください";
    const String m = d["v"] | "";
    if (m != "wifi" && m != "master") return "wifi か master をえらんでください";
    if (m == "master" && !canBeMaster()) return "親機になれるのはCore2だけです";
    config.mode = m;
    config.save();
    restartAt = millis() + 500;
  } else if (c == "trust") {
    if (from == link_::From::Server) return "この設定はBluetoothから変えてください";
    return link_::trust(d["sha"] | "", from);
  } else if (c == "forget") {
    if (from == link_::From::Server) return "この設定はBluetoothから変えてください";
    return link_::forget(d["ssid"] | "");
  } else if (c == "wifi" || c == "server") {
    // つながらなくなると困る設定なので、手元(Bluetooth/USB)からだけ変えられる
    if (from == link_::From::Server) return "この設定はBluetoothから変えてください";
    if (c == "wifi") {
      WifiNet n;
      n.ssid = d["ssid"] | "", n.pass = d["pass"] | "", n.user = d["user"] | "", n.anon = d["anon"] | "";
      n.eap = strcmp(d["eap"] | "", "ttls") == 0 ? "ttls" : "peap";
      if (n.ssid.isEmpty() || n.ssid.length() > 32) return "Wi-Fiの名前を入れてください";
      if (n.user.length() > 64 || n.anon.length() > 64 || n.pass.length() > 64) return "IDとパスワードは64文字までです";
      if (n.uni() && n.pass.isEmpty()) return "パスワードを入れてください";
      const String err = link_::remember(n, !(d["later"] | false));
      if (err.length()) return err;
    }
    if (c == "server" || d["host"].is<const char*>()) {
      config.host = d["host"] | "";
      config.host.trim();
      config.key = d["key"] | "";
    }
    config.save();
    link_::reconnectServer();
  } else {
    return "知らない命令です: " + c;
  }
  return "";
}

// 電池と電源のようす。{"c":"power"} でUSBシリアルに出す(充電されないときの手がかり)
static void printPower() {
  JsonDocument d;
  d["t"] = "power";
  d["bat_mv"] = M5.Power.getBatteryVoltage();
  d["bat_pct"] = M5.Power.getBatteryLevel();
  d["charging"] = M5.Power.isCharging();
  d["vbus_mv"] = M5.Power.getVBUSVoltage();
  d["grove5v_out"] = M5.Power.getExtOutput();
#if CONFIG_IDF_TARGET_ESP32S3
  if (M5.Power.getType() == m5::Power_Class::pmic_m5pm1) {
    bool chg = false;
    if (M5.Power.M5pm1.getBatteryCharge(&chg)) d["chg_en"] = chg;
    const auto src = M5.Power.M5pm1.getPowerSource();  // bit0=USB bit1=Groveの5V bit2=電池
    d["src_usb"] = (src & 1) != 0;
    d["src_grove"] = (src & 2) != 0;
    d["src_bat"] = (src & 4) != 0;
    d["grove5v_mv"] = M5.Power.M5pm1.get5VoutVoltage();
  }
#endif
  d["wifi_tx"] = (int)WiFi.getTxPower() / 4.0;  // dBm
  d["cpu_mhz"] = getCpuFrequencyMhz();
  d["heap"] = ESP.getFreeHeap();
  serializeJson(d, Serial);
  Serial.println();
}

// USBシリアルからも、スマホと同じJSONを1行で送れる
static void readSerial() {
  static String line;
  while (Serial.available()) {
    const char ch = Serial.read();
    if (ch == '\r') continue;
    if (ch != '\n') {
      if (line.length() < 1024) line += ch;
      continue;
    }
    if (line.length()) {
      const String err = handleCommand(line, link_::From::Usb);
      Serial.println(err.isEmpty() ? "ok" : "error: " + err);
    }
    line = "";
  }
}

// ---- 起動とループ -----------------------------------------------------
static const char* detectBoard() {
  switch (M5.getBoard()) {
    case m5::board_t::board_M5NanoC6: return "NanoC6";
    case m5::board_t::board_M5AtomMatrix: return "AtomMatrix";
    case m5::board_t::board_M5StickS3: return "StickS3";
    case m5::board_t::board_M5StickCPlus2: return "StickCPlus2";
    case m5::board_t::board_M5StackCore2: return "Core2";
    default: return "M5";
  }
}

void setup() {
  auto cfg = M5.config();
  cfg.serial_baudrate = 115200;
  cfg.internal_mic = false;
  cfg.output_power = true;  // Groveへ5Vを出す
  M5.begin(cfg);
  M5.BtnA.setHoldThresh(1000);
#if CONFIG_IDF_TARGET_ESP32S3
  // StickS3: 充電を許可するビット(PM1のCHG_EN)はライブラリが触らず、電源チップの初期値まかせ。はっきり入れておく
  if (M5.getBoard() == m5::board_t::board_M5StickS3) {
    bool was = false;
    const bool known = M5.Power.M5pm1.getBatteryCharge(&was);
    M5.Power.setBatteryCharge(true);
    Serial.printf("charge: %s -> on\n", known ? (was ? "on" : "off") : "?");
    setCpuFrequencyMhz(160);  // httpsの計算の電流の山を小さくする(速さは足りる)
  }
#endif

  char      id[16];
  const uint64_t mac = ESP.getEfuseMac();
  snprintf(id, sizeof(id), "mono-%02x%02x%02x", (uint8_t)(mac >> 24), (uint8_t)(mac >> 32),
           (uint8_t)(mac >> 40));
  deviceId = id;
  boardName = detectBoard();

  config.load();
  sensors::begin();
  if (canBeMaster()) {
    M5.BtnC.setHoldThresh(2000);
    // はじめて(Wi-Fiも未設定)なら、どちらで使うかをきく
    if (config.mode.isEmpty() && config.nets.empty()) askMode(false);
    masterMode = config.mode == "master";
  }
  if (masterMode) {
    master::begin();
    ui::begin();
  } else {
    outputs::begin();
    link_::begin();
  }
  Serial.printf("\n%s (%s) role=%s fw=%s%s\n", deviceId.c_str(), boardName.c_str(), sensors::role(),
                FW_VERSION, masterMode ? " master" : "");
}

// 親機モードのループ。自分のセンサーの値も「なかま」の1台として使う
static void loopMaster() {
  if (sensors::poll())
    if (Sensor* s = sensors::current()) master::feedSelf(s->values, s->count);
  if (sensors::pollBoard()) master::feedSelf(sensors::board().data(), sensors::board().size());
  if (M5.BtnC.wasHold()) askMode(true);
  ui::tick();
}

void loop() {
  M5.update();
  readSerial();
  if (restartAt && (int32_t)(millis() - restartAt) >= 0) ESP.restart();
  if (masterMode) {
    loopMaster();
    delay(1);
    return;
  }
  if (canBeMaster() && M5.BtnC.wasHold()) askMode(true);

  const bool fresh = sensors::poll();
  if (sensors::roleChanged()) link_::sendHello();
  if (fresh) link_::sendValues();
  if (sensors::pollBoard()) link_::sendBoard();

  // 画面が消えていたら、その押し方は画面をつけるだけにする(離すまで)
  static bool waking = false;
  if (M5.BtnA.wasPressed() || M5.BtnB.wasPressed() || M5.BtnPWR.wasPressed()) waking |= outputs::wake();
  const bool ignore = waking;
  if (waking && !M5.BtnA.isPressed() && !M5.BtnB.isPressed() && !M5.BtnPWR.isPressed()) waking = false;

  if (!ignore && M5.BtnA.wasClicked() && !link_::confirmTrust()) {
    outputs::next();
    link_::sendEvent("click");
  }
  if (!ignore && M5.BtnA.wasHold()) {
    Sensor* s = sensors::current();
    if (!s || !s->zero()) link_::sendEvent("hold");  // サーバー側で「差」のゼロあわせ
    outputs::identify();
  }

  link_::tick();
  outputs::tick();
  delay(1);
}
