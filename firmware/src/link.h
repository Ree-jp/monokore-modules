// 外とのやりとり: Wi-Fi + サーバー(WebSocket) と、スマホ(Bluetooth)
#pragma once
#include "config.h"

namespace link_ {  // "link" はPOSIXの関数名とぶつかる
enum class From { Server, Phone, Master, Usb };  // Master = Core2の親機
void begin();
void tick();
void sendValues();             // センサーの値を送る
void sendBoard();              // マイコン本体の値を送る
void sendEvent(const char* name);  // ボタンなどのできごとを送る
void sendHello();              // 自分の情報を送り直す(名前や役割が変わったとき)
// Wi-Fiを覚える(同じ名前なら入れかえる)。now なら今すぐつなぐ。失敗したら理由
String remember(const WifiNet& n, bool now);
String forget(const String& ssid);
void reconnectServer();
String trust(const String& sha, From from);  // 大学のWi-Fiの証明書を信頼する。失敗したら理由
bool confirmTrust();           // 本体のボタンが押された。信頼の確認待ちだったら true
bool wifiUp();
bool serverUp();
bool phoneUp();
bool masterUp();               // Core2の親機とBluetoothでつながっている
String masterName();
bool linked();                 // サーバーか親機のどちらかとつながっている
}  // namespace link_

// main.cpp にある。届いた命令を実行し、失敗したら理由を返す(成功なら空)
String handleCommand(const String& json, link_::From from);
