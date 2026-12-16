#include "eap.h"

#include <WiFi.h>
#include <esp_eap_client.h>
#include <mbedtls/oid.h>
#include <mbedtls/sha256.h>
#include <mbedtls/ssl.h>

// ESP-IDFが、証明書の確かめ方を決めるときに呼ぶ関数の置き場所(wpa_supplicantの中にある)。
// 呼ばれる時点で「確認は必須」になっているので、ここがうまく動かなければ接続は失敗する側に倒れる。
extern "C" esp_err_t (*esp_crt_bundle_attach_fn)(void* conf);

namespace eap {

static char trusted[MAX_CERTS][65];  // つなぎ直す前にだけ書きかえる。空きは空文字

// Wi-Fi側のタスクが書き、fresh を立てる。ループ側が読み終えて倒すまで上書きしない
static struct {
  char sha[65], name[65], issuer[65], until[11];
} seen;
static volatile bool fresh = false;

static void commonName(const mbedtls_x509_name* n, char* out, size_t size) {
  *out = 0;
  for (; n; n = n->next) {
    if (MBEDTLS_OID_CMP(MBEDTLS_OID_AT_CN, &n->oid) != 0) continue;
    size_t i = 0;
    for (; i < n->val.len && i < size - 1; ++i)
      out[i] = n->val.p[i] >= 0x20 && n->val.p[i] < 0x7f ? n->val.p[i] : '?';
    out[i] = 0;
    return;
  }
}

// 証明書1枚ごとに呼ばれる。depth 0 がサーバー本人のもの。
// 本人の証明書そのものを照合するので、上の認証局やこの本体の時計(合っていない)には頼らない。
static int check(void*, mbedtls_x509_crt* crt, int depth, uint32_t* flags) {
  *flags = 0;
  if (depth > 0) return 0;

  uint8_t hash[32];
  char    sha[65];
  if (mbedtls_sha256(crt->raw.p, crt->raw.len, hash, 0) != 0) {
    *flags = MBEDTLS_X509_BADCERT_OTHER;
    return 0;
  }
  for (int i = 0; i < 32; ++i) snprintf(sha + i * 2, 3, "%02x", hash[i]);
  for (const auto& t : trusted)
    if (strcmp(sha, t) == 0) return 0;

  *flags = MBEDTLS_X509_BADCERT_NOT_TRUSTED;  // ここで止まるので、パスワードは送られない
  if (!fresh) {
    strcpy(seen.sha, sha);
    commonName(&crt->subject, seen.name, sizeof(seen.name));
    commonName(&crt->issuer, seen.issuer, sizeof(seen.issuer));
    snprintf(seen.until, sizeof(seen.until), "%04u-%02u-%02u", (unsigned)crt->valid_to.year % 10000,
             (unsigned)crt->valid_to.mon % 100, (unsigned)crt->valid_to.day % 100);
    fresh = true;
  }
  return 0;
}

static esp_err_t attach(void* p) {
  static mbedtls_x509_crt none;  // 「信頼する認証局」は空。渡さないと mbedTLS がエラーにする
  auto*                   conf = static_cast<mbedtls_ssl_config*>(p);
  mbedtls_x509_crt_init(&none);
  mbedtls_ssl_conf_authmode(conf, MBEDTLS_SSL_VERIFY_REQUIRED);
  mbedtls_ssl_conf_ca_chain(conf, &none, nullptr);
  mbedtls_ssl_conf_verify(conf, check, nullptr);
  return ESP_OK;
}

void off() { esp_wifi_sta_enterprise_disable(); }

void connect(const WifiNet& n) {
  off();  // 前の設定を消してから入れ直す
  fresh = false;
  memset(trusted, 0, sizeof(trusted));
  for (size_t i = 0; i < n.certs.size() && i < MAX_CERTS; ++i)
    strlcpy(trusted[i], n.certs[i].c_str(), sizeof(trusted[i]));

  const bool ttls = n.eap == "ttls";
  esp_eap_client_set_eap_methods(ttls ? ESP_EAP_TYPE_TTLS : ESP_EAP_TYPE_PEAP);
  esp_eap_client_use_default_cert_bundle(true);  // 確認を必須にする
  esp_crt_bundle_attach_fn = attach;             // そのうえで、確かめ方を自前のものにする

  const String& outer = n.anon.length() ? n.anon : n.user;
  WiFi.begin(n.ssid.c_str(), ttls ? WPA2_AUTH_TTLS : WPA2_AUTH_PEAP, outer.c_str(),
             n.user.c_str(), n.pass.c_str(), nullptr, nullptr, nullptr,
             ttls ? ESP_EAP_TTLS_PHASE2_PAP : -1);
}

bool takeUnknown(Cert& out) {
  if (!fresh) return false;
  out = {seen.sha, seen.name, seen.issuer, seen.until};
  fresh = false;
  return true;
}

}  // namespace eap
