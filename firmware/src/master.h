// Core2の親機モード: Wi-Fiもサーバーも使わず、Bluetoothでモジュールとつながる
//
//   ・「なかま」に入れたモジュールにだけつなぐ(教室にたくさんあっても、ほかの班のものにはつながない)
//   ・値を受け取り、「つなぎ方」(サーバーと同じ計算)で計算して、表示するモジュールへ送る
//   ・なかま・つなぎ方は本体に保存するので、電源を入れ直してもそのまま動く
//
//   Bluetoothの細かい処理は専用のタスクで動く。画面(ui.cpp)からはここの関数だけを使う。
#pragma once
#include <mkcore.h>

#include <vector>

#include "config.h"

namespace master {

constexpr size_t MAX_MEMBERS = 8;   // 同時につなげるのは9台まで(1台は「さがす」用にあけておく)
constexpr size_t MAX_LINKS = 16;
constexpr size_t KEY_COUNT = 15;    // mk::keyCount() と同じ

struct NodeView {
  String  id, name, board, role, want, outs, problem, fw;
  String  state;          // つながっていないときの理由
  uint8_t bright = 50;
  bool    quiet = false;
  bool    online = false;
  bool    self = false;   // この親機自身
  int8_t  rssi = -127;
  float   values[KEY_COUNT];  // 使えない値は NAN
  bool    has(int key) const { return key >= 0 && key < (int)KEY_COUNT && !isnan(values[key]); }
};

struct LinkView {
  mk::Link     link;
  mk::LinkItem item;
};

// 近くにいる、なかまでないモジュール
struct Candidate {
  String  addr, id;
  uint8_t addrType = 0;
  uint8_t role = 0;
  bool    taken = false;  // ほかの親機とつながっている
  int8_t  rssi = -127;
};

// 「さがす」でえらんだモジュールにためしにつないだ様子
struct Probe {
  enum State { None, Connecting, Ready, Failed } state = None;
  String addr, id, name, role, err;
};

void begin();
void feedSelf(const Reading* r, size_t n);  // 親機自身のセンサーの値(ループから呼ぶ)

std::vector<NodeView>  nodes();  // 親機自身が先頭、そのあとなかまの順
std::vector<LinkView>  links();
std::vector<Candidate> candidates();  // 電波の強い順
String                 nodeName(const String& id);
size_t                 memberCount();
size_t                 onlineCount();

// つなぎ方。失敗したら理由を返す
String addLink(mk::Link l);
void   delLink(size_t i);
String zeroLink(size_t i);
void   unzeroLink(size_t i);
void   swapLink(size_t i);
void   setAlert(size_t i, char cmp, float v);
void   clearLinks();

// なかま
void   wantScan(bool on);  // 「さがす」画面を開いている
void   probe(const Candidate& c);
Probe  probeState();
void   acceptProbe();
void   cancelProbe();
void   removeMember(const String& id);
void   removeAll();
void   command(const String& id, const String& json);  // モジュールに命令を送る({"c":"identify"} など)

}  // namespace master
