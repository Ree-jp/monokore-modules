// 本体に保存する設定と、画面に出す項目の型
#pragma once
#include <Arduino.h>

#include <vector>

constexpr const char* FW_VERSION = "1.3.0";
constexpr uint16_t    BEACON_PORT = 8788;  // サーバーが「ここにいるよ」と知らせてくるUDPポート

constexpr size_t MAX_NETWORKS = 8, MAX_CERTS = 8;

// モジュールの役割。Bluetoothの広告では番号で伝える(順番を変えないこと)。名前は server/public/meta.js の ROLES と同じ
struct RoleInfo {
  const char* name;
  const char* label;
};
inline constexpr RoleInfo ROLES[] = {
    {"none", "センサーなし"}, {"env", "温湿度・気圧"}, {"tof", "距離"},     {"tmos", "人感"},
    {"light", "明るさ"},      {"scale", "重さ"},       {"hall", "磁石"},    {"mic", "音"},
    {"imu", "ゆれ（内蔵）"},  {"seg", "7セグ表示"},    {"display", "画面だけ"},
};
inline constexpr size_t ROLE_COUNT = sizeof(ROLES) / sizeof(ROLES[0]);
inline int roleIndex(const char* name) {
  for (size_t i = 0; i < ROLE_COUNT; ++i)
    if (!strcmp(ROLES[i].name, name)) return (int)i;
  return 0;
}
// Bluetoothの広告に入れる印。会社番号 0xFFFF(試作用) + 'm' + 版
constexpr uint8_t ADV_MAGIC = 'm', ADV_VERSION = 1;
constexpr uint8_t ADV_HAS_MASTER = 1;  // 親機とつながっている

// 覚えているWi-Fi 1つ分
struct WifiNet {
  String ssid, pass;
  String user, anon;          // 大学のWi-Fi用。user が空ならふつうのWi-Fi。anon は外から見えるID(空なら user)
  String eap = "peap";        // peap / ttls
  std::vector<String> certs;  // 信頼した証明書のSHA-256。古い順

  bool uni() const { return user.length() > 0; }
};

struct Config {
  String  name;    // 表示名(日本語OK)
  std::vector<WifiNet> nets;
  String  host;    // 空なら自動でさがす。"192.168.1.5:8787" や "https://example.com" のように固定もできる
  String  key;     // 公開サーバーの合言葉
  String  role;    // auto / hall / mic / imu / display
  uint8_t bright;  // 明るさ 0〜100
  bool    quiet;   // 音を鳴らさない
  String  mode;    // Core2だけ: "" (まだ決めていない) / "wifi" / "master"(Bluetoothの親機)

  void load();
  void save() const;
  bool saveNets() const;
};

extern Config config;
extern String deviceId;   // mono-a1b2c3
extern String boardName;  // NanoC6 など

// センサーが読んだ1つの値
struct Reading {
  const char* key;
  float       value;
};

// 画面・LED・7セグに出す1項目
struct Item {
  float   value = NAN;
  String  label, unit;
  char    segUnit = 0;
  uint8_t dec = 1;
  float   pos = NAN;  // 0〜1。色やバーに使う
  bool    alert = false;
};
