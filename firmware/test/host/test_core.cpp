// PC上で動くテスト:  ./test/host/run.sh
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../../lib/mkcore/mkcore.h"

#include <map>
#include <string>

static bool near(float a, float b) { return fabsf(a - b) < 1e-4f; }

// server/rules.test.ts と同じ場面
static void rules() {
  const int T = mk::keyIndex("temp"), H = mk::keyIndex("hum");
  std::map<std::string, float> data = {{"in/temp", 25.3f}, {"out/temp", 18.1f}, {"in/hum", 40},
                                       {"out/hum", 55},     {"dead/temp", NAN}};
  const mk::Lookup get = [&](const mk::Source& s) {
    auto it = data.find(s.node + "/" + mk::keyAt(s.key).key);
    return it == data.end() ? NAN : it->second;
  };
  auto link = [&](uint8_t op, int key = -1) {
    mk::Link l;
    l.a = {"in", key < 0 ? T : key}, l.b = {"out", key < 0 ? T : key}, l.op = op, l.target = "seg";
    mk::defaultRange(l);
    return l;
  };

  // 2つの温度の差
  mk::Link l = link(mk::OP_SUB);
  assert(!mk::checkLink(l));
  assert(near(mk::linkValue(l, get), 7.2f));
  mk::LinkItem it = mk::linkItem(l, get);
  assert(near(it.v, 7.2f) && near(it.p, 0.72f) && it.label == "おんどの差" && !strcmp(it.unit, "℃") &&
         it.seg == 'C' && it.dec == 1 && !it.alert);

  // ひき算はマイナスになり、ちがいはならない
  assert(mk::linkValue(link(mk::OP_SUB, H), get) == -15 && mk::linkValue(link(mk::OP_ABS, H), get) == 15);

  // 平均・最大・最小・そのまま
  assert(near(mk::linkValue(link(mk::OP_AVG), get), 21.7f));
  assert(near(mk::linkValue(link(mk::OP_MAX), get), 25.3f) && near(mk::linkValue(link(mk::OP_MIN), get), 18.1f));
  l = link(mk::OP_A);
  l.b = {};
  assert(!mk::checkLink(l) && near(mk::linkValue(l, get), 25.3f) && mk::linkLabel(l) == "おんど");

  // 片方でもつながっていなければ値を出さない
  for (uint8_t op = mk::OP_SUB; op < mk::OP_COUNT; ++op) {
    l = link(op);
    l.b.node = "dead", l.cmp = '<', l.alertV = 100;
    it = mk::linkItem(l, get);
    assert(isnan(it.v) && isnan(it.p) && !it.alert);
  }

  // ゼロあわせ
  for (uint8_t op : {mk::OP_SUB, mk::OP_ABS}) {
    l = link(op);
    l.offset = mk::rawValue(l, get);
    assert(near(mk::linkValue(l, get), 0));
  }
  l = link(mk::OP_ABS, H);
  l.offset = mk::rawValue(l, get);
  assert(mk::linkValue(l, get) == 0);

  // お知らせ
  l = link(mk::OP_SUB);
  l.cmp = '>', l.alertV = 5;
  assert(mk::linkItem(l, get).alert);
  l.cmp = '<';
  assert(!mk::linkItem(l, get).alert);

  // おかしな入力はことわる
  l = link(mk::OP_SUB), l.op = 99;
  assert(mk::checkLink(l));
  l = link(mk::OP_SUB), l.a.key = 99;
  assert(mk::checkLink(l));
  l = link(mk::OP_SUB), l.b.key = H;
  assert(mk::checkLink(l));
  l = link(mk::OP_SUB), l.b = {};
  assert(mk::checkLink(l));
  l = link(mk::OP_SUB), l.b.node = "in";
  assert(mk::checkLink(l));
  l = link(mk::OP_SUB), l.target = "";
  assert(mk::checkLink(l));

  // 範囲
  assert(link(mk::OP_SUB).lo == 0 && link(mk::OP_SUB).hi == 10 && link(mk::OP_AVG).lo == 10);
  assert(mk::opIndex("a-b") == mk::OP_SUB && mk::opIndex("nope") == -1);

  // 画面の文字
  assert(mk::valueText(T, -0.04f) == "0.0" && mk::valueText(T, 23.46f) == "23.5" && mk::valueText(T, NAN) == "--");
  const int P = mk::keyIndex("pir");
  assert(mk::valueText(P, 1) == "いる" && mk::valueText(P, 0) == "いない" && mk::valueText(P, 1, mk::OP_SUB) == "1");

  // お知らせの数字の刻み
  assert(near(mk::niceStep(10), 0.5f) && near(mk::niceStep(1), 0.05f) && near(mk::niceStep(1000), 50) &&
         near(mk::niceStep(30), 2) && mk::niceStep(0) == 1);
}

static void seg(float v, int dec, char u, const char* want) {
  char out[16];
  mk::segText(v, dec, u, out, sizeof(out));
  if (strcmp(out, want)) {
    printf("NG segText(%g,%d,%c) = [%s] want [%s]\n", v, dec, u ? u : ' ', out, want);
    assert(false);
  }
}

int main() {
  seg(3.2f, 1, 'C', " 3.2C");
  seg(-3.2f, 1, 'C', "-3.2C");
  seg(23.46f, 1, 'C', "23.5C");
  seg(-12.3f, 1, 'C', "-12C");
  seg(-0.04f, 1, 'C', " 0.0C");
  seg(99.96f, 1, 'C', "100C");
  seg(12, 0, 'H', " 12H");
  seg(1013.2f, 0, 0, "1013");
  seg(1013.2f, 1, 0, "1013");
  seg(1.234f, 2, 0, " 1.23");
  seg(1234.0f, 0, 'C', "1234");
  seg(12345, 0, 0, " Hi ");
  seg(-12345, 1, 'C', " Lo ");
  seg(1e30f, 1, 'C', " Hi ");
  seg(NAN, 1, 'C', "----");

  assert(mk::position(5, 0, 10) == 0.5f);
  assert(mk::position(-5, 0, 10) == 0 && mk::position(50, 0, 10) == 1);
  assert(mk::position(2, 10, 0) == 0.8f);  // 逆向きの範囲も使える
  assert(mk::position(1, 1, 1) == 1 && isnan(mk::position(NAN, 0, 1)));

  assert(mk::heatColor(0) == 0x003CFF && mk::heatColor(1) == 0xFF1400);
  assert(mk::heatColor(-9) == mk::heatColor(0) && mk::heatColor(9) == mk::heatColor(1));

  const uint8_t beef[] = {0xBE, 0xEF};  // SHT30 データシートの例
  assert(mk::shtCrc(beef, 2) == 0x92);

  assert(!strcmp(mk::keyInfo("temp")->label, "おんど") && !mk::keyInfo("nope"));
  {
    mk::NetState s[3];
    assert(mk::pickNetwork(s, 0, 5) == -1);
    assert(mk::pickNetwork(s, 3, 5) == 0);  // 何も見えない: 順番に
    s[0].fails = 1;
    assert(mk::pickNetwork(s, 3, 5) == 1);
    s[1].visible = s[2].visible = true, s[1].rssi = -80, s[2].rssi = -50;
    assert(mk::pickNetwork(s, 3, 5) == 2);  // 電波の強いほう
    s[2].fails = 1;
    assert(mk::pickNetwork(s, 3, 5) == 1);  // 失敗したら別のほう
    s[1].notBefore = 100;
    assert(mk::pickNetwork(s, 3, 5) == 2 && mk::pickNetwork(s, 3, 100) == 1);
    s[2].notBefore = 100;
    assert(mk::pickNetwork(s, 3, 5) == -1);  // 見えているものは待ち時間。見えないものは試さない
    s[1].notBefore = s[2].notBefore = 3;     // ミリ秒が一周しても動く
    assert(mk::pickNetwork(s, 3, 0xFFFFFFF0u) == -1 && mk::pickNetwork(s, 3, 4) == 1);
  }
  rules();
  puts("core: OK");
}
