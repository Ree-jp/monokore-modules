#include "mkcore.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

namespace mk {

static const KeyInfo KEYS[] = {
    {"temp", "おんど", "℃", 'C', 1, 10, 40},
    {"hum", "しつど", "%", 'H', 0, 20, 90},
    {"pres", "きあつ", "hPa", 0, 0, 980, 1040},
    {"dist", "きょり", "cm", 0, 1, 0, 200},
    {"lux", "あかるさ", "lx", 0, 0, 0, 1000},
    {"pir", "ひと", "", 0, 0, 0, 1},
    {"mot", "うごき", "", 0, 0, 0, 1},
    {"mag", "じしゃく", "", 0, 0, 0, 1},
    {"snd", "おと", "", 0, 0, 0, 100},
    {"acc", "ゆれ", "G", 0, 2, 1, 4},
    {"wt", "おもさ", "g", 0, 1, 0, 1000},
    {"tilt", "かたむき", "°", 0, 0, 0, 180},
    {"bat", "でんち", "%", 0, 0, 0, 100},
    {"chip", "ほんたいのおんど", "℃", 'C', 0, 20, 80},
    {"rssi", "でんぱ", "dBm", 0, 0, -90, -40},
};

const KeyInfo* keyInfo(const char* key) {
  for (const auto& k : KEYS)
    if (!strcmp(k.key, key)) return &k;
  return nullptr;
}

int pickNetwork(const NetState* s, size_t n, uint32_t now) {
  bool anyVisible = false;
  for (size_t i = 0; i < n; ++i) anyVisible |= s[i].visible;
  int best = -1;
  for (size_t i = 0; i < n; ++i) {
    if (s[i].visible != anyVisible || (int32_t)(now - s[i].notBefore) < 0) continue;
    if (best < 0 || s[i].fails < s[best].fails || (s[i].fails == s[best].fails && s[i].rssi > s[best].rssi))
      best = (int)i;
  }
  return best;
}

// 小数点を除いた文字数
static size_t cells(const char* s) {
  size_t n = 0;
  for (; *s; ++s) n += *s != '.';
  return n;
}

void segText(float v, uint8_t dec, char unit, char* out, size_t outSize) {
  if (!isfinite(v)) {
    snprintf(out, outSize, "----");
    return;
  }
  // 単位つき(数字3桁) → 単位なし(数字4桁) の順で、入る書き方をさがす
  for (int pass = unit ? 0 : 1; pass < 2; ++pass) {
    const size_t room = pass == 0 ? 3 : 4;
    for (int d = dec > 3 ? 3 : dec; d >= 0; --d) {
      char buf[48];
      snprintf(buf, sizeof(buf), "%.*f", d, (double)v);
      if (buf[0] == '-' && strspn(buf, "-0.") == strlen(buf)) memmove(buf, buf + 1, strlen(buf));
      const size_t n = cells(buf);
      if (n > room) continue;
      char tail[2] = {pass == 0 ? unit : '\0', '\0'};
      snprintf(out, outSize, "%*s%s%s", (int)(room - n), "", buf, tail);
      return;
    }
  }
  snprintf(out, outSize, v > 0 ? " Hi " : " Lo ");
}

float position(float v, float lo, float hi) {
  if (isnan(v)) return NAN;
  if (hi == lo) return v >= hi ? 1.0f : 0.0f;
  const float p = (v - lo) / (hi - lo);
  return p < 0 ? 0 : p > 1 ? 1 : p;
}

uint32_t heatColor(float p) {
  if (isnan(p)) return 0x202020;
  static const uint8_t STOPS[4][3] = {{0, 60, 255}, {0, 200, 60}, {255, 180, 0}, {255, 20, 0}};
  p = p < 0 ? 0 : p > 1 ? 1 : p;
  const float x = p * 3;
  const int   i = x >= 3 ? 2 : (int)x;
  const float f = x - i;
  uint32_t    c = 0;
  for (int k = 0; k < 3; ++k)
    c = c << 8 | (uint8_t)lroundf(STOPS[i][k] + (STOPS[i + 1][k] - STOPS[i][k]) * f);
  return c;
}

uint8_t shtCrc(const uint8_t* d, size_t n) {
  uint8_t crc = 0xFF;
  while (n--) {
    crc ^= *d++;
    for (int i = 0; i < 8; ++i) crc = crc & 0x80 ? crc << 1 ^ 0x31 : crc << 1;
  }
  return crc;
}

void Qmp6988Calc::load(const uint8_t c[25]) {
  auto s16 = [&](int i) { return (int64_t)(int16_t)(c[i] << 8 | c[i + 1]); };
  auto s20 = [](uint32_t v) { return (int32_t)(v << 12) >> 12; };
  a0_  = s20((uint32_t)c[18] << 12 | c[19] << 4 | (c[24] & 0x0F));
  b00_ = s20((uint32_t)c[0] << 12 | c[1] << 4 | c[24] >> 4);
  a1_  = 3608 * s16(20) - 1731677965;
  a2_  = 16889 * s16(22) - 87619360;
  bt1_ = 2982 * s16(2) + 107370906;
  bt2_ = 329854 * s16(4) + 108083093;
  bp1_ = 19923 * s16(6) + 1133836764;
  b11_ = 2406 * s16(8) + 118215883;
  bp2_ = 3079 * s16(10) - 181579595;
  b12_ = 6846 * s16(12) + 85590281;
  b21_ = 13836 * s16(14) + 79333336;
  bp3_ = 2915 * s16(16) + 157155561;
}

float Qmp6988Calc::pascal(const uint8_t r[6]) const {
  auto          u24 = [&](int i) { return (int32_t)(r[i] << 16 | r[i + 1] << 8 | r[i + 2]); };
  const int64_t dp = u24(0) - 8388608, dt = u24(3) - 8388608;

  int64_t w = (a2_ * dt) >> 14;
  w         = (w * dt) >> 10;
  w         = ((a1_ * dt + w) / 32767) >> 19;
  const int64_t tx = (int16_t)((a0_ + w) >> 4);

  int64_t w1 = bt1_ * tx + ((bp1_ * dp) >> 5);
  int64_t w3 = (((bt2_ * tx) >> 1) * tx) >> 8;
  w3 += (((b11_ * tx) >> 4) * dp) >> 1;
  w3 += (((bp2_ * dp) >> 13) * dp) >> 1;
  w1 += w3 >> 14;
  w3 = (((b12_ * tx * tx) >> 22) * dp) >> 1;
  w3 += (((((b21_ * tx) >> 6) * dp) >> 23) * dp) >> 1;
  w3 += (((bp3_ * dp) >> 12) * dp >> 23) * dp;
  w1 += w3 >> 15;
  w1 = (w1 / 32767) >> 11;
  return (float)(int32_t)(w1 + b00_) / 16.0f;
}

}  // namespace mk
