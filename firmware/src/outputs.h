// 画面・LED・7セグ・ブザーへの表示
#pragma once
#include <vector>

#include "config.h"

namespace outputs {
void begin();
void tick();
void applyBrightness();
// サーバーやスマホから届いた表示内容。holdMs たっても更新がなければ「--」にする(0なら消さない)
void show(std::vector<Item> items, uint32_t holdMs);
void clear();
void next();      // 次の項目へ
void identify();  // 「わたしだよ」と3秒光る(画面が消えていたらつける)
// Stickは電池が小さいので、ボタンを押さないと画面を消す。ボタンが押されたら呼ぶ。
// 消えていたなら画面をつけて true(その押し方は画面をつけるだけに使う)
bool wake();
const char* list();  // この本体で使える出力。"lcd,seg" など
}  // namespace outputs
