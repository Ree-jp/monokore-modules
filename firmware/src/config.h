// 本体に保存する設定と、画面に出す項目の型
#pragma once
#include <Arduino.h>

#include <vector>

constexpr const char* FW_VERSION = "1.2.0";
constexpr uint16_t    BEACON_PORT = 8788;  // サーバーが「ここにいるよ」と知らせてくるUDPポート

constexpr size_t MAX_NETWORKS = 8, MAX_CERTS = 8;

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
