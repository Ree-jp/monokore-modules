// 大学のWi-Fi(eduroamなど)。ユーザーIDでログインし、相手の証明書は「信頼したもの」とだけ照合する
#pragma once
#include "config.h"

namespace eap {
struct Cert {
  String sha;                  // 証明書のSHA-256(16進64文字)
  String name, issuer, until;  // だれの / だれが発行した / いつまで
};
void connect();              // config の内容でつなぎ始める
void off();                  // ふつうのWi-Fiに戻す
bool takeUnknown(Cert& out);  // まだ信頼していない証明書を受け取っていたら true
}  // namespace eap
