// PC上で動くテスト:  ./test/host/run.sh
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../../lib/mkcore/mkcore.h"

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
  puts("core: OK");
}
