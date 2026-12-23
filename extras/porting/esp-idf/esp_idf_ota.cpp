// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include <cJSON.h>
#include <ctype.h>
#include <esp_http_client.h>
#include <esp_idf_ota.h>
#include <esp_ota_ops.h>
#include <esp_task_wdt.h>
#include <mbedtls/x509.h>
#include <stdio.h>
#include <supla-common/log.h>
#include <supla/device/register_device.h>
#include <supla/device/supla_ca_cert.h>
#include <supla/log_wrapper.h>
#include <supla/rsa_verificator.h>
#include <supla/sha256.h>
#include <supla/time.h>
#include <supla/tools.h>

#include <cstring>

#include "supla/device/sw_update.h"

#define BUFFER_SIZE 4096

namespace {

constexpr size_t UPDATE_URL_REWRITE_BUFFER_SIZE = 256;

// Match supla-idf's <prefix>_vNN and <prefix>_sw_NN build numbers.
struct BoardBuild {
  size_t prefixLength = 0;
  const char *digits = nullptr;
};

bool parseBoardBuild(const esp_app_desc_t &app, BoardBuild *build) {
  const char *version = app.version;
  const size_t length = strnlen(version, sizeof(app.version));
  if (length == sizeof(app.version)) return false;
  for (size_t i = 0; i < length; ++i) {
    if (version[i] < '!' || version[i] > '~') return false;
  }
  size_t pos = length;
  while (pos && version[pos - 1] >= '0' && version[pos - 1] <= '9') --pos;
  if (pos == length) return false;

  if (pos > 2 && memcmp(version + pos - 2, "_v", 2) == 0) {
    build->prefixLength = pos - 2;
  } else if (pos > 4 && memcmp(version + pos - 4, "_sw_", 4) == 0) {
    build->prefixLength = pos - 1;  // Keep _sw, as in <prefix>_sw_vNN.
  } else {
    return false;
  }
  while (version[pos] == '0') ++pos;
  build->digits = version + pos;
  return true;
}

bool checkBoardBuild(const esp_partition_t *partition) {
  esp_app_desc_t next = {};
  if (esp_ota_get_partition_description(partition, &next) != ESP_OK) {
    SUPLA_LOG_WARNING(
        "SW update: WOULD REJECT (cannot read target descriptor)");
    return false;
  }

  const auto *current = esp_app_get_description();
  SUPLA_LOG_INFO("SW update: board build %.32s -> %.32s",
                 current ? current->version : "<unavailable>", next.version);
  BoardBuild from, to;
  if (!parseBoardBuild(next, &to)) {
    SUPLA_LOG_WARNING("SW update: WOULD REJECT (unknown target build format)");
    return false;
  }
  // Allow recovery from legacy builds only with a valid target build.
  if (!current || !parseBoardBuild(*current, &from)) {
    SUPLA_LOG_INFO("SW update: ALLOW (unknown current build)");
    return true;
  }
  if (from.prefixLength != to.prefixLength ||
      memcmp(current->version, next.version, from.prefixLength) != 0) {
    SUPLA_LOG_INFO("SW update: ALLOW (signed product migration)");
    return true;
  }

  // Compare decimal digits without integer overflow or leading zeroes.
  const size_t oldLength = strlen(from.digits);
  const size_t newLength = strlen(to.digits);
  if (newLength < oldLength ||
      (newLength == oldLength && strcmp(to.digits, from.digits) <= 0)) {
    SUPLA_LOG_WARNING("SW update: WOULD REJECT (same or older build)");
    return false;
  }
  SUPLA_LOG_INFO("SW update: ALLOW (newer build)");
  return true;
}

const char *rewriteUpdateHost(const char *url,
                              char *buffer,
                              size_t bufferSize) {
  if (url == nullptr || buffer == nullptr || bufferSize == 0) {
    return url;
  }

  static const char oldHost[] = "https://updates.supla.org";
  static const char newHost[] = "https://iot.updates.supla.org";
  size_t oldHostLen = sizeof(oldHost) - 1;

  if (strncmp(url, oldHost, oldHostLen) != 0) {
    return url;
  }

  int written = snprintf(buffer, bufferSize, "%s%s", newHost, url + oldHostLen);
  if (written < 0 || static_cast<size_t>(written) >= bufferSize) {
    SUPLA_LOG_WARNING("SW update: failed to rewrite update host");
    return url;
  }

  return buffer;
}

}  // namespace

static bool formatHttpClientError(const char *prefix,
                                  esp_http_client_handle_t client,
                                  char *buf,
                                  size_t bufLen) {
  if (buf == nullptr || bufLen == 0 || client == nullptr || prefix == nullptr) {
    return false;
  }

  int errnoCode = esp_http_client_get_errno(client);
  int tlsCode = 0;
  int tlsFlags = 0;
  esp_err_t tlsErr =
      esp_http_client_get_and_clear_last_tls_error(client, &tlsCode, &tlsFlags);
  (void)tlsErr;

  if (tlsFlags != 0 || tlsCode == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED ||
      tlsCode == -MBEDTLS_ERR_X509_CERT_VERIFY_FAILED) {
    snprintf(buf,
             bufLen,
             "%s: certificate verification failed, flags=0x%x",
             prefix,
             tlsFlags);
    return true;
  }
  int errorCode = errnoCode != 0 ? errnoCode : tlsCode;
  if (errorCode < 0) {
    errorCode = -errorCode;
  }
  if (errorCode == 0) {
    errorCode = 1;
  }

  snprintf(buf, bufLen, "%s: Error %d", prefix, errorCode);
  return false;
}

#ifndef SUPLA_TEST
Supla::Device::SwUpdate *Supla::Device::SwUpdate::Create(
    SuplaDeviceClass *sdc, const char *newUrl, Supla::SwUpdateMode mode) {
  return new Supla::EspIdfOta(sdc, newUrl, mode);
}
#endif  // SUPLA_TEST

Supla::EspIdfOta::EspIdfOta(SuplaDeviceClass *sdc,
                            const char *newUrl,
                            Supla::SwUpdateMode mode)
    : Supla::Device::SwUpdate(sdc, newUrl, mode) {
}

Supla::EspIdfOta::~EspIdfOta() {
  if (client) {
    esp_http_client_cleanup(client);
    client = 0;
  }
  delete[] otaBuffer;
  otaBuffer = nullptr;
  delete[] httpAgent;
  httpAgent = nullptr;
}

void Supla::EspIdfOta::iterate() {
  if (!isStarted()) {
    return;
  }

  if (httpAgent == nullptr) {
#define HTTP_AGENT_SIZE 100
    httpAgent = new char[HTTP_AGENT_SIZE];
    if (httpAgent) {
      Supla::RegisterDevice::generateHttpAgent(httpAgent, HTTP_AGENT_SIZE);
    }
  }
  finished = true;

#define URL_SIZE 512
#define BUF_SIZE 512

  char queryParams[URL_SIZE] = {};
  char buf[BUF_SIZE] = {};
  int curPos = 0;

  int v = 0;

  while (1) {
    v = stringAppend(
        queryParams + curPos, "manufacturerId=", URL_SIZE - curPos - 1);
    if (v == 0) break;
    curPos += v;
    snprintf(
        buf, sizeof(buf), "%d", Supla::RegisterDevice::getManufacturerId());
    v = stringAppend(queryParams + curPos, buf, URL_SIZE - curPos - 1);
    if (v == 0) break;
    curPos += v;

    v = stringAppend(
        queryParams + curPos, "&productId=", URL_SIZE - curPos - 1);
    if (v == 0) break;
    curPos += v;
    snprintf(buf, sizeof(buf), "%d", Supla::RegisterDevice::getProductId());
    v = stringAppend(queryParams + curPos, buf, URL_SIZE - curPos - 1);
    if (v == 0) break;
    curPos += v;

    v = stringAppend(
        queryParams + curPos, "&productName=", URL_SIZE - curPos - 1);
    if (v == 0) break;
    curPos += v;
    urlEncode(Supla::RegisterDevice::getName(), buf, BUF_SIZE);
    v = stringAppend(queryParams + curPos, buf, URL_SIZE - curPos - 1);
    if (v == 0) break;
    curPos += v;

    v = stringAppend(queryParams + curPos, "&platform=", URL_SIZE - curPos - 1);
    if (v == 0) break;
    curPos += v;
    snprintf(buf, sizeof(buf), "%d", Supla::getPlatformId());
    v = stringAppend(queryParams + curPos, buf, URL_SIZE - curPos - 1);
    if (v == 0) break;
    curPos += v;

    v = stringAppend(queryParams + curPos, "&version=", URL_SIZE - curPos - 1);
    if (v == 0) break;
    curPos += v;
    urlEncode(Supla::RegisterDevice::getSoftVer(), buf, BUF_SIZE);
    v = stringAppend(queryParams + curPos, buf, URL_SIZE - curPos - 1);
    if (v == 0) break;
    curPos += v;

    v = stringAppend(queryParams + curPos, "&guidHash=", URL_SIZE - curPos - 1);
    if (v == 0) break;
    curPos += v;
    {
      Supla::Sha256 hash;
      hash.update(
          reinterpret_cast<const uint8_t *>(Supla::RegisterDevice::getGUID()),
          SUPLA_GUID_SIZE);

      uint8_t sha[32] = {};
      hash.digest(sha);

      if (curPos < URL_SIZE - 1 - 32 * 2) {
        curPos += generateHexString(sha, queryParams + curPos, 32);
      } else {
        v = 0;
        break;
      }
    }

    if (!Supla::RegisterDevice::isEmailEmpty()) {
      v = stringAppend(
          queryParams + curPos, "&userEmailHash=", URL_SIZE - curPos - 1);
      if (v == 0) break;
      curPos += v;
      Supla::Sha256 hash;
      strncpy(buf, Supla::RegisterDevice::getEmail(), BUF_SIZE - 1);
      buf[BUF_SIZE - 1] = '\0';
      auto bufPtr = buf;
      int size = 0;
      while (*bufPtr) {
        *bufPtr = tolower(*bufPtr);
        bufPtr++;
        size++;
      }
      hash.update(reinterpret_cast<uint8_t *>(buf), size);
      uint8_t sha[32] = {};
      hash.digest(sha);
      if (curPos < URL_SIZE - 1 - 32 * 2) {
        curPos += generateHexString(sha, queryParams + curPos, 32);
      } else {
        v = 0;
        break;
      }
    }

    if (beta) {
      v = stringAppend(
          queryParams + curPos, "&beta=true", URL_SIZE - curPos - 1);
      if (v == 0) break;
      curPos += v;
    }

    if (isSecurityOnly()) {
      v = stringAppend(
          queryParams + curPos, "&securityOnly=true", URL_SIZE - curPos - 1);
      if (v == 0) break;
      curPos += v;
    }

    break;
  }

  if (v == 0) {
    fail("SW update: fail - too long request url");
    return;
  }

  //  SUPLA_LOG_INFO(
  //      "SW update: checking updates from url: \"%s\", with query: \"%s\"",
  //      url,
  //      queryParams);

  int querySize = strlen(queryParams);

  esp_http_client_config_t configCheckUpdate = {};
  configCheckUpdate.url = url;
  configCheckUpdate.timeout_ms = 5000;
  configCheckUpdate.user_agent = httpAgent;
  if (!skipCert) {
    configCheckUpdate.cert_pem = ::suplaCACert;
  } else {
    SUPLA_LOG_WARNING("SW update: skip checking Supla CA cert (INSECURE)");
  }

  if (client) {
    esp_http_client_cleanup(client);
    client = nullptr;
  }
  client = esp_http_client_init(&configCheckUpdate);
  if (client == nullptr) {
    fail("SW update: failed initialize connection with update server");
    return;
  }

  esp_http_client_set_method(client, HTTP_METHOD_POST);
  esp_http_client_set_header(
      client, "Content-Type", "application/x-www-form-urlencoded");
  esp_err_t err;
  err = esp_http_client_open(client, querySize);
  if (err != ESP_OK) {
    char failReason[256] = {};
    bool certificateFailure = formatHttpClientError(
        "SW update: failed to open connection with update server",
        client,
        failReason,
        sizeof(failReason));
    retryAllowed = mode != Supla::SwUpdateMode::OnlyCheck &&
                   !certificateFailure;
    fail(failReason);
    return;
  }

  if (esp_http_client_write(client, queryParams, querySize) != querySize) {
    retryAllowed = mode != Supla::SwUpdateMode::OnlyCheck;
    fail("SW update: failed to send request to update server");
    return;
  }
  int64_t headerResult = esp_http_client_fetch_headers(client);
  if (headerResult < 0) {
    char failReason[256] = {};
    bool certificateFailure = formatHttpClientError(
        "SW update: failed to read response headers",
        client,
        failReason,
        sizeof(failReason));
    retryAllowed = mode != Supla::SwUpdateMode::OnlyCheck &&
                   !certificateFailure;
    fail(failReason);
    return;
  }
  int checkStatusCode = esp_http_client_get_status_code(client);
  if (checkStatusCode != 200 && checkStatusCode != 404) {
    snprintf(buf,
             BUF_SIZE,
             "SW update: update check failed with status code %d",
             checkStatusCode);
    retryAllowed = mode != Supla::SwUpdateMode::OnlyCheck &&
                   (checkStatusCode == 408 || checkStatusCode == 429 ||
                    (checkStatusCode >= 500 && checkStatusCode <= 599));
    fail(buf);
    return;
  }

  SUPLA_LOG_DEBUG("Starting OTA");

  delete[] otaBuffer;
  otaBuffer = nullptr;
  otaBuffer = new uint8_t[BUFFER_SIZE + 1];
  if (otaBuffer == nullptr) {
    fail("SW udpate: failed to allocate memory");
    return;
  }
  otaBuffer[0] = '\0';

  size_t responseSize = 0;
  while (true) {
    int dataRead =
        esp_http_client_read(client,
                             reinterpret_cast<char *>(otaBuffer + responseSize),
                             BUFFER_SIZE - responseSize);
    if (dataRead < 0) {
      retryAllowed = checkStatusCode == 200 &&
                     mode != Supla::SwUpdateMode::OnlyCheck;
      fail("SW update: data read error");
      return;
    } else if (dataRead > 0) {
      responseSize += dataRead;
      otaBuffer[responseSize] = '\0';
      SUPLA_LOG_DEBUG("Read: %s", otaBuffer);
      if (esp_http_client_is_complete_data_received(client) == true) {
        break;
      }
      if (responseSize == BUFFER_SIZE) {
        fail("SW update: check update response too large");
        return;
      }
    } else if (dataRead == 0) {
      if (esp_http_client_is_complete_data_received(client) == true) {
        break;
      }
      retryAllowed = checkStatusCode == 200 &&
                     mode != Supla::SwUpdateMode::OnlyCheck;
      fail("SW update: data read error");
      return;
    }
  }

  if (esp_http_client_is_complete_data_received(client) != true) {
    fail("SW update: error in receiving check update response");
    return;
  }
  const char *body = reinterpret_cast<const char *>(otaBuffer);
  const char *parseEnd = nullptr;
  cJSON *json = checkStatusCode == 404 ?
      cJSON_ParseWithOpts(body, &parseEnd, true) : cJSON_Parse(body);
  cJSON *status = cJSON_GetObjectItemCaseSensitive(json, "status");
  cJSON *latestUpdate = cJSON_GetObjectItemCaseSensitive(json, "latestUpdate");
  // Products enter the SUPLA Updates catalog with their first published
  // update. Until then, 404 "Unknown product" is reported as UP_TO_DATE.
  if (checkStatusCode == 404 &&
      (parseEnd != body + responseSize ||
       !cJSON_IsString(status) || status->valuestring == nullptr ||
       strcmp(status->valuestring, "Unknown product") != 0 ||
       latestUpdate != nullptr)) {
    cJSON_Delete(json);
    fail("SW update: update check failed with status code 404");
    return;
  }

  if (json == nullptr) {
    fail("SW update: failed to parse check update response");
    return;
  }
  if (cJSON_IsString(status) && (status->valuestring != NULL)) {
    snprintf(buf, BUF_SIZE, "SW update status: %s", status->valuestring);
    SUPLA_LOG_INFO("%s", buf);
    //    log(buf);
  }

  esp_http_client_cleanup(client);
  client = nullptr;

  if (cJSON_IsObject(latestUpdate)) {
    cJSON *version = cJSON_GetObjectItemCaseSensitive(latestUpdate, "version");
    cJSON *url = cJSON_GetObjectItemCaseSensitive(latestUpdate, "updateUrl");
    if (cJSON_IsString(version) && (version->valuestring != NULL) &&
        cJSON_IsString(url) && (url->valuestring != NULL)) {
      char rewrittenUrl[UPDATE_URL_REWRITE_BUFFER_SIZE] = {};
      const char *effectiveUrl = rewriteUpdateHost(
          url->valuestring, rewrittenUrl, sizeof(rewrittenUrl));
      if (mode == Supla::SwUpdateMode::PeriodicCheckAndUpdate) {
        mode = Supla::SwUpdateMode::CheckAndUpdate;
      }
      snprintf(
          buf, BUF_SIZE, "SW update new version: %s", version->valuestring);
      SUPLA_LOG_INFO("%s", buf);
      log(buf);
      snprintf(buf, BUF_SIZE, "SW update url: \"%s\"", effectiveUrl);
      SUPLA_LOG_INFO("%s", buf);
      log(buf);

      // copy to newVersion
      delete[] newVersion;
      int versionLen = strlen(version->valuestring) + 1;
      newVersion = new char[versionLen];
      if (newVersion) {
        snprintf(newVersion, versionLen, "%s", version->valuestring);
      }

      // copy to updateUrl
      delete[] updateUrl;
      int urlLen = strlen(effectiveUrl) + 1;
      updateUrl = new char[urlLen];
      if (updateUrl == nullptr) {
        fail("SW update: failed to allocate memory");
        cJSON_Delete(json);
        return;
      }
      snprintf(updateUrl, urlLen, "%s", effectiveUrl);

      // copy changelogUrl parameter (if available)
      cJSON *changelogUrlJson =
          cJSON_GetObjectItemCaseSensitive(latestUpdate, "changelogUrl");
      if (cJSON_IsString(changelogUrlJson) &&
          (changelogUrlJson->valuestring != NULL)) {
        char rewrittenChangelogUrl[UPDATE_URL_REWRITE_BUFFER_SIZE] = {};
        const char *effectiveChangelogUrl =
            rewriteUpdateHost(changelogUrlJson->valuestring,
                              rewrittenChangelogUrl,
                              sizeof(rewrittenChangelogUrl));
        delete[] changelogUrl;

        int urlLen = strlen(effectiveChangelogUrl) + 1;
        if (urlLen < SUPLA_URL_PATH_MAXSIZE) {
          changelogUrl = new char[urlLen];
          if (changelogUrl) {
            snprintf(changelogUrl, urlLen, "%s", effectiveChangelogUrl);
          }
        } else {
          SUPLA_LOG_WARNING("SW update: changelogUrl too long, skipping");
        }
      } else {
        SUPLA_LOG_WARNING("SW update: no changelogUrl received");
      }
    } else {
      fail("SW update: no url and version received - finishing");
      cJSON_Delete(json);
      return;
    }
  } else {
    abort = true;
    retryAllowed = false;
    notifyFinished(Supla::Device::SwUpdateResult::UP_TO_DATE);
    cJSON_Delete(json);
    return;
  }

  cJSON_Delete(json);

  if (mode == Supla::SwUpdateMode::OnlyCheck) {
    abort = true;
    retryAllowed = false;
    notifyFinished(true);
    return;
  }
  mode = Supla::SwUpdateMode::CheckAndUpdate;

  //////////////////
  // download update
  //////////////////
  esp_http_client_config_t configGet = {};
  configGet.url = updateUrl;
  configGet.timeout_ms = 10000;
  configGet.user_agent = httpAgent;
  if (!skipCert) {
    configGet.cert_pem = ::suplaCACert;
  } else {
    SUPLA_LOG_WARNING("SW update: skip checking Supla CA cert (INSECURE)");
  }
  client = esp_http_client_init(&configGet);
  if (client == NULL) {
    retryAllowed = true;
    fail("SW update: connection init with update server failed");
    return;
  }
  esp_http_client_set_method(client, HTTP_METHOD_GET);
  err = esp_http_client_open(client, 0);
  if (err != ESP_OK) {
    char failReason[256] = {};
    bool certificateFailure = formatHttpClientError(
        "SW update: failed to open HTTPS connection",
        client,
        failReason,
        sizeof(failReason));
    retryAllowed = !certificateFailure;
    fail(failReason);
    return;
  }
  err = esp_http_client_fetch_headers(client);
  if (err < 0) {
    char failReason[256] = {};
    bool certificateFailure = formatHttpClientError(
        "SW update: failed to read file from url",
        client,
        failReason,
        sizeof(failReason));
    retryAllowed = !certificateFailure;
    fail(failReason);
    SUPLA_LOG_DEBUG("SW update: result %d", err);
    return;
  }

  int returnCode = esp_http_client_get_status_code(client);
  SUPLA_LOG_INFO("HTTPS return code %d", returnCode);
  if (returnCode != 200) {
    snprintf(buf,
             BUF_SIZE,
             "SW update: HTTPS GET failed with status code %d",
             returnCode);
    retryAllowed = returnCode == 408 || returnCode == 429 ||
                   (returnCode >= 500 && returnCode <= 599);
    fail(buf);
    return;
  }

  int64_t contentLength = esp_http_client_get_content_length(client);
  uint32_t totalBytes = contentLength > 0 && contentLength <= UINT32_MAX
                            ? static_cast<uint32_t>(contentLength)
                            : 0;
  notifyProgress(0, totalBytes);

  // Start fetching bin file and perform update
  const esp_partition_t *updatePartition = NULL;

  updatePartition = esp_ota_get_next_update_partition(NULL);
  if (updatePartition == NULL) {
    retryAllowed = true;
    fail("SW update: failed to get next update partition");
    return;
  }
  SUPLA_LOG_DEBUG("Used ota partition subtype %d, offset 0x%x",
                  updatePartition->subtype,
                  updatePartition->address);

  int binSize = 0;

  err =
      esp_ota_begin(updatePartition, OTA_WITH_SEQUENTIAL_WRITES, &updateHandle);
  if (err != ESP_OK) {
    retryAllowed = true;
    fail("SW update: OTA begin failed");
    return;
  }

  SUPLA_LOG_DEBUG("Getting file from server...");
  int bytesRead = 0;
  int bytesReadPrinted = 0;
  int bytesReadNotified = 0;
  while (true) {
    int dataRead = esp_http_client_read(
        client, reinterpret_cast<char *>(otaBuffer), BUFFER_SIZE);
    if (dataRead < 0) {
      retryAllowed = true;
      fail("SW update: data read error");
      return;
    } else if (dataRead > 0) {
      bytesRead += dataRead;
      if (bytesRead - bytesReadNotified > 64 * 1024) {
        notifyProgress(bytesRead, totalBytes);
        bytesReadNotified = bytesRead;
      }
      if (bytesRead - bytesReadPrinted > 1024 * 100) {
        bytesReadPrinted = bytesRead;
        SUPLA_LOG_DEBUG("SW update: downloaded %d bytes...", bytesRead);
      }
      err = esp_ota_write(updateHandle, (const void *)otaBuffer, dataRead);
      if (err == ESP_ERR_OTA_VALIDATE_FAILED) {
        fail("SW update: image corrupted - invalid magic byte");
        return;
      }
      if (err != ESP_OK) {
        retryAllowed = true;
        fail("SW update: flash write fail");
        return;
      }
      binSize += dataRead;
    } else if (dataRead == 0) {
      if (esp_http_client_is_complete_data_received(client) == true) {
        break;
      }
      retryAllowed = true;
      fail("SW update: data read error");
      return;
    }
  }
  SUPLA_LOG_INFO("Download complete. Wrote %d bytes", binSize);
  if (esp_http_client_is_complete_data_received(client) != true) {
    retryAllowed = true;
    fail("SW update: error in receiving complete file");
    return;
  }

  esp_http_client_cleanup(client);
  client = nullptr;

  err = esp_ota_end(updateHandle);
  updateHandle = 0;

  if (err != ESP_OK) {
    if (err == ESP_ERR_OTA_VALIDATE_FAILED) {
      fail("SW update: image validation failed - image is corrupted");
    } else {
      retryAllowed = true;
      fail("SW update: OTA end failed");
    }
    return;
  }

  // If we are here, then file was correctly downloaded and stored on flash.
  // We apply here additional RSA signature check added to Supla firmware

  if (!verifyRsaSignature(updatePartition, binSize)) {
    fail("SW update: RSA signature verification failed");
    return;
  }

  // Diagnostic only until the build policy has been tested on devices.
  if (!checkBoardBuild(updatePartition)) {
    // fail("SW update: board build check failed");
    // return;
  }
  err = esp_ota_set_boot_partition(updatePartition);
  if (err != ESP_OK) {
    retryAllowed = true;
    fail("SW update: failed to set boot partition");
    return;
  }
  delete[] otaBuffer;
  otaBuffer = nullptr;
  notifyProgress(binSize, totalBytes);
  notifyFinished(true);
  return;
}

#define RSA_FOOTER_SIZE 16
bool Supla::EspIdfOta::verifyRsaSignature(
    const esp_partition_t *updatePartition, int binSize) {
  uint8_t footer[RSA_FOOTER_SIZE] = {};
  // footer contain some information, however supla-esp-signtool is able to
  // produce only one footer, so here we hardcode it. Please check
  // supla-esp-signtool for details.
  const uint8_t expectedFooter[RSA_FOOTER_SIZE] = {0xBA,
                                                   0xBE,
                                                   0x2B,
                                                   0xED,
                                                   0x00,
                                                   0x01,
                                                   0x02,
                                                   0x00,
                                                   0x10,
                                                   0x00,
                                                   0x00,
                                                   0x00,
                                                   0x00,
                                                   0x00,
                                                   0x00,
                                                   0x00};

  Supla::Sha256 hash;

  if (binSize < RSA_FOOTER_SIZE + RSA_NUM_BYTES + 1) {
    SUPLA_LOG_ERROR("Fail: bin size too small");
    return false;
  }

  int appSize = binSize - RSA_FOOTER_SIZE - RSA_NUM_BYTES;

  for (int i = 0; i < appSize; i += BUFFER_SIZE) {
    int sizeToRead = BUFFER_SIZE;
    if (i + sizeToRead > appSize) {
      sizeToRead = appSize - i;
    }
    esp_err_t err =
        esp_partition_read(updatePartition, i, otaBuffer, sizeToRead);

    if (err != ESP_OK) {
      SUPLA_LOG_ERROR("Fail: error reading app");
      return false;
    }

    hash.update(otaBuffer, sizeToRead);
  }

  esp_err_t err = esp_partition_read(
      updatePartition, binSize - RSA_FOOTER_SIZE, footer, RSA_FOOTER_SIZE);

  if (err != ESP_OK) {
    SUPLA_LOG_ERROR("Fail: error reading footer");
    return false;
  }

  if (memcmp(footer, expectedFooter, RSA_FOOTER_SIZE) != 0) {
    SUPLA_LOG_ERROR("Fail: invalid footer");
    return false;
  }

  err = esp_partition_read(updatePartition,
                           binSize - RSA_FOOTER_SIZE - RSA_NUM_BYTES,
                           otaBuffer,
                           RSA_NUM_BYTES);

  if (err != ESP_OK) {
    SUPLA_LOG_ERROR("Fail: error reading signature");
    return false;
  }

  if (sdc && sdc->getRsaPublicKey()) {
    Supla::RsaVerificator rsa(sdc->getRsaPublicKey());
    if (rsa.verify(&hash, otaBuffer)) {
      SUPLA_LOG_DEBUG("RSA signature verification successful");
      return true;
    } else {
      SUPLA_LOG_ERROR("Fail: Incorrect RSA signature");
      return false;
    }
  } else {
    SUPLA_LOG_ERROR("Fail: RSA public key not set in SuplaDevice instance");
    return false;
  }
  return false;
}

void Supla::EspIdfOta::fail(const char *reason) {
  delete[] otaBuffer;
  otaBuffer = nullptr;

  if (client) {
    esp_http_client_cleanup(client);
    client = 0;
  }
  if (updateHandle) {
    esp_ota_abort(updateHandle);
    updateHandle = 0;
  }

  log(reason);
  notifyFinished(false, reason);
  abort = true;
}

void Supla::EspIdfOta::log(const char *value) {
  if (sdc && mode != Supla::SwUpdateMode::PeriodicCheckAndUpdate) {
    // in periodic check mode we don't log to last state
    sdc->addLastStateLog(value);
  }
}
