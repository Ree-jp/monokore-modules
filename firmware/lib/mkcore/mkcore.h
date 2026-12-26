// ハードウェアに依存しない計算だけを集めたもの。PC上でテストできる(test/host)。
#pragma once
#include <math.h>
#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <string>

namespace mk {

// 値の種類ごとの見せ方。server/public/meta.js と同じキーを使う。
struct KeyInfo {
  const char* key;
  const char* label;
  const char* unit;
  char        segUnit;  // 7セグの右端に出す文字。0 なら出さない
  uint8_t     dec;      // 小数の桁数
  float       lo, hi;   // LEDの色やバーの範囲
  float       dlo, dhi; // 「差」のときの範囲
  const char* off;      // 0/1 の値のときの言い方(「いない」など)。数の値なら nullptr
  const char* on;
};
const KeyInfo* keyInfo(const char* key);  // 知らないキーなら nullptr
size_t         keyCount();
const KeyInfo& keyAt(size_t i);
int            keyIndex(const char* key);  // 知らないキーなら -1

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

// ---- つなぎ方 (server/rules.ts と同じ計算) ------------------------------
enum Op : uint8_t { OP_A, OP_SUB, OP_ABS, OP_AVG, OP_MAX, OP_MIN, OP_COUNT };
struct OpInfo {
  const char* code;    // サーバーと同じ名前 "a-b" など
  const char* label;   // えらぶときの説明
  bool        two;     // 値を2つ使う
  const char* suffix;  // 名前のうしろにつける「の差」など
};
const OpInfo& opInfo(uint8_t op);
int           opIndex(const char* code);  // 知らなければ -1
inline bool   isDiff(uint8_t op) { return op == OP_SUB || op == OP_ABS; }

struct Source {
  std::string node;  // モジュールのID
  int         key = -1;
  bool operator==(const Source& o) const { return node == o.node && key == o.key; }
};

struct Link {
  std::string id;
  Source      a, b;  // b は2つ使うときだけ
  uint8_t     op = OP_A;
  std::string target;  // 出すモジュールのID
  float       offset = 0;  // ゼロあわせで引く値
  float       lo = 0, hi = 1;  // 色やバーの範囲
  char        cmp = 0;  // お知らせ: '>' / '<' / 0(なし)
  float       alertV = 0;
};

// 使える値がないとき(未接続・はかれない)は NAN を返す
using Lookup = std::function<float(const Source&)>;

// おかしなところがあれば理由を返す。なければ nullptr。lo/hi は決めない
const char* checkLink(const Link& l);
void        defaultRange(Link& l);  // 値の種類と計算のしかたから lo/hi を決める
float       rawValue(const Link& l, const Lookup& get);  // ゼロあわせの前の値
float       linkValue(const Link& l, const Lookup& get);
std::string linkLabel(const Link& l);  // 「おんどの差」など

struct LinkItem {
  float       v = NAN, p = NAN;  // 値と、lo〜hi の中の位置 0〜1
  std::string label;
  const char* unit = "";
  char        seg = 0;
  uint8_t     dec = 1;
  bool        alert = false;
};
LinkItem linkItem(const Link& l, const Lookup& get);

// 画面に出す文字。0/1 の値は「あり/なし」にする(そのままのときだけ)。NANは "--"
std::string valueText(int key, float v, uint8_t op = OP_A);

// だいたい span/20 になる、1・2・5 × 10のn乗 の刻み
float niceStep(float span);

}  // namespace mk
