#include "outputs.h"

#include <M5Unified.h>
#include <WiFi.h>
#include <mkcore.h>

#include "link.h"
#include "sensors.h"

namespace outputs {

static constexpr uint32_t CYCLE_MS = 3000;  // 項目が複数あるときに切りかえる間隔
static constexpr uint32_t SLEEP_MS = 5000;  // Stickはこの間ボタンを押さないと画面を消す

static M5Canvas          canvas(&M5.Display);
static bool              hasLcd = false;
static std::vector<Item> remote;  // 外から届いた表示内容
static uint32_t          remoteAt = 0, holdMs = 0, cycleAt = 0, identifyUntil = 0, lastDraw = 0;
static size_t            index_ = 0;
static bool              wasAlert = false;
static String            lastSeg;
static int               lastSegLevel = -1;
static bool              sleeps = false;  // 画面を自動で消すボード
static bool              asleep = false;
static uint32_t          activeAt = 0;    // 最後にボタンが押された時刻

// ---- 何を出すか -------------------------------------------------------
static std::vector<Item> items() {
  if (!remote.empty()) return remote;
  std::vector<Item> own;
  if (Sensor* s = sensors::current()) {
    for (uint8_t i = 0; i < s->count; ++i) {
      const mk::KeyInfo* k = mk::keyInfo(s->values[i].key);
      if (!k) continue;
      Item it;
      it.value = s->values[i].value;
      it.label = k->label;
      it.unit = k->unit;
      it.segUnit = k->segUnit;
      it.dec = k->dec;
      it.pos = mk::position(it.value, k->lo, k->hi);
      own.push_back(it);
    }
  }
  return own;
}

// 0/1 の値は「あり/なし」と読めるようにする
static String text(const Item& it) {
  if (isnan(it.value)) return "--";
  String s(it.value, (unsigned)it.dec);
  bool   zero = s.startsWith("-");
  for (char c : s) zero &= c == '-' || c == '0' || c == '.';
  return zero ? s.substring(1) : s;  // "-0.0" を出さない
}

static uint16_t color565(uint32_t rgb) { return m5gfx::color565(rgb >> 16, rgb >> 8, rgb); }

// ---- 液晶 -------------------------------------------------------------
static void statusDot(int x, bool on, const char* label) {
  canvas.setTextColor(on ? TFT_WHITE : TFT_DARKGREY);
  canvas.fillCircle(x, 11, 4, on ? TFT_GREEN : TFT_DARKGREY);
  canvas.drawString(label, x + 8, 4);
}

static void bar(int x, int y, int w, int h, float pos) {
  canvas.drawRect(x, y, w, h, TFT_DARKGREY);
  if (!isnan(pos)) canvas.fillRect(x + 1, y + 1, (w - 2) * pos, h - 2, color565(mk::heatColor(pos)));
}

static void drawLcd(const std::vector<Item>& list, const Item* cur, bool flash) {
  const int  w = canvas.width(), h = canvas.height();
  const bool wide = h >= 200;  // Core2

  canvas.fillScreen(flash ? TFT_RED : TFT_BLACK);
  canvas.setTextDatum(textdatum_t::top_left);
  canvas.setFont(&fonts::lgfxJapanGothic_16);
  canvas.setTextColor(TFT_WHITE);
  canvas.drawString(config.name, 6, 3);
  canvas.fillRect(w - 100, 0, 100, 22, flash ? TFT_RED : TFT_BLACK);
  statusDot(w - 92, link_::wifiUp(), "W");
  statusDot(w - 62, link_::linked(), link_::masterUp() ? "親" : "S");
  statusDot(w - 32, link_::phoneUp(), "B");

  if (!cur) {
    canvas.setTextDatum(textdatum_t::middle_center);
    canvas.setTextColor(TFT_YELLOW);
    const bool fresh = config.nets.empty() && !link_::masterUp();
    canvas.drawString(fresh ? "親機かスマホで" : link_::linked() ? "つなぎ方を" : "サーバーを", w / 2, h / 2 - 14);
    canvas.drawString(fresh ? "せっていしてね" : link_::linked() ? "えらんでね" : "さがしています", w / 2, h / 2 + 8);
    canvas.setTextColor(TFT_WHITE);
    canvas.drawString(deviceId, w / 2, h / 2 + 36);
  } else if (wide && list.size() > 1) {  // 大きい画面なら一覧で見せる
    const int n = min<size_t>(list.size(), 4), row = (h - 30) / n;
    for (int i = 0; i < n; ++i) {
      const Item& it = list[i];
      const int   y = 28 + row * i;
      canvas.setTextDatum(textdatum_t::top_left);
      canvas.setFont(&fonts::lgfxJapanGothic_16);
      canvas.setTextColor(it.alert ? TFT_YELLOW : TFT_LIGHTGREY);
      canvas.drawString(it.label, 8, y);
      canvas.setTextDatum(textdatum_t::top_right);
      canvas.setTextColor(TFT_WHITE);
      canvas.drawString(it.unit, w - 8, y + 12);
      canvas.setFont(n > 3 ? &fonts::FreeSansBold18pt7b : &fonts::FreeSansBold24pt7b);
      canvas.drawString(text(it), w - 50, y + 2);
      bar(8, y + row - 10, w - 16, 5, it.pos);
    }
  } else {
    canvas.setTextDatum(textdatum_t::top_left);
    canvas.setTextColor(TFT_LIGHTGREY);
    canvas.drawString(cur->label, 8, wide ? 40 : 27);
    canvas.setTextDatum(textdatum_t::middle_center);
    canvas.setTextColor(TFT_WHITE);
    canvas.setFont(&fonts::FreeSansBold24pt7b);
    canvas.setTextSize(wide ? 2 : 1.4f);
    const String t = text(*cur);
    const int    cy = wide ? 125 : 76, tw = canvas.textWidth(t);
    canvas.drawString(t, w / 2 - 14, cy);
    canvas.setTextSize(1);
    canvas.setFont(&fonts::lgfxJapanGothic_24);
    canvas.setTextDatum(textdatum_t::middle_left);
    canvas.drawString(cur->unit, w / 2 - 14 + tw / 2 + 8, cy + 8);
    bar(8, h - 20, w - 16, 12, cur->pos);
  }
  canvas.pushSprite(0, 0);
}

// ---- LED --------------------------------------------------------------
static void drawLeds(const Item* cur, bool blinkOff, bool identifying) {
  const size_t n = M5.Led.getCount();
  if (!n) return;
  uint32_t color = 0;
  float    level = 1;
  if (identifying) {
    color = blinkOff ? 0 : 0xFFFFFF;
  } else if (cur && cur->alert) {
    color = blinkOff ? 0 : 0xFF0000;
  } else if (cur) {
    color = mk::heatColor(cur->pos);
    level = isnan(cur->pos) ? 1 : cur->pos;
  } else if (!link_::linked()) {
    color = blinkOff ? 0 : 0x000040;  // つながるのを待っている
  }
  const size_t lit = n == 1 ? 1 : 1 + lroundf(level * (n - 1));
  M5.Led.setAutoDisplay(false);
  for (size_t i = 0; i < n; ++i) {
    // Atom Matrix は左上から番号がつくので、下の段から光らせる
    const uint32_t c = n - i <= lit ? color : 0;
    M5.Led.setColor(i, c >> 16 & 255, c >> 8 & 255, c & 255);
  }
  M5.Led.display();
}

// ---- 7セグ ------------------------------------------------------------
static void drawSeg(const Item* cur, bool dim) {
  if (!sensors::hasSegDisplay()) {
    lastSeg = "";  // さし直したら必ず書き直す
    lastSegLevel = -1;
    return;
  }
  char buf[16];
  if (cur) mk::segText(cur->value, cur->dec, cur->segUnit, buf, sizeof(buf));
  else strcpy(buf, link_::linked() ? "----" : config.nets.empty() ? " 5Et" : "Conn");
  // 抜き差しに気づけるよう、同じ内容でも1秒ごとに書く
  static uint32_t wroteAt = 0;
  if (lastSeg != buf || millis() - wroteAt > 1000) {
    wroteAt = millis();
    sensors::segWrite(buf);
    lastSeg = buf;
  }
  const int level = dim ? 0 : max(1, config.bright * 8 / 100);
  if (level != lastSegLevel) sensors::segBrightness(lastSegLevel = level);
}

// ---- 外から呼ぶもの ---------------------------------------------------
void applyBrightness() {
  if (!asleep) M5.Display.setBrightness(20 + config.bright * 2);
  M5.Led.setBrightness(4 + config.bright * 3 / 4);  // まぶしすぎないように上限をおさえる
  lastSegLevel = -1;
}

void begin() {
  hasLcd = M5.Display.width() > 64;
  sleeps = M5.getBoard() == m5::board_t::board_M5StickS3 || M5.getBoard() == m5::board_t::board_M5StickCPlus2;
  activeAt = millis();
  if (hasLcd) {
    if (M5.Display.width() < M5.Display.height()) M5.Display.setRotation(1);
    canvas.setColorDepth(8);  // メモリ節約
    canvas.setPsram(true);
    if (!canvas.createSprite(M5.Display.width(), M5.Display.height())) hasLcd = false;
  }
  if (M5.Speaker.isEnabled()) M5.Speaker.setVolume(120);
  applyBrightness();
}

void show(std::vector<Item> list, uint32_t hold) {
  remote = std::move(list);
  remoteAt = millis();
  holdMs = hold;
}

void clear() { remote.clear(); }

void next() {
  ++index_;
  cycleAt = millis();
}

static void beep(float hz, uint32_t ms) {
  if (!config.quiet && M5.Speaker.isEnabled()) M5.Speaker.tone(hz, ms);
}

bool wake() {
  activeAt = millis();
  if (!asleep) return false;
  asleep = false;
  M5.Display.wakeup();
  applyBrightness();
  lastDraw = 0;  // すぐ描く
  return true;
}

void identify() {
  wake();
  identifyUntil = millis() + 3000;
  beep(1760, 150);
}

const char* list() {
  static String s;
  s = "";
  if (hasLcd) s += "lcd,";
  if (M5.Led.getCount()) s += "led,";
  if (sensors::hasSegDisplay()) s += "seg,";
  if (M5.Speaker.isEnabled()) s += "beep,";
  if (s.length()) s.remove(s.length() - 1);
  return s.c_str();
}

void tick() {
  const uint32_t now = millis();
  if (now - lastDraw < 100) return;
  lastDraw = now;

  if (holdMs && now - remoteAt > holdMs)
    for (Item& it : remote) {
      it.value = it.pos = NAN;
      it.alert = false;
    }

  const std::vector<Item> list = items();
  if (now - cycleAt >= CYCLE_MS) next();
  const Item* cur = list.empty() ? nullptr : &list[index_ % list.size()];

  bool alert = false;
  for (const Item& it : list) alert |= it.alert;
  if (alert && !wasAlert) beep(2000, 300);
  wasAlert = alert;

  const bool identifying = (int32_t)(identifyUntil - now) > 0;
  const bool off = now / 250 % 2;
  if (hasLcd && sleeps && !asleep && now - activeAt > SLEEP_MS) {
    asleep = true;
    M5.Display.setBrightness(0);
    M5.Display.sleep();  // 液晶とバックライトを止める
  }
  if (hasLcd && !asleep) drawLcd(list, cur, (alert || identifying) && !off);
  drawLeds(cur, off, identifying);
  drawSeg(cur, (identifying || (cur && cur->alert)) && off);
  if (M5.getBoard() == m5::board_t::board_M5NanoC6)
    M5.Power.setLed(link_::linked() ? 40 : 0);  // 青い小さいLED = サーバーか親機につながっている
}

}  // namespace outputs
