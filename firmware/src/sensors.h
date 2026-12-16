// Groveにつないだセンサーを見つけて読む
#pragma once
#include <memory>
#include <vector>

#include "config.h"

class Sensor {
 public:
  virtual ~Sensor() = default;
  virtual const char* role() const = 0;
  virtual bool        begin() = 0;
  virtual bool        poll() = 0;      // 新しい値がそろったら true。毎ループ呼ぶ
  virtual bool        zero() { return false; }  // はかりのゼロ点など

  Reading values[4];
  uint8_t count = 0;
  uint8_t errors = 0;                  // 続けて失敗した回数

 protected:
  bool ok() { errors = 0; return true; }
  bool fail() { if (errors < 255) ++errors; return false; }
  // 前回から ms 経っていたら true
  bool due(uint32_t ms) {
    const uint32_t now = millis();
    if (now - last_ < ms) return false;
    last_ = now;
    return true;
  }
  uint32_t last_ = 0;
};

namespace sensors {
void        begin();
bool        poll();         // 新しい値が出たら true
bool        pollBoard();    // マイコン本体の値(ゆれ・電池など)がそろったら true。毎ループ呼ぶ
const std::vector<Reading>& board();
const char* role();         // env / tof / tmos / light / scale / hall / mic / imu / display / seg / none
const char* problem();      // 使えない理由。なければ ""
Sensor*     current();      // センサーがなければ nullptr
bool        hasSegDisplay();
bool        roleChanged();  // 役割が変わった直後に1回だけ true
void        segWrite(const char* text);
void        segBrightness(uint8_t level);  // 0〜8
}  // namespace sensors
