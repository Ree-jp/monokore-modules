// 外とのやりとり: Wi-Fi + サーバー(WebSocket) と、スマホ(Bluetooth)
#pragma once
#include "config.h"

namespace link_ {  // "link" はPOSIXの関数名とぶつかる
enum class From { Server, Phone, Usb };
void begin();
void tick();
void sendValues();             // センサーの値を送る
void sendEvent(const char* name);  // ボタンなどのできごとを送る
void sendHello();              // 自分の情報を送り直す(名前や役割が変わったとき)
void reconnectWifi();
void reconnectServer();
bool wifiUp();
bool serverUp();
bool phoneUp();
}  // namespace link_

// main.cpp にある。届いた命令を実行し、失敗したら理由を返す(成功なら空)
String handleCommand(const String& json, link_::From from);
