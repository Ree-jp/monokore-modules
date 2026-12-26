#include "master.h"

#include <ArduinoJson.h>
#include <NimBLEDevice.h>
#include <Preferences.h>

#include <deque>

#include "sensors.h"

namespace master {

// firmware/src/link.cpp・server/public/ble.js と同じ番号
static const NimBLEUUID SERVICE("6d6f6e6f-6b6f-7265-8000-000000000001");
static const NimBLEUUID CH_INFO("6d6f6e6f-6b6f-7265-8000-000000000002");
static const NimBLEUUID CH_DATA("6d6f6e6f-6b6f-7265-8000-000000000003");
static const NimBLEUUID CH_CMD("6d6f6e6f-6b6f-7265-8000-000000000004");

static constexpr uint32_t STALE_MS = 6000;  // これより古い値は使わない(サーバーと同じ)
static constexpr const char* NS = "mono-master";

struct Value {
  float    v = NAN;
  uint32_t at = 0;
};

// なかまのモジュール1台(「さがす」でためしにつないでいるものも)
struct Member {
  NimBLEAddress               addr;
  String                      id, name;
  NimBLEClient*               client = nullptr;
  NimBLERemoteCharacteristic* cmd = nullptr;
  bool                        online = false;
  uint32_t                    seenAt = 0, retryAt = 0;
  uint8_t                     fails = 0;
  int8_t                      rssi = -127;
  String                      board, role = "none", want, outs, problem, fw, state = "さがしています";
  uint8_t                     bright = 50;
  bool                        quiet = false;
  Value                       values[KEY_COUNT];
  String                      sent;  // 最後に送った表示
  uint32_t                    sentAt = 0;
  volatile int                ack = 0;  // 1=OK -1=ことわられた 0=まだ
  String                      ackErr;
};

struct Action {
  enum Kind { Probe, Accept, Cancel, Remove, RemoveAll, Command } kind;
  String a, b;
};

static SemaphoreHandle_t   mu;
static std::vector<Member*> members;
static Member*             probing = nullptr;
static Probe               probeView;
static std::vector<mk::Link> rules;
static bool                autoDone = false;
static Value               selfValues[KEY_COUNT];
static String              selfRole = "none";
static std::deque<Action>  actions;
static std::vector<Candidate> seen;  // 最近見えたモジュール
static std::vector<uint32_t>  seenAt;
static bool                scanWanted = false;
static std::vector<String> zeroRequests;  // ボタン長押しでゼロあわせしたい表示モジュール

struct Lock {
  Lock() { xSemaphoreTakeRecursive(mu, portMAX_DELAY); }
  ~Lock() { xSemaphoreGiveRecursive(mu); }
};

// ---- 保存 -------------------------------------------------------------
static void saveMembers() {
  JsonDocument d;
  d.to<JsonArray>();
  for (const Member* m : members) {
    JsonArray a = d.add<JsonArray>();
    a.add(m->addr.toString().c_str());
    a.add(m->addr.getType());
    a.add(m->id);
    a.add(m->name);
  }
  String s;
  serializeJson(d, s);
  Preferences p;
  p.begin(NS, false);
  p.putString("members", s);
  p.end();
}

static void saveLinks() {
  JsonDocument d;
  JsonArray    list = d["links"].to<JsonArray>();
  for (const mk::Link& l : rules) {
    JsonObject o = list.add<JsonObject>();
    o["id"] = l.id.c_str();
    o["op"] = mk::opInfo(l.op).code;
    o["a"]["node"] = l.a.node.c_str();
    o["a"]["key"] = mk::keyAt(l.a.key).key;
    if (mk::opInfo(l.op).two) {
      o["b"]["node"] = l.b.node.c_str();
      o["b"]["key"] = mk::keyAt(l.b.key).key;
    }
    o["target"] = l.target.c_str();
    o["offset"] = l.offset;
    o["lo"] = l.lo;
    o["hi"] = l.hi;
    if (l.cmp) {
      o["alert"]["cmp"] = String(l.cmp);
      o["alert"]["v"] = l.alertV;
    }
  }
  d["auto"] = autoDone;
  String s;
  serializeJson(d, s);
  Preferences p;
  p.begin(NS, false);
  p.putBytes("links", s.c_str(), s.length());
  p.end();
}

static void load() {
  Preferences p;
  p.begin(NS, true);
  const String ms = p.getString("members", "[]");
  String       ls;
  const size_t n = p.getBytesLength("links");
  if (n) {
    std::vector<char> buf(n + 1, 0);
    p.getBytes("links", buf.data(), n);
    ls = buf.data();
  }
  p.end();

  JsonDocument d;
  if (!deserializeJson(d, ms))
    for (JsonArrayConst a : d.as<JsonArrayConst>()) {
      if (members.size() >= MAX_MEMBERS) break;
      auto* m = new Member;
      m->addr = NimBLEAddress(std::string(a[0] | ""), a[1] | 0);
      m->id = a[2] | "";
      m->name = a[3] | "";
      members.push_back(m);
    }
  if (ls.length() && !deserializeJson(d, ls)) {
    autoDone = d["auto"] | false;
    for (JsonObjectConst o : d["links"].as<JsonArrayConst>()) {
      mk::Link l;
      l.id = o["id"] | "";
      l.op = (uint8_t)max(0, mk::opIndex(o["op"] | "a"));
      l.a = {o["a"]["node"] | "", mk::keyIndex(o["a"]["key"] | "")};
      if (o["b"].is<JsonObjectConst>()) l.b = {o["b"]["node"] | "", mk::keyIndex(o["b"]["key"] | "")};
      l.target = o["target"] | "";
      mk::defaultRange(l);
      l.offset = o["offset"] | 0.0f;
      l.lo = o["lo"] | l.lo;
      l.hi = o["hi"] | l.hi;
      l.cmp = (o["alert"]["cmp"] | "")[0];
      l.alertV = o["alert"]["v"] | 0.0f;
      if (!mk::checkLink(l) && rules.size() < MAX_LINKS) rules.push_back(l);
    }
  }
}

// ---- 値 ---------------------------------------------------------------
static Member* findMember(const String& id) {
  for (Member* m : members)
    if (m->id == id) return m;
  return nullptr;
}

static float fresh(const Value& v, uint32_t now) { return now - v.at > STALE_MS ? NAN : v.v; }

static float lookup(const mk::Source& s) {
  if (s.key < 0 || s.key >= (int)KEY_COUNT) return NAN;
  const uint32_t now = millis();
  if (s.node == deviceId.c_str()) return fresh(selfValues[s.key], now);
  const Member* m = findMember(s.node.c_str());
  return m && m->online ? fresh(m->values[s.key], now) : NAN;
}

static void putValues(Value* dst, JsonObjectConst v) {
  const uint32_t now = millis();
  for (JsonPairConst kv : v) {
    const int k = mk::keyIndex(kv.key().c_str());
    if (k < 0) continue;
    dst[k].v = kv.value().is<float>() ? kv.value().as<float>() : NAN;
    dst[k].at = now;
  }
}

static void putHello(Member* m, JsonObjectConst d) {
  const String id = d["id"] | "";
  if (id.length()) {
    if (m->id.length() && m->id != id) Serial.printf("master: %s changed id to %s\n", m->id.c_str(), id.c_str());
    m->id = id;
  }
  m->name = d["name"] | m->name;
  m->board = d["board"] | "";
  const String role = d["role"] | "none";
  if (role != m->role)
    for (Value& v : m->values) v = {};  // 役割が変わったら古い値は使わない
  m->role = role;
  m->want = d["want"] | "";
  m->outs = d["outs"] | "";
  m->problem = d["problem"] | "";
  m->fw = d["fw"] | "";
  m->bright = d["bright"] | 50;
  m->quiet = d["quiet"] | false;
}

// モジュールから届いた通知(Bluetoothのタスクで呼ばれる)
static void onNotify(Member* m, const uint8_t* data, size_t len) {
  JsonDocument d;
  if (deserializeJson(d, (const char*)data, len)) return;
  const String t = d["t"] | "";
  Lock         lock;
  if (t == "data") {
    putValues(m->values, d["v"].as<JsonObjectConst>());
  } else if (t == "hello") {
    putHello(m, d.as<JsonObjectConst>());
  } else if (t == "ack") {
    m->ackErr = d["err"] | "";
    m->ack = (d["ok"] | false) ? 1 : -1;
  } else if (t == "event" && d["e"] == "hold") {
    zeroRequests.push_back(m->id);
  }
}

void feedSelf(const Reading* r, size_t n) {
  Lock           lock;
  const uint32_t now = millis();
  for (size_t i = 0; i < n; ++i) {
    const int k = mk::keyIndex(r[i].key);
    if (k >= 0) selfValues[k] = {r[i].value, now};
  }
  const String role = sensors::role();
  if (role != selfRole)
    for (Value& v : selfValues) v = {};
  selfRole = role;
}

// ---- Bluetooth --------------------------------------------------------
class ClientEvents : public NimBLEClientCallbacks {
  void onDisconnect(NimBLEClient* c, int reason) override {
    Lock lock;
    std::vector<Member*> all = members;
    if (probing) all.push_back(probing);
    for (Member* m : all)
      if (m->client == c && m->online) {
        m->online = false;
        m->state = "切れました";
        m->retryAt = millis() + 1000;
        Serial.printf("master: lost %s (%d)\n", m->name.c_str(), reason);
      }
  }
} clientEvents;

class ScanEvents : public NimBLEScanCallbacks {
  void onResult(const NimBLEAdvertisedDevice* dev) override {
    if (!dev->isAdvertisingService(SERVICE)) return;
    Candidate c;
    c.addr = dev->getAddress().toString().c_str();
    c.addrType = dev->getAddress().getType();
    c.rssi = dev->getRSSI();
    for (uint8_t i = 0; i < dev->getManufacturerDataCount(); ++i) {
      const std::string m = dev->getManufacturerData(i);
      if (m.size() >= 6 && (uint8_t)m[0] == 0xFF && (uint8_t)m[1] == 0xFF && m[2] == ADV_MAGIC) {
        c.role = (uint8_t)m[4] < ROLE_COUNT ? (uint8_t)m[4] : 0;
        c.taken = m[5] & ADV_HAS_MASTER;
      }
    }
    if (dev->haveName()) c.id = dev->getName().c_str();
    Lock           lock;
    const uint32_t now = millis();
    for (Member* m : members)
      if (m->addr == dev->getAddress()) {
        m->seenAt = now;
        m->rssi = c.rssi;
      }
    for (size_t i = 0; i < seen.size(); ++i)
      if (seen[i].addr == c.addr) {
        if (c.id.isEmpty()) c.id = seen[i].id;  // 名前は返事(スキャン応答)にだけ入っている
        seen[i] = c;
        seenAt[i] = now;
        return;
      }
    if (seen.size() >= 40) return;
    seen.push_back(c);
    seenAt.push_back(now);
  }
} scanEvents;

static void stopScan() {
  NimBLEScan* s = NimBLEDevice::getScan();
  if (s->isScanning()) s->stop();
}

// 返事(ack)を待つ。ack は通知で届く
static int waitAck(Member* m, uint32_t ms) {
  for (uint32_t t0 = millis(); millis() - t0 < ms; vTaskDelay(pdMS_TO_TICKS(20)))
    if (m->ack) return m->ack;
  return 0;
}

static bool sendTo(Member* m, const String& json, bool response) {
  NimBLERemoteCharacteristic* c;
  {
    Lock lock;
    if (!m->online || !m->cmd) return false;
    c = m->cmd;
  }
  // 返事なしで送れるのは1回の大きさ(MTU)まで
  if (!response && json.length() + 3 > m->client->getMTU()) response = true;
  return c->writeValue((const uint8_t*)json.c_str(), json.length(), response);
}

// つないで、親機だと名のる。失敗したら理由を m->state に入れる(このタスクだけが呼ぶ)
static bool connect(Member* m) {
  stopScan();
  auto fail = [&](const char* why) {
    Lock lock;
    m->state = why;
    m->fails = min(m->fails + 1, 10);
    m->retryAt = millis() + 1000u * min(30, 2 * m->fails);
    Serial.printf("master: %s: %s\n", m->addr.toString().c_str(), why);
    if (m->client && m->client->isConnected()) m->client->disconnect();
    return false;
  };
  {
    Lock lock;
    m->state = "つないでいます";
  }
  if (!m->client) {
    m->client = NimBLEDevice::createClient(m->addr);
    if (!m->client) return fail("これ以上つなげません");
    m->client->setClientCallbacks(&clientEvents, false);
    m->client->setConnectTimeout(4000);
    m->client->setConnectionParams(24, 48, 0, 400);  // 30〜60ms ごと。4秒とぎれたら切れたとみなす
  }
  if (!m->client->connect(m->addr, true, false, true)) return fail("つながりませんでした");
  if (!m->client->secureConnection()) {
    // 相手が書き直されてペアリングを忘れていると失敗する。こちらも忘れて、次はペアリングからやり直す
    NimBLEDevice::deleteBond(m->addr);
    return fail("ペアリングできませんでした");
  }
  NimBLERemoteService* svc = m->client->getService(SERVICE);
  if (!svc) return fail("モジュールではありません");
  NimBLERemoteCharacteristic *info = svc->getCharacteristic(CH_INFO), *data = svc->getCharacteristic(CH_DATA),
                             *cmd = svc->getCharacteristic(CH_CMD);
  if (!info || !data || !cmd) return fail("ファームが古いかもしれません");
  if (!data->subscribe(true, [m](NimBLERemoteCharacteristic*, uint8_t* p, size_t n, bool) { onNotify(m, p, n); }))
    return fail("通知を受けられません");
  {
    JsonDocument d;
    const NimBLEAttValue v = info->readValue();
    if (!deserializeJson(d, (const char*)v.data(), v.length())) {
      Lock lock;
      putHello(m, d.as<JsonObjectConst>());
    }
  }
  m->ack = 0;
  {
    Lock lock;
    m->cmd = cmd;
    m->online = true;  // 名のるまでの間だけ。ことわられたらすぐ切る
  }
  JsonDocument hi;
  hi["c"] = "master";
  hi["name"] = config.name;
  String s;
  serializeJson(hi, s);
  if (!cmd->writeValue((const uint8_t*)s.c_str(), s.length(), true) || waitAck(m, 3000) != 1) {
    Lock        lock;
    // 古いファームは "master" を知らない。ほかの親機がいるときは、その名前が返ってくる
    const String why = m->ack == 0                         ? String("返事がありません")
                       : m->ackErr.startsWith("知らない命令") ? String("ファームが古いので書きこみ直してください")
                                                              : m->ackErr;
    m->online = false;
    m->cmd = nullptr;
    fail(why.c_str());
    if (m->ack < 0) m->retryAt = millis() + 15000;
    return false;
  }
  Lock lock;
  m->fails = 0;
  m->state = "";
  m->sent = "";
  Serial.printf("master: connected %s (%s)\n", m->name.c_str(), m->id.c_str());
  return true;
}

static void dropClient(Member* m) {
  if (m->client) NimBLEDevice::deleteClient(m->client);  // つながっていれば切ってから消す
  Lock lock;
  m->client = nullptr;
  m->cmd = nullptr;
  m->online = false;
}

// ---- つなぎ方の計算と送信 ---------------------------------------------
static String newId() {
  char b[9];
  snprintf(b, sizeof(b), "%08lx", (unsigned long)esp_random());
  return b;
}

// 温湿度が2つそろったら「おんどの差」「しつどの差」を作る(サーバーと同じ。消したら復活しない)
static void autoLink() {
  if (autoDone || !rules.empty()) return;
  std::vector<String> env;
  if (selfRole == "env") env.push_back(deviceId);
  String seg;
  for (const Member* m : members) {
    if (!m->online) continue;
    if (m->role == "env") env.push_back(m->id);
    if (m->role == "seg" && seg.isEmpty()) seg = m->id;
  }
  if (env.size() < 2) return;
  std::sort(env.begin(), env.end());
  for (const char* key : {"temp", "hum"}) {
    mk::Link l;
    l.id = newId().c_str();
    l.op = mk::OP_SUB;
    l.a = {env[0].c_str(), mk::keyIndex(key)};
    l.b = {env[1].c_str(), mk::keyIndex(key)};
    l.target = (seg.length() ? seg : deviceId).c_str();
    mk::defaultRange(l);
    rules.push_back(l);
  }
  autoDone = true;
  saveLinks();
  Serial.println("master: auto link");
}

static String showJson(const String& target) {
  JsonDocument d;
  d["c"] = "show";
  JsonArray items = d["items"].to<JsonArray>();
  for (const mk::Link& l : rules) {
    if (l.target != target.c_str() || items.size() >= 5) continue;
    const mk::LinkItem it = mk::linkItem(l, lookup);
    JsonObject         o = items.add<JsonObject>();
    if (isnan(it.v)) o["v"] = nullptr;
    else o["v"] = serialized(String(it.v, 3));
    if (isnan(it.p)) o["p"] = nullptr;
    else o["p"] = serialized(String(it.p, 3));
    o["l"] = it.label.c_str();
    o["u"] = it.unit;
    o["s"] = it.seg ? String(it.seg) : String("");
    o["d"] = it.dec;
    o["a"] = it.alert;
  }
  String s;
  serializeJson(d, s);
  return s;
}

static void zeroFor(const String& target) {  // その表示モジュールに出している値をぜんぶゼロあわせ
  bool any = false;
  for (mk::Link& l : rules) {
    if (l.target != target.c_str()) continue;
    const float raw = mk::rawValue(l, lookup);
    if (isnan(raw)) continue;
    l.offset = raw;
    any = true;
  }
  if (any) saveLinks();
}

static void sendShows() {
  std::vector<std::pair<Member*, String>> out;
  {
    Lock           lock;
    const uint32_t now = millis();
    for (const String& id : zeroRequests) zeroFor(id);
    zeroRequests.clear();
    autoLink();
    for (Member* m : members) {
      if (!m->online || !m->cmd || m->id.isEmpty()) continue;
      const String msg = showJson(m->id);
      // 変わったときと、3秒ごと(モジュールは10秒届かないと「--」にする)
      if (msg == m->sent && now - m->sentAt < 3000) continue;
      if (msg == m->sent && msg.indexOf("[]") >= 0) continue;  // 何も出さないなら、くり返さない
      m->sent = msg;
      m->sentAt = now;
      out.emplace_back(m, msg);
    }
  }
  for (auto& [m, msg] : out) sendTo(m, msg, false);
}

// ---- 命令 -------------------------------------------------------------
static void run(const Action& a) {
  switch (a.kind) {
    case Action::Probe: {
      if (probing) {
        dropClient(probing);
        delete probing;
        probing = nullptr;
      }
      auto* m = new Member;
      m->addr = NimBLEAddress(std::string(a.a.c_str()), (uint8_t)a.b.toInt());
      {
        Lock lock;
        probing = m;
        probeView = {};
        probeView.state = Probe::Connecting;
        probeView.addr = a.a;
      }
      const bool ok = connect(m);
      if (ok) sendTo(m, "{\"c\":\"identify\"}", true);
      Lock lock;
      if (probing != m) break;  // 待っている間にやめた
      probeView.state = ok ? Probe::Ready : Probe::Failed;
      probeView.id = m->id, probeView.name = m->name, probeView.role = m->role, probeView.err = m->state;
      if (!ok) {
        dropClient(m);
        delete m;
        probing = nullptr;
      }
      break;
    }
    case Action::Accept: {
      Lock lock;
      if (!probing || probeView.state != Probe::Ready) break;
      if (Member* old = findMember(probing->id)) {  // 同じものを入れなおした
        dropClient(old);
        members.erase(std::find(members.begin(), members.end(), old));
        delete old;
      }
      if (members.size() < MAX_MEMBERS) {
        probing->seenAt = millis();
        members.push_back(probing);
        saveMembers();
      } else {
        dropClient(probing);
        delete probing;
      }
      probing = nullptr;
      probeView = {};
      break;
    }
    case Action::Cancel:
      if (probing) {
        Member* m = probing;
        {
          Lock lock;
          probing = nullptr;
          probeView = {};
        }
        dropClient(m);
        delete m;
      }
      break;
    case Action::Remove:
    case Action::RemoveAll: {
      std::vector<Member*> gone;
      {
        Lock lock;
        for (auto it = members.begin(); it != members.end();)
          if (a.kind == Action::RemoveAll || (*it)->id == a.a) gone.push_back(*it), it = members.erase(it);
          else ++it;
        saveMembers();
      }
      for (Member* m : gone) {
        dropClient(m);
        NimBLEDevice::deleteBond(m->addr);
        delete m;
      }
      break;
    }
    case Action::Command: {
      Member* m;
      {
        Lock lock;
        m = findMember(a.a);
      }
      if (m) sendTo(m, a.b, true);
      break;
    }
  }
}

static void task(void*) {
  NimBLEScan* scan = NimBLEDevice::getScan();
  uint32_t    lastShow = 0;
  for (;;) {
    for (;;) {
      Action a;
      {
        Lock lock;
        if (actions.empty()) break;
        a = actions.front();
        actions.pop_front();
      }
      run(a);
    }

    // 見えている、つながっていないなかまに1台ずつつなぐ
    Member*        next = nullptr;
    bool           offline = false;
    const uint32_t now = millis();
    {
      Lock lock;
      for (Member* m : members) {
        if (m->online) continue;
        offline = true;
        if (!next && m->seenAt && now - m->seenAt < 3000 && (int32_t)(now - m->retryAt) >= 0) next = m;
        if (now - m->seenAt > 10000 && now > 10000) m->state = "見つかりません";
      }
      for (size_t i = 0; i < seen.size();)  // 見えなくなったものは一覧から消す
        if (now - seenAt[i] > 8000) seen.erase(seen.begin() + i), seenAt.erase(seenAt.begin() + i);
        else ++i;
    }
    if (next) connect(next);

    const bool want = scanWanted || offline;
    if (want && !scan->isScanning()) scan->start(0, false, false);
    else if (!want && scan->isScanning()) scan->stop();

    if (millis() - lastShow >= 200) {
      lastShow = millis();
      sendShows();
    }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

static void push(Action a) {
  Lock lock;
  actions.push_back(std::move(a));
}

void begin() {
  mu = xSemaphoreCreateRecursiveMutex();
  load();
  NimBLEDevice::init((deviceId + "-oya").c_str());
  NimBLEDevice::setMTU(517);
  NimBLEDevice::setSecurityAuth(true, false, true);  // ペアリングを覚える / 番号の入力なし / 新しい方式
  NimBLEScan* scan = NimBLEDevice::getScan();
  scan->setScanCallbacks(&scanEvents, true);  // 電波の強さを更新し続けたいので、同じ相手も毎回知らせる
  scan->setActiveScan(true);                  // 名前はスキャン応答に入っている
  scan->setDuplicateFilter(false);
  scan->setMaxResults(0);                     // 結果はためない(コールバックで受ける)
  scan->setInterval(100);
  scan->setWindow(40);                        // つないでいるモジュールとの通信の時間を残す
  xTaskCreatePinnedToCore(task, "master", 8192, nullptr, 2, nullptr, 0);
  Serial.printf("master: %u members, %u links\n", (unsigned)members.size(), (unsigned)rules.size());
}

// ---- 画面から使うもの -------------------------------------------------
std::vector<NodeView> nodes() {
  Lock                  lock;
  const uint32_t        now = millis();
  std::vector<NodeView> out;
  NodeView              me;
  me.id = deviceId, me.name = config.name, me.board = boardName, me.role = selfRole, me.want = config.role;
  me.outs = "lcd", me.fw = FW_VERSION, me.bright = config.bright, me.quiet = config.quiet;
  me.online = me.self = true;
  me.problem = sensors::problem();
  for (size_t k = 0; k < KEY_COUNT; ++k) me.values[k] = fresh(selfValues[k], now);
  out.push_back(me);
  for (const Member* m : members) {
    NodeView v;
    v.id = m->id, v.name = m->name.length() ? m->name : m->id, v.board = m->board, v.role = m->role;
    v.want = m->want, v.outs = m->outs, v.problem = m->problem, v.fw = m->fw, v.state = m->state;
    v.bright = m->bright, v.quiet = m->quiet, v.online = m->online, v.rssi = m->rssi;
    for (size_t k = 0; k < KEY_COUNT; ++k) v.values[k] = m->online ? fresh(m->values[k], now) : NAN;
    out.push_back(v);
  }
  return out;
}

std::vector<LinkView> links() {
  Lock                  lock;
  std::vector<LinkView> out;
  for (const mk::Link& l : rules) out.push_back({l, mk::linkItem(l, lookup)});
  return out;
}

std::vector<Candidate> candidates() {
  Lock                   lock;
  std::vector<Candidate> out;
  for (const Candidate& c : seen) {
    bool mine = false;
    for (const Member* m : members) mine |= c.addr == m->addr.toString().c_str();
    if (probing) mine |= c.addr == probing->addr.toString().c_str();
    if (!mine) out.push_back(c);
  }
  std::sort(out.begin(), out.end(), [](const Candidate& a, const Candidate& b) { return a.rssi > b.rssi; });
  return out;
}

String nodeName(const String& id) {
  if (id == deviceId) return "この親機";
  Lock          lock;
  const Member* m = findMember(id);
  return m ? (m->name.length() ? m->name : m->id) : id;
}

size_t memberCount() {
  Lock lock;
  return members.size();
}

size_t onlineCount() {
  Lock   lock;
  size_t n = 0;
  for (const Member* m : members) n += m->online;
  return n;
}

String addLink(mk::Link l) {
  if (const char* err = mk::checkLink(l)) return err;
  Lock lock;
  if (rules.size() >= MAX_LINKS) return "つなぎ方は16個までです";
  l.id = newId().c_str();
  mk::defaultRange(l);
  rules.push_back(l);
  autoDone = true;
  saveLinks();
  return "";
}

void delLink(size_t i) {
  Lock lock;
  if (i >= rules.size()) return;
  rules.erase(rules.begin() + i);
  saveLinks();
}

String zeroLink(size_t i) {
  Lock lock;
  if (i >= rules.size()) return "";
  const float raw = mk::rawValue(rules[i], lookup);
  if (isnan(raw)) return "いまは値がないので、ゼロあわせできません";
  rules[i].offset = raw;
  saveLinks();
  return "";
}

void unzeroLink(size_t i) {
  Lock lock;
  if (i >= rules.size()) return;
  rules[i].offset = 0;
  saveLinks();
}

void swapLink(size_t i) {
  Lock lock;
  if (i >= rules.size() || !mk::opInfo(rules[i].op).two) return;
  mk::Link& l = rules[i];
  std::swap(l.a, l.b);
  if (mk::isDiff(l.op)) l.offset = -l.offset;
  saveLinks();
}

void setAlert(size_t i, char cmp, float v) {
  Lock lock;
  if (i >= rules.size()) return;
  rules[i].cmp = cmp;
  rules[i].alertV = v;
  saveLinks();
}

void clearLinks() {
  Lock lock;
  rules.clear();
  autoDone = true;
  saveLinks();
}

void wantScan(bool on) {
  Lock lock;
  scanWanted = on;
}

void probe(const Candidate& c) { push({Action::Probe, c.addr, String(c.addrType)}); }

Probe probeState() {
  Lock lock;
  return probeView;
}

void acceptProbe() { push({Action::Accept, "", ""}); }
void cancelProbe() {
  {
    Lock lock;
    probeView = {};
  }
  push({Action::Cancel, "", ""});
}
void removeMember(const String& id) { push({Action::Remove, id, ""}); }
void removeAll() { push({Action::RemoveAll, "", ""}); }
void command(const String& id, const String& json) { push({Action::Command, id, json}); }

}  // namespace master
