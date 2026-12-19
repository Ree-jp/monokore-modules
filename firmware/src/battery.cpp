#include "battery.h"

#include <LittleFS.h>
#include <Preferences.h>

#include "config.h"
#include "outputs.h"

namespace battery {

static constexpr uint32_t SHOW_MS = 5000;     // ボタンを押したとき画面をつけておく時間
static constexpr uint32_t LOG_EVERY_S = 60;   // 記録の間隔(秒)
static constexpr int      USB_MV = 4000;      // VBUS がこれ以上なら USB 給電中
static constexpr int      HISTORY_MAX = 5;    // 結果を何回分とっておくか
static const char*        LOG_PATH = "/battery.csv";

enum EndReason : uint8_t { END_NONE = 0, END_EMPTY = 1, END_USB = 2 };

// 1回の計測。NVS にそのまま保存する
struct Run {
  uint32_t id;
  uint32_t sec;  // 電池で動いた秒数 (最後に記録した時点)
  uint16_t start_mv, end_mv;
  int8_t   start_pct, end_pct;
  uint8_t  reason;  // EndReason
  uint8_t  active;  // 計測中なら 1
};

static bool        enabled = false;  // StickS3 と Core2
static bool        autoOff = false;  // 電池のとき画面を消す (StickS3 だけ。Core2 はつけたまま)
static bool        fsOk = false;
static Preferences prefs;

static Run      cur{};
static bool     running = false;
static uint32_t runStart = 0, nextLog = 0;

static bool usb = true;
static int  usbStreak = 0, vbusMv = 0, batMv = 0, batPct = 0;

static bool     screenOn = true;
static uint32_t showUntil = 0, pageUntil = 0, lastPoll = 0;
static int      page = 0;            // 0=今の状態 1=過去の結果 2=メッセージ
static const char* message = "";

// ---- 記録 -------------------------------------------------------------
static String histKey(uint32_t id) { return "h" + String(id % HISTORY_MAX); }
static void   saveCur() { prefs.putBytes("cur", &cur, sizeof(cur)); }

static bool loadRun(const char* key, Run* r) {
  return prefs.getBytesLength(key) == sizeof(Run) && prefs.getBytes(key, r, sizeof(Run)) == sizeof(Run);
}

static void appendLog(uint32_t sec) {
  if (!fsOk) return;
  const bool fresh = !LittleFS.exists(LOG_PATH);
  File       f = LittleFS.open(LOG_PATH, FILE_APPEND);
  if (!f) return;
  if (fresh) f.println("run,sec,bat_mv,bat_pct,vbus_mv");
  f.printf("%lu,%lu,%d,%d,%d\n", (unsigned long)cur.id, (unsigned long)sec, batMv, batPct, vbusMv);
  f.close();
}

static void finishRun(EndReason reason) {
  cur.reason = reason;
  cur.active = 0;
  prefs.putBytes(histKey(cur.id).c_str(), &cur, sizeof(cur));
  saveCur();
  running = false;
}

static void startRun() {
  const uint32_t id = prefs.getUInt("last_id", 0) + 1;
  prefs.putUInt("last_id", id);
  const uint16_t mv = max(batMv, 0);
  cur = Run{id, 0, mv, mv, (int8_t)batPct, (int8_t)batPct, END_NONE, 1};
  saveCur();
  running = true;
  runStart = millis();
  nextLog = LOG_EVERY_S;
  appendLog(0);
}

static void record(uint32_t sec) {
  cur.sec = sec;
  cur.end_mv = max(batMv, 0);
  cur.end_pct = batPct;
  saveCur();
  appendLog(sec);
}

static bool clearAll() {
  if (running) return false;
  prefs.clear();
  if (fsOk) LittleFS.remove(LOG_PATH);
  cur = Run{};
  return true;
}

static void readPower() {
  vbusMv = M5.Power.getVBUSVoltage();
  batMv = M5.Power.getBatteryVoltage();
  batPct = M5.Power.getBatteryLevel();
}

// ---- 画面 -------------------------------------------------------------
static void screenOff() {
  if (!screenOn) return;
  M5.Display.fillScreen(TFT_BLACK);
  M5.Display.setBrightness(0);
  M5.Display.sleep();
  screenOn = false;
}

static void showPage(int p, const char* msg = "") {
  page = p;
  message = msg;
  pageUntil = millis() + SHOW_MS;
  wake();
}

static String hms(uint32_t s) {
  char b[16];
  snprintf(b, sizeof(b), "%lu:%02lu:%02lu", (unsigned long)(s / 3600), (unsigned long)(s / 60 % 60),
           (unsigned long)(s % 60));
  return b;
}

static const char* reasonText(uint8_t r) {
  return r == END_EMPTY ? "電池切れ" : r == END_USB ? "USBで中断" : "";
}

static String volts(int mv) { return String(mv / 1000.0f, 2) + "V"; }

static void text(M5Canvas& c, int y, const String& s, uint16_t color = TFT_WHITE) {
  c.setTextColor(color);
  c.drawString(s, 6, y);
}

static void drawStatus(M5Canvas& c) {
  if (running) {
    text(c, 3, "電池テスト 計測中 #" + String(cur.id), TFT_GREEN);
    c.setFont(&fonts::Font4);
    text(c, 26, hms((millis() - runStart) / 1000));
    c.setFont(&fonts::lgfxJapanGothic_16);
    text(c, 60, "電池 " + volts(batMv) + "  " + String(batPct) + "%");
    text(c, 82, "開始 " + volts(cur.start_mv) + "  " + String(cur.start_pct) + "%", TFT_LIGHTGREY);
    text(c, 112, "B: 過去の結果", TFT_DARKGREY);
    return;
  }
  text(c, 3, usb ? "電池テスト  USB給電中" : "電池テスト", TFT_YELLOW);
  text(c, 25, "電池 " + volts(batMv) + "  " + String(batPct) + "%");
  text(c, 47, "USBを抜くと計測開始", TFT_CYAN);
  if (cur.id && !cur.active) {
    text(c, 73, "前回 #" + String(cur.id) + " " + reasonText(cur.reason));
    c.setFont(&fonts::Font4);
    text(c, 95, hms(cur.sec), TFT_GREEN);
    c.setFont(&fonts::lgfxJapanGothic_16);
  } else {
    text(c, 73, "まだ結果はありません", TFT_LIGHTGREY);
  }
}

static void drawHistory(M5Canvas& c) {
  text(c, 3, "過去の結果 (新しい順)", TFT_YELLOW);
  const uint32_t last = prefs.getUInt("last_id", 0);
  int            y = 25, shown = 0;
  for (uint32_t id = last; id > 0 && last - id < HISTORY_MAX; --id) {
    Run r;
    if (!loadRun(histKey(id).c_str(), &r) || r.id != id || r.active) continue;
    text(c, y, "#" + String(r.id) + " " + hms(r.sec) + " " + reasonText(r.reason),
         r.reason == END_EMPTY ? TFT_GREEN : TFT_LIGHTGREY);
    y += 21;
    ++shown;
  }
  if (!shown) text(c, y, "まだ結果はありません", TFT_LIGHTGREY);
}

// ---- 外から呼ぶもの ---------------------------------------------------
void begin() {
  const auto board = M5.getBoard();
  enabled = board == m5::board_t::board_M5StickS3 || board == m5::board_t::board_M5StackCore2;
  autoOff = board == m5::board_t::board_M5StickS3;
  if (!enabled) return;
  M5.BtnB.setHoldThresh(3000);
  prefs.begin("battest", false);
  fsOk = LittleFS.begin(true);
  readPower();
  usb = vbusMv >= USB_MV;
  // 前回が計測中のまま止まっていた = 電池が切れた
  if (loadRun("cur", &cur) && cur.active) finishRun(END_EMPTY);
  showPage(0);  // 起動したことがわかるよう、最初に数秒だけ出す
}

void tick() {
  if (!enabled) return;
  const uint32_t now = millis();

  if (M5.BtnB.wasClicked()) {
    const bool shown = screenOn && (int32_t)(pageUntil - now) > 0;
    showPage(shown && page == 0 ? 1 : 0);
  }
  if (M5.BtnB.wasHold()) showPage(2, usb && clearAll() ? "電池の記録を消しました" : "消せるのはUSB給電中だけ");

  if (now - lastPoll >= 1000) {
    lastPoll = now;
    readPower();
    // USB の抜き差し (2回続けて同じ読みなら確定)
    const bool reading = vbusMv >= USB_MV;
    usbStreak = reading != usb ? usbStreak + 1 : 0;
    if (usbStreak >= 2) {
      usb = reading;
      usbStreak = 0;
      if (usb && running) {
        record((now - runStart) / 1000);
        finishRun(END_USB);
      }
      showPage(0);
    }
    if (running) {
      const uint32_t sec = (now - runStart) / 1000;
      if (sec >= nextLog) {
        record(sec);
        nextLog += LOG_EVERY_S;
      }
    } else if (!usb) {
      startRun();  // USB を抜いた / 電池で電源を入れた
    }
  }

  // USB給電中はいつもどおり画面をつけたまま。電池のときは時間が来たら消す (StickS3)
  if (autoOff && !usb && (int32_t)(now - showUntil) >= 0) screenOff();
}

bool wake() {
  if (!enabled) return false;
  showUntil = millis() + SHOW_MS;
  if (screenOn) return false;
  screenOn = true;
  M5.Display.wakeup();
  outputs::applyBrightness();
  return true;
}

bool lcdOn() { return !enabled || screenOn; }

bool drawPage(M5Canvas& c) {
  if (!enabled || (int32_t)(pageUntil - millis()) <= 0) return false;
  c.fillScreen(TFT_BLACK);
  c.setTextDatum(textdatum_t::top_left);
  c.setTextSize(1);
  c.setFont(&fonts::lgfxJapanGothic_16);
  if (page == 0) drawStatus(c);
  else if (page == 1) drawHistory(c);
  else text(c, 56, message, TFT_YELLOW);
  c.pushSprite(0, 0);
  return true;
}

bool serialLine(const String& line) {
  if (!line.startsWith("battery")) return false;
  if (!enabled) {
    Serial.println("error: 電池テストは StickS3 と Core2 だけです");
    return true;
  }
  const String arg = line.substring(7);
  if (arg == " dump") {
    Serial.printf("---DEVICE--- %s %s\n", deviceId.c_str(), boardName.c_str());
    Serial.println("---BEGIN LOG---");
    File f = fsOk ? LittleFS.open(LOG_PATH, FILE_READ) : File();
    if (f) {
      while (f.available()) Serial.write(f.read());
      f.close();
    }
    Serial.println("---END LOG---");
    Serial.println("---BEGIN RESULTS---");
    Serial.println("run,sec,start_mv,end_mv,start_pct,end_pct,reason");
    const uint32_t last = prefs.getUInt("last_id", 0);
    for (uint32_t id = last; id > 0 && last - id < HISTORY_MAX; --id) {
      Run r;
      if (!loadRun(histKey(id).c_str(), &r) || r.id != id || r.active) continue;
      Serial.printf("%lu,%lu,%u,%u,%d,%d,%s\n", (unsigned long)r.id, (unsigned long)r.sec, r.start_mv, r.end_mv,
                    r.start_pct, r.end_pct, r.reason == END_EMPTY ? "empty" : "usb");
    }
    Serial.println("---END RESULTS---");
  } else if (arg == " clear") {
    Serial.println(clearAll() ? "ok" : "error: 計測中は消せません");
  } else {
    Serial.printf("usb=%d vbus=%dmV bat=%dmV %d%% running=%d run#%lu sec=%lu\n", usb, vbusMv, batMv, batPct,
                  running, (unsigned long)cur.id,
                  (unsigned long)(running ? (millis() - runStart) / 1000 : cur.sec));
    Serial.println("battery dump = ログを出す / battery clear = 記録を消す");
  }
  return true;
}

}  // namespace battery
