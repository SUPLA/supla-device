// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include <arpa/inet.h>
#include <ctype.h>
#include <esp_tls.h>
#include <esp_netif.h>
#include <limits.h>
#include <mbedtls/oid.h>
#include <mbedtls/pk.h>
#include <mbedtls/x509_crt.h>
#include <netinet/in.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <supla-common/log.h>
#include <supla/crypto.h>
#include <supla/device/register_device.h>
#include <supla/log_wrapper.h>
#include <supla/network/html_generator.h>
#include <supla/network/network.h>
#include <supla/network/web_host.h>
#include <supla/storage/config.h>
#include <supla/storage/storage.h>
#include <supla/time.h>
#include <supla/tools.h>
#include <sys/socket.h>
#if defined(__has_include)
#if __has_include(<mbedtls/aes.h>)
#define SUPLA_HAVE_MBEDTLS_AES 1
#include <mbedtls/aes.h>
#elif __has_include(<psa/crypto.h>)
#define SUPLA_HAVE_PSA_CRYPTO 1
#include <psa/crypto.h>
#endif
#endif
#if !defined(SUPLA_HAVE_MBEDTLS_AES) && !defined(SUPLA_HAVE_PSA_CRYPTO)
#define SUPLA_HAVE_MBEDTLS_AES 1
#include <mbedtls/aes.h>
#endif

#include <memory>
#include <new>

#include "esp_https_server.h"
#include "esp_idf_web_server.h"

#define IV_SIZE                      16  // AES block size
#define SESSION_EXPIRATION_MS        600000  // 10 minutes

static constexpr const char *HTTPS_CERT_KEY = "https_cert";
static constexpr const char *HTTPS_KEY_KEY = "https_key";
static constexpr size_t HTTPS_CERT_BUFFER_SIZE = 4096;
static constexpr size_t HTTPS_KEY_BUFFER_SIZE = 4096;
static constexpr size_t HTTPS_RSA_KEY_BITS = 2048;
// HTTP-only serves root, beta and favicon. HTTPS additionally serves login,
// logout, setup and logs.
static constexpr uint16_t HTTP_STANDARD_URI_HANDLER_COUNT = 3;
static constexpr uint16_t HTTPS_STANDARD_URI_HANDLER_COUNT = 7;
static constexpr size_t CUSTOM_POST_BODY_MAX_SIZE = 8192;
// Setup can add authentication and cookie headers before its final redirect.
static constexpr uint16_t WEB_RESPONSE_HEADER_COUNT = 12;

static Supla::EspIdfWebServer *srvInst = nullptr;

static void setFrameProtectionHeaders(httpd_req_t *req) {
  httpd_resp_set_hdr(req, "X-Frame-Options", "DENY");
  httpd_resp_set_hdr(req, "Content-Security-Policy", "frame-ancestors 'none'");
}

static bool matchesHostAddress(esp_netif_t *netif, void *context) {
  const auto *host = static_cast<const Supla::WebHost *>(context);
  if (!esp_netif_is_netif_up(netif)) {
    return false;
  }
  if (host->ipv4) {
    esp_netif_ip_info_t info = {};
    return esp_netif_get_ip_info(netif, &info) == ESP_OK &&
           info.ip.addr != 0 &&
           memcmp(&info.ip.addr, host->address, sizeof(host->address)) == 0;
  }
#if CONFIG_LWIP_IPV6
  if (host->ipv6) {
    struct in6_addr address = {};
    if (inet_pton(AF_INET6, host->name, &address) != 1) {
      return false;
    }
    esp_ip6_addr_t addresses[LWIP_IPV6_NUM_ADDRESSES] = {};
    const int count =
        esp_netif_get_all_preferred_ip6(netif, addresses);
    for (int i = 0; i < count; i++) {
      if (memcmp(addresses[i].addr, &address, sizeof(address)) == 0) {
        return true;
      }
    }
  }
#endif
  return false;
}

static bool validateHost(httpd_req_t *req) {
  char value[262] = {};
  Supla::WebHost host;
  const size_t length = httpd_req_get_hdr_value_len(req, "Host");
  if (length == 0 || length >= sizeof(value) ||
      httpd_req_get_hdr_value_str(
          req, "Host", value, sizeof(value)) != ESP_OK ||
      !host.parse(value)) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid Host");
    return false;
  }
  struct in_addr ipv4 = {};
#if CONFIG_LWIP_IPV6
  struct in6_addr ipv6 = {};
#endif
  if ((host.ipv4 && inet_pton(AF_INET, host.name, &ipv4) != 1) ||
#if CONFIG_LWIP_IPV6
      (host.ipv6 && inet_pton(AF_INET6, host.name, &ipv6) != 1)) {
#else
      host.ipv6) {
#endif
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid Host");
    return false;
  }
#if CONFIG_LWIP_IPV6
  struct sockaddr_storage local = {};
#else
  struct sockaddr_in local = {};
#endif
  socklen_t localSize = sizeof(local);
  if (getsockname(httpd_req_to_sockfd(req),
                 reinterpret_cast<struct sockaddr *>(&local),
                 &localSize) != 0) {
    httpd_resp_send_err(
        req, HTTPD_500_INTERNAL_SERVER_ERROR, "Local address unavailable");
    return false;
  }
  uint16_t port = 0;
  bool allowed = false;
#if CONFIG_LWIP_IPV6
  if (local.ss_family == AF_INET6) {
    const auto *addr = reinterpret_cast<const struct sockaddr_in6 *>(&local);
    port = ntohs(addr->sin6_port);
    allowed = host.ipv6 &&
              memcmp(&ipv6, &addr->sin6_addr, sizeof(ipv6)) == 0;
  } else if (local.ss_family == AF_INET) {
    const auto *addr = reinterpret_cast<const struct sockaddr_in *>(&local);
#else
  if (local.sin_family == AF_INET) {
    const auto *addr = &local;
#endif
    port = ntohs(addr->sin_port);
    allowed = host.ipv4 && ipv4.s_addr != 0 &&
              ipv4.s_addr == addr->sin_addr.s_addr;
  }
  if (port == 0) {
    httpd_resp_send_err(
        req, HTTPD_500_INTERNAL_SERVER_ERROR, "Local address unavailable");
    return false;
  }
  for (auto *network = Supla::Network::FirstInstance(); network != nullptr;
       network = Supla::Network::NextInstance(network)) {
    if (host.matchesName(network->getHostname())) {
      allowed = true;
    }
  }
  // The predicate runs on the TCP/IP task, avoiding unsafe netif iteration.
  if ((host.ipv4 || host.ipv6) &&
      esp_netif_find_if(matchesHostAddress, &host) != nullptr) {
    allowed = true;
  }
  if (!allowed || (host.hasPort && host.port != port)) {
    httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Host not allowed");
    return false;
  }
  return true;
}

static bool readCsrfTokenFromBody(httpd_req_t *req,
                                  char *csrfToken,
                                  size_t csrfTokenLen) {
  char buf[256] = {};
  size_t remaining = req->content_len;
  if (remaining >= sizeof(buf)) {
    SUPLA_LOG_INFO("Request too large");
    return false;
  }

  size_t offset = 0;
  while (remaining > 0) {
    int ret = httpd_req_recv(req, buf + offset, remaining);
    if (ret <= 0) {
      SUPLA_LOG_INFO("Failed to read request body");
      return false;
    }
    offset += ret;
    remaining -= ret;
  }

  buf[offset] = '\0';
  if (httpd_query_key_value(buf, "csrf", csrfToken, csrfTokenLen) != ESP_OK) {
    csrfToken[0] = '\0';
  }
  return true;
}

#if defined(SUPLA_HAVE_MBEDTLS_AES)
static int decryptAesCbc(const uint8_t *key,
                         size_t keyLen,
                         uint8_t *iv,
                         const uint8_t *input,
                         size_t inputLen,
                         uint8_t *output) {
  mbedtls_aes_context aes = {};
  mbedtls_aes_init(&aes);
  int result = mbedtls_aes_setkey_dec(&aes, key, keyLen * 8);
  if (result == 0) {
    result = mbedtls_aes_crypt_cbc(
        &aes, MBEDTLS_AES_DECRYPT, inputLen, iv, input, output);
  }
  mbedtls_aes_free(&aes);
  return result;
}
#elif defined(SUPLA_HAVE_PSA_CRYPTO)
static int decryptAesCbc(const uint8_t *key,
                         size_t keyLen,
                         uint8_t *iv,
                         const uint8_t *input,
                         size_t inputLen,
                         uint8_t *output) {
  psa_status_t status = psa_crypto_init();
  if (status != PSA_SUCCESS) {
    return -1;
  }
  psa_key_attributes_t attr = psa_key_attributes_init();
  psa_set_key_type(&attr, PSA_KEY_TYPE_AES);
  psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_DECRYPT);
  psa_set_key_algorithm(&attr, PSA_ALG_CBC_NO_PADDING);
  psa_key_id_t keyId = 0;
  status = psa_import_key(&attr, key, keyLen, &keyId);
  psa_reset_key_attributes(&attr);
  if (status != PSA_SUCCESS) {
    return -1;
  }
  psa_cipher_operation_t op = psa_cipher_operation_init();
  status = psa_cipher_decrypt_setup(&op, keyId, PSA_ALG_CBC_NO_PADDING);
  if (status == PSA_SUCCESS) {
    status = psa_cipher_set_iv(&op, iv, IV_SIZE);
  }
  size_t outLen = 0;
  if (status == PSA_SUCCESS) {
    status = psa_cipher_update(&op, input, inputLen, output, inputLen, &outLen);
  }
  if (status == PSA_SUCCESS) {
    size_t finishLen = 0;
    status =
        psa_cipher_finish(&op, output + outLen, inputLen - outLen, &finishLen);
    outLen += finishLen;
  }
  psa_cipher_abort(&op);
  psa_destroy_key(keyId);
  return status == PSA_SUCCESS ? 0 : -1;
}
#endif

namespace {

static bool startsWith(const uint8_t *buffer,
                       size_t bufferLen,
                       const char *prefix) {
  const size_t prefixLen = strlen(prefix);
  return buffer != nullptr && bufferLen > prefixLen &&
         strncmp(reinterpret_cast<const char *>(buffer), prefix, prefixLen) ==
             0;
}

static bool makeCertificateCommonName(char *output, size_t capacity) {
  const char *name = Supla::RegisterDevice::getName();
  output[0] = '\0';
  if (name == nullptr) {
    return false;
  }

  size_t length = 0;
  for (; name[length] != '\0'; ++length) {
    const char c = name[length] == '/' ? ' ' : name[length];
    if (length == capacity - 1 ||
        !((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
          (c >= '0' && c <= '9') || c == ' ' || c == '-' || c == '_' ||
          c == '.')) {
      output[0] = '\0';
      return false;
    }
    output[length] = c;
  }
  // HTTP clients can trim spaces at the edges of a header value.
  if (length == 0 || output[0] == ' ' || output[length - 1] == ' ') {
    output[0] = '\0';
    return false;
  }
  output[length] = '\0';
  return true;
}

static bool matchesCertificateCommonName(const mbedtls_x509_name &subject,
                                         const char *expected) {
  const mbedtls_x509_buf *commonName = nullptr;
  for (auto *name = &subject; name != nullptr; name = name->next) {
    if (MBEDTLS_OID_CMP(MBEDTLS_OID_AT_CN, &name->oid) == 0) {
      if (commonName != nullptr) {
        return false;
      }
      commonName = &name->val;
    }
  }
  return commonName != nullptr && commonName->len == strlen(expected) &&
         memcmp(commonName->p, expected, commonName->len) == 0;
}

static bool validateHttpsCertificates(const uint8_t *serverCert,
                                      size_t serverCertLen,
                                      const uint8_t *prvtKey,
                                      size_t prvtKeyLen,
                                      const char *expectedCommonName) {
  if (serverCert == nullptr || prvtKey == nullptr || serverCertLen == 0 ||
      prvtKeyLen == 0) {
    return false;
  }

  mbedtls_x509_crt cert = {};
  mbedtls_x509_crt_init(&cert);
  int result = mbedtls_x509_crt_parse(
      &cert,
      reinterpret_cast<const unsigned char *>(serverCert),
      serverCertLen);
  if (result != 0) {
    SUPLA_LOG_ERROR("SERVER: failed to parse server certificate: -0x%04X",
                    -result);
    mbedtls_x509_crt_free(&cert);
    return false;
  }

  if (expectedCommonName != nullptr &&
      !matchesCertificateCommonName(cert.subject, expectedCommonName)) {
    SUPLA_LOG_ERROR("SERVER: expected a single HTTPS certificate CN \"%s\"",
                    expectedCommonName);
    mbedtls_x509_crt_free(&cert);
    return false;
  }

  mbedtls_pk_context pk = {};
  mbedtls_pk_init(&pk);
  result =
      mbedtls_pk_parse_key(&pk,
                           reinterpret_cast<const unsigned char *>(prvtKey),
                           prvtKeyLen,
                           nullptr,
                           0);
  if (result != 0) {
    SUPLA_LOG_ERROR("SERVER: failed to parse private key: -0x%04X", -result);
    mbedtls_pk_free(&pk);
    mbedtls_x509_crt_free(&cert);
    return false;
  }

//   result = mbedtls_pk_check_pair(&cert.pk, &pk);
//   if (result != 0) {
//  SUPLA_LOG_ERROR("SERVER: certificate and private key do not match: -0x%04X",
//                     -result);
//     mbedtls_pk_free(&pk);
//     mbedtls_x509_crt_free(&cert);
//     return false;
//   }

  mbedtls_pk_free(&pk);
  mbedtls_x509_crt_free(&cert);
  return true;
}

static bool validatePemHttpsCertificates(const uint8_t *serverCert,
                                         size_t serverCertLen,
                                         const uint8_t *prvtKey,
                                         size_t prvtKeyLen,
                                         const char *expectedCommonName =
                                             nullptr) {
  if (serverCert == nullptr || prvtKey == nullptr || serverCertLen == 0 ||
      prvtKeyLen == 0) {
    return false;
  }
  if (serverCert[serverCertLen - 1] != '\0') {
    SUPLA_LOG_WARNING("serverCert not valid, missing null terminator");
    return false;
  }
  if (prvtKey[prvtKeyLen - 1] != '\0') {
    SUPLA_LOG_WARNING("prvtKey not valid, missing null terminator");
    return false;
  }

  if (!startsWith(serverCert, serverCertLen, "-----BEGIN CERTIFICATE-----")) {
    SUPLA_LOG_WARNING("serverCert not valid, missing header");
    return false;
  }
  if (!startsWith(prvtKey, prvtKeyLen, "-----BEGIN PRIVATE KEY-----") &&
      !startsWith(prvtKey, prvtKeyLen, "-----BEGIN EC PRIVATE KEY-----") &&
      !startsWith(prvtKey, prvtKeyLen, "-----BEGIN RSA PRIVATE KEY-----")) {
    SUPLA_LOG_WARNING("prvtKey not valid, missing header");
    return false;
  }
  if (strstr(reinterpret_cast<const char *>(serverCert),
             "-----END CERTIFICATE-----") == nullptr) {
    SUPLA_LOG_WARNING("serverCert not valid, missing footer");
    return false;
  }
  if (strstr(reinterpret_cast<const char *>(prvtKey),
             "-----END PRIVATE KEY-----") == nullptr &&
      strstr(reinterpret_cast<const char *>(prvtKey),
             "-----END EC PRIVATE KEY-----") == nullptr &&
      strstr(reinterpret_cast<const char *>(prvtKey),
             "-----END RSA PRIVATE KEY-----") == nullptr) {
    SUPLA_LOG_WARNING("prvtKey not valid, missing footer");
    return false;
  }

  return validateHttpsCertificates(
      serverCert, serverCertLen, prvtKey, prvtKeyLen, expectedCommonName);
}

static bool looksLikePemPrivateKey(const uint8_t *prvtKey, size_t prvtKeyLen) {
  if (prvtKey == nullptr || prvtKeyLen == 0) {
    return false;
  }
  return startsWith(prvtKey, prvtKeyLen, "-----BEGIN PRIVATE KEY-----") ||
         startsWith(prvtKey, prvtKeyLen, "-----BEGIN EC PRIVATE KEY-----") ||
         startsWith(prvtKey, prvtKeyLen, "-----BEGIN RSA PRIVATE KEY-----");
}

static bool generateHttpsCertificates(char *serverCert,
                                      size_t serverCertLen,
                                      char *prvtKey,
                                      size_t prvtKeyLen,
                                      const char *commonName) {
#if defined(MBEDTLS_X509_CRT_WRITE_C) && defined(MBEDTLS_PK_WRITE_C) && \
    defined(MBEDTLS_PSA_CRYPTO_C)
  if (serverCert == nullptr || prvtKey == nullptr) {
    return false;
  }

  psa_status_t status = psa_crypto_init();
  if (status != PSA_SUCCESS) {
    SUPLA_LOG_ERROR("SERVER: failed to initialize PSA crypto: %d",
                    static_cast<int>(status));
    return false;
  }

  psa_key_attributes_t attrs = PSA_KEY_ATTRIBUTES_INIT;
  psa_set_key_type(&attrs, PSA_KEY_TYPE_RSA_KEY_PAIR);
  psa_set_key_bits(&attrs, HTTPS_RSA_KEY_BITS);
  psa_set_key_usage_flags(&attrs,
                          PSA_KEY_USAGE_SIGN_HASH | PSA_KEY_USAGE_EXPORT);
  psa_set_key_algorithm(&attrs, PSA_ALG_RSA_PKCS1V15_SIGN(PSA_ALG_SHA_256));

  psa_key_id_t keyId = 0;
  status = psa_generate_key(&attrs, &keyId);
  psa_reset_key_attributes(&attrs);
  if (status != PSA_SUCCESS) {
    SUPLA_LOG_ERROR("SERVER: failed to generate PSA RSA key: %d",
                    static_cast<int>(status));
    return false;
  }

  mbedtls_pk_context pk = {};
  mbedtls_x509write_cert crt = {};
  mbedtls_pk_init(&pk);
  mbedtls_x509write_crt_init(&crt);

  int result =
      mbedtls_pk_copy_from_psa(static_cast<mbedtls_svc_key_id_t>(keyId), &pk);
  if (result != 0) {
    SUPLA_LOG_ERROR("SERVER: failed to wrap PSA RSA key: -0x%04X", -result);
    psa_destroy_key(keyId);
    return false;
  }

  result = mbedtls_pk_write_key_pem(
      &pk, reinterpret_cast<unsigned char *>(prvtKey), prvtKeyLen);
  if (result != 0) {
    SUPLA_LOG_ERROR("SERVER: failed to write private key PEM: -0x%04X",
                    -result);
    mbedtls_pk_free(&pk);
    psa_destroy_key(keyId);
    return false;
  }

  uint8_t serial[16] = {};
  Supla::fillRandom(serial, sizeof(serial));
  result = mbedtls_x509write_crt_set_serial_raw(&crt, serial, sizeof(serial));
  if (result != 0) {
    SUPLA_LOG_ERROR("SERVER: failed to set certificate serial: -0x%04X",
                    -result);
    mbedtls_x509write_crt_free(&crt);
    mbedtls_pk_free(&pk);
    psa_destroy_key(keyId);
    return false;
  }

  result = mbedtls_x509write_crt_set_issuer_name(&crt, "C=PL,O=SUPLA,CN=SUPLA");
  if (result != 0) {
    SUPLA_LOG_ERROR("SERVER: failed to set issuer name: -0x%04X", -result);
    mbedtls_x509write_crt_free(&crt);
    mbedtls_pk_free(&pk);
    psa_destroy_key(keyId);
    return false;
  }

  char subjectName[128] = {};
  snprintf(subjectName, sizeof(subjectName), "C=PL,O=SUPLA,CN=%s", commonName);
  result = mbedtls_x509write_crt_set_subject_name(&crt, subjectName);
  if (result != 0) {
    SUPLA_LOG_ERROR("SERVER: failed to set subject name: -0x%04X", -result);
    mbedtls_x509write_crt_free(&crt);
    mbedtls_pk_free(&pk);
    psa_destroy_key(keyId);
    return false;
  }

  mbedtls_x509write_crt_set_subject_key(&crt, &pk);
  mbedtls_x509write_crt_set_issuer_key(&crt, &pk);
  mbedtls_x509write_crt_set_md_alg(&crt, MBEDTLS_MD_SHA256);
  mbedtls_x509write_crt_set_validity(&crt, "20000101000000", "20991231235959");
  mbedtls_x509write_crt_set_basic_constraints(&crt, 0, -1);

  result = mbedtls_x509write_crt_pem(
      &crt, reinterpret_cast<unsigned char *>(serverCert), serverCertLen);
  if (result != 0) {
    SUPLA_LOG_ERROR("SERVER: failed to write server certificate PEM: -0x%04X",
                    -result);
    mbedtls_x509write_crt_free(&crt);
    mbedtls_pk_free(&pk);
    psa_destroy_key(keyId);
    return false;
  }

  mbedtls_x509write_crt_free(&crt);
  mbedtls_pk_free(&pk);
  psa_destroy_key(keyId);
  return true;
#else
#error "Missing menuconfig flags for certificate generation"
  (void)(serverCert);
  (void)(serverCertLen);
  (void)(prvtKey);
  (void)(prvtKeyLen);
  (void)(commonName);
  SUPLA_LOG_ERROR("SERVER: HTTPS certificate generation is not available");
  return false;
#endif
}

}  // namespace

// request: GET /favicon.ico
// no auth required, just send the icon
esp_err_t getFavicon(httpd_req_t *req) {
  if (!validateHost(req)) {
    return ESP_OK;
  }
  SUPLA_LOG_DEBUG("SERVER: get favicon.ico");
  if (srvInst) {
    srvInst->notifyClientConnected();
    srvInst->setCertificateCommonNameHeader(req);
  }
  httpd_resp_set_type(req, "image/x-icon");
  httpd_resp_send(req, (const char *)(Supla::favico), sizeof(Supla::favico));
  return ESP_OK;
}

// request: GET/POST /
// - if not authorized, redirect to /login or /setup
esp_err_t rootHandler(httpd_req_t *req) {
  if (!validateHost(req)) {
    return ESP_OK;
  }
  setFrameProtectionHeaders(req);
  srvInst->setCertificateCommonNameHeader(req);
  srvInst->reloadSaltPassword();
  char sessionCookie[256] = {};
  if (req->method == HTTP_GET) {
    SUPLA_LOG_DEBUG("SERVER: get request");
    if (srvInst->htmlGenerator) {
      if (!srvInst->ensureAuthorized(
              req, sessionCookie, sizeof(sessionCookie))) {
        return srvInst->redirect(req, 303, srvInst->loginOrSetupUrl(), "main");
      } else {
        Supla::EspIdfSender sender(req,
                                   srvInst->getSendBufPtr(),
                                   Supla::EspIdfSender::kBufferSize);
        srvInst->htmlGenerator->sendPage(
            &sender, srvInst->dataSaved, srvInst->isHttpsEnalbled());
      }
      srvInst->dataSaved = false;
    }
    return ESP_OK;
  } else if (req->method == HTTP_POST) {
    // request: POST /
    SUPLA_LOG_DEBUG("SERVER: post request");
    if (!srvInst->ensureAuthorized(req, sessionCookie, sizeof(sessionCookie))) {
      return srvInst->redirect(req, 303, srvInst->loginOrSetupUrl(), "main");
    }
    auto postResult = srvInst->handlePost(req);
    if (postResult == Supla::EspIdfWebServer::PostRequestResult::OK) {
      SUPLA_LOG_DEBUG("SERVER: post request handled OK, redirecting to /");
      auto redirectResult = srvInst->redirect(req, 303, "/", "deleted");
      SUPLA_LOG_DEBUG("SERVER: redirect result %d", redirectResult);
      if (redirectResult != ESP_OK) {
        httpd_resp_send_err(
            req, HTTPD_500_INTERNAL_SERVER_ERROR, "Redirect failed");
      }
      return ESP_OK;
    }
    switch (postResult) {
      case Supla::EspIdfWebServer::PostRequestResult::TIMEOUT:
        httpd_resp_send_err(req, HTTPD_408_REQ_TIMEOUT, "Request timeout");
        break;
      case Supla::EspIdfWebServer::PostRequestResult::CSRF_INVALID:
        httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Invalid CSRF token");
        break;
      case Supla::EspIdfWebServer::PostRequestResult::INVALID_REQUEST:
      default:
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid POST request");
        break;
    }
    return ESP_OK;
  }

  return ESP_FAIL;
}

// request: GET/POST /login
esp_err_t loginHandler(httpd_req_t *req) {
  if (!validateHost(req)) {
    return ESP_OK;
  }
  setFrameProtectionHeaders(req);
  srvInst->setCertificateCommonNameHeader(req);
  srvInst->reloadSaltPassword();

  srvInst->notifyClientConnected();
  if (!srvInst->isPasswordConfigured()) {
    SUPLA_LOG_DEBUG(
        "SERVER: login request without password configured redirect to setup");
    return srvInst->redirect(req, 303, srvInst->loginOrSetupUrl(), "deleted");
  }
  char sessionCookie[256] = {};
  if (req->method == HTTP_GET) {
    SUPLA_LOG_DEBUG("SERVER: GET login request");
    if (srvInst->htmlGenerator) {
      if (srvInst->ensureAuthorized(
              req, sessionCookie, sizeof(sessionCookie))) {
        SUPLA_LOG_DEBUG("SERVER: already authorized, redirect to root");
        srvInst->redirect(req, 303, "/", "deleted");
        return ESP_OK;
      }
      SUPLA_LOG_DEBUG("SERVER: not authorized, send login page");
      Supla::EspIdfSender sender(
          req, srvInst->getSendBufPtr(), Supla::EspIdfSender::kBufferSize);
      srvInst->htmlGenerator->sendLoginPage(&sender);
    }
    return ESP_OK;
  } else if (req->method == HTTP_POST) {
    SUPLA_LOG_DEBUG("SERVER: POST login request");

    if (srvInst->htmlGenerator) {
      bool loginResult =
          srvInst->login(req, nullptr, sessionCookie, sizeof(sessionCookie));
      SUPLA_LOG_DEBUG("SERVER: login result %d", loginResult);
      if (!loginResult &&
          !srvInst->ensureAuthorized(
              req, sessionCookie, sizeof(sessionCookie), true)) {
        const bool loginBlocked = srvInst->isAuthorizationBlocked(req);
        const char *loginLog = loginBlocked
                                  ? "Login blocked: too many failed attempts"
                                  : "Failed login attempt";
        srvInst->addSecurityLog(req, loginLog);
        SUPLA_LOG_DEBUG("SERVER: login failed, send login page");
        Supla::EspIdfSender sender(req,
                                   srvInst->getSendBufPtr(),
                                   Supla::EspIdfSender::kBufferSize);
        if (loginBlocked) {
          srvInst->htmlGenerator->sendLoginBlockedPage(&sender);
        } else {
          srvInst->htmlGenerator->sendLoginPage(&sender, true);
        }
      } else {
        // redirect based on cookie value
        srvInst->addSecurityLog(req, "Successful login");
        SUPLA_LOG_DEBUG("SERVER: login success, redirect to root or beta");
        srvInst->redirect(req, 303, nullptr, "deleted");
      }
    }
    return ESP_OK;
  }
  SUPLA_LOG_DEBUG("SERVER: unknown request method");
  return ESP_FAIL;
}

// request: POST /logout
esp_err_t logoutHandler(httpd_req_t *req) {
  if (!validateHost(req)) {
    return ESP_OK;
  }
  setFrameProtectionHeaders(req);
  SUPLA_LOG_DEBUG("SERVER: post logout request");
  srvInst->reloadSaltPassword();
  srvInst->setCertificateCommonNameHeader(req);

  char csrfToken[65] = {};
  if (!readCsrfTokenFromBody(req, csrfToken, sizeof(csrfToken)) ||
      !srvInst->isCsrfTokenValid(csrfToken)) {
    SUPLA_LOG_WARNING("Invalid CSRF token on logout request");
    httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Invalid CSRF token");
    return ESP_OK;
  }

  char sessionCookie[256] = {};
  if (!srvInst->ensureAuthorized(req, sessionCookie, sizeof(sessionCookie))) {
    httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Valid session required");
    return ESP_OK;
  }

  if (srvInst->htmlGenerator) {
    srvInst->handleLogout(req);
    srvInst->redirect(req, 303, srvInst->loginOrSetupUrl(), "deleted");
  }
  return ESP_OK;
}

// request: GET/POST /setup
esp_err_t setupHandler(httpd_req_t *req) {
  if (!validateHost(req)) {
    return ESP_OK;
  }
  setFrameProtectionHeaders(req);
  srvInst->reloadSaltPassword();
  srvInst->setCertificateCommonNameHeader(req);

  char sessionCookie[256] = {};
  if (req->method == HTTP_GET) {
    SUPLA_LOG_DEBUG("SERVER: GET setup request");
    if (srvInst->htmlGenerator) {
      Supla::EspIdfSender sender(
          req, srvInst->getSendBufPtr(), Supla::EspIdfSender::kBufferSize);
      if (!srvInst->isPasswordConfigured()) {
        srvInst->htmlGenerator->sendSetupPage(&sender, false);
      } else if (srvInst->ensureAuthorized(
                     req, sessionCookie, sizeof(sessionCookie))) {
        srvInst->htmlGenerator->sendSetupPage(&sender, true);
      } else {
        return srvInst->redirect(req, 303, "/login");
      }
    }
    return ESP_OK;
  } else if (req->method == HTTP_POST) {
    SUPLA_LOG_DEBUG("SERVER: POST setup request");
    if (srvInst->htmlGenerator) {
      if (!srvInst->isPasswordConfigured() ||
          srvInst->ensureAuthorized(
              req, sessionCookie, sizeof(sessionCookie))) {
        auto setupResult =
            srvInst->handleSetup(req, sessionCookie, sizeof(sessionCookie));
        if (setupResult != Supla::SetupRequestResult::OK) {
          Supla::EspIdfSender sender(req,
                                     srvInst->getSendBufPtr(),
                                     Supla::EspIdfSender::kBufferSize);
          srvInst->htmlGenerator->sendSetupPage(
              &sender, srvInst->isPasswordConfigured(), setupResult);
        } else {
          srvInst->redirect(req, 303, nullptr, "deleted");
        }
      }
    }
    return ESP_OK;
  }
  return ESP_FAIL;
}

// request: GET /logs
// - if not authorized, redirect to /login or /setup
esp_err_t logsHandler(httpd_req_t *req) {
  if (!validateHost(req)) {
    return ESP_OK;
  }
  setFrameProtectionHeaders(req);
  srvInst->setCertificateCommonNameHeader(req);
  srvInst->reloadSaltPassword();
  char sessionCookie[256] = {};
  if (req->method == HTTP_GET) {
    SUPLA_LOG_DEBUG("SERVER: get request");
    if (srvInst->htmlGenerator) {
      if (!srvInst->ensureAuthorized(
              req, sessionCookie, sizeof(sessionCookie))) {
        return srvInst->redirect(req, 303, srvInst->loginOrSetupUrl(), "main");
      } else {
        Supla::EspIdfSender sender(req,
                                   srvInst->getSendBufPtr(),
                                   Supla::EspIdfSender::kBufferSize);
        srvInst->htmlGenerator->sendLogsPage(&sender,
                                             srvInst->isHttpsEnalbled());
      }
      srvInst->dataSaved = false;
    }
    return ESP_OK;
  }

  return ESP_FAIL;
}

// request: GET/POST /beta
esp_err_t betaHandler(httpd_req_t *req) {
  if (!validateHost(req)) {
    return ESP_OK;
  }
  setFrameProtectionHeaders(req);
  srvInst->reloadSaltPassword();
  srvInst->setCertificateCommonNameHeader(req);

  char sessionCookie[256] = {};
  if (req->method == HTTP_GET) {
    SUPLA_LOG_DEBUG("SERVER: get beta request");
    if (srvInst->htmlGenerator) {
      if (!srvInst->ensureAuthorized(
              req, sessionCookie, sizeof(sessionCookie))) {
        return srvInst->redirect(req, 303, srvInst->loginOrSetupUrl(), "beta");
      } else {
        Supla::EspIdfSender sender(req,
                                   srvInst->getSendBufPtr(),
                                   Supla::EspIdfSender::kBufferSize);
        srvInst->htmlGenerator->sendBetaPage(
            &sender, srvInst->dataSaved, srvInst->isHttpsEnalbled());
      }
      srvInst->dataSaved = false;
    }

    return ESP_OK;
  } else if (req->method == HTTP_POST) {
    SUPLA_LOG_DEBUG("SERVER: beta post request");
    if (!srvInst->ensureAuthorized(req, sessionCookie, sizeof(sessionCookie))) {
      return srvInst->redirect(req, 303, srvInst->loginOrSetupUrl(), "beta");
    }
    auto postResult = srvInst->handlePost(req, true);
    if (postResult == Supla::EspIdfWebServer::PostRequestResult::OK) {
      SUPLA_LOG_DEBUG(
          "SERVER: beta post request handled OK, redirecting to /beta");
      auto redirectResult = srvInst->redirect(req, 303, "/beta", "deleted");
      SUPLA_LOG_DEBUG("SERVER: redirect result %d", redirectResult);
      if (redirectResult != ESP_OK) {
        httpd_resp_send_err(
            req, HTTPD_500_INTERNAL_SERVER_ERROR, "Redirect failed");
      }
      return ESP_OK;
    }
    switch (postResult) {
      case Supla::EspIdfWebServer::PostRequestResult::TIMEOUT:
        httpd_resp_send_err(req, HTTPD_408_REQ_TIMEOUT, "Request timeout");
        break;
      case Supla::EspIdfWebServer::PostRequestResult::CSRF_INVALID:
        httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Invalid CSRF token");
        break;
      case Supla::EspIdfWebServer::PostRequestResult::INVALID_REQUEST:
      default:
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid POST request");
        break;
    }
    return ESP_OK;
  }

  return ESP_FAIL;
}

esp_err_t Supla::EspIdfWebServer::customPageHandler(httpd_req_t *req) {
  if (srvInst == nullptr || req == nullptr) {
    if (req != nullptr) {
      httpd_resp_send_err(
          req, HTTPD_500_INTERNAL_SERVER_ERROR, "Web server unavailable");
    }
    return ESP_OK;
  }

  auto *page = static_cast<const Supla::EspIdfWebServer::CustomPage *>(
      req->user_ctx);
  return srvInst->handleCustomPage(req, page);
}

/**
 * Custom URI matcher that will catch all URLs for http->https redirect
 *
 * @param reference_uri
 * @param uri_to_match
 * @param match_upto
 *
 * @return true
 */
httpd_uri_t uriRoot = {.uri = "/",
                       .method = static_cast<httpd_method_t>(HTTP_ANY),
                       .handler = rootHandler,
                       .user_ctx = NULL};

httpd_uri_t uriBeta = {.uri = "/beta",
                       .method = static_cast<httpd_method_t>(HTTP_ANY),
                       .handler = betaHandler,
                       .user_ctx = NULL};

httpd_uri_t uriFavicon = {.uri = "/favicon.ico",
                          .method = HTTP_GET,
                          .handler = getFavicon,
                          .user_ctx = NULL};

httpd_uri_t uriLogout = {.uri = "/logout",
                         .method = HTTP_POST,
                         .handler = logoutHandler,
                         .user_ctx = NULL};

httpd_uri_t uriLogin = {.uri = "/login",
                        .method = static_cast<httpd_method_t>(HTTP_ANY),
                        .handler = loginHandler,
                        .user_ctx = NULL};

httpd_uri_t uriSetup = {.uri = "/setup",
                        .method = static_cast<httpd_method_t>(HTTP_ANY),
                        .handler = setupHandler,
                        .user_ctx = NULL};

httpd_uri_t uriLogs = {.uri = "/logs",
                       .method = static_cast<httpd_method_t>(HTTP_ANY),
                       .handler = logsHandler,
                       .user_ctx = NULL};

/**
 * Custom URI matcher that will catch all URLs for http->https redirect
 */
bool uriMatchAll(const char *reference_uri,
                 const char *uri_to_match,
                 size_t match_upto) {
  return true;
}

esp_err_t redirectHandler(httpd_req_t *req) {
  if (req->uri[0] != '/' || req->uri[1] == '/') {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid redirect path");
    return ESP_OK;
  }
  for (const char *p = req->uri; *p; p++) {
    if (*p == '\\' || static_cast<unsigned char>(*p) < 0x20 || *p == 0x7f) {
      httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid redirect path");
      return ESP_OK;
    }
  }

#if defined(CONFIG_LWIP_IPV6) && CONFIG_LWIP_IPV6
  struct sockaddr_storage addr = {};
#else
  struct sockaddr_in addr = {};
#endif
  socklen_t addrLen = sizeof(addr);
  int sockfd = httpd_req_to_sockfd(req);
  if (getsockname(sockfd, reinterpret_cast<struct sockaddr *>(&addr),
                  &addrLen) != 0) {
    httpd_resp_send_err(
        req, HTTPD_500_INTERNAL_SERVER_ERROR, "Local address unavailable");
    return ESP_OK;
  }

  char host[48] = {};
  bool ipv6 = false;
  const char *converted = nullptr;
#if defined(CONFIG_LWIP_IPV6) && CONFIG_LWIP_IPV6
  if (addr.ss_family == AF_INET6) {
    auto *addr6 = reinterpret_cast<struct sockaddr_in6 *>(&addr);
    if (IN6_IS_ADDR_V4MAPPED(&addr6->sin6_addr)) {
      struct in_addr addr4 = {};
      memcpy(&addr4, &addr6->sin6_addr.s6_addr[12], sizeof(addr4));
      converted = inet_ntop(AF_INET, &addr4, host, sizeof(host));
    } else {
      converted = inet_ntop(AF_INET6, &addr6->sin6_addr, host, sizeof(host));
      ipv6 = true;
    }
  } else if (addr.ss_family == AF_INET) {
#else
  if (addr.sin_family == AF_INET) {
#endif
    auto *addr4 = reinterpret_cast<struct sockaddr_in *>(&addr);
    converted = inet_ntop(AF_INET, &addr4->sin_addr, host, sizeof(host));
  }
  if (converted == nullptr) {
    httpd_resp_send_err(
        req, HTTPD_500_INTERNAL_SERVER_ERROR, "Local address unavailable");
    return ESP_OK;
  }

  char httpsUrl[600];
  int length = snprintf(httpsUrl, sizeof(httpsUrl),
                         ipv6 ? "https://[%s]%s" : "https://%s%s",
                         host, req->uri);
  if (length < 0 || static_cast<size_t>(length) >= sizeof(httpsUrl)) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Redirect URL too long");
    return ESP_OK;
  }
  SUPLA_LOG_DEBUG("SERVER: redirect to %s (uri: %s)", httpsUrl, req->uri);

  httpd_resp_set_status(req, "301 Moved Permanently");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  srvInst->setCertificateCommonNameHeader(req);
  httpd_resp_set_hdr(req, "Location", httpsUrl);
  httpd_resp_send(req, NULL, 0);
  return ESP_OK;
}

Supla::EspIdfWebServer::EspIdfWebServer(Supla::HtmlGenerator *generator,
                                        WebServerMode mode)
    : WebServer(generator), webServerMode(mode) {
  srvInst = this;
}

Supla::EspIdfWebServer::~EspIdfWebServer() {
  srvInst = nullptr;
  cleanupCerts();
}

void Supla::EspIdfWebServer::setCertificateCommonNameHeader(
    httpd_req_t *req) const {
  if (certificateCommonName[0] != '\0') {
    httpd_resp_set_hdr(req, "CN", certificateCommonName);
  }
}

bool Supla::EspIdfWebServer::CustomPostRequest::getValue(
    const char *field, char *value, size_t valueLen) const {
  if (body == nullptr || bodyLen == 0 || field == nullptr ||
      field[0] == '\0' || value == nullptr || valueLen == 0 ||
      valueLen > static_cast<size_t>(INT_MAX)) {
    return false;
  }

  value[0] = '\0';
  std::unique_ptr<char[]> decoded(new (std::nothrow) char[bodyLen + 1]());
  if (!decoded ||
      httpd_query_key_value(body, field, decoded.get(), bodyLen + 1) !=
          ESP_OK) {
    return false;
  }

  if (!urlDecodeInplace(decoded.get(), static_cast<int>(bodyLen + 1))) {
    return false;
  }
  const size_t decodedLen = strlen(decoded.get());
  if (decodedLen >= valueLen) {
    return false;
  }
  memcpy(value, decoded.get(), decodedLen + 1);
  return true;
}

bool Supla::EspIdfWebServer::registerCustomPage(const CustomPage *page) {
  const char *uri = page && page->uri ? page->uri : "<null>";
  // The log macros can compile out their arguments when logging is disabled.
  (void)uri;
  if (page == nullptr || page->uri == nullptr || page->uri[0] != '/') {
    SUPLA_LOG_ERROR("SERVER: rejecting custom page with invalid URI: %s", uri);
    return false;
  }

  if (page->getHandler == nullptr && page->postHandler == nullptr) {
    SUPLA_LOG_ERROR("SERVER: rejecting custom page %s without a handler", uri);
    return false;
  }

  if (serverHttps || serverHttp) {
    SUPLA_LOG_ERROR(
        "SERVER: rejecting custom page %s because the server is running", uri);
    return false;
  }

  if (customPageUriMethodConflicts(page)) {
    SUPLA_LOG_ERROR(
        "SERVER: rejecting custom page %s because URI/method is already "
        "registered",
        uri);
    return false;
  }

  if (customPageHandlerCount() +
          (page->getHandler != nullptr ? 1U : 0U) +
          (page->postHandler != nullptr ? 1U : 0U) >
      static_cast<size_t>(UINT16_MAX - HTTPS_STANDARD_URI_HANDLER_COUNT)) {
    SUPLA_LOG_ERROR("SERVER: rejecting custom page %s: URI handler limit "
                    "would be exceeded",
                    uri);
    return false;
  }

  customPages.push_back(page);
  SUPLA_LOG_INFO("SERVER: registered custom page %s (GET=%d POST=%d)",
                 uri,
                 page->getHandler != nullptr,
                 page->postHandler != nullptr);
  return true;
}

bool Supla::EspIdfWebServer::customPageUriMethodConflicts(
    const CustomPage *page) const {
  if (page == nullptr || page->uri == nullptr) {
    return true;
  }

  struct StandardUriMethod {
    const char *uri;
    httpd_method_t method;
  };
  static constexpr StandardUriMethod standardHandlers[] = {
      {"/", static_cast<httpd_method_t>(HTTP_ANY)},
      {"/beta", static_cast<httpd_method_t>(HTTP_ANY)},
      {"/favicon.ico", HTTP_GET},
      {"/login", static_cast<httpd_method_t>(HTTP_ANY)},
      {"/logout", HTTP_POST},
      {"/setup", static_cast<httpd_method_t>(HTTP_ANY)},
      {"/logs", static_cast<httpd_method_t>(HTTP_ANY)},
  };

  auto methodsConflict = [](httpd_method_t left, httpd_method_t right) {
    return left == HTTP_ANY || right == HTTP_ANY || left == right;
  };
  auto uriMethodConflicts = [&](const char *uri, httpd_method_t method) {
    for (const auto &standard : standardHandlers) {
      if (strcmp(uri, standard.uri) == 0 &&
          methodsConflict(method, standard.method)) {
        return true;
      }
    }
    for (const auto *registered : customPages) {
      if (registered == nullptr || registered->uri == nullptr ||
          strcmp(uri, registered->uri) != 0) {
        continue;
      }
      if ((registered->getHandler != nullptr &&
           methodsConflict(method, HTTP_GET)) ||
          (registered->postHandler != nullptr &&
           methodsConflict(method, HTTP_POST))) {
        return true;
      }
    }
    return false;
  };

  return (page->getHandler != nullptr &&
          uriMethodConflicts(page->uri, HTTP_GET)) ||
         (page->postHandler != nullptr &&
          uriMethodConflicts(page->uri, HTTP_POST));
}

size_t Supla::EspIdfWebServer::customPageHandlerCount() const {
  size_t count = 0;
  for (const auto *page : customPages) {
    if (page == nullptr) {
      continue;
    }
    if (page->getHandler != nullptr) {
      count++;
    }
    if (page->postHandler != nullptr) {
      count++;
    }
  }
  return count;
}

bool Supla::EspIdfWebServer::registerCustomPageHandlers(httpd_handle_t server) {
  for (const auto *page : customPages) {
    if (page == nullptr) {
      continue;
    }

    if (page->getHandler != nullptr) {
      httpd_uri_t uri = {.uri = page->uri,
                         .method = HTTP_GET,
                         .handler = &Supla::EspIdfWebServer::customPageHandler,
                         .user_ctx = const_cast<CustomPage *>(page)};
      esp_err_t result = httpd_register_uri_handler(server, &uri);
      if (result != ESP_OK) {
        SUPLA_LOG_ERROR(
            "SERVER: failed to register custom GET page %s: %d", page->uri,
            result);
        return false;
      }
    }

    if (page->postHandler != nullptr) {
      httpd_uri_t uri = {.uri = page->uri,
                         .method = HTTP_POST,
                         .handler = &Supla::EspIdfWebServer::customPageHandler,
                         .user_ctx = const_cast<CustomPage *>(page)};
      esp_err_t result = httpd_register_uri_handler(server, &uri);
      if (result != ESP_OK) {
        SUPLA_LOG_ERROR(
            "SERVER: failed to register custom POST page %s: %d", page->uri,
            result);
        return false;
      }
    }
  }
  return true;
}

bool Supla::EspIdfWebServer::readCustomPostBody(httpd_req_t *req,
                                                char **postBody,
                                                size_t *postBodyLen) {
  if (req == nullptr || postBody == nullptr || postBodyLen == nullptr) {
    return false;
  }

  *postBody = nullptr;
  *postBodyLen = 0;
  if (req->content_len >= CUSTOM_POST_BODY_MAX_SIZE) {
    SUPLA_LOG_WARNING("SERVER: custom POST body is too large: %zu",
                      req->content_len);
    httpd_resp_send_err(
        req, HTTPD_413_CONTENT_TOO_LARGE, "POST body too large");
    return false;
  }

  const size_t bodyLen = req->content_len;
  char *body = new (std::nothrow) char[bodyLen + 1];
  if (body == nullptr) {
    SUPLA_LOG_ERROR("SERVER: failed to allocate custom POST body");
    httpd_resp_send_err(
        req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
    return false;
  }

  size_t remaining = bodyLen;
  size_t offset = 0;
  while (remaining > 0) {
    int ret = httpd_req_recv(req, body + offset, remaining);
    if (ret <= 0) {
      delete[] body;
      if (ret == HTTPD_SOCK_ERR_TIMEOUT) {
        httpd_resp_send_err(req, HTTPD_408_REQ_TIMEOUT, "Request timeout");
      } else {
        httpd_resp_send_err(
            req, HTTPD_400_BAD_REQUEST, "Invalid POST request");
      }
      return false;
    }
    offset += static_cast<size_t>(ret);
    remaining -= static_cast<size_t>(ret);
  }

  body[offset] = '\0';
  char csrfToken[65] = {};
  if (httpd_query_key_value(body, "csrf", csrfToken, sizeof(csrfToken)) !=
          ESP_OK ||
      !isCsrfTokenValid(csrfToken)) {
    SUPLA_LOG_WARNING("SERVER: invalid CSRF token on custom page POST");
    delete[] body;
    httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Invalid CSRF token");
    return false;
  }

  *postBody = body;
  *postBodyLen = offset;
  return true;
}

esp_err_t Supla::EspIdfWebServer::handleCustomPage(
    httpd_req_t *req, const CustomPage *page) {
  if (req != nullptr && !validateHost(req)) {
    return ESP_OK;
  }
  if (req != nullptr) {
    setFrameProtectionHeaders(req);
  }
  if (req == nullptr || page == nullptr) {
    if (req != nullptr) {
      httpd_resp_send_err(
          req, HTTPD_404_NOT_FOUND, "Custom page not found");
    }
    return ESP_OK;
  }

  CustomPageGetHandler getCallback = nullptr;
  CustomPagePostHandler postCallback = nullptr;
  if (req->method == HTTP_GET) {
    getCallback = page->getHandler;
  } else if (req->method == HTTP_POST) {
    postCallback = page->postHandler;
  }
  if ((req->method == HTTP_GET && getCallback == nullptr) ||
      (req->method == HTTP_POST && postCallback == nullptr) ||
      (req->method != HTTP_GET && req->method != HTTP_POST)) {
    httpd_resp_send_err(
        req, HTTPD_405_METHOD_NOT_ALLOWED, "Method not allowed");
    return ESP_OK;
  }

  setCertificateCommonNameHeader(req);
  const bool httpOnly = resolveWebServerMode() == WebServerMode::HttpOnly;
  reloadSaltPassword();

  const bool passwordConfigured = isPasswordConfigured();
  if (!httpOnly && !passwordConfigured &&
      page->factoryDefaultPolicy ==
          CustomPageFactoryDefaultPolicy::RedirectToSetup) {
    notifyClientConnected(req->method == HTTP_POST);
    if (req->method == HTTP_POST) {
      char *postBody = nullptr;
      size_t postBodyLen = 0;
      if (!readCustomPostBody(req, &postBody, &postBodyLen)) {
        return ESP_OK;
      }
      delete[] postBody;
    }
    return redirect(req, 303, "/setup");
  }

  char sessionCookie[256] = {};
  if (!httpOnly && passwordConfigured) {
    if (!ensureAuthorized(req, sessionCookie, sizeof(sessionCookie))) {
      return redirect(req, 303, loginOrSetupUrl(), "main");
    }
    if (req->method == HTTP_POST) {
      notifyClientConnected(true);
    }
  } else {
    notifyClientConnected(req->method == HTTP_POST);
  }

  if (req->method == HTTP_GET) {
    return getCallback(req, page->userData);
  }

  char *postBody = nullptr;
  size_t postBodyLen = 0;
  if (!readCustomPostBody(req, &postBody, &postBodyLen)) {
    return ESP_OK;
  }
  CustomPostRequest postRequest(postBody, postBodyLen);
  esp_err_t result = postCallback(req, postRequest, page->userData);
  delete[] postBody;
  return result;
}

void Supla::EspIdfWebServer::setWebServerMode(WebServerMode mode) {
  webServerMode = mode;
}

Supla::WebServer::WebServerMode Supla::EspIdfWebServer::getWebServerMode()
    const {
  return webServerMode;
}

esp_err_t Supla::EspIdfWebServer::redirect(httpd_req_t *req,
                                           int code,
                                           const char *destination,
                                           const char *cookieRedirect) {
  char buf[100] = {};
  if (cookieRedirect) {
    int maxAge = 360;
    if (strcmp(cookieRedirect, "deleted") == 0) {
      maxAge = 0;
    }
    snprintf(
        buf,
        sizeof(buf),
        "redirect_to=%s; Path=/; HttpOnly; Secure; SameSite=Lax; Max-Age=%d",
        cookieRedirect,
        maxAge);
    httpd_resp_set_hdr(req, "Set-Cookie", buf);
    SUPLA_LOG_DEBUG("SERVER: Set-Cookie: %s", buf);
  }

  switch (code) {
    default:
    case 302: {
      httpd_resp_set_status(req, "302 Found");
      break;
    }
    case 303: {
      httpd_resp_set_status(req, "303 See Other");
      break;
    }
  }
  if (destination) {
    httpd_resp_set_hdr(req, "Location", destination);
  } else {
    bool redirectToRoot = true;
    char buf[10] = {};
    size_t len = sizeof(buf);
    if (httpd_req_get_cookie_val(req, "redirect_to", buf, &len) == ESP_OK) {
      if (strcmp(buf, "beta") == 0) {
        redirectToRoot = false;
      }
    }

    httpd_resp_set_hdr(req, "Location", redirectToRoot ? "/" : "/beta");
  }
  httpd_resp_send(req, "Supla", 5);
  return ESP_OK;
}

bool Supla::EspIdfWebServer::isAuthorizationBlocked(httpd_req_t *req) {
  WebLoginLimiter::Address address;
  if (!getLoginAddressFromReq(req, &address) ||
      loginLimiter.isBlocked(address, millis())) {
    SUPLA_LOG_WARNING("SERVER: login source blocked or no source slot");
    return true;
  }
  return false;
}

bool Supla::EspIdfWebServer::isSessionCookieValid(const char *sessionCookie) {
  if (sessionCookie == nullptr) {
    return false;
  }
  // extract timestamp:
  char timestampStr[20] = {};
  const char *separator = strchr(sessionCookie, '|');
  if (separator == nullptr || separator - sessionCookie > 19) {
    SUPLA_LOG_WARNING("SERVER: invalid session cookie: missing separator");
    return false;
  }

  strncpy(timestampStr, sessionCookie, separator - sessionCookie);
  timestampStr[separator - sessionCookie] = '\0';
  uint32_t timestamp = atoi(timestampStr);
  if (millis() - timestamp > SESSION_EXPIRATION_MS) {
    SUPLA_LOG_WARNING("SERVER: invalid session cookie: expired");
    return false;
  }

  // check hmac:
  char sessionHmacHex[65] = {};
  const char *receivedHmac = separator + 1;
  const size_t hmacLength = sizeof(sessionHmacHex) - 1;
  if (strnlen(receivedHmac, sizeof(sessionHmacHex)) != hmacLength) {
    SUPLA_LOG_WARNING("SERVER: invalid session cookie: hmac length");
    return false;
  }
  char key[65] = {};
  generateHexString(sessionSecret, key, sizeof(sessionSecret));
  if (!Supla::Crypto::hmacSha256Hex(key,
                               strlen(key),
                               timestampStr,
                               strlen(timestampStr),
                               sessionHmacHex,
                               sizeof(sessionHmacHex))) {
    SUPLA_LOG_WARNING("SERVER: session hmac calculation failed");
    return false;
  }
  if (Supla::Crypto::constantTimeEqual(
          sessionHmacHex, receivedHmac, hmacLength)) {
    return true;
  }

  SUPLA_LOG_WARNING("SERVER: invalid session cookie: hmac mismatch");
  //  SUPLA_LOG_WARNING("SERVER: expected: %s, received: %s", sessionHmacHex,
  //                    separator + 1);
  return false;
}

bool Supla::EspIdfWebServer::ensureAuthorized(httpd_req_t *req,
                                              char *sessionCookie,
                                              int sessionCookieLen,
                                              bool loginFailed) {
  notifyClientConnected();
  reloadSaltPassword();

  if (resolveWebServerMode() == WebServerMode::HttpOnly) {
    // Plain HTTP mode keeps the legacy behavior without login.
    return true;
  }

  size_t len = sessionCookieLen;
  if (httpd_req_get_cookie_val(req, "session", sessionCookie, &len) == ESP_OK) {
    if (isSessionCookieValid(sessionCookie)) {
      httpd_resp_set_hdr(req, "Auth-Status", "ok");
      // renew cookie
      SUPLA_LOG_DEBUG("SERVER: renewing session cookie");
      setSessionCookie(req, sessionCookie, sessionCookieLen);
      SUPLA_LOG_DEBUG("SERVER: session cookie renewed");

      return true;
    }
  }

  // Missing, expired and invalid cookies all require a new login. Only
  // password verification failures contribute to the login throttle.
  if (!loginFailed) {
    httpd_resp_set_hdr(req, "Auth-Status", "login-required");
  }
  return false;
}

Supla::EspIdfWebServer::PostRequestResult Supla::EspIdfWebServer::handlePost(
    httpd_req_t *req, bool beta) {
  notifyClientConnected(true);
  auto cfg = Supla::Storage::ConfigInstance();
  char email[SUPLA_EMAIL_MAXSIZE] = {};
  char ssid[MAX_SSID_SIZE] = {};
  char password[MAX_WIFI_PASSWORD_SIZE] = {};
  char server[SUPLA_SERVER_NAME_MAXSIZE] = {};
  if (cfg) {
    cfg->getEmail(email);
    cfg->getWiFiSSID(ssid);
    cfg->getWiFiPassword(password);
    cfg->getSuplaServer(server);
  }
  resetParser();
  if (beta) {
    setBetaProcessing();
  }

  size_t contentLen = req->content_len;
  SUPLA_LOG_DEBUG("SERVER: content length %d B", contentLen);

  char content[500];
  size_t recvSize = req->content_len;
  if (sizeof(content) - 1 < recvSize) {
    recvSize = sizeof(content) - 1;
  }

  int ret = 0;

  while (contentLen > 0) {
    ret = httpd_req_recv(req, content, recvSize);
    if (ret <= 0) {
      SUPLA_LOG_WARNING("SERVER: failed to receive POST chunk: %d", ret);
      contentLen = 0;
      break;
    }
    content[ret] = '\0';
    SUPLA_LOG_DEBUG("SERVER: received %d B (cl %d)", ret, contentLen);
    contentLen -= ret;

    parsePost(content, ret, (contentLen == 0));

    delay(1);
  }

  if (cfg) {
    char buf[SUPLA_EMAIL_MAXSIZE] = {};
    static_assert(SUPLA_EMAIL_MAXSIZE >= MAX_SSID_SIZE);
    static_assert(SUPLA_EMAIL_MAXSIZE >= MAX_WIFI_PASSWORD_SIZE);
    static_assert(SUPLA_EMAIL_MAXSIZE >= SUPLA_SERVER_NAME_MAXSIZE);
    cfg->getEmail(buf);
    if (strcmp(email, buf) != 0) {
      addSecurityLog(req, "Email changed");
    }

    memset(buf, 0, sizeof(buf));
    cfg->getWiFiSSID(buf);
    if (strcmp(ssid, buf) != 0) {
      addSecurityLog(req, "Wi-Fi SSID changed");
    }

    memset(buf, 0, sizeof(buf));
    cfg->getWiFiPassword(buf);
    if (strcmp(password, buf) != 0) {
      addSecurityLog(req, "Wi-Fi password changed");
    }

    memset(buf, 0, sizeof(buf));
    cfg->getSuplaServer(buf);
    if (strcmp(server, buf) != 0) {
      addSecurityLog(req, "Supla server changed");
    }
  }

  if (ret <= 0) {
    resetParser();
    if (ret == HTTPD_SOCK_ERR_TIMEOUT) {
      return PostRequestResult::TIMEOUT;
    }
    return PostRequestResult::INVALID_REQUEST;
  }

  if (csrfRejected || !csrfValidated) {
    resetParser();
    return csrfRejected ? PostRequestResult::CSRF_INVALID
                        : PostRequestResult::INVALID_REQUEST;
  }

  // call getHandler to generate config html page
  srvInst->dataSaved = true;
  resetParser();

  return PostRequestResult::OK;
}

Supla::WebServer::WebServerMode Supla::EspIdfWebServer::resolveWebServerMode()
    const {
  if (webServerMode != WebServerMode::Auto) {
    return webServerMode;
  }

  // Backward compatibility note:
  // - Older devices may not have a device-data partition and do not support
  //   HTTPS private-key decryption.
  // - Newer devices include device-data and must run with HTTPS in Auto mode.
  // Auto only falls back to HTTP when the partition is genuinely absent.
  auto cfg = Supla::Storage::ConfigInstance();
  return cfg && cfg->isDeviceDataPartitionDeclared()
             ? WebServerMode::HttpsOnly
             : WebServerMode::HttpOnly;
}

bool Supla::EspIdfWebServer::loadEmbeddedHttpsCertificates(bool storeActive) {
  if (embeddedServerCert == nullptr || embeddedPrvtKey == nullptr ||
      embeddedServerCertLen == 0 || embeddedPrvtKeyLen == 0) {
    SUPLA_LOG_WARNING("SERVER: embedded HTTPS certificates are missing");
    return false;
  }

  char expectedCommonName[MAX_CERTIFICATE_COMMON_NAME_LENGTH + 1];
  if (!storeActive && !makeCertificateCommonName(expectedCommonName,
                                                sizeof(expectedCommonName))) {
    SUPLA_LOG_ERROR("SERVER: device name cannot be used as an HTTPS CN");
    return false;
  }
  const char *commonName = storeActive ? nullptr : expectedCommonName;
  if (looksLikePemPrivateKey(embeddedPrvtKey, embeddedPrvtKeyLen)) {
    return validatePemHttpsCertificates(embeddedServerCert,
                                        embeddedServerCertLen,
                                        embeddedPrvtKey,
                                        embeddedPrvtKeyLen,
                                        commonName);
  }

  auto cfg = Supla::Storage::ConfigInstance();
  if (cfg == nullptr) {
    SUPLA_LOG_WARNING("SERVER: config storage not available");
    return false;
  }

  uint8_t aesKey[33] = {};
  if (!cfg->getAESKey(aesKey)) {
    SUPLA_LOG_INFO("AES key not found");
    return false;
  }
  SUPLA_LOG_INFO("AES key found");

  if (embeddedPrvtKeyLen <= IV_SIZE) {
    SUPLA_LOG_WARNING("SERVER: embedded encrypted private key is too short");
    return false;
  }

  uint8_t iv[IV_SIZE] = {};
  memcpy(iv, embeddedPrvtKey, IV_SIZE);

  size_t encryptedLen = embeddedPrvtKeyLen - IV_SIZE;
  SUPLA_LOG_INFO("prvtKeyLen: %d, IV_SIZE: %d",
                 static_cast<int>(embeddedPrvtKeyLen),
                 IV_SIZE);
  uint8_t *encryptedData = new uint8_t[encryptedLen + 1];
  uint8_t *decryptedKey = new uint8_t[encryptedLen + 1];
  if (encryptedData == nullptr || decryptedKey == nullptr) {
    delete[] encryptedData;
    delete[] decryptedKey;
    SUPLA_LOG_ERROR("SERVER: failed to allocate embedded certificate buffers");
    return false;
  }

  memcpy(encryptedData, embeddedPrvtKey + IV_SIZE, encryptedLen);
  encryptedData[encryptedLen] = '\0';
  memset(decryptedKey, 0, encryptedLen + 1);

  int decryptResult =
      decryptAesCbc(aesKey, 32, iv, encryptedData, encryptedLen, decryptedKey);
  delete[] encryptedData;
  if (decryptResult != 0) {
    delete[] decryptedKey;
    SUPLA_LOG_ERROR("AES-CBC decrypt result: %d", decryptResult);
    return false;
  }

  if (!validatePemHttpsCertificates(embeddedServerCert,
                                    embeddedServerCertLen,
                                    decryptedKey,
                                    encryptedLen + 1,
                                    commonName)) {
    SUPLA_LOG_WARNING("SERVER: embedded HTTPS certificates are invalid");
    delete[] decryptedKey;
    return false;
  }

  if (!storeActive) {
    delete[] decryptedKey;
    return true;
  }

  bool stored = setActivePrivateKeyBuffer(decryptedKey,
                                          static_cast<int>(encryptedLen + 1));
  if (!stored) {
    delete[] decryptedKey;
    SUPLA_LOG_WARNING("SERVER: failed to store embedded HTTPS certificates");
    return false;
  }
  return true;
}

bool Supla::EspIdfWebServer::verifyEmbeddedHttpsCertificates() {
  return loadEmbeddedHttpsCertificates(false);
}

bool Supla::EspIdfWebServer::loadHttpsCertificatesFromStorage() {
  auto cfg = Supla::Storage::ConfigInstance();
  if (cfg == nullptr) {
    SUPLA_LOG_WARNING("SERVER: config storage not available");
    return false;
  }

  int serverCertSize = cfg->getStringSize(HTTPS_CERT_KEY);
  int prvtKeySize = cfg->getStringSize(HTTPS_KEY_KEY);
  if (serverCertSize <= 0 || prvtKeySize <= 0) {
    SUPLA_LOG_WARNING("SERVER: stored HTTPS certificates not found");
    return false;
  }
  if (serverCertSize > static_cast<int>(UINT16_MAX) ||
      prvtKeySize > static_cast<int>(UINT16_MAX)) {
    SUPLA_LOG_ERROR("SERVER: stored HTTPS certificates are too large");
    return false;
  }

  uint8_t *serverCertBuf = new uint8_t[serverCertSize];
  uint8_t *prvtKeyBuf = new uint8_t[prvtKeySize];
  if (serverCertBuf == nullptr || prvtKeyBuf == nullptr) {
    delete[] serverCertBuf;
    delete[] prvtKeyBuf;
    SUPLA_LOG_ERROR("SERVER: failed to allocate HTTPS certificate buffers");
    return false;
  }

  bool result =
      cfg->getString(HTTPS_CERT_KEY,
                     reinterpret_cast<char *>(serverCertBuf),
                     serverCertSize) &&
      cfg->getString(
          HTTPS_KEY_KEY, reinterpret_cast<char *>(prvtKeyBuf), prvtKeySize);
  if (!result) {
    SUPLA_LOG_WARNING("SERVER: failed to read stored HTTPS certificates");
    delete[] serverCertBuf;
    delete[] prvtKeyBuf;
    return false;
  }

  if (!looksLikePemPrivateKey(prvtKeyBuf, prvtKeySize)) {
    SUPLA_LOG_WARNING("SERVER: stored HTTPS private key is not PEM");
    delete[] serverCertBuf;
    delete[] prvtKeyBuf;
    return false;
  }

  if (!validatePemHttpsCertificates(serverCertBuf,
                                    static_cast<size_t>(serverCertSize),
                                    prvtKeyBuf,
                                    static_cast<size_t>(prvtKeySize))) {
    SUPLA_LOG_WARNING("SERVER: stored HTTPS certificates are invalid");
    delete[] serverCertBuf;
    delete[] prvtKeyBuf;
    return false;
  }

  bool loaded = setActiveCertificateBuffers(serverCertBuf,
                                            static_cast<int>(serverCertSize),
                                            prvtKeyBuf,
                                            static_cast<int>(prvtKeySize));
  if (!loaded) {
    delete[] serverCertBuf;
    delete[] prvtKeyBuf;
  }

  return loaded;
}

bool Supla::EspIdfWebServer::generateHttpsCertificates() {
  if (certificateCommonName[0] == '\0') {
    return false;
  }
  uint8_t *serverCertBuf = new uint8_t[HTTPS_CERT_BUFFER_SIZE];
  uint8_t *prvtKeyBuf = new uint8_t[HTTPS_KEY_BUFFER_SIZE];
  if (serverCertBuf == nullptr || prvtKeyBuf == nullptr) {
    delete[] serverCertBuf;
    delete[] prvtKeyBuf;
    SUPLA_LOG_ERROR("SERVER: failed to allocate temporary HTTPS buffers");
    return false;
  }
  memset(serverCertBuf, 0, HTTPS_CERT_BUFFER_SIZE);
  memset(prvtKeyBuf, 0, HTTPS_KEY_BUFFER_SIZE);

  bool result =
      ::generateHttpsCertificates(reinterpret_cast<char *>(serverCertBuf),
                                  HTTPS_CERT_BUFFER_SIZE,
                                  reinterpret_cast<char *>(prvtKeyBuf),
                                 HTTPS_KEY_BUFFER_SIZE,
                                 certificateCommonName);
  if (!result) {
    delete[] serverCertBuf;
    delete[] prvtKeyBuf;
    return false;
  }

  bool stored = setActiveCertificateBuffers(
      serverCertBuf,
      strlen(reinterpret_cast<char *>(serverCertBuf)) + 1,
      prvtKeyBuf,
      strlen(reinterpret_cast<char *>(prvtKeyBuf)) + 1);
  if (!stored) {
    delete[] serverCertBuf;
    delete[] prvtKeyBuf;
  }

  if (!stored || this->serverCert == nullptr || this->prvtKey == nullptr) {
    SUPLA_LOG_ERROR(
        "SERVER: generated HTTPS certificates could not be stored in memory");
    return false;
  }

  auto cfg = Supla::Storage::ConfigInstance();
  if (cfg) {
    bool saved =
        cfg->setString(HTTPS_CERT_KEY,
                       reinterpret_cast<const char *>(serverCert)) &&
        cfg->setString(HTTPS_KEY_KEY, reinterpret_cast<const char *>(prvtKey));
    if (saved) {
      cfg->commit();
      SUPLA_LOG_INFO("SERVER: generated and stored new HTTPS certificates");
    } else {
      SUPLA_LOG_WARNING(
          "SERVER: generated HTTPS certificates but failed to store them");
    }
  } else {
    SUPLA_LOG_WARNING(
        "SERVER: generated HTTPS certificates without config storage");
  }

  return validatePemHttpsCertificates(
      serverCert, serverCertLen, prvtKey, prvtKeyLen);
}

bool Supla::EspIdfWebServer::ensureHttpsCertificates() {
  cleanupCerts();

  if (loadEmbeddedHttpsCertificates()) {
    return true;
  }

  if (loadHttpsCertificatesFromStorage()) {
    return true;
  }

  SUPLA_LOG_WARNING("SERVER: HTTPS certificates are missing or invalid");
  SUPLA_LOG_WARNING("SERVER: generating replacement HTTPS certificates");
  return generateHttpsCertificates();
}

void Supla::EspIdfWebServer::start() {
  if (serverHttps || serverHttp) {
    return;
  }

  SUPLA_LOG_INFO("Starting local web server");
  if (!makeCertificateCommonName(certificateCommonName,
                                 sizeof(certificateCommonName))) {
    SUPLA_LOG_ERROR("SERVER: device name cannot be used as an HTTPS CN");
  }

  WebServerMode activeMode = resolveWebServerMode();

  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.max_resp_headers = WEB_RESPONSE_HEADER_COUNT;
  config.lru_purge_enable = true;
  config.max_open_sockets = 2;
  config.stack_size = 6144;

  if (activeMode == WebServerMode::HttpOnly) {
    SUPLA_LOG_INFO("SERVER: starting local web server in HTTP mode");
    config.max_uri_handlers = static_cast<uint16_t>(
        HTTP_STANDARD_URI_HANDLER_COUNT + customPageHandlerCount());
    if (httpd_start(&serverHttp, &config) == ESP_OK) {
      httpd_register_uri_handler(serverHttp, &uriRoot);
      httpd_register_uri_handler(serverHttp, &uriBeta);
      httpd_register_uri_handler(serverHttp, &uriFavicon);
      if (!registerCustomPageHandlers(serverHttp)) {
        SUPLA_LOG_ERROR("SERVER: stopping HTTP server after custom page "
                        "registration failure");
        httpd_stop(serverHttp);
        serverHttp = nullptr;
      }
      // for http we do not have login/logout and setup currently
      //      httpd_register_uri_handler(serverHttp, &uriLogin);
      //      httpd_register_uri_handler(serverHttp, &uriLogout);
      //      httpd_register_uri_handler(serverHttp, &uriSetup);
    } else {
      SUPLA_LOG_ERROR("Failed to start local http web server");
    }
  } else {
    if (!ensureHttpsCertificates()) {
      SUPLA_LOG_ERROR("Failed to prepare HTTPS certificates");
    } else {
      const uint8_t *httpsServerCert =
          serverCert != nullptr ? serverCert : embeddedServerCert;
      uint16_t httpsServerCertLen =
          serverCert != nullptr ? serverCertLen : embeddedServerCertLen;
      const uint8_t *httpsPrvtKey =
          prvtKey != nullptr ? prvtKey : embeddedPrvtKey;
      uint16_t httpsPrvtKeyLen =
          prvtKey != nullptr ? prvtKeyLen : embeddedPrvtKeyLen;

      if (httpsServerCert == nullptr || httpsPrvtKey == nullptr ||
          httpsServerCertLen == 0 || httpsPrvtKeyLen == 0) {
        SUPLA_LOG_ERROR("Failed to select HTTPS certificates for startup");
      } else {
        // ESP-IDF 6.1 omits use_secure_element from this default initializer.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
        httpd_ssl_config_t configHttps = HTTPD_SSL_CONFIG_DEFAULT();
#pragma GCC diagnostic pop
        configHttps.httpd.max_resp_headers = WEB_RESPONSE_HEADER_COUNT;
        configHttps.httpd.lru_purge_enable = true;
        configHttps.httpd.max_open_sockets = 5;
#ifdef CONFIG_ESP_TLS_SERVER_SESSION_TICKETS
        // Resumed sessions skip the RSA and ECDHE work of a full handshake.
        configHttps.session_tickets = true;
#endif
        configHttps.httpd.max_uri_handlers = static_cast<uint16_t>(
            HTTPS_STANDARD_URI_HANDLER_COUNT + customPageHandlerCount());

        configHttps.servercert = httpsServerCert;
        configHttps.servercert_len = httpsServerCertLen;

        configHttps.prvtkey_pem = httpsPrvtKey;
        configHttps.prvtkey_len = httpsPrvtKeyLen;
        delay(100);
        if (httpd_ssl_start(&serverHttps, &configHttps) == ESP_OK) {
          httpd_register_uri_handler(serverHttps, &uriRoot);
          httpd_register_uri_handler(serverHttps, &uriBeta);
          httpd_register_uri_handler(serverHttps, &uriFavicon);
          httpd_register_uri_handler(serverHttps, &uriLogin);
          httpd_register_uri_handler(serverHttps, &uriLogout);
          httpd_register_uri_handler(serverHttps, &uriSetup);
          httpd_register_uri_handler(serverHttps, &uriLogs);

          if (!registerCustomPageHandlers(serverHttps)) {
            SUPLA_LOG_ERROR("SERVER: stopping HTTPS server after custom page "
                            "registration failure");
            httpd_stop(serverHttps);
            serverHttps = nullptr;
          } else {
            config.uri_match_fn = uriMatchAll;
            config.max_uri_handlers = 1;
            config.max_open_sockets = 1;
            if (httpd_start(&serverHttp, &config) == ESP_OK) {
              httpd_uri_t redirectAll = {
                  .uri = "/",  // we use uriMatchAll which will catch all URLs
                  .method = static_cast<httpd_method_t>(HTTP_ANY),
                  .handler = redirectHandler,
                  .user_ctx = NULL};
              httpd_register_uri_handler(serverHttp, &redirectAll);
            }
          }
        } else {
          SUPLA_LOG_ERROR("Failed to start local https web server");
          if (serverHttps) {
            httpd_stop(serverHttps);
            serverHttps = nullptr;
          }
        }
      }
    }
  }

  if (!sendBuf) {
    sendBuf = new char[Supla::EspIdfSender::kBufferSize];
  }
}

void Supla::EspIdfWebServer::stop() {
  SUPLA_LOG_INFO("Stopping local web server");
  if (serverHttp) {
    httpd_stop(serverHttp);
    serverHttp = nullptr;
  }
  if (serverHttps) {
    httpd_stop(serverHttps);
    serverHttps = nullptr;
  }
  delete[] sendBuf;
  sendBuf = nullptr;
}

Supla::EspIdfSender::EspIdfSender(httpd_req_t *req,
                                  char *sendBuf,
                                  int sendBufLen)
    : reqHandler(req) {
  if (sendBuf != nullptr &&
      sendBufLen > kChunkHeadRoom + kChunkTailRoom + 1) {
    payload = sendBuf + kChunkHeadRoom;
    outputBuffer.setBuffer(payload,
                           sendBufLen - kChunkHeadRoom - kChunkTailRoom);
  }
}

bool Supla::EspIdfWebServer::isHttpsEnalbled() const {
  return serverHttps != nullptr;
}

Supla::EspIdfSender::~EspIdfSender() {
  if (reqHandler == nullptr || outputBuffer.error()) {
    return;
  }
  // The last buffered chunk carries the terminating zero chunk.
  finishing = true;
  if (outputBuffer.flush(this, &EspIdfSender::flushChunk) && !finished) {
    finish();
  }
}

bool Supla::EspIdfSender::flushChunk(void *context, const char *buf, int size) {
  if (context == nullptr || buf == nullptr || size < 0) {
    return false;
  }
  return static_cast<EspIdfSender *>(context)->sendChunk(buf, size);
}

bool Supla::EspIdfSender::sendRaw(const char *buf, int size) {
  while (size > 0) {
    const int sent = httpd_send(reqHandler, buf, size);
    if (sent <= 0) {
      return false;
    }
    buf += sent;
    size -= sent;
  }
  return true;
}

bool Supla::EspIdfSender::finish() {
  finished = true;
  if (!headersSent) {
    headersSent = true;
    return httpd_resp_send(reqHandler, "", 0) == ESP_OK;
  }
  return sendRaw("0\r\n\r\n", 5);
}

bool Supla::EspIdfSender::sendChunk(const char *buf, int size) {
  if (size == 0) {
    return true;
  }
  const bool last = finishing;
  if (!headersSent) {
    // httpd builds the status line and headers; it needs its own API once.
    headersSent = true;
    if (last) {
      // The whole response fits the buffer: send it with Content-Length.
      finished = true;
      return httpd_resp_send(reqHandler, buf, size) == ESP_OK;
    }
    return httpd_resp_send_chunk(reqHandler, buf, size) == ESP_OK;
  }

  char sizeLine[12] = {};
  const int sizeLen = snprintf(sizeLine, sizeof(sizeLine), "%x\r\n",
                               static_cast<unsigned>(size));
  static const char kTail[] = "\r\n0\r\n\r\n";
  const int tailLen = last ? kChunkTailRoom : 2;
  if (last) {
    finished = true;
  }
  if (buf == payload && sizeLen <= kChunkHeadRoom) {
    // Frame the buffered data in place and send the chunk in one write.
    char *frame = payload - sizeLen;
    memcpy(frame, sizeLine, sizeLen);
    memcpy(payload + size, kTail, tailLen);
    return sendRaw(frame, sizeLen + size + tailLen);
  }
  // Data larger than the buffer is passed through without copying.
  return sendRaw(sizeLine, sizeLen) && sendRaw(buf, size) &&
         sendRaw(kTail, tailLen);
}

void Supla::EspIdfSender::send(const char *buf, int size) {
  if (!buf || !reqHandler) {
    return;
  }
  outputBuffer.send(this, &EspIdfSender::flushChunk, buf, size);
}

void Supla::EspIdfWebServer::cleanupCerts() {
  delete[] this->serverCert;
  delete[] this->prvtKey;
  serverCert = nullptr;
  prvtKey = nullptr;
  serverCertLen = 0;
  prvtKeyLen = 0;
}

bool Supla::EspIdfWebServer::setActiveCertificateBuffers(uint8_t *serverCert,
                                                         int serverCertLen,
                                                         uint8_t *prvtKey,
                                                         int prvtKeyLen) {
  if (serverCert == nullptr || prvtKey == nullptr || serverCertLen <= 0 ||
      prvtKeyLen <= 0) {
    SUPLA_LOG_ERROR("Failed to set active server certificate or private key");
    return false;
  }
  if (serverCertLen > static_cast<int>(UINT16_MAX) ||
      prvtKeyLen > static_cast<int>(UINT16_MAX)) {
    SUPLA_LOG_ERROR("Active server certificate or private key is too large");
    return false;
  }

  SUPLA_LOG_INFO("Server certificate length: %d, private key length: %d",
                 serverCertLen,
                 prvtKeyLen);

  cleanupCerts();
  this->serverCert = serverCert;
  this->prvtKey = prvtKey;
  this->serverCertLen = static_cast<uint16_t>(serverCertLen);
  this->prvtKeyLen = static_cast<uint16_t>(prvtKeyLen);
  return true;
}

bool Supla::EspIdfWebServer::setActivePrivateKeyBuffer(uint8_t *prvtKey,
                                                       int prvtKeyLen) {
  if (prvtKey == nullptr || prvtKeyLen <= 0) {
    SUPLA_LOG_ERROR("Failed to set active private key");
    return false;
  }
  if (prvtKeyLen > static_cast<int>(UINT16_MAX)) {
    SUPLA_LOG_ERROR("Active private key is too large");
    return false;
  }

  cleanupCerts();
  this->prvtKey = prvtKey;
  this->prvtKeyLen = static_cast<uint16_t>(prvtKeyLen);
  return true;
}

void Supla::EspIdfWebServer::setServerCertificate(const uint8_t *serverCert,
                                                  int serverCertLen,
                                                  const uint8_t *prvtKey,
                                                  int prvtKeyLen) {
  if (serverCert == nullptr || prvtKey == nullptr || serverCertLen <= 0 ||
      prvtKeyLen <= 0) {
    SUPLA_LOG_ERROR("Failed to set embedded server certificate or private key");
    return;
  }
  if (serverCertLen > static_cast<int>(UINT16_MAX) ||
      prvtKeyLen > static_cast<int>(UINT16_MAX)) {
    SUPLA_LOG_ERROR("Embedded server certificate or private key is too large");
    return;
  }

  embeddedServerCert = serverCert;
  embeddedPrvtKey = prvtKey;
  embeddedServerCertLen = static_cast<uint16_t>(serverCertLen);
  embeddedPrvtKeyLen = static_cast<uint16_t>(prvtKeyLen);
  SUPLA_LOG_INFO("Embedded server certificate pointers updated: cert=%p key=%p",
                 static_cast<const void *>(embeddedServerCert),
                 static_cast<const void *>(embeddedPrvtKey));
}

bool Supla::EspIdfWebServer::isPasswordConfigured() const {
  return saltPassword.salt[0] != 0;
}

const char *Supla::EspIdfWebServer::loginOrSetupUrl() const {
  if (isPasswordConfigured()) {
    return "/login";
  } else {
    return "/setup";
  }
}

bool Supla::EspIdfWebServer::isPasswordCorrect(const char *password) const {
  if (isPasswordConfigured()) {
    Supla::SaltPassword userPassword = {};
    userPassword.copySalt(saltPassword);
    Supla::Config::generateSaltPassword(password, &userPassword);
    return userPassword == saltPassword;
  }
  return false;
}

bool Supla::EspIdfWebServer::login(httpd_req_t *req,
                                   const char *password,
                                   char *sessionCookie,
                                   int sessionCookieLen) {
  reloadSaltPassword();
  bool passwordIsCorrect = false;
  if (isPasswordConfigured()) {
    if (isAuthorizationBlocked(req)) {
      httpd_resp_set_hdr(req, "Auth-Status", "too-many");
      return false;
    }
    if (password == nullptr) {
      // check if password is send in form
      char buf[256] = {};
      size_t remaining = req->content_len;

      if (remaining >= sizeof(buf)) {
        SUPLA_LOG_INFO("Setup request too large");
        return false;
      }

      size_t offset = 0;
      while (remaining > 0) {
        int ret = httpd_req_recv(req, buf + offset, remaining);
        if (ret <= 0) {
          SUPLA_LOG_INFO("Failed to read setup request");
          return false;
        }
        offset += ret;
        remaining -= ret;
      }

      buf[offset] = '\0';
      char csrfToken[65] = {};
      if (httpd_query_key_value(buf, "csrf", csrfToken, sizeof(csrfToken)) !=
              ESP_OK ||
          !isCsrfTokenValid(csrfToken)) {
        SUPLA_LOG_WARNING("Invalid CSRF token on login request");
        return false;
      }
      char formPassword[64] = {};
      httpd_query_key_value(buf, "cfg_pwd", formPassword, sizeof(formPassword));
      urlDecodeInplace(formPassword, sizeof(formPassword));

      if (isPasswordCorrect(formPassword)) {
        passwordIsCorrect = true;
      }
    } else if (isPasswordCorrect(password)) {
      passwordIsCorrect = true;
    }

    if (passwordIsCorrect) {
      resetLoginAttempts(req);
      // save session cookie
      SUPLA_LOG_DEBUG("SERVER: setting session cookie");
      httpd_resp_set_hdr(req, "Auth-Status", "ok");
      setSessionCookie(req, sessionCookie, sessionCookieLen);
      SUPLA_LOG_INFO("Login successful");
      return true;
    }
    httpd_resp_set_hdr(req, "Auth-Status", "failed");
    failedLoginAttempt(req);
  }
  SUPLA_LOG_INFO("Login failed");
  return false;
}

void Supla::EspIdfWebServer::setSessionCookie(httpd_req_t *req,
                                              char *buf,
                                              int bufLen) {
  uint32_t timestamp = millis();
  char timestampStr[20] = {};
  snprintf(timestampStr, sizeof(timestampStr) - 1, "%ld", timestamp);
  char sessionHmacHex[65] = {};
  char key[65] = {};
  generateHexString(sessionSecret, key, sizeof(sessionSecret));

  Supla::Crypto::hmacSha256Hex(key,
                               strlen(key),
                               timestampStr,
                               strlen(timestampStr),
                               sessionHmacHex,
                               sizeof(sessionHmacHex));

  snprintf(buf,
           bufLen,
           "session=%s|%s; Path=/; HttpOnly; Secure; SameSite=Lax",
           timestampStr,
           sessionHmacHex);
  httpd_resp_set_hdr(req, "Set-Cookie", buf);
}

void Supla::EspIdfWebServer::handleLogout(httpd_req_t *req) {
  rotateSessionSecret();
  // delete session cookie
  httpd_resp_set_hdr(
      req,
      "Set-Cookie",
      "session=deleted; Path=/; HttpOnly; Secure; SameSite=Lax; Max-Age=0");
}

Supla::SetupRequestResult Supla::EspIdfWebServer::handleSetup(
    httpd_req_t *req, char *sessionCookie, int sessionCookieLen) {
  // Keep the existing password form capacity plus the CSRF field.
  char buf[256 + sizeof("&csrf=") - 1 + 32] = {};
  int ret = 0;
  size_t remaining = req->content_len;

  if (remaining >= sizeof(buf)) {
    SUPLA_LOG_INFO("Setup request too large");
    return SetupRequestResult::INVALID_REQUEST;
  }

  size_t offset = 0;
  while (remaining > 0) {
    ret = httpd_req_recv(req, buf + offset, remaining);
    if (ret <= 0) {
      SUPLA_LOG_INFO("Failed to read setup request");
      return SetupRequestResult::INVALID_REQUEST;
    }
    offset += ret;
    remaining -= ret;
  }

  buf[offset] = '\0';
  if (ret <= 0) {
    return SetupRequestResult::INVALID_REQUEST;
  }

  char csrfToken[65] = {};
  if (httpd_query_key_value(buf, "csrf", csrfToken, sizeof(csrfToken)) !=
          ESP_OK ||
      !isCsrfTokenValid(csrfToken)) {
    SUPLA_LOG_WARNING("Invalid CSRF token on setup request");
    return SetupRequestResult::INVALID_REQUEST;
  }

  char oldPassword[64] = {};
  char password[64] = {};
  char confirmPassword[64] = {};

  httpd_query_key_value(buf, "cfg_pwd", password, sizeof(password));
  httpd_query_key_value(
      buf, "confirm_cfg_pwd", confirmPassword, sizeof(confirmPassword));
  httpd_query_key_value(buf, "old_cfg_pwd", oldPassword, sizeof(oldPassword));
  urlDecodeInplace(password, sizeof(password));
  urlDecodeInplace(confirmPassword, sizeof(confirmPassword));
  urlDecodeInplace(oldPassword, sizeof(oldPassword));

  if (isPasswordConfigured()) {
    if (isAuthorizationBlocked(req)) {
      httpd_resp_set_hdr(req, "Auth-Status", "too-many");
      return SetupRequestResult::INVALID_REQUEST;
    }
    if (!isPasswordCorrect(oldPassword)) {
      failedLoginAttempt(req);
      SUPLA_LOG_INFO("Invalid old password");
      addSecurityLog(req, "Password change failed: invalid old password");
      return SetupRequestResult::INVALID_OLD_PASSWORD;
    }
    resetLoginAttempts(req);
  }

  if (strcmp(password, confirmPassword) != 0) {
    SUPLA_LOG_INFO("Passwords do not match");
    addSecurityLog(req, "Password change failed: passwords do not match");
    return SetupRequestResult::PASSWORD_MISMATCH;
  }

  if (!saltPassword.isPasswordStrong(password)) {
    SUPLA_LOG_INFO("Password is not strong enough");
    addSecurityLog(req, "Password change failed: password too weak");
    return SetupRequestResult::WEAK_PASSWORD;
  }

  saltPassword.clear();
  Supla::Config::generateSaltPassword(password, &saltPassword);
  auto cfg = Supla::Storage::ConfigInstance();
  if (cfg) {
    cfg->setCfgModeSaltPassword(saltPassword);
    cfg->saveWithDelay(2000);
  }
  // Local setup already replaced saltPassword, so reload cannot detect this
  // change. Invalidate existing sessions before issuing the new login cookie.
  rotateSessionSecret();
  addSecurityLog(req, "Password successfully changed");
  return login(req, password, sessionCookie, sessionCookieLen)
             ? SetupRequestResult::OK
             : SetupRequestResult::INVALID_REQUEST;
}

void Supla::EspIdfWebServer::reloadSaltPassword() {
  const Supla::SaltPassword previous = saltPassword;
  auto cfg = Supla::Storage::ConfigInstance();
  if (cfg) {
    cfg->getCfgModeSaltPassword(&saltPassword);
  }
  if (!(previous == saltPassword) || !sessionSecretInitialized) {
    // A remote password change becomes visible before authorizing a request.
    rotateSessionSecret();
  }
}

void Supla::EspIdfWebServer::rotateSessionSecret() {
  Supla::fillRandom(sessionSecret, sizeof(sessionSecret));
  sessionSecretInitialized = true;
}

bool Supla::EspIdfWebServer::getLoginAddressFromReq(
    httpd_req_t *req, WebLoginLimiter::Address *address) {
  *address = {};
  const int sockfd = httpd_req_to_sockfd(req);
#if defined(CONFIG_LWIP_IPV6) && CONFIG_LWIP_IPV6
  struct sockaddr_storage peer = {};
#else
  struct sockaddr_in peer = {};
#endif
  socklen_t length = sizeof(peer);
  if (getpeername(sockfd, reinterpret_cast<struct sockaddr *>(&peer),
                  &length) != 0) {
    return false;
  }
  const auto *socketAddress = reinterpret_cast<const struct sockaddr *>(&peer);
  if (socketAddress->sa_family == AF_INET &&
      length >= sizeof(struct sockaddr_in)) {
    const auto *ipv4 = reinterpret_cast<const struct sockaddr_in *>(&peer);
    address->bytes[10] = 0xff;
    address->bytes[11] = 0xff;
    memcpy(address->bytes + 12, &ipv4->sin_addr.s_addr, 4);
    return true;
  }
#if defined(CONFIG_LWIP_IPV6) && CONFIG_LWIP_IPV6
  if (socketAddress->sa_family == AF_INET6 &&
      length >= sizeof(struct sockaddr_in6)) {
    const auto *ipv6 = reinterpret_cast<const struct sockaddr_in6 *>(&peer);
    memcpy(address->bytes, &ipv6->sin6_addr, sizeof(address->bytes));
    address->scope = ipv6->sin6_scope_id;
    return true;
  }
#endif
  return false;
}

uint32_t Supla::EspIdfWebServer::getIpFromReq(httpd_req_t *req) {
  WebLoginLimiter::Address address;
  if (!getLoginAddressFromReq(req, &address)) {
    return 0;
  }
  // The existing security log stores only 32 bits. The limiter above always
  // uses the full address, independently of this legacy log representation.
  uint32_t ip = 0;
  memcpy(&ip, address.bytes + 12, sizeof(ip));
  return ntohl(ip);
}

void Supla::EspIdfWebServer::addSecurityLog(httpd_req_t *req,
                                            const char *log) const {
  WebServer::addSecurityLog(getIpFromReq(req), log);
}

void Supla::EspIdfWebServer::failedLoginAttempt(httpd_req_t *req) {
  WebLoginLimiter::Address address;
  if (!getLoginAddressFromReq(req, &address)) {
    return;
  }
  const uint8_t attempts = loginLimiter.failedAttempt(address, millis());
  SUPLA_LOG_INFO("Failed login attempts from source: %u", attempts);
  if (attempts >= WebLoginLimiter::MAX_ATTEMPTS) {
    addSecurityLog(req, "Too many failed login attempts");
  }
}

void Supla::EspIdfWebServer::resetLoginAttempts(httpd_req_t *req) {
  WebLoginLimiter::Address address;
  if (getLoginAddressFromReq(req, &address)) {
    loginLimiter.reset(address);
  }
}

char *Supla::EspIdfWebServer::getSendBufPtr() const {
  return sendBuf;
}
