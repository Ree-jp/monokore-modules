// StickS3 / Core2 の電池持ち検証
//   StickS3 は電池で動いているあいだ画面を消しておき、ボタンを押したときだけ数秒つける。
//   Core2 は画面をつけたまま測る。
//   USB を抜いた時点から、1分ごとに経過時間と電池の電圧を記録する。
//   電池が切れて止まったら、次に起動したとき最後の記録を「持った時間」として残す。
//   ほかのボードでは何もしない。電池のページは BtnB (Core2 は画面下の真ん中) で出す。
#pragma once
#include <M5Unified.h>

namespace battery {
void begin();
void tick();                  // 毎ループ (M5.update() のあと)
bool wake();                  // 画面をつける。消えていたら true (そのボタン操作は「つけるだけ」に使う)
bool lcdOn();                 // 画面がついているか
bool drawPage(M5Canvas& c);   // 電池のページを出す番なら描いて true
bool serialLine(const String& line);  // USBシリアルの "battery ..." を扱ったら true
}  // namespace battery
