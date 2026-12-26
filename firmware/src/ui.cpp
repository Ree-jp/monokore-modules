#include "ui.h"

#include <M5Unified.h>
#include <mkcore.h>

#include <functional>

#include "master.h"
#include "outputs.h"

namespace ui {

// ---- 色と大きさ -------------------------------------------------------
static constexpr int W = 320, H = 240, TOP = 28, BOTTOM = 220;
static constexpr uint16_t BG = TFT_BLACK, PANEL = 0x2104, LINE = 0x4208, DIM = TFT_DARKGREY, ACCENT = 0x05FF,
                          GOOD = TFT_GREEN, WARN = TFT_YELLOW, BAD = TFT_RED;

static M5Canvas canvas(&M5.Display);
static bool     ready = false;

enum class Screen { Home, Link, Alert, NewOp, NewA, NewB, NewTarget, Members, Member, Role, Scan, Probe, Settings, Confirm };
static Screen   screen = Screen::Home;
static int      tapX = -1, tapY = -1;  // このフレームでさわった場所(使ったら -1)
static int      top = 0;               // 一覧の先頭
static size_t   linkSel = 0;           // えらんでいるつなぎ方
static String   nodeSel;               // えらんでいるモジュール
static mk::Link draft;                 // 作っているつなぎ方
static char     alertCmp = 0;
static float    alertV = 0;
static String   toast;
static uint32_t toastUntil = 0;
static String   confirmText;
static std::function<void()> confirmDo;
static Screen   confirmBack = Screen::Home;
static bool     wasAlert = false;

static uint16_t rgb(uint32_t c) { return m5gfx::color565(c >> 16, c >> 8, c); }

static void say(const String& s) {
  toast = s;
  toastUntil = millis() + 2500;
}

static void beep(float hz, uint32_t ms) {
  if (!config.quiet && M5.Speaker.isEnabled()) M5.Speaker.tone(hz, ms);
}

static void go(Screen s) {
  screen = s;
  top = 0;
  master::wantScan(s == Screen::Scan);
}

// ---- 部品 -------------------------------------------------------------
static void jp(int size) { canvas.setFont(size >= 24 ? &fonts::lgfxJapanGothic_24 : &fonts::lgfxJapanGothic_16); }

// 日本語フォントにない文字を、ある文字にする
static String clean(String s) {
  s.replace("\u2212", "\uFF0D");  // − → －
  return s;
}

static void text(String s, int x, int y, uint16_t color = TFT_WHITE, textdatum_t datum = top_left, int size = 16) {
  s = clean(s);
  jp(size);
  canvas.setTextDatum(datum);
  canvas.setTextColor(color);
  canvas.drawString(s, x, y);
}

// 長い文字は「…」で切る
static String fit(String s, int width, int size = 16) {
  s = clean(s);
  jp(size);
  if (canvas.textWidth(s) <= width) return s;
  while (s.length() && canvas.textWidth(s + "…") > width) {
    int cut = s.length() - 1;
    while (cut > 0 && (s[cut] & 0xC0) == 0x80) --cut;  // UTF-8の文字の途中で切らない
    s.remove(cut);
  }
  return s + "…";
}

// 指は少しずれるので、まわり2ドットまでは押したことにする。
// Core2のタッチは画面の端を押すと x=319 のように端の値になるので、端にあるボタンはここで拾える
static constexpr int SLOP = 2;
static bool hit(int x, int y, int w, int h) {
  if (tapX < x - SLOP || tapX >= x + w + SLOP || tapY < y - SLOP || tapY >= y + h + SLOP) return false;
  tapX = tapY = -1;
  return true;
}

// ボタンを描いて、さわられたら true
static bool button(int x, int y, int w, int h, const String& label, uint16_t bg = PANEL, bool enabled = true) {
  canvas.fillRoundRect(x, y, w, h, 6, enabled ? bg : (uint16_t)0x1082);
  canvas.drawRoundRect(x, y, w, h, 6, enabled ? LINE : (uint16_t)0x2104);
  text(fit(label, w - 8), x + w / 2, y + h / 2, enabled ? TFT_WHITE : DIM, middle_center);
  return enabled && hit(x, y, w, h);
}

static void bar(int x, int y, int w, int h, float p) {
  canvas.drawRect(x, y, w, h, LINE);
  if (!isnan(p)) canvas.fillRect(x + 1, y + 1, (w - 2) * p, h - 2, rgb(mk::heatColor(p)));
}

static void header(const String& title, bool alert = false) {
  canvas.fillRect(0, 0, W, TOP - 2, alert && millis() / 250 % 2 ? BAD : (uint16_t)0x18C3);
  text(fit(title, 190), 6, 5);
  const int bat = M5.Power.getBatteryLevel();
  String    right = String(master::onlineCount()) + "/" + String(master::memberCount()) + "台";
  if (bat >= 0 && bat <= 100) right += "  " + String(bat) + "%";
  text(right, W - 6, 5, TFT_LIGHTGREY, top_right);
}

static void footer() {
  static const char* LABELS[] = {"ホーム", "なかま", "せってい"};
  const Screen       tab = screen == Screen::Settings                                          ? Screen::Settings
                           : (screen >= Screen::Members && screen <= Screen::Probe) ? Screen::Members
                                                                                     : Screen::Home;
  const int          on = tab == Screen::Home ? 0 : tab == Screen::Members ? 1 : 2;
  canvas.fillRect(0, BOTTOM + 2, W, H - BOTTOM - 2, 0x18C3);
  for (int i = 0; i < 3; ++i) text(LABELS[i], 53 + i * 107, H - 9, i == on ? ACCENT : TFT_LIGHTGREY, middle_center);
}

// ページ送りの▲▼。表示しきれないときだけ出す
static void pager(int& first, int count, int visible, int x = W - 46) {
  if (count <= visible) {
    first = 0;
    return;
  }
  first = constrain(first, 0, count - visible);
  const int h = (BOTTOM - TOP) / 2 - 4;
  // 右端まで広げる(端を押すと x=319 になるため)
  if (button(x, TOP + 2, W - x, h, "▲", PANEL, first > 0)) first = max(0, first - visible);
  if (button(x, TOP + 6 + h, W - x, h, "▼", PANEL, first + visible < count)) first = min(count - visible, first + visible);
  const int page = (first + visible - 1) / visible + 1, pages = (count + visible - 1) / visible;
  text(String(page) + "/" + String(pages), x + (W - x) / 2, TOP + h + 4, DIM, middle_center);
}

struct Row {
  String   title, sub, right;
  uint16_t color = TFT_WHITE;
};

// 一覧。さわった行の番号を返す(なければ -1)
static int list(const std::vector<Row>& rows, int y0 = TOP + 2, int rowH = 47) {
  const int visible = (BOTTOM - y0) / rowH, n = rows.size();
  const int w = n > visible ? W - 50 : W - 4;
  pager(top, n, visible);
  int tapped = -1;
  for (int i = top; i < min(n, top + visible); ++i) {
    const int y = y0 + (i - top) * rowH;
    canvas.fillRoundRect(2, y, w, rowH - 4, 6, PANEL);
    const int rw = rows[i].right.length() ? 110 : 0;
    text(fit(rows[i].title, w - 16 - rw), 10, y + 4, rows[i].color);
    if (rows[i].sub.length()) text(fit(rows[i].sub, w - 16 - rw), 10, y + 23, DIM);
    if (rw) text(fit(rows[i].right, rw), w - 6, y + (rowH - 4) / 2, TFT_WHITE, middle_right);
    if (hit(2, y, w, rowH - 4)) tapped = i;
  }
  return tapped;
}

static void confirm(const String& q, std::function<void()> yes) {
  confirmText = q;
  confirmDo = std::move(yes);
  confirmBack = screen;
  go(Screen::Confirm);
}

// ---- 値の名前 ---------------------------------------------------------
static const char* roleLabel(const String& r) { return ROLES[roleIndex(r.c_str())].label; }

// センサーの役割で出る値と、マイコン本体の値(meta.js の ROLES / BUILTIN と同じ)
static std::vector<int> keysOf(const master::NodeView& n) {
  static const struct {
    const char* role;
    const char* keys[3];
  } MAP[] = {{"env", {"temp", "hum", "pres"}}, {"tof", {"dist"}}, {"tmos", {"pir", "mot"}}, {"light", {"lux"}},
             {"scale", {"wt"}}, {"hall", {"mag"}}, {"mic", {"snd"}}, {"imu", {"acc"}}};
  std::vector<int> out;
  for (const auto& m : MAP)
    if (n.role == m.role)
      for (const char* k : m.keys)
        if (k) out.push_back(mk::keyIndex(k));
  for (const char* k : {"acc", "tilt", "bat", "chip", "rssi"}) {
    const int i = mk::keyIndex(k);
    if (n.has(i) && std::find(out.begin(), out.end(), i) == out.end()) out.push_back(i);
  }
  return out;
}

static String withUnit(int key, float v, uint8_t op = mk::OP_A) {
  const std::string t = mk::valueText(key, v, op);
  const mk::KeyInfo& k = mk::keyAt(key);
  return String(t.c_str()) + (t == "--" || (k.off && op == mk::OP_A) ? "" : k.unit);
}

// 大きな数字。数字は英字の太いフォント、単位と「いる/いない」は日本語のフォントで描く
static void bigValue(int key, float v, uint8_t op, int cx, int cy, uint16_t color, const lgfx::IFont* font) {
  const std::string  t = mk::valueText(key, v, op);
  const mk::KeyInfo& k = mk::keyAt(key);
  if (k.off && op == mk::OP_A && t != "--") return text(t.c_str(), cx, cy, color, middle_center, 24);
  canvas.setFont(font);
  const int   nw = canvas.textWidth(t.c_str());
  const char* unit = t == "--" ? "" : k.unit;
  jp(24);
  const int uw = *unit ? canvas.textWidth(unit) + 4 : 0, x = cx - (nw + uw) / 2;
  canvas.setFont(font);
  canvas.setTextDatum(middle_left);
  canvas.setTextColor(color);
  canvas.drawString(t.c_str(), x, cy);
  if (*unit) text(unit, x + nw + 4, cy + 4, color, middle_left, 24);
}

static String sourceName(const mk::Source& s) {
  return master::nodeName(s.node.c_str()) + " の" + mk::keyAt(s.key).label;
}

static String outsLabel(const String& outs) {
  String s;
  if (outs.indexOf("seg") >= 0) s += "7セグ ";
  if (outs.indexOf("lcd") >= 0) s += "画面 ";
  if (outs.indexOf("led") >= 0) s += "LED ";
  if (outs.indexOf("beep") >= 0) s += "音";
  return s;
}

static const master::NodeView* findNode(const std::vector<master::NodeView>& ns, const String& id) {
  for (const auto& n : ns)
    if (n.id == id) return &n;
  return nullptr;
}

// ---- ホーム -----------------------------------------------------------
static void drawHome(const std::vector<master::LinkView>& ls, bool alert) {
  header(config.name, alert);
  if (ls.empty()) {
    const bool none = master::memberCount() == 0;
    text("つなぎ方がまだありません", W / 2, 70, WARN, middle_center);
    text(none ? "まず「なかま」でモジュールをふやしてね" : "下のボタンからつくってね", W / 2, 98, TFT_LIGHTGREY,
         middle_center);
    if (button(40, 130, 240, 56, none ? "なかまをふやす" : "つなぎ方をつくる", ACCENT)) {
      if (none) go(Screen::Scan);
      else draft = {}, go(Screen::NewOp);
    }
    return;
  }
  const int  rowH = 64, visible = 3, n = ls.size();
  const bool more = n < (int)master::MAX_LINKS;  // 最後に「つくる」の行をおく
  const int  rows = n + more, w = rows > visible ? W - 50 : W - 4;
  pager(top, rows, visible);
  for (int i = top; i < min(rows, top + visible); ++i) {
    const int y = TOP + 2 + (i - top) * rowH;
    if (i == n) {
      if (button(2, y, w, rowH - 4, "＋ つなぎ方をつくる")) {
        draft = {};
        go(Screen::NewOp);
      }
      continue;
    }
    const auto& lv = ls[i];
    canvas.fillRoundRect(2, y, w, rowH - 4, 6, lv.item.alert && millis() / 250 % 2 ? (uint16_t)0x6000 : PANEL);
    text(fit(lv.item.label.c_str(), w - 130), 10, y + 4, lv.item.alert ? WARN : TFT_LIGHTGREY);
    const mk::Link& l = lv.link;
    String          who = master::nodeName(l.a.node.c_str());
    if (mk::opInfo(l.op).two) who += (l.op == mk::OP_SUB ? " － " : " / ") + master::nodeName(l.b.node.c_str());
    text(fit(who, w - 130), 10, y + 24, DIM);
    bigValue(l.a.key, lv.item.v, l.op, w - 64, y + 24, TFT_WHITE, &fonts::FreeSansBold18pt7b);
    bar(10, y + rowH - 14, w - 20, 6, lv.item.p);
    if (hit(2, y, w, rowH - 4)) {
      linkSel = i;
      go(Screen::Link);
    }
  }
}

static void drawLink(const std::vector<master::LinkView>& ls) {
  if (linkSel >= ls.size()) return go(Screen::Home);
  const auto&     lv = ls[linkSel];
  const mk::Link& l = lv.link;
  header(lv.item.label.c_str(), lv.item.alert);
  bigValue(l.a.key, lv.item.v, l.op, W / 2, 58, lv.item.alert ? WARN : TFT_WHITE, &fonts::FreeSansBold24pt7b);
  int y = 86;
  text(fit("A: " + sourceName(l.a), W - 12), 6, y, TFT_LIGHTGREY);
  if (mk::opInfo(l.op).two) text(fit("B: " + sourceName(l.b), W - 12), 6, y += 18, TFT_LIGHTGREY);
  String info = "出す場所: " + master::nodeName(l.target.c_str());
  if (l.cmp) info += String("  お知らせ: ") + (l.cmp == '>' ? "＞" : "＜") + mk::valueText(l.a.key, l.alertV, mk::OP_SUB).c_str();
  text(fit(info, W - 12), 6, y += 18, DIM);
  if (l.offset != 0) text("ゼロあわせ中（" + String(l.offset, 2) + " を引いています）", 6, y += 18, DIM);

  const int bw = 102, bh = 40, y1 = BOTTOM - 2 * bh - 6, y2 = BOTTOM - bh - 2;
  if (button(4, y1, bw, bh, "ゼロあわせ")) {
    const String err = master::zeroLink(linkSel);
    say(err.length() ? err : "ゼロにしました");
  }
  if (button(109, y1, bw, bh, "ゼロをやめる", PANEL, l.offset != 0)) master::unzeroLink(linkSel);
  if (button(214, y1, bw, bh, "AとBを入れかえ", PANEL, mk::opInfo(l.op).two)) master::swapLink(linkSel);
  if (button(4, y2, bw, bh, "お知らせ")) {
    alertCmp = l.cmp ? l.cmp : '>';
    alertV = l.cmp ? l.alertV : (isnan(lv.item.v) ? (l.lo + l.hi) / 2 : lv.item.v);
    go(Screen::Alert);
  }
  if (button(109, y2, bw, bh, "消す", 0x6000)) {
    const size_t i = linkSel;
    confirm("「" + String(lv.item.label.c_str()) + "」を消しますか？", [i] {
      master::delLink(i);
      go(Screen::Home);
    });
  }
  if (button(214, y2, bw, bh, "もどる")) go(Screen::Home);
}

static void drawAlert(const std::vector<master::LinkView>& ls) {
  if (linkSel >= ls.size()) return go(Screen::Home);
  const mk::Link& l = ls[linkSel].link;
  header("お知らせ（光と音）");
  text("いまの値: " + withUnit(l.a.key, ls[linkSel].item.v, l.op), 8, TOP + 6, TFT_LIGHTGREY);
  const char* names[] = {"つけない", "より大きい", "より小さい"};
  const char  cmps[] = {0, '>', '<'};
  for (int i = 0; i < 3; ++i)
    if (button(4 + i * 105, TOP + 30, 101, 40, names[i], alertCmp == cmps[i] ? ACCENT : PANEL)) alertCmp = cmps[i];
  const float step = mk::niceStep(l.hi - l.lo);
  const bool  on = alertCmp != 0;
  bigValue(l.a.key, alertV, mk::OP_SUB, W / 2, TOP + 100, on ? TFT_WHITE : DIM, &fonts::FreeSansBold18pt7b);
  const int    y = TOP + 126;
  const String s1 = String(step, step < 1 ? 2 : 0), s10 = String(step * 10, step < 0.1f ? 2 : step < 1 ? 1 : 0);
  if (button(4, y, 74, 40, "-" + s10, PANEL, on)) alertV -= step * 10;
  if (button(82, y, 74, 40, "-" + s1, PANEL, on)) alertV -= step;
  if (button(164, y, 74, 40, "+" + s1, PANEL, on)) alertV += step;
  if (button(242, y, 74, 40, "+" + s10, PANEL, on)) alertV += step * 10;
  alertV = roundf(alertV / step) * step;
  if (button(4, BOTTOM - 40, 150, 38, "やめる")) go(Screen::Link);
  if (button(166, BOTTOM - 40, 150, 38, "きめる", ACCENT)) {
    master::setAlert(linkSel, alertCmp, alertV);
    go(Screen::Link);
  }
}

// ---- つなぎ方をつくる -------------------------------------------------
static void drawNewOp() {
  header("1. どう計算する？");
  std::vector<Row> rows;
  for (int op = 0; op < mk::OP_COUNT; ++op) {
    Row r;
    r.title = mk::opInfo(op).label;
    r.sub = mk::opInfo(op).two ? "2つのモジュールの値を使う" : "1つの値をそのまま出す";
    rows.push_back(r);
  }
  const int i = list(rows);
  if (i >= 0) {
    draft.op = i;
    go(Screen::NewA);
  }
}

static void drawSources(const std::vector<master::NodeView>& ns, bool second) {
  const bool two = mk::opInfo(draft.op).two;
  header(second ? "3. B の値をえらぶ" : two ? "2. A の値をえらぶ" : "2. どの値？");
  std::vector<Row>         rows;
  std::vector<mk::Source> srcs;
  for (const auto& n : ns)
    for (int k : keysOf(n)) {
      if (second && (k != draft.a.key || n.id == draft.a.node.c_str())) continue;
      Row r;
      r.title = (n.self ? String("この親機") : n.name) + " の" + mk::keyAt(k).label;
      r.sub = n.online ? roleLabel(n.role) : "つながっていません";
      r.right = withUnit(k, n.values[k]);
      r.color = n.online ? TFT_WHITE : DIM;
      rows.push_back(r);
      srcs.push_back({n.id.c_str(), k});
    }
  if (rows.empty()) {
    text(second ? "同じ種類の値を出すモジュールがありません" : "値を出すモジュールがありません", W / 2, 90, WARN,
         middle_center);
    if (button(80, 130, 160, 44, "もどる")) go(second ? Screen::NewA : Screen::NewOp);
    return;
  }
  const int i = list(rows);
  if (i < 0) return;
  if (second) {
    draft.b = srcs[i];
    go(Screen::NewTarget);
  } else {
    draft.a = srcs[i];
    go(two ? Screen::NewB : Screen::NewTarget);
  }
}

static void drawTarget(const std::vector<master::NodeView>& ns) {
  header(String(mk::opInfo(draft.op).two ? "4" : "3") + ". どこに出す？");
  std::vector<Row>    rows;
  std::vector<String> ids;
  for (const auto& n : ns) {
    if (!n.self && n.outs.indexOf("lcd") < 0 && n.outs.indexOf("led") < 0 && n.outs.indexOf("seg") < 0) continue;
    Row r;
    r.title = n.self ? String("この親機の画面だけ") : n.name;
    r.sub = n.self ? String("ホームに出る（つなぎ方はいつもホームにも出る）") : outsLabel(n.outs);
    if (!n.self && !n.online) r.sub += " つながっていません";
    rows.push_back(r);
    ids.push_back(n.id);
  }
  // 7セグを上にする
  const int i = list(rows);
  if (i < 0) return;
  draft.target = ids[i].c_str();
  const String err = master::addLink(draft);
  if (err.length()) {
    say(err);
    return;
  }
  say("つなぎ方をつくりました");
  go(Screen::Home);
  top = 99;  // 新しいものが見えるよう最後のページへ(pager が丸める)
}

// ---- なかま -----------------------------------------------------------
static void drawMembers(const std::vector<master::NodeView>& ns) {
  header("なかま");
  std::vector<Row> rows;
  for (const auto& n : ns) {
    Row r;
    r.title = n.self ? "この親機（" + n.name + "）" : n.name;
    r.sub = roleLabel(n.role);
    if (!n.online) r.sub = n.state.length() ? n.state : String("つながっていません");
    else if (n.problem.length()) r.sub = n.problem;
    const auto keys = keysOf(n);
    if (n.online && !keys.empty()) r.right = withUnit(keys[0], n.values[keys[0]]);
    r.color = n.online ? TFT_WHITE : DIM;
    rows.push_back(r);
  }
  const bool full = master::memberCount() >= master::MAX_MEMBERS;
  Row        add;
  add.title = full ? "なかまはいっぱいです（8台まで）" : "＋ なかまをふやす";
  add.sub = full ? "使わないものを外してください" : "近くのモジュールをさがします";
  add.color = full ? DIM : ACCENT;
  rows.push_back(add);
  const int i = list(rows, TOP + 2, 46);
  if (i >= 0 && i < (int)ns.size()) {
    nodeSel = ns[i].id;
    go(Screen::Member);
  } else if (i == (int)ns.size() && !full) {
    go(Screen::Scan);
  }
}

static void drawMember(const std::vector<master::NodeView>& ns) {
  const master::NodeView* n = findNode(ns, nodeSel);
  if (!n) return go(Screen::Members);
  header(n->self ? "この親機" : n->name);
  String sub = String(roleLabel(n->role)) + "・" + n->board;
  if (n->fw.length()) sub += "・" + n->fw;
  text(fit(sub, W - 12), 6, TOP + 4, TFT_LIGHTGREY);
  int y = TOP + 24;
  if (!n->online) text(n->state.length() ? n->state : String("つながっていません"), 6, y, WARN), y += 18;
  if (n->problem.length()) text(fit(n->problem, W - 12), 6, y, WARN), y += 18;
  String vals;
  for (int k : keysOf(*n)) vals += String(mk::keyAt(k).label) + " " + withUnit(k, n->values[k]) + "  ";
  text(fit(vals, W - 12), 6, y, TFT_WHITE);

  const int  bw = 102, bh = 40, y1 = BOTTOM - 2 * bh - 6, y2 = BOTTOM - bh - 2;
  const auto send = [&](const String& json) {
    if (!n->online) say("いまはつながっていません");
    else master::command(n->id, json);
  };
  if (n->self) {
    if (button(4, y1, 150, bh, "センサーの種類")) go(Screen::Role);
    if (button(166, y2, 150, bh, "もどる")) go(Screen::Members);
    return;
  }
  if (button(4, y1, bw, bh, "光らせる")) send("{\"c\":\"identify\"}");
  if (button(109, y1, bw, bh, "暗く " + String(n->bright))) send("{\"c\":\"bright\",\"v\":" + String(max(0, n->bright - 25)) + "}");
  if (button(214, y1, bw, bh, "明るく")) send("{\"c\":\"bright\",\"v\":" + String(min(100, n->bright + 25)) + "}");
  if (n->outs.indexOf("beep") >= 0) {
    if (button(4, y2, bw, bh, n->quiet ? "音: なし" : "音: あり")) send(String("{\"c\":\"quiet\",\"v\":") + (n->quiet ? "false}" : "true}"));
  } else if (n->role == "scale") {
    if (button(4, y2, bw, bh, "ゼロにする")) send("{\"c\":\"zero\"}");
  } else if (button(4, y2, bw, bh, "センサーの種類")) {
    go(Screen::Role);
  }
  if (button(109, y2, bw, bh, "外す", 0x6000)) {
    const String id = n->id, name = n->name;
    confirm("「" + name + "」をなかまから外しますか？", [id] {
      master::removeMember(id);
      go(Screen::Members);
    });
  }
  if (button(214, y2, bw, bh, "もどる")) go(Screen::Members);
}

static void drawRole(const std::vector<master::NodeView>& ns) {
  const master::NodeView* n = findNode(ns, nodeSel);
  if (!n) return go(Screen::Members);
  header("センサーの種類");
  static const char* ids[] = {"auto", "hall", "mic", "imu", "display"};
  static const char* names[] = {"自動（Groveにさしたもの）", "磁石（ホール）", "音（PDMマイク）", "ゆれ（内蔵）", "画面だけ"};
  std::vector<Row>   rows;
  for (int i = 0; i < 5; ++i) {
    Row r;
    r.title = names[i];
    if (n->want == ids[i]) r.title = "● " + r.title, r.color = ACCENT;
    rows.push_back(r);
  }
  const int i = list(rows, TOP + 2, 38);
  if (i < 0) return;
  if (n->self) {
    config.role = ids[i];
    config.save();
    canvas.fillScreen(BG);
    text("きりかえています…", W / 2, H / 2, TFT_WHITE, middle_center);
    canvas.pushSprite(0, 0);
    delay(300);
    ESP.restart();
  }
  master::command(n->id, String("{\"c\":\"role\",\"role\":\"") + ids[i] + "\"}");
  say("きりかえました（モジュールが起動し直します）");
  go(Screen::Member);
}

static void drawScan() {
  header("なかまをふやす");
  const auto cs = master::candidates();
  if (cs.empty()) {
    text("近くのモジュールをさがしています…", W / 2, 80, TFT_LIGHTGREY, middle_center);
    text("電源が入っているか、たしかめてね", W / 2, 106, DIM, middle_center);
  }
  std::vector<Row> rows;
  for (const auto& c : cs) {
    Row r;
    r.title = c.id.length() ? c.id : c.addr;
    r.sub = ROLES[c.role].label;
    if (c.taken) r.sub += "・ほかの親機とつながっています", r.color = DIM;
    const int bars = c.rssi > -55 ? 4 : c.rssi > -65 ? 3 : c.rssi > -75 ? 2 : 1;
    r.right = String("●●●●").substring(0, bars * 3) + String("○○○○").substring(0, (4 - bars) * 3);
    rows.push_back(r);
  }
  const int i = list(rows, TOP + 24, 47);
  if (!cs.empty()) text("近い順。えらぶと光ります", 8, TOP + 4, DIM);
  if (i >= 0) {
    master::probe(cs[i]);
    go(Screen::Probe);
  }
  if (cs.empty() && button(80, 150, 160, 44, "もどる")) go(Screen::Members);
}

static void drawProbe() {
  header("なかまをふやす");
  const master::Probe p = master::probeState();
  if (p.state == master::Probe::Ready) {
    text("「" + fit(p.name, 200) + "」", W / 2, 60, TFT_WHITE, middle_center, 24);
    text(String(roleLabel(p.role)) + " が光っています", W / 2, 92, TFT_LIGHTGREY, middle_center);
    text("このモジュールを なかまにしますか？", W / 2, 122, TFT_WHITE, middle_center);
    if (button(4, BOTTOM - 54, 150, 50, "ちがう")) {
      master::cancelProbe();
      go(Screen::Scan);
    }
    if (button(166, BOTTOM - 54, 150, 50, "なかまにする", ACCENT)) {
      master::acceptProbe();
      say("なかまにしました");
      go(Screen::Members);
    }
  } else if (p.state == master::Probe::Failed) {
    text("つなげませんでした", W / 2, 70, WARN, middle_center, 24);
    text(fit(p.err, W - 20), W / 2, 106, TFT_LIGHTGREY, middle_center);
    if (button(80, 150, 160, 44, "もどる")) go(Screen::Scan);
  } else {
    text("つないでいます…", W / 2, 80, TFT_WHITE, middle_center, 24);
    text("はじめてのモジュールは少し時間がかかります", W / 2, 116, DIM, middle_center);
    if (button(80, 150, 160, 44, "やめる")) {
      master::cancelProbe();
      go(Screen::Scan);
    }
  }
}

// ---- せってい ---------------------------------------------------------
static void drawSettings() {
  header("せってい");
  text("画面の明るさ", 8, TOP + 14, TFT_LIGHTGREY);
  if (button(150, TOP + 4, 50, 36, "－")) config.bright = max(0, config.bright - 10), config.save(), outputs::applyBrightness();
  text(String(config.bright), 228, TOP + 22, TFT_WHITE, middle_center);
  if (button(256, TOP + 4, 50, 36, "＋")) config.bright = min(100, config.bright + 10), config.save(), outputs::applyBrightness();
  text("お知らせの音", 8, TOP + 56, TFT_LIGHTGREY);
  if (button(150, TOP + 46, 156, 36, config.quiet ? "鳴らさない" : "鳴らす")) {
    config.quiet = !config.quiet;
    config.save();
    if (!config.quiet) beep(1760, 100);
  }
  if (button(4, TOP + 92, 154, 40, "つなぎ方をぜんぶ消す"))
    confirm("つなぎ方をぜんぶ消しますか？", [] { master::clearLinks(); go(Screen::Settings); });
  if (button(162, TOP + 92, 154, 40, "なかまをぜんぶ外す"))
    confirm("なかまをぜんぶ外しますか？", [] { master::removeAll(); go(Screen::Settings); });
  if (button(4, TOP + 138, 312, 40, "Wi-Fi・サーバーのモードにする"))
    confirm("Wi-Fi・サーバーのモードにして起動し直しますか？", [] {
      config.mode = "wifi";
      config.save();
      ESP.restart();
    });
  text(fit(deviceId + "  ver " + FW_VERSION + "  親機モード", W - 12), 6, BOTTOM - 16, DIM);
}

static void drawConfirm() {
  header("かくにん");
  text(fit(confirmText, W - 16), W / 2, 90, TFT_WHITE, middle_center);
  if (button(4, BOTTOM - 54, 150, 50, "やめる")) go(confirmBack);
  if (button(166, BOTTOM - 54, 150, 50, "はい", 0x6000)) {
    auto f = confirmDo;
    go(confirmBack);
    if (f) f();
  }
}

// ---- まとめ -----------------------------------------------------------
static bool makeCanvas() {
  if (ready) return true;
  canvas.setColorDepth(16);
  canvas.setPsram(true);
  ready = canvas.createSprite(W, H);
  return ready;
}

void begin() {
  makeCanvas();
  if (M5.Speaker.isEnabled()) M5.Speaker.setVolume(120);
  outputs::applyBrightness();
}

// 1画面ぶん描く。かかった時間を ms[0]=値を集める ms[1]=描く ms[2]=画面に送る に入れる
static void render(uint32_t now, uint32_t* ms = nullptr) {
  uint32_t t0 = micros();
  const auto ns = master::nodes();
  const auto ls = master::links();
  bool       alert = false;
  for (const auto& l : ls) alert |= l.item.alert;
  if (alert && !wasAlert) beep(2000, 300);
  wasAlert = alert;

  uint32_t t1 = micros();
  canvas.fillScreen(BG);
  switch (screen) {
    case Screen::Home: drawHome(ls, alert); break;
    case Screen::Link: drawLink(ls); break;
    case Screen::Alert: drawAlert(ls); break;
    case Screen::NewOp: drawNewOp(); break;
    case Screen::NewA: drawSources(ns, false); break;
    case Screen::NewB: drawSources(ns, true); break;
    case Screen::NewTarget: drawTarget(ns); break;
    case Screen::Members: drawMembers(ns); break;
    case Screen::Member: drawMember(ns); break;
    case Screen::Role: drawRole(ns); break;
    case Screen::Scan: drawScan(); break;
    case Screen::Probe: drawProbe(); break;
    case Screen::Settings: drawSettings(); break;
    case Screen::Confirm: drawConfirm(); break;
  }
  if ((int32_t)(toastUntil - now) > 0) {
    jp(16);
    const int tw = min(W - 16, (int)canvas.textWidth(toast) + 24);
    canvas.fillRoundRect((W - tw) / 2, BOTTOM - 36, tw, 30, 8, 0x0230);
    text(fit(toast, tw - 16), W / 2, BOTTOM - 21, TFT_WHITE, middle_center);
  }
  footer();
  tapX = tapY = -1;
  uint32_t t2 = micros();
  canvas.pushSprite(0, 0);
  if (ms) ms[0] = (t1 - t0) / 1000, ms[1] = (t2 - t1) / 1000, ms[2] = (micros() - t2) / 1000;
}

void tick() {
  static uint32_t last = 0;
  const auto      t = M5.Touch.getDetail();
  if (t.wasClicked() && t.y < BOTTOM) tapX = t.x, tapY = t.y;
  // 画面の下の3つのボタン
  if (M5.BtnA.wasClicked()) go(Screen::Home), beep(1200, 20);
  if (M5.BtnB.wasClicked()) go(Screen::Members), beep(1200, 20);
  if (M5.BtnC.wasClicked()) go(Screen::Settings), beep(1200, 20);
  const uint32_t now = millis();
  if (tapX < 0 && now - last < 120) return;
  last = now;
  if (tapX >= 0) beep(1200, 15);

  render(now);
}

void bench() {
  static const struct {
    Screen      s;
    const char* name;
  } LIST[] = {{Screen::Home, "home"},       {Screen::Link, "link"},       {Screen::NewOp, "newOp"},
              {Screen::NewA, "newA"},       {Screen::NewTarget, "target"}, {Screen::Members, "members"},
              {Screen::Member, "member"},   {Screen::Scan, "scan"},       {Screen::Settings, "settings"}};
  const Screen saved = screen;
  const auto   ns = master::nodes();
  if (!ns.empty()) nodeSel = ns.back().id;
  draft = {};
  for (const auto& e : LIST) {
    uint32_t worst[3] = {0, 0, 0};
    for (int i = 0; i < 3; ++i) {
      screen = e.s;
      linkSel = 0;
      uint32_t ms[3];
      render(millis(), ms);
      for (int k = 0; k < 3; ++k) worst[k] = max(worst[k], ms[k]);
    }
    Serial.printf("ui: %-9s data %3u ms  draw %3u ms  push %3u ms\n", e.name, (unsigned)worst[0], (unsigned)worst[1],
                  (unsigned)worst[2]);
  }
  go(saved);
}

String chooseMode(bool cancelable) {
  if (!makeCanvas()) return "wifi";
  for (;;) {
    M5.update();
    const auto t = M5.Touch.getDetail();
    if (t.wasClicked()) tapX = t.x, tapY = t.y;
    canvas.fillScreen(BG);
    text("どちらで使いますか？", W / 2, 18, TFT_WHITE, middle_center, 24);
    String pick;
    if (button(8, 40, W - 16, 78, "", 0x0210)) pick = "master";
    text("Bluetoothの親機", 20, 50, TFT_WHITE, top_left, 24);
    text("Wi-Fiなし。この画面でモジュールをまとめる", 20, 80, TFT_LIGHTGREY);
    text("（授業・Wi-Fiがない場所に）", 20, 98, DIM);
    if (button(8, 126, W - 16, 78, "", PANEL)) pick = "wifi";
    text("Wi-Fi・サーバー", 20, 136, TFT_WHITE, top_left, 24);
    text("Macや公開サーバーにつなぐ。スマホで見る、", 20, 166, TFT_LIGHTGREY);
    text("記録をCSVで保存する", 20, 184, TFT_LIGHTGREY);
    if (cancelable && button(W - 100, 210, 92, 28, "もどる")) pick = "-";
    else if (!cancelable) text("あとで変えるときは 右下のボタンを2秒長押し", W / 2, 224, DIM, middle_center);
    tapX = tapY = -1;
    canvas.pushSprite(0, 0);
    if (pick.length()) return pick == "-" ? "" : pick;
    delay(20);
  }
}

}  // namespace ui
