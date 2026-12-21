// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef EXTRAS_PORTING_ESP_IDF_ESP_IDF_WEB_SERVER_H_
#define EXTRAS_PORTING_ESP_IDF_ESP_IDF_WEB_SERVER_H_

#include <esp_http_server.h>
#include <supla/network/html_output_buffer.h>
#include <supla/network/web_sender.h>
#include <supla/network/web_server.h>
#include <supla/network/html_generator.h>
#include <supla/storage/config.h>
#include <vector>

#include "web_login_limiter.h"

namespace Supla {

// Size of the shared buffer passed to EspIdfSender. A full chunk (size line,
// data, CRLF and the final zero chunk) fits one TLS record of
// CONFIG_MBEDTLS_SSL_OUT_CONTENT_LEN (2048 by default).
#ifndef SUPLA_ESP_IDF_HTML_SEND_BUFFER_SIZE
#define SUPLA_ESP_IDF_HTML_SEND_BUFFER_SIZE 2048
#endif

class EspIdfSender : public Supla::WebSender {
 public:
  static constexpr int kBufferSize = SUPLA_ESP_IDF_HTML_SEND_BUFFER_SIZE;

  explicit EspIdfSender(httpd_req_t *req, char *sendBuf, int sendBufLen);
  ~EspIdfSender();
  void send(const char *, int) override;

 protected:
  // Room around the buffered data for the chunk framing, so that a chunk goes
  // out as one write (one TLS record) instead of three.
  static constexpr int kChunkHeadRoom = 5;  // "7ff\r\n"
  static constexpr int kChunkTailRoom = 7;  // "\r\n" + "0\r\n\r\n"
  static_assert(kBufferSize - kChunkHeadRoom - kChunkTailRoom <= 0xFFF,
                "Chunk size line must fit in kChunkHeadRoom");

  static bool flushChunk(void *context, const char *buf, int size);
  bool sendChunk(const char *buf, int size);
  bool sendRaw(const char *buf, int size);
  bool finish();

  httpd_req_t *reqHandler;
  char *payload = nullptr;
  bool headersSent = false;
  bool finishing = false;
  bool finished = false;
  HtmlOutputBuffer outputBuffer;
};

class EspIdfWebServer : public Supla::WebServer {
 public:
  /**
   * Parsed data from a custom page POST request.
   *
   * The web server owns the request body and keeps it alive only for the
   * duration of the POST callback. Use getValue() for URL-decoded form
   * fields; the callback does not need to split or decode the body itself.
   */
  class CustomPostRequest {
   public:
    /**
     * Copies and URL-decodes a form field into value.
     *
     * @return true when the field is present and its decoded value, including
     * the null terminator, fits in value.
     */
    bool getValue(const char *key, char *value, size_t valueLen) const;

   private:
    friend class EspIdfWebServer;
    CustomPostRequest(const char *body, size_t bodyLen)
        : body(body), bodyLen(bodyLen) {}

    const char *body;
    size_t bodyLen;
  };

  using CustomPageGetHandler = esp_err_t (*)(httpd_req_t *req,
                                             void *userData);
  using CustomPagePostHandler = esp_err_t (*)(
      httpd_req_t *req, const CustomPostRequest &postRequest, void *userData);

  enum class CustomPageFactoryDefaultPolicy {
    // Applies only to HTTPS. HTTP-only always allows access without a password.
    RedirectToSetup,
    AllowWithoutPassword,
  };

  /**
   * Non-owning description of a device-provided local configuration page.
   *
   * The pointed-to object, its URI and userData must remain valid until the
   * web server is destroyed. Register pages before start() is called.
   */
  struct CustomPage {
    const char *uri = nullptr;
    CustomPageGetHandler getHandler = nullptr;
    CustomPagePostHandler postHandler = nullptr;
    void *userData = nullptr;
    CustomPageFactoryDefaultPolicy factoryDefaultPolicy =
        CustomPageFactoryDefaultPolicy::RedirectToSetup;
  };

  enum class PostRequestResult {
    OK,
    TIMEOUT,
    INVALID_REQUEST,
    CSRF_INVALID,
  };

  explicit EspIdfWebServer(HtmlGenerator *generator = nullptr,
                           WebServerMode mode = WebServerMode::Auto);
  virtual ~EspIdfWebServer();
  void start() override;
  void stop() override;
  void setWebServerMode(WebServerMode mode) override;
  WebServerMode getWebServerMode() const override;
  WebServerMode resolveWebServerMode() const override;

  /**
   * Registers a device-provided page for local config mode.
   *
   * Registration is non-owning and is accepted only before start(). A page
   * may provide either or both GET and POST handlers. URI/method collisions,
   * including collisions with standard routes, are rejected.
   */
  bool registerCustomPage(const CustomPage *page);

  PostRequestResult handlePost(httpd_req_t *req, bool beta = false);

  // Stores pointers to the embedded HTTPS certificate material provided by
  // the board code. The web server keeps a separate active runtime copy.
  void setServerCertificate(const uint8_t *serverCert,
                            int serverCertLen,
                            const uint8_t *prvtKey,
                            int prvtKeyLen);

  bool dataSaved = false;

  /**
   * @brief Verifies embedded HTTPS certificate format and subject CN.
   *
   * @return true if certificates are valid
   * @return false otherwise
   */
  bool verifyEmbeddedHttpsCertificates() override;
  bool ensureAuthorized(httpd_req_t *req,
                        char *sessionCookie,
                        int sessionCookieLen,
                        bool loginFailed = false);
  void renderLoginPage(httpd_req_t *req);
  esp_err_t redirect(httpd_req_t *req,
                int code,
                const char *destination,
                const char *cookieRedirect = nullptr);
  const char *loginOrSetupUrl() const;

  bool login(httpd_req_t *req,
             const char *password,
             char *sessionCookie,
             int sessionCookieLen);
  void handleLogout(httpd_req_t *req);
  SetupRequestResult handleSetup(httpd_req_t *req,
                                 char *sessionCookie,
                                 int sessionCookieLen);

  bool isPasswordConfigured() const;
  bool isPasswordCorrect(const char *password) const;
  bool isHttpsEnalbled() const;
  void setCertificateCommonNameHeader(httpd_req_t *req) const;
  bool isAuthorizationBlocked(httpd_req_t *req);
  void reloadSaltPassword();
  void addSecurityLog(httpd_req_t *req, const char *log) const;

  char *getSendBufPtr() const;

 protected:
  static esp_err_t customPageHandler(httpd_req_t *req);
  esp_err_t handleCustomPage(httpd_req_t *req, const CustomPage *page);
  bool readCustomPostBody(httpd_req_t *req,
                          char **postBody,
                          size_t *postBodyLen);
  bool customPageUriMethodConflicts(const CustomPage *page) const;
  size_t customPageHandlerCount() const;
  bool registerCustomPageHandlers(httpd_handle_t server);

  static uint32_t getIpFromReq(httpd_req_t *req);
  static bool getLoginAddressFromReq(httpd_req_t *req,
                                    WebLoginLimiter::Address *address);
  // Clears only the runtime HTTPS cert copy owned by the web server. The
  // embedded source pointers passed from board code are borrowed and must stay
  // untouched.
  void cleanupCerts();
  bool setActiveCertificateBuffers(uint8_t *serverCert,
                                   int serverCertLen,
                                   uint8_t *prvtKey,
                                   int prvtKeyLen);
  bool setActivePrivateKeyBuffer(uint8_t *prvtKey, int prvtKeyLen);
  bool isSessionCookieValid(const char *sessionCookie);
  void rotateSessionSecret();
  void setSessionCookie(httpd_req_t *req, char *buf, int bufLen);
  void failedLoginAttempt(httpd_req_t *req);
  void resetLoginAttempts(httpd_req_t *req);
  bool loadEmbeddedHttpsCertificates(bool storeActive = true);
  bool ensureHttpsCertificates();
  bool loadHttpsCertificatesFromStorage();
  bool generateHttpsCertificates();

  httpd_handle_t serverHttps = {};
  httpd_handle_t serverHttp = {};
  // Borrowed pointers to the embedded cert/key material provided by board
  // code. The web server never owns or frees them.
  const uint8_t *embeddedServerCert = nullptr;
  const uint8_t *embeddedPrvtKey = nullptr;
  uint16_t embeddedServerCertLen = 0;
  uint16_t embeddedPrvtKeyLen = 0;
  // Runtime HTTPS cert/key owned by the web server. Embedded PEM certificates
  // can leave these null and are passed directly to esp_https_server at start.
  uint8_t *serverCert = nullptr;
  uint8_t *prvtKey = nullptr;
  uint16_t serverCertLen = 0;
  uint16_t prvtKeyLen = 0;
  WebServerMode webServerMode = WebServerMode::Auto;

  std::vector<const CustomPage *> customPages;

  WebLoginLimiter loginLimiter;
  SaltPassword saltPassword = {};
  uint8_t sessionSecret[32] = {};
  bool sessionSecretInitialized = false;

  char *sendBuf = nullptr;

 private:
  static constexpr size_t MAX_CERTIFICATE_COMMON_NAME_LENGTH = 64;
  char certificateCommonName[MAX_CERTIFICATE_COMMON_NAME_LENGTH + 1] = {};
};

};  // namespace Supla

#endif  // EXTRAS_PORTING_ESP_IDF_ESP_IDF_WEB_SERVER_H_
