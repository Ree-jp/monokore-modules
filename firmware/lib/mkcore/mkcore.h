// ハードウェアに依存しない計算だけを集めたもの。PC上でテストできる(test/host)。
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace mk {

// 値の種類ごとの見せ方。server/public/meta.js と同じキーを使う。
struct KeyInfo {
  const char* key;
  const char* label;
  const char* unit;
  char        segUnit;  // 7セグの右端に出す文字。0 なら出さない
  uint8_t     dec;      // 小数の桁数
  float       lo, hi;   // LEDの色やバーの範囲
};
const KeyInfo* keyInfo(const char* key);  // 知らないキーなら nullptr

// 7セグ(4桁)用の文字列を作る。必ず4文字+小数点になる。例: 3.2,'C' -> " 3.2C"
// 入りきらないときは小数を減らし、それでもだめなら " Hi " / " Lo "。NANは "----"
void segText(float v, uint8_t dec, char unit, char* out, size_t outSize);

// 覚えているWi-Fiの、いまの様子
struct NetState {
  bool     visible = false;  // さっきの検索で見えた
  int8_t   rssi = -127;
  uint8_t  fails = 0;        // 続けてつながらなかった回数
  uint8_t  rejected = 0;     // IDやパスワードを続けて断られた回数
  uint32_t notBefore = 0;    // この時刻までは試さない(ミリ秒)
};
// 次に試すWi-Fiの番号。見えているもののうち、失敗が少なく電波が強い順。
// 1つも見えていなければ、名前を隠しているWi-Fiかもしれないので順番に試す。なければ -1
int pickNetwork(const NetState* s, size_t n, uint32_t now);

// lo〜hi のどこにいるかを 0〜1 で返す(範囲外は端に丸める)。値がNANならNAN
float position(float v, float lo, float hi);

// 0〜1 を 青→緑→黄→赤 の 0xRRGGBB にする
uint32_t heatColor(float p);

// SHT30 のCRC(多項式0x31, 初期値0xFF)
uint8_t shtCrc(const uint8_t* d, size_t n);

// QMP6988 の補正計算。式は M5Stack 公式ライブラリ M5Unit-ENV (MIT) と同じ
class Qmp6988Calc {
 public:
  void  load(const uint8_t cal[25]);         // レジスタ 0xA0〜0xB8
  float pascal(const uint8_t raw[6]) const;  // レジスタ 0xF7〜0xFC
 private:
  int32_t a0_ = 0, b00_ = 0;
  int64_t a1_ = 0, a2_ = 0, bt1_ = 0, bt2_ = 0, bp1_ = 0, b11_ = 0, bp2_ = 0, b12_ = 0, b21_ = 0,
          bp3_ = 0;
};

}  // namespace mk
