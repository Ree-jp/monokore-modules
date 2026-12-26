// Core2の親機モードのタッチ画面
//
//   画面の下の3つのボタン: ホーム / なかま / せってい
//   ホーム   … つなぎ方の値の一覧。さわると ゼロあわせ・お知らせ・消す
//   なかま   … つなぐモジュール。「ふやす」で近くのモジュールをさがして、光ったものを入れる
//   せってい … 明るさ・音・Wi-Fiモードへのきりかえ
#pragma once
#include <Arduino.h>

namespace ui {
void begin();
void tick();
void bench();  // 画面ごとに描く時間をUSBシリアルに出す(調べる用)
// 起動時などに「どちらで使う？」をきく。"wifi" / "master"。cancelable なら「もどる」で "" を返す
String chooseMode(bool cancelable);
}  // namespace ui
