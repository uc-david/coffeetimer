// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file lm_cloud.cpp
 * @brief Bluetooth-Token aus der La-Marzocco-Cloud (siehe lm_cloud.h).
 *
 * Signatur der Anfragen (wie pylamarzocco, util/_authentication.py):
 *  - Schlüssel: ECDSA P-256, öffentlicher Schlüssel als DER (SubjectPublicKeyInfo).
 *  - secret   = SHA256("<id>.<b64(pubDer)>.<b64(SHA256(id))>")
 *  - proof(s) = eigener Misch-Algorithmus über s mit secret, danach SHA256, Base64
 *  - /auth/init: X-App-Installation-Id, X-Request-Proof = proof("<id>.<b64(SHA256(pubDer))>"),
 *    Body {"pk": b64(pubDer)}
 *  - sonst: X-App-Installation-Id, X-Timestamp (ms), X-Nonce (UUID),
 *    X-Request-Signature = b64(ECDSA-SHA256-DER("<id>.<nonce>.<ts>.<proof("<id>.<nonce>.<ts>")>"))
 */
#include "lm_cloud.h"
#include "i18n.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <mbedtls/base64.h>
#include <mbedtls/platform.h>
#include <mbedtls/version.h>
#if MBEDTLS_VERSION_MAJOR >= 4
// mbedTLS 4 (Arduino-Core 4.x, z. B. Tab5): ECDSA und SHA-256 nur noch über PSA Crypto
#include <psa/crypto.h>
#define LM_PSA 1
#else
#include <mbedtls/ecdsa.h>
#include <mbedtls/sha256.h>
#define LM_PSA 0
#endif
#include <sys/time.h>

#include <functional>
#include <vector>

#if LM_PSA
#elif MBEDTLS_VERSION_MAJOR >= 3
#define LM_PRIV(x) MBEDTLS_PRIVATE(x)
#else
#define LM_PRIV(x) x
#endif

namespace {

constexpr const char* kHost = "lion.lamarzocco.io";
constexpr const char* kApi = "/api/customer-app";
constexpr time_t kValidEpoch = 1735689600;  ///< 01.01.2025 – davor ist die Uhr nicht gestellt

/// Wurzelzertifikate für lion.lamarzocco.io (Amazon, gültig bis 2038 bzw. 2037).
/// Das Passwort geht so nur an den echten Server.
const char kRootCa[] = R"PEM(-----BEGIN CERTIFICATE-----
MIIDQTCCAimgAwIBAgITBmyfz5m/jAo54vB4ikPmljZbyjANBgkqhkiG9w0BAQsF
ADA5MQswCQYDVQQGEwJVUzEPMA0GA1UEChMGQW1hem9uMRkwFwYDVQQDExBBbWF6
b24gUm9vdCBDQSAxMB4XDTE1MDUyNjAwMDAwMFoXDTM4MDExNzAwMDAwMFowOTEL
MAkGA1UEBhMCVVMxDzANBgNVBAoTBkFtYXpvbjEZMBcGA1UEAxMQQW1hem9uIFJv
b3QgQ0EgMTCCASIwDQYJKoZIhvcNAQEBBQADggEPADCCAQoCggEBALJ4gHHKeNXj
ca9HgFB0fW7Y14h29Jlo91ghYPl0hAEvrAIthtOgQ3pOsqTQNroBvo3bSMgHFzZM
9O6II8c+6zf1tRn4SWiw3te5djgdYZ6k/oI2peVKVuRF4fn9tBb6dNqcmzU5L/qw
IFAGbHrQgLKm+a/sRxmPUDgH3KKHOVj4utWp+UhnMJbulHheb4mjUcAwhmahRWa6
VOujw5H5SNz/0egwLX0tdHA114gk957EWW67c4cX8jJGKLhD+rcdqsq08p8kDi1L
93FcXmn/6pUCyziKrlA4b9v7LWIbxcceVOF34GfID5yHI9Y/QCB/IIDEgEw+OyQm
jgSubJrIqg0CAwEAAaNCMEAwDwYDVR0TAQH/BAUwAwEB/zAOBgNVHQ8BAf8EBAMC
AYYwHQYDVR0OBBYEFIQYzIU07LwMlJQuCFmcx7IQTgoIMA0GCSqGSIb3DQEBCwUA
A4IBAQCY8jdaQZChGsV2USggNiMOruYou6r4lK5IpDB/G/wkjUu0yKGX9rbxenDI
U5PMCCjjmCXPI6T53iHTfIUJrU6adTrCC2qJeHZERxhlbI1Bjjt/msv0tadQ1wUs
N+gDS63pYaACbvXy8MWy7Vu33PqUXHeeE6V/Uq2V8viTO96LXFvKWlJbYK8U90vv
o/ufQJVtMVT8QtPHRh8jrdkPSHCa2XV4cdFyQzR1bldZwgJcJmApzyMZFo6IQ6XU
5MsI+yMRQ+hDKXJioaldXgjUkK642M4UwtBV8ob2xJNDd2ZhwLnoQdeXeGADbkpy
rqXRfboQnoZsG4q5WTP468SQvvG5
-----END CERTIFICATE-----
-----BEGIN CERTIFICATE-----
MIID7zCCAtegAwIBAgIBADANBgkqhkiG9w0BAQsFADCBmDELMAkGA1UEBhMCVVMx
EDAOBgNVBAgTB0FyaXpvbmExEzARBgNVBAcTClNjb3R0c2RhbGUxJTAjBgNVBAoT
HFN0YXJmaWVsZCBUZWNobm9sb2dpZXMsIEluYy4xOzA5BgNVBAMTMlN0YXJmaWVs
ZCBTZXJ2aWNlcyBSb290IENlcnRpZmljYXRlIEF1dGhvcml0eSAtIEcyMB4XDTA5
MDkwMTAwMDAwMFoXDTM3MTIzMTIzNTk1OVowgZgxCzAJBgNVBAYTAlVTMRAwDgYD
VQQIEwdBcml6b25hMRMwEQYDVQQHEwpTY290dHNkYWxlMSUwIwYDVQQKExxTdGFy
ZmllbGQgVGVjaG5vbG9naWVzLCBJbmMuMTswOQYDVQQDEzJTdGFyZmllbGQgU2Vy
dmljZXMgUm9vdCBDZXJ0aWZpY2F0ZSBBdXRob3JpdHkgLSBHMjCCASIwDQYJKoZI
hvcNAQEBBQADggEPADCCAQoCggEBANUMOsQq+U7i9b4Zl1+OiFOxHz/Lz58gE20p
OsgPfTz3a3Y4Y9k2YKibXlwAgLIvWX/2h/klQ4bnaRtSmpDhcePYLQ1Ob/bISdm2
8xpWriu2dBTrz/sm4xq6HZYuajtYlIlHVv8loJNwU4PahHQUw2eeBGg6345AWh1K
Ts9DkTvnVtYAcMtS7nt9rjrnvDH5RfbCYM8TWQIrgMw0R9+53pBlbQLPLJGmpufe
hRhJfGZOozptqbXuNC66DQO4M99H67FrjSXZm86B0UVGMpZwh94CDklDhbZsc7tk
6mFBrMnUVN+HL8cisibMn1lUaJ/8viovxFUcdUBgF4UCVTmLfwUCAwEAAaNCMEAw
DwYDVR0TAQH/BAUwAwEB/zAOBgNVHQ8BAf8EBAMCAQYwHQYDVR0OBBYEFJxfAN+q
AdcwKziIorhtSpzyEZGDMA0GCSqGSIb3DQEBCwUAA4IBAQBLNqaEd2ndOxmfZyMI
bw5hyf2E3F/YNoHN2BtBLZ9g3ccaaNnRbobhiCPPE95Dz+I0swSdHynVv/heyNXB
ve6SbzJ08pGCL72CQnqtKrcgfU28elUSwhXqvfdqlS5sdJ/PHLTyxQGjhdByPq1z
qwubdQxtRbeOlKyWN7Wg0I8VRw7j6IPdj/3vQQF3zCepYoUz8jcI73HPdwbeyBkd
iEDPfUYd/x7H4c7/I9vG+o1VTqkC50cRRj70/b17KSa7qWFiNyi2LSr2EIZkyXCn
0q23KXB56jzaYyWf/Wi3MOxw+3WKt21gZ7IeyLnp2KhvAotnDU0mV3HaIPzBSlCN
sSi6
-----END CERTIFICATE-----
)PEM";

/// Anfang des DER-kodierten öffentlichen P-256-Schlüssels; danach folgt der Punkt (04 || X || Y).
constexpr uint8_t kSpkiPrefix[26] = {0x30, 0x59, 0x30, 0x13, 0x06, 0x07, 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x02, 0x01,
                                     0x06, 0x08, 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x03, 0x01, 0x07, 0x03, 0x42, 0x00};
constexpr size_t kPubDerLen = sizeof(kSpkiPrefix) + 65;

int rng(void*, unsigned char* buf, size_t len) {
  esp_fill_random(buf, len);  // Hardware-Zufall (bei aktivem WLAN echter Zufall)
  return 0;
}

void sha256(const void* data, size_t len, uint8_t out[32]) {
#if LM_PSA
  size_t olen = 0;
  psa_hash_compute(PSA_ALG_SHA_256, static_cast<const uint8_t*>(data), len, out, 32, &olen);
#elif MBEDTLS_VERSION_MAJOR >= 3
  mbedtls_sha256(static_cast<const unsigned char*>(data), len, out, 0);
#else
  mbedtls_sha256_ret(static_cast<const unsigned char*>(data), len, out, 0);
#endif
}

String b64(const uint8_t* data, size_t len) {
  std::vector<unsigned char> buf(4 * ((len + 2) / 3) + 1);
  size_t olen = 0;
  if (mbedtls_base64_encode(buf.data(), buf.size(), &olen, data, len) != 0) return String();
  return String(reinterpret_cast<const char*>(buf.data()));  // mbedtls schließt mit '\0' ab
}

String uuid4() {
  uint8_t b[16];
  esp_fill_random(b, sizeof(b));
  b[6] = (b[6] & 0x0F) | 0x40;
  b[8] = (b[8] & 0x3F) | 0x80;
  char s[37];
  snprintf(s, sizeof(s), "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", b[0], b[1], b[2],
           b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
  return s;
}

/// "Proof" der App (pylamarzocco: generate_request_proof).
String proof(const String& base, const uint8_t secret[32]) {
  uint8_t w[32];
  memcpy(w, secret, sizeof(w));
  for (size_t i = 0; i < base.length(); ++i) {
    const uint8_t b = static_cast<uint8_t>(base[i]);
    const uint8_t idx = b % 32;
    const uint8_t shift = w[(idx + 1) % 32] & 7;
    const uint8_t x = b ^ w[idx];
    w[idx] = static_cast<uint8_t>((x << shift) | (x >> (8 - shift)));
  }
  uint8_t h[32];
  sha256(w, sizeof(w), h);
  return b64(h, sizeof(h));
}

#if LM_PSA
/// ECDSA-Signatur r||s (je 32 Byte) als DER: SEQUENCE { INTEGER r, INTEGER s }.
/// @return 0 bei Erfolg; out braucht höchstens 72 Byte.
int rawToDer(const uint8_t* raw, size_t rawLen, uint8_t* out, size_t& outLen) {
  if (rawLen != 64) return -1;
  uint8_t ints[2][35];
  size_t lens[2];
  for (int k = 0; k < 2; ++k) {
    const uint8_t* v = raw + 32 * k;
    size_t skip = 0;
    while (skip < 31 && v[skip] == 0) ++skip;  // führende Nullen weglassen
    const bool pad = v[skip] & 0x80;           // sonst negativ -> 0x00 voranstellen
    const size_t n = 32 - skip + (pad ? 1 : 0);
    ints[k][0] = 0x02;
    ints[k][1] = static_cast<uint8_t>(n);
    if (pad) ints[k][2] = 0x00;
    memcpy(ints[k] + 2 + (pad ? 1 : 0), v + skip, 32 - skip);
    lens[k] = n + 2;
  }
  out[0] = 0x30;
  out[1] = static_cast<uint8_t>(lens[0] + lens[1]);
  memcpy(out + 2, ints[0], lens[0]);
  memcpy(out + 2 + lens[0], ints[1], lens[1]);
  outLen = 2 + lens[0] + lens[1];
  return 0;
}
#endif

/// Schlüssel dieser Installation (im NVS, Namensraum "lmcloud").
struct Key {
  String id;
#if LM_PSA
  psa_key_id_t key = 0;
#else
  mbedtls_ecdsa_context ec;
#endif
  uint8_t pubDer[kPubDerLen] = {};
  uint8_t secret[32] = {};
  bool registered = false;

#if LM_PSA
  Key() { psa_crypto_init(); }
  ~Key() {
    if (key) psa_destroy_key(key);
    memset(secret, 0, sizeof(secret));
  }
#else
  Key() { mbedtls_ecdsa_init(&ec); }
  ~Key() {
    mbedtls_ecdsa_free(&ec);
    memset(secret, 0, sizeof(secret));
  }
#endif
  Key(const Key&) = delete;
  Key& operator=(const Key&) = delete;

  /// Lädt den gespeicherten Schlüssel oder erzeugt (fresh = immer) einen neuen.
  bool load(bool fresh) {
#if LM_PSA
    if (key) psa_destroy_key(key);
    key = 0;
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&attr, 256);
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_SIGN_HASH | PSA_KEY_USAGE_EXPORT);
    psa_set_key_algorithm(&attr, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
#else
    mbedtls_ecdsa_free(&ec);
    mbedtls_ecdsa_init(&ec);
#endif
    Preferences p;
    p.begin("lmcloud", false);
    uint8_t d[32];
    String storedId = p.getString("id", "");
    const bool have = !fresh && storedId.length() == 36 && p.getBytes("d", d, sizeof(d)) == sizeof(d);
    bool ok;
    if (have) {
      id = storedId;
      registered = p.getBool("reg", false);
#if LM_PSA
      ok = psa_import_key(&attr, d, sizeof(d), &key) == PSA_SUCCESS;
#else
      ok = mbedtls_ecp_group_load(&ec.LM_PRIV(grp), MBEDTLS_ECP_DP_SECP256R1) == 0 &&
           mbedtls_mpi_read_binary(&ec.LM_PRIV(d), d, sizeof(d)) == 0 &&
           mbedtls_ecp_mul(&ec.LM_PRIV(grp), &ec.LM_PRIV(Q), &ec.LM_PRIV(d), &ec.LM_PRIV(grp).G, rng, nullptr) == 0;
#endif
    } else {
      id = uuid4();
      registered = false;
#if LM_PSA
      size_t dlen = 0;
      ok = psa_generate_key(&attr, &key) == PSA_SUCCESS &&
           psa_export_key(key, d, sizeof(d), &dlen) == PSA_SUCCESS && dlen == sizeof(d);
#else
      ok = mbedtls_ecdsa_genkey(&ec, MBEDTLS_ECP_DP_SECP256R1, rng, nullptr) == 0 &&
           mbedtls_mpi_write_binary(&ec.LM_PRIV(d), d, sizeof(d)) == 0;
#endif
      if (ok) {
        p.putString("id", id);
        p.putBytes("d", d, sizeof(d));
        p.putBool("reg", false);
        Serial.println("[lmcloud] neuer Schlüssel erzeugt");
      }
    }
    memset(d, 0, sizeof(d));
    p.end();
    if (!ok) return false;

    memcpy(pubDer, kSpkiPrefix, sizeof(kSpkiPrefix));
    size_t olen = 0;
#if LM_PSA
    if (psa_export_public_key(key, pubDer + sizeof(kSpkiPrefix), 65, &olen) != PSA_SUCCESS || olen != 65) {
#else
    if (mbedtls_ecp_point_write_binary(&ec.LM_PRIV(grp), &ec.LM_PRIV(Q), MBEDTLS_ECP_PF_UNCOMPRESSED, &olen,
                                       pubDer + sizeof(kSpkiPrefix), 65) != 0 ||
        olen != 65) {
#endif
      return false;
    }
    uint8_t idHash[32];
    sha256(id.c_str(), id.length(), idHash);
    const String triple = id + "." + b64(pubDer, sizeof(pubDer)) + "." + b64(idHash, sizeof(idHash));
    sha256(triple.c_str(), triple.length(), secret);
    return true;
  }

  void markRegistered() {
    Preferences p;
    p.begin("lmcloud", false);
    p.putBool("reg", true);
    p.end();
    registered = true;
  }

  /// Kopfzeilen für normale Anfragen (signiert).
  bool sign(HTTPClient& http) {
    const String nonce = uuid4();
    timeval tv;
    gettimeofday(&tv, nullptr);
    char ts[24];
    snprintf(ts, sizeof(ts), "%llu", (unsigned long long)tv.tv_sec * 1000ULL + tv.tv_usec / 1000);
    const String input = id + "." + nonce + "." + ts;
    const String data = input + "." + proof(input, secret);
    uint8_t h[32];
    sha256(data.c_str(), data.length(), h);
    size_t slen = 0;
#if LM_PSA
    // PSA liefert r||s, die Cloud erwartet wie bisher DER
    uint8_t raw[64];
    uint8_t sig[80];
    size_t rawLen = 0;
    const int rc = psa_sign_hash(key, PSA_ALG_ECDSA(PSA_ALG_SHA_256), h, sizeof(h), raw, sizeof(raw), &rawLen) ==
                           PSA_SUCCESS
                       ? rawToDer(raw, rawLen, sig, slen)
                       : -1;
#elif MBEDTLS_VERSION_MAJOR >= 3
    uint8_t sig[MBEDTLS_ECDSA_MAX_LEN];
    const int rc = mbedtls_ecdsa_write_signature(&ec, MBEDTLS_MD_SHA256, h, sizeof(h), sig, sizeof(sig), &slen, rng,
                                                 nullptr);
#else
    uint8_t sig[MBEDTLS_ECDSA_MAX_LEN];
    const int rc = mbedtls_ecdsa_write_signature(&ec, MBEDTLS_MD_SHA256, h, sizeof(h), sig, &slen, rng, nullptr);
#endif
    if (rc != 0) return false;
    http.addHeader("X-App-Installation-Id", id);
    http.addHeader("X-Timestamp", ts);
    http.addHeader("X-Nonce", nonce);
    http.addHeader("X-Request-Signature", b64(sig, slen));
    return true;
  }
};

/// Eine HTTPS-Anfrage. Rückgabe: HTTP-Status oder < 0 bei Verbindungsfehler.
int call(WiFiClientSecure& tls, const char* method, const String& path, const String& body,
         const std::function<bool(HTTPClient&)>& headers, String& response) {
  HTTPClient http;
  http.setConnectTimeout(10000);
  http.setTimeout(15000);
  http.useHTTP10(true);  // keine Chunked-Antwort
  if (!http.begin(tls, String("https://") + kHost + kApi + path)) return HTTPC_ERROR_CONNECTION_REFUSED;
  http.addHeader("Accept", "application/json");
  if (body.length()) http.addHeader("Content-Type", "application/json");
  if (!headers(http)) {
    http.end();
    return HTTPC_ERROR_SEND_HEADER_FAILED;
  }
  const int code = !strcmp(method, "GET") ? http.GET() : http.POST(body);
  response = code > 0 ? http.getString() : String();
  http.end();
  return code;
}

String errorText(int code, const String& response, const char* what) {
  if (code < 0) return String(TR("Cloud nicht erreichbar (", "Cloud not reachable (", "Cloud injoignable (", "Nube no accesible (", "Cloud non raggiungibile (")) + HTTPClient::errorToString(code) + ")";
  if (code == 401) return TR("Cloud: E-Mail oder Passwort falsch (Google-/Apple-Anmeldung geht nicht, nur E-Mail + Passwort)", "Cloud: wrong email or password (Google/Apple sign-in does not work, only email + password)", "Cloud : e-mail ou mot de passe incorrect (connexion Google/Apple impossible, uniquement e-mail + mot de passe)", "Nube: correo o contraseña incorrectos (Google/Apple no funciona, solo correo + contraseña)", "Cloud: e-mail o password errati (l’accesso Google/Apple non funziona, solo e-mail + password)");
  if (code == 403 && response.indexOf("USER_MUST_ACCEPT_POLICY") >= 0)
    return TR("Cloud: in der La-Marzocco-App zuerst die neue Datenschutzerklärung bestätigen", "Cloud: first accept the new privacy policy in the La Marzocco app", "Cloud : accepter d’abord la nouvelle politique de confidentialité dans l’app La Marzocco", "Nube: acepta primero la nueva política de privacidad en la app La Marzocco", "Cloud: accetta prima la nuova informativa privacy nell’app La Marzocco");
  return String(TR("Cloud: ", "Cloud: ", "Cloud : ", "Nube: ", "Cloud: ")) + what + TR(" fehlgeschlagen (HTTP ", " failed (HTTP ", " a échoué (HTTP ", " falló (HTTP ", " non riuscito (HTTP ") + code + ")";
}

/// mbedtls (TLS) holt seinen Speicher bevorzugt aus dem PSRAM – der interne RAM ist mit
/// WLAN und Bluetooth knapp. Freigeben funktioniert für beide Bereiche gleich.
void* tlsCalloc(size_t n, size_t size) {
  void* p = heap_caps_calloc(n, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return p ? p : heap_caps_calloc(n, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}
void tlsFree(void* p) { heap_caps_free(p); }
}  // namespace

void lmcloud::tlsInPsram() {
  if (psramFound()) mbedtls_platform_set_calloc_free(tlsCalloc, tlsFree);
}

namespace {

String jsonString(const char* key1, const char* val1, const char* key2, const char* val2) {
  JsonDocument doc;
  doc[key1] = val1;
  if (key2) doc[key2] = val2;
  String s;
  serializeJson(doc, s);
  return s;
}

}  // namespace

namespace lmcloud {

namespace {

/// Prüft Zugangsdaten, WLAN und Uhrzeit vor einer Cloud-Anfrage.
bool ready(const char* user, const char* password, const char* what, String& message) {
  if (!user || !user[0] || !password || !password[0]) {
    message = TR("La-Marzocco-Konto (E-Mail/Passwort) fehlt", "La Marzocco account (email/password) missing", "Compte La Marzocco (e-mail/mot de passe) manquant", "Falta la cuenta La Marzocco (correo/contraseña)", "Account La Marzocco (e-mail/password) mancante");
    return false;
  }
  if (!WiFi.isConnected()) {
    message = String(what) + TR(": kein WLAN", ": no Wi-Fi", " : pas de Wi-Fi", ": sin Wi-Fi", ": nessun Wi-Fi");
    return false;
  }
  if (time(nullptr) < kValidEpoch) {
    message = String(what) + TR(": Uhrzeit noch nicht gestellt", ": clock not set yet", " : heure pas encore réglée", ": hora aún no ajustada", ": ora non ancora impostata");
    return false;
  }
  lmcloud::tlsInPsram();
  return true;
}

/// Registriert die Installation (einmalig) und meldet sich an -> accessToken.
Result signIn(WiFiClientSecure& tls, Key& key, const char* user, const char* password, String& accessToken,
              String& message) {
  String response;
  const String signinBody = jsonString("username", user, "password", password);
  for (int attempt = 0; attempt < 2; ++attempt) {
    if (!key.load(attempt > 0)) {
      message = TR("Cloud: Schlüssel fehlerhaft", "Cloud: key invalid", "Cloud : clé invalide", "Nube: clave no válida", "Cloud: chiave non valida");
      return Result::Error;
    }
    const bool justRegistered = !key.registered;
    if (!key.registered) {
      const String body = jsonString("pk", b64(key.pubDer, sizeof(key.pubDer)).c_str(), nullptr, nullptr);
      uint8_t pubHash[32];
      sha256(key.pubDer, sizeof(key.pubDer), pubHash);
      const String initProof = proof(key.id + "." + b64(pubHash, sizeof(pubHash)), key.secret);
      const int code = call(tls, "POST", "/auth/init", body,
                            [&](HTTPClient& http) {
                              http.addHeader("X-App-Installation-Id", key.id);
                              http.addHeader("X-Request-Proof", initProof);
                              return true;
                            },
                            response);
      if (code < 200 || code >= 300) {
        message = errorText(code, response, TR("Registrierung", "Registration", "Enregistrement", "Registro", "Registrazione"));
        Serial.printf("[lmcloud] /auth/init: %d %s\n", code, response.c_str());
        return Result::Error;
      }
      key.markRegistered();
      Serial.println("[lmcloud] Installation registriert");
    }
    const int code = call(tls, "POST", "/auth/signin", signinBody,
                          [&](HTTPClient& http) { return key.sign(http); }, response);
    if (code >= 200 && code < 300) {
      JsonDocument doc;
      if (!deserializeJson(doc, response)) accessToken = doc["accessToken"] | "";
      if (accessToken.isEmpty()) {
        message = TR("Cloud: Anmeldung ohne Zugangs-Token", "Cloud: login without access token", "Cloud : connexion sans jeton d’accès", "Nube: acceso sin token", "Cloud: accesso senza token");
        return Result::Error;
      }
      return Result::Ok;
    }
    {
      // Diagnose: Antwort der Cloud, Uhrzeit (Signatur enthält einen Zeitstempel) und
      // Länge der Zugangsdaten – die Zugangsdaten selbst werden nicht ausgegeben.
      const time_t now = time(nullptr);
      struct tm t;
      gmtime_r(&now, &t);
      char utc[24];
      strftime(utc, sizeof(utc), "%Y-%m-%d %H:%M:%S", &t);
      Serial.printf("[lmcloud] /auth/signin: HTTP %d, Uhrzeit %s UTC, E-Mail %u Z., Passwort %u Z., Antwort: %.200s\n",
                    code, utc, (unsigned)strlen(user), (unsigned)strlen(password), response.c_str());
    }
    // Kennt die Cloud die Installation nicht mehr, einmal neu registrieren. Nicht bei falschen
    // Zugangsdaten: das brächte nichts und legte nur weitere Installationen im Konto an.
    const bool badCredentials = response.indexOf("Bad credentials") >= 0;
    if ((code == 401 || code == 403) && !justRegistered && !badCredentials &&
        response.indexOf("USER_MUST_ACCEPT_POLICY") < 0) {
      continue;
    }
    message = errorText(code, response, TR("Anmeldung", "Login", "Connexion", "Acceso", "Accesso"));
    return code == 401 ? Result::BadLogin : Result::Error;
  }
  message = TR("Cloud: Anmeldung fehlgeschlagen", "Cloud: login failed", "Cloud : échec de la connexion", "Nube: error de acceso", "Cloud: accesso non riuscito");
  return Result::Error;
}

/// Eine Maschine aus der Geräteliste.
struct Thing {
  String serial;
  String bleToken;
  String info;  ///< TR(", Maschine online", ", machine online", ", machine en ligne", ", máquina en línea", ", macchina online") usw.
  bool online = false;
};

/**
 * Liest die Geräteliste und wählt die Maschine: passend zum Bluetooth-Namen,
 * sonst die einzige im Konto (needToken: nur Maschinen mit Bluetooth-Token zählen).
 */
Result findThing(WiFiClientSecure& tls, Key& key, const String& accessToken, const char* bleName, bool needToken,
                 Thing& out, String& message) {
  String response;
  const String bearer = "Bearer " + accessToken;
  const int code = call(tls, "GET", "/things", "",
                        [&](HTTPClient& http) {
                          http.addHeader("Authorization", bearer);
                          return key.sign(http);
                        },
                        response);
  if (code < 200 || code >= 300) {
    message = errorText(code, response, TR("Geräteliste", "Device list", "Liste des appareils", "Lista de dispositivos", "Elenco dispositivi"));
    return Result::Error;
  }
  JsonDocument filter;
  filter[0]["serialNumber"] = true;
  filter[0]["bleAuthToken"] = true;
  filter[0]["connected"] = true;
  filter[0]["offlineMode"] = true;
  JsonDocument doc;
  if (deserializeJson(doc, response, DeserializationOption::Filter(filter)) || !doc.is<JsonArray>()) {
    message = TR("Cloud: Geräteliste unlesbar", "Cloud: device list unreadable", "Cloud : liste des appareils illisible", "Nube: lista de dispositivos ilegible", "Cloud: elenco dispositivi illeggibile");
    return Result::Error;
  }

  // Seriennummer aus dem Bluetooth-Namen: "MICRA_MR012345" -> "MR012345"
  String serial = bleName ? bleName : "";
  const int sep = serial.lastIndexOf('_');
  if (sep >= 0) serial = serial.substring(sep + 1);
  Thing fallback;
  String all;
  int candidates = 0;
  for (JsonObjectConst t : doc.as<JsonArrayConst>()) {
    Thing th;
    th.serial = t["serialNumber"] | "";
    th.bleToken = t["bleAuthToken"] | "";
    th.online = t["connected"] | false;
    // Ist die Maschine nicht mit der Cloud verbunden, kann ihr Token dort veraltet sein.
    th.info = String(t["offlineMode"] | false ? TR(", Offline-Modus", ", offline mode", ", mode hors ligne", ", modo sin conexión", ", modalità offline") : "") +
              (th.online ? TR(", Maschine online", ", machine online", ", machine en ligne", ", máquina en línea", ", macchina online") : TR(", Maschine NICHT online", ", machine NOT online", ", machine PAS en ligne", ", máquina NO en línea", ", macchina NON online"));
    if (all.length()) all += ", ";
    all += th.serial;
    if (needToken && th.bleToken.isEmpty()) continue;
    ++candidates;
    fallback = th;
    if (serial.length() && th.serial.equalsIgnoreCase(serial)) {
      out = th;
      return Result::Ok;
    }
  }
  if (candidates == 1) {  // nur eine Maschine im Konto -> die ist es
    out = fallback;
    return Result::Ok;
  }
  if (candidates == 0) {
    message = all.length() && needToken ? TR("Cloud: kein Bluetooth-Token im Konto (", "Cloud: no Bluetooth token in the account (", "Cloud : aucun jeton Bluetooth dans le compte (", "Nube: no hay token Bluetooth en la cuenta (", "Cloud: nessun token Bluetooth nell’account (") + all + ")"
                                        : String(TR("Cloud: keine Maschine im Konto", "Cloud: no machine in the account", "Cloud : aucune machine dans le compte", "Nube: ninguna máquina en la cuenta", "Cloud: nessuna macchina nell’account"));
  } else {
    message = TR("Cloud: Maschine ", "Cloud: machine ", "Cloud : machine ", "Nube: máquina ", "Cloud: macchina ") + serial + TR(" nicht im Konto (", " not in the account (", " absente du compte (", " no está en la cuenta (", " non è nell’account (") + all + ")";
  }
  return Result::Error;
}

}  // namespace

Result fetchBleToken(const char* user, const char* password, const char* bleName, String& token, String& message) {
  token = "";
  if (!ready(user, password, TR("Token aus der Cloud", "Cloud token", "Jeton du cloud", "Token de la nube", "Token dal cloud"), message)) return Result::Error;
  WiFiClientSecure tls;
  tls.setCACert(kRootCa);
  tls.setHandshakeTimeout(15);
  Key key;
  String accessToken;
  Result r = signIn(tls, key, user, password, accessToken, message);
  if (r != Result::Ok) return r;
  Thing th;
  r = findThing(tls, key, accessToken, bleName, true, th, message);
  if (r != Result::Ok) return r;
  token = th.bleToken;
  message = TR("Token aus der Cloud geholt (", "Token fetched from the cloud (", "Jeton récupéré dans le cloud (", "Token obtenido de la nube (", "Token recuperato dal cloud (") + th.serial + th.info + ")";
  return Result::Ok;
}

Result startBackflush(const char* user, const char* password, const char* bleName, String& message) {
  if (!ready(user, password, TR("Rückspülen", "Backflush", "Rétrolavage", "Retrolavado", "Controlavaggio"), message)) return Result::Error;
  WiFiClientSecure tls;
  tls.setCACert(kRootCa);
  tls.setHandshakeTimeout(15);
  Key key;
  String accessToken;
  Result r = signIn(tls, key, user, password, accessToken, message);
  if (r != Result::Ok) return r;
  Thing th;
  r = findThing(tls, key, accessToken, bleName, false, th, message);
  if (r != Result::Ok) return r;
  if (!th.online) {
    message = TR("Rückspülen: Maschine ", "Backflush: machine ", "Rétrolavage : machine ", "Retrolavado: máquina ", "Controlavaggio: macchina ") + th.serial + TR(" ist nicht mit der Cloud verbunden (WLAN der Maschine?)", " is not connected to the cloud (machine Wi-Fi?)", " n’est pas connectée au cloud (Wi-Fi de la machine ?)", " no está conectada a la nube (¿Wi-Fi de la máquina?)", " non è collegata al cloud (Wi-Fi della macchina?)");
    return Result::Error;
  }
  // POST /things/{Seriennummer}/command/CoffeeMachineBackFlushStartCleaning {"enabled": true}
  String response;
  const String bearer = "Bearer " + accessToken;
  const int code = call(tls, "POST", "/things/" + th.serial + "/command/CoffeeMachineBackFlushStartCleaning",
                        "{\"enabled\":true}",
                        [&](HTTPClient& http) {
                          http.addHeader("Authorization", bearer);
                          return key.sign(http);
                        },
                        response);
  Serial.printf("[lmcloud] Rückspülen: HTTP %d %.200s\n", code, response.c_str());
  if (code < 200 || code >= 300) {
    message = errorText(code, response, TR("Rückspülen", "Backflush", "Rétrolavage", "Retrolavado", "Controlavaggio"));
    return Result::Error;
  }
  message = TR("Rückspülen bereit – Blindsieb mit Reiniger einsetzen und Hebel betätigen", "Backflush ready – insert blind basket with cleaner and operate the lever", "Rétrolavage prêt – insérer le filtre aveugle avec nettoyant et actionner le levier", "Retrolavado listo – coloca el filtro ciego con limpiador y acciona la palanca", "Controlavaggio pronto – inserisci il filtro cieco con detergente e aziona la leva");
  return Result::Ok;
}

}  // namespace lmcloud
