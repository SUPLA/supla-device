// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

/*
 * Default Config implementation assumes that values are stored in key-value
 * structures. Device config parameters may be overriden and stored in simpler
 * (and shorter) way, however for Element Config it is still required to
 * provide some key-value based interface.
 */

#include "config.h"

#include <stdio.h>
#include <string.h>
#include <supla-common/proto.h>
#include <supla/crypto.h>
#include <supla/device/remote_device_config.h>
#include <supla/device/sw_update.h>
#include <supla/element.h>
#include <supla/log_wrapper.h>
#include <supla/network/network.h>
#include <supla/storage/config_tags.h>
#include <supla/storage/storage.h>
#include <supla/time.h>
#include <supla/tools.h>

#ifndef ARDUINO_ARCH_AVR
#include <supla/suplan/suplan_server_identity.h>
#endif

namespace Supla {

namespace {

uint32_t swapNetworkOrder(uint32_t value) {
  return ((value & 0x000000FFu) << 24) | ((value & 0x0000FF00u) << 8) |
         ((value & 0x00FF0000u) >> 8) | ((value & 0xFF000000u) >> 24);
}

uint32_t toNetworkOrder(uint32_t value) {
  return Supla::isLittleEndian() ? swapNetworkOrder(value) : value;
}

uint32_t fromNetworkOrder(uint32_t value) {
  return toNetworkOrder(value);
}

}  // namespace

Config::Config() {
  Storage::SetConfigInstance(this);
}

Config::~Config() {
  Storage::SetConfigInstance(nullptr);
}

bool Config::getWiFiSSID(char* result) {
  return getString("wifissid", result, MAX_SSID_SIZE);
}

bool Config::getWiFiPassword(char* result) {
  return getString("wifipasswd", result, MAX_WIFI_PASSWORD_SIZE);
}

bool Config::getAltWiFiSSID(char* result) {
  return getString("altwifissid", result, MAX_SSID_SIZE);
}

bool Config::getAltWiFiPassword(char* result) {
  return getString("altwifipasswd", result, MAX_WIFI_PASSWORD_SIZE);
}

bool Config::getDeviceName(char* result) {
  return getString("devicename", result, SUPLA_DEVICE_NAME_MAXSIZE);
}

bool Config::isSuplaCommProtocolEnabled() {
  // by default Supla communication protocol is enabled
  int8_t result = 1;
  getInt8("suplacommproto", &result);
  return result == 1;
}

bool Config::isMqttCommProtocolEnabled() {
  // by default MQTT communication protocol is disabled
  int8_t result = 0;
  getInt8("mqttcommproto", &result);
  return result == 1;
}

bool Config::setMqttTlsEnabled(bool enabled) {
  int8_t value = (enabled ? 1 : 0);
  return setInt8("mqtttls", value);
}

bool Config::isMqttTlsEnabled() {
  int8_t result = isEncryptionEnabled() ? 1 : 0;
  getInt8("mqtttls", &result);
  return result == 1;
}

bool Config::setMqttBrokerVerificationEnabled(bool enabled) {
  int8_t value = enabled ? 1 : 0;
  return setInt8("mqttverify", value);
}

bool Config::isMqttBrokerVerificationEnabled() {
  int8_t result = 0;
  if (getInt8("mqttverify", &result)) {
    return result == 1;
  }

  // Preserve the legacy behavior for already configured MQTT brokers. New
  // configurations use certificate verification by default.
  char mqttServer[SUPLA_SERVER_NAME_MAXSIZE] = {};
  return !getMqttServer(mqttServer) || mqttServer[0] == '\0';
}

bool Config::setMqttAuthEnabled(bool enabled) {
  int8_t value = (enabled ? 1 : 0);
  return setInt8("mqttauth", value);
}

bool Config::isMqttAuthEnabled() {
  int8_t result = 1;
  getInt8("mqttauth", &result);
  return result == 1;
}

bool Config::setMqttRetainEnabled(bool enabled) {
  int8_t value = (enabled ? 1 : 0);
  return setInt8("mqttretain", value);
}

bool Config::isMqttRetainEnabled() {
  int8_t result = 0;
  getInt8("mqttretain", &result);
  return result == 1;
}

enum DeviceMode Config::getDeviceMode() {
  int32_t result = 0;
  if (getInt32("devicemode", &result)) {
    switch (result) {
      case 0:
        return DEVICE_MODE_NOT_SET;
      case 1:
        return DEVICE_MODE_TEST;
      case 2:
        return DEVICE_MODE_NORMAL;
      case 3:
        return DEVICE_MODE_CONFIG;
      case 4:
        return DEVICE_MODE_SW_UPDATE;
      default:
        return DEVICE_MODE_NOT_SET;
    }
  } else {
    return DEVICE_MODE_NOT_SET;
  }
}

bool Config::getSuplaServer(char* result) {
  return getString("suplaserver", result, SUPLA_SERVER_NAME_MAXSIZE);
}

int32_t Config::getSuplaServerPort() {
  int32_t result = -1;
  getInt32("suplaport", &result);
  if (result <= 0 || result > 65535) {
    result = -1;
  }

  return result;
}

bool Config::getEmail(char* result) {
  return getString("email", result, SUPLA_EMAIL_MAXSIZE);
}

bool Config::getGUID(char* result) {
  return getBlob("guid", result, SUPLA_GUID_SIZE);
}

bool Config::getAuthKey(char* result) {
  return getBlob("authkey", result, SUPLA_AUTHKEY_SIZE);
}

bool Config::getMqttServer(char* result) {
  return getString("mqttserver", result, SUPLA_SERVER_NAME_MAXSIZE);
}

bool Config::getAESKey(uint8_t*) {
  return false;
}

bool Config::loadNetifConfig(const char* blobName, NetifConfigBlob* cfg) {
  if (cfg == nullptr) {
    return false;
  }

  normalizeDhcpNetifConfig(cfg);
  if (blobName == nullptr || blobName[0] == '\0') {
    return false;
  }

  NetifConfigBlob stored = {};
  if (!getBlob(blobName, reinterpret_cast<char*>(&stored), sizeof(stored))) {
    return false;
  }

  if (stored.version != NETIF_CONFIG_BLOB_VERSION) {
    SUPLA_LOG_WARNING("Invalid netif config version \"%s\"", blobName);
    return false;
  }

  if (stored.ipMode == static_cast<uint8_t>(NetifIpMode::DHCP)) {
    normalizeDhcpNetifConfig(&stored);
  } else if (stored.ipMode == static_cast<uint8_t>(NetifIpMode::Static)) {
    stored.ip = fromNetworkOrder(stored.ip);
    stored.netmask = fromNetworkOrder(stored.netmask);
    stored.gateway = fromNetworkOrder(stored.gateway);
    stored.dns1 = fromNetworkOrder(stored.dns1);
    stored.dns2 = fromNetworkOrder(stored.dns2);
    if (!isValidStaticNetifConfig(stored)) {
      SUPLA_LOG_WARNING("Invalid netif config blob \"%s\"", blobName);
      return false;
    }
  } else {
    SUPLA_LOG_WARNING("Invalid netif config mode \"%s\"", blobName);
    return false;
  }

  *cfg = stored;
  return true;
}

bool Config::saveNetifConfig(const char* blobName, const NetifConfigBlob& cfg) {
  if (blobName == nullptr || blobName[0] == '\0') {
    return false;
  }

  NetifConfigBlob stored = cfg;
  if (stored.ipMode == static_cast<uint8_t>(NetifIpMode::DHCP)) {
    normalizeDhcpNetifConfig(&stored);
  } else if (!isValidStaticNetifConfig(stored)) {
    SUPLA_LOG_WARNING("Rejected invalid static netif config blob \"%s\"",
                      blobName);
    return false;
  }

  if (stored.ipMode == static_cast<uint8_t>(NetifIpMode::Static)) {
    stored.ip = toNetworkOrder(stored.ip);
    stored.netmask = toNetworkOrder(stored.netmask);
    stored.gateway = toNetworkOrder(stored.gateway);
    stored.dns1 = toNetworkOrder(stored.dns1);
    stored.dns2 = toNetworkOrder(stored.dns2);
  }

  stored.version = NETIF_CONFIG_BLOB_VERSION;
  stored.reserved[0] = 0;
  stored.reserved[1] = 0;
  return setBlob(
      blobName, reinterpret_cast<const char*>(&stored), sizeof(stored));
}

bool Config::removeNetifConfig(const char* blobName) {
  if (blobName == nullptr || blobName[0] == '\0') {
    return false;
  }
  return eraseKey(blobName);
}

int32_t Config::getMqttServerPort() {
  int32_t result = -1;
  getInt32("mqttport", &result);
  if (result <= 0 || result > 65535) {
    if (isMqttTlsEnabled()) {
      result = 8883;
    } else {
      result = 1883;
    }
  }
  return result;
}

bool Config::getMqttUser(char* result) {
  return getString("mqttuser", result, MQTT_USERNAME_MAX_SIZE);
}

bool Config::getMqttPassword(char* result) {
  return getString("mqttpasswd", result, MQTT_PASSWORD_MAX_SIZE);
}

int32_t Config::getMqttQos() {
  int32_t result = -1;
  getInt32("mqttqos", &result);
  if (result < 0) {
    result = 0;
  }
  return result;
}

bool Config::setWiFiSSID(const char* ssid) {
  if (strlen(ssid) > MAX_SSID_SIZE - 1) {
    return false;
  }
  return setString("wifissid", ssid);
}

bool Config::setWiFiPassword(const char* password) {
  if (strlen(password) > MAX_WIFI_PASSWORD_SIZE - 1) {
    return false;
  }
  return setString("wifipasswd", password);
}

bool Config::setAltWiFiSSID(const char* ssid) {
  if (strlen(ssid) > MAX_SSID_SIZE - 1) {
    return false;
  }
  return setString("altwifissid", ssid);
}

bool Config::setAltWiFiPassword(const char* password) {
  if (strlen(password) > MAX_WIFI_PASSWORD_SIZE - 1) {
    return false;
  }
  return setString("altwifipasswd", password);
}

bool Config::setDeviceName(const char* name) {
  if (strlen(name) > SUPLA_DEVICE_NAME_MAXSIZE - 1) {
    return false;
  }
  return setString("devicename", name);
}

bool Config::setSuplaCommProtocolEnabled(bool enabled) {
  int8_t value = (enabled ? 1 : 0);
  return setInt8("suplacommproto", value);
}

bool Config::setMqttCommProtocolEnabled(bool enabled) {
  int8_t value = (enabled ? 1 : 0);
  return setInt8("mqttcommproto", value);
}

bool Config::setDeviceMode(enum DeviceMode mode) {
  int32_t value = 0;
  switch (mode) {
    case DEVICE_MODE_TEST:
      value = 1;
      break;
    case DEVICE_MODE_NORMAL:
      value = 2;
      break;
    case DEVICE_MODE_CONFIG:
      value = 3;
      break;
    case DEVICE_MODE_SW_UPDATE:
      value = 4;
      break;
    default:
      value = 0;
  }
  return setInt32("devicemode", value);
}

bool Config::setSuplaServer(const char* server) {
  if (!server || strlen(server) > SUPLA_SERVER_NAME_MAXSIZE - 1) return false;
#ifndef ARDUINO_ARCH_AVR
  char previous[SUPLA_SERVER_NAME_MAXSIZE] = {};
  const bool hadServer = getString("suplaserver", previous, sizeof(previous));
  // Some backends persist setString immediately. Secure the old SupLAN scope
  // first, then accept the new address even if migration fails.
  if ((!hadServer || strcmp(previous, server)) &&
      !Supla::Device::ServerIdentity::configuredServerChanged(this) &&
      hadServer && previous[0] && getStringSize("sl-service") < 0) {
    // Provisioning can precede the first boot after an upgrade. Preserve the
    // old service alongside the address change if no baseline exists yet.
    setString("sl-service", previous);
  }
#endif
  return setSuplaServerFromDiscovery(server);
}

bool Config::setSuplaServerFromDiscovery(const char* server) {
  if (!server || strlen(server) > SUPLA_SERVER_NAME_MAXSIZE - 1) {
    return false;
  }
  return setString("suplaserver", server);
}

bool Config::setSuplaServerPort(int32_t port) {
  if (port <= 0 || port > 65535) {
    port = 2016;
  }
  return setInt32("suplaport", port);
}

bool Config::setEmail(const char* email) {
  if (strlen(email) > SUPLA_EMAIL_MAXSIZE - 1) {
    return false;
  }
  return setString("email", email);
}

bool Config::setGUID(const char* guid) {
  return setBlob("guid", guid, SUPLA_GUID_SIZE);
}

bool Config::setAuthKey(const char* authkey) {
  return setBlob("authkey", authkey, SUPLA_AUTHKEY_SIZE);
}

bool Config::setMqttServer(const char* server) {
  if (strlen(server) > SUPLA_SERVER_NAME_MAXSIZE - 1) {
    return false;
  }
  return setString("mqttserver", server);
}

bool Config::setMqttServerPort(int32_t port) {
  if (port <= 0 || port > 65535) {
    port = 1883;
  }
  return setInt32("mqttport", port);
}

bool Config::setMqttUser(const char* user) {
  if (strlen(user) > MQTT_USERNAME_MAX_SIZE - 1) {
    return false;
  }
  return setString("mqttuser", user);
}

bool Config::setMqttPassword(const char* password) {
  if (strlen(password) > MQTT_PASSWORD_MAX_SIZE - 1) {
    return false;
  }
  return setString("mqttpasswd", password);
}

bool Config::setMqttQos(int32_t qos) {
  if (qos < 0) {
    qos = 0;
  } else if (qos > 2) {
    qos = 2;
  }
  return setInt32("mqttqos", qos);
}

bool Config::setMqttPrefix(const char* prefix) {
  if (strlen(prefix) > 49 - 1) {
    return false;
  }
  return setString("mqttprefix", prefix);
}

bool Config::getMqttPrefix(char* result) {
  return getString("mqttprefix", result, 49);
}

bool Config::setMqttCA(const char* mqttCA) {
  return setString("mqtt_ca", mqttCA);
}

bool Config::getMqttCA(char* result, int maxSize) {
  return getString("mqtt_ca", result, maxSize);
}

int Config::getMqttCASize() {
  int size = getStringSize("mqtt_ca");
  return size > 0 ? size - 1 : size;
}

bool Config::commit() {
  return false;
}

bool Config::commitWithResult() {
  return commit();
}

bool Config::generateGuidAndAuthkey() {
  return false;
}

bool Config::getSwUpdateServer(char* url) {
  return getString("swupdateurl", url, SUPLA_MAX_URL_LENGTH);
}

bool Config::isSwUpdateSkipCert() {
  int8_t result = 0;
  getInt8("swUpdNoCert", &result);
  return result == 1;
}

bool Config::isSwUpdateBeta() {
  // by default beta sw update is disabled
  int8_t result = 0;
  getInt8("swupdatebeta", &result);
  return result == 1;
}

bool Config::setSwUpdateServer(const char* url) {
  if (strlen(url) > SUPLA_MAX_URL_LENGTH - 1) {
    return false;
  }
  return setString("swupdateurl", url);
}

bool Config::setSwUpdateSkipCert(bool enabled) {
  int8_t value = (enabled ? 1 : 0);
  return setInt8("swUpdNoCert", value);
}

bool Config::setSwUpdateBeta(bool enabled) {
  int8_t value = (enabled ? 1 : 0);
  return setInt8("swupdatebeta", value);
}

bool Config::getCustomCA(char* result, int size) {
  return getString("custom_ca", result, size);
}

int Config::getCustomCASize() {
  return getStringSize("custom_ca");
}

bool Config::setCustomCA(const char* customCA) {
  return setString("custom_ca", customCA);
}

void Config::saveWithDelay(uint16_t delayMs) {
  if (saveDelayMs == 0) {
    saveDelayMs = delayMs;
    saveDelayTimestamp = millis();
  }
}

void Config::saveIfNeeded() {
  if (saveDelayMs) {
    if (millis() - saveDelayTimestamp > saveDelayMs) {
      if (commitWithResult()) {
        saveDelayMs = 0;
        saveDelayTimestamp = 0;
      } else {
        SUPLA_LOG_WARNING("Configuration commit failed, retry in 5 s");
        saveDelayMs = 5000;
        saveDelayTimestamp = millis();
      }
    }
  }
  if (deviceConfigUpdateDelayTimestamp) {
    if (millis() - deviceConfigUpdateDelayTimestamp > 1000) {
      if (deviceConfigChangeFlag == 1) {
        deviceConfigChangeFlag = 2;
      }
      deviceConfigUpdateDelayTimestamp = 0;
    }
  }
}

void Config::generateKey(char* output, int number, const char* key) {
  snprintf(output, SUPLA_CONFIG_MAX_KEY_SIZE, "%d_%s", number, key);
}

bool Config::isMinimalConfigReady(bool showLogs) {
  char buf[512] = {};
  // TODO(klew): minimal config check for protocol related params shoud be
  // moved to protocol layer level.

  // Common part
  memset(buf, 0, sizeof(buf));
  auto net = Supla::Network::Instance();
  Supla::Network::LoadConfig();

  if (net != nullptr && !net->isIntfDisabledInConfig() &&
      net->isWifiConfigRequired()) {
    if (!getWiFiSSID(buf) || strlen(buf) == 0) {
      if (showLogs) {
        SUPLA_LOG_DEBUG("Wi-Fi SSID missing");
      }
      return false;
    }
    memset(buf, 0, sizeof(buf));
    if (!getWiFiPassword(buf) || strlen(buf) == 0) {
      if (showLogs) {
        SUPLA_LOG_DEBUG("Wi-Fi password missing");
      }
      return false;
    }
  }

  // Supla protocol part
  // TODO(klew): move to supla srpc layer
  if (isSuplaCommProtocolEnabled()) {
    if (!getSuplaServer(buf) || strlen(buf) == 0) {
      if (showLogs) {
        SUPLA_LOG_DEBUG("Supla server missing");
      }
      return false;
    }
    memset(buf, 0, sizeof(buf));
    if (!getEmail(buf) || strlen(buf) == 0) {
      if (showLogs) {
        SUPLA_LOG_DEBUG("Mail address missing");
      }
      return false;
    }
  }

  // TODO(klew): move to MQTT layer
  if (isMqttCommProtocolEnabled()) {
    memset(buf, 0, sizeof(buf));
    if (!getMqttServer(buf) || strlen(buf) == 0) {
      if (showLogs) {
        SUPLA_LOG_DEBUG("MQTT: Missing server address");
      }
      return false;
    }

    if (isMqttAuthEnabled()) {
      memset(buf, 0, sizeof(buf));
      if (!getMqttUser(buf) || strlen(buf) == 0) {
        if (showLogs) {
          SUPLA_LOG_DEBUG("MQTT: Missing username");
        }
        return false;
      }

      memset(buf, 0, sizeof(buf));
      if (!getMqttPassword(buf) || strlen(buf) == 0) {
        if (showLogs) {
          SUPLA_LOG_DEBUG("MQTT: Missing password");
        }
        return false;
      }
    }
  }
  return true;
}

bool Config::isConfigModeSupported() {
  return true;
}

bool Config::isDeviceConfigChangeFlagSet() {
  if (deviceConfigChangeFlag == -1) {
    uint8_t result = 0;
    getUInt8(Supla::ConfigTag::DeviceConfigChangeCfgTag, &result);
    deviceConfigChangeFlag = result;
    if (deviceConfigChangeFlag == 1) {
      // value 2 means that device config change is ready to be send.
      // This part of code will be called only during startup initialization,
      // so here we don't wait for commit()
      deviceConfigChangeFlag = 2;
    }
  }
  return deviceConfigChangeFlag != 0;
}

bool Config::isDeviceConfigChangeReadyToSend() {
  return (isDeviceConfigChangeFlagSet() && deviceConfigChangeFlag == 2);
}

bool Config::setDeviceConfigChangeFlag() {
  deviceConfigUpdateDelayTimestamp = millis();
  deviceConfigChangeFlag = 1;
  return setUInt8(Supla::ConfigTag::DeviceConfigChangeCfgTag, 1);
}

bool Config::clearDeviceConfigChangeFlag() {
  if (deviceConfigChangeFlag == 2) {
    deviceConfigUpdateDelayTimestamp = 0;
    deviceConfigChangeFlag = 0;
    return setUInt8(Supla::ConfigTag::DeviceConfigChangeCfgTag, 0);
  }
  return true;
}

void Config::initDefaultDeviceConfig() {
}

bool Config::setChannelConfigChangeFlag(int channelNo, int configType) {
  switch (configType) {
    case 0: {
      char key[SUPLA_CONFIG_MAX_KEY_SIZE] = {};
      generateKey(
          key, channelNo, Supla::ConfigTag::ChannelConfigChangedFlagTag);
      return setUInt8(key, 1);
    }
  }
  SUPLA_LOG_ERROR("Unknown config type");
  return false;
}

bool Config::clearChannelConfigChangeFlag(int channelNo, int configType) {
  switch (configType) {
    case 0: {
      char key[SUPLA_CONFIG_MAX_KEY_SIZE] = {};
      generateKey(
          key, channelNo, Supla::ConfigTag::ChannelConfigChangedFlagTag);
      return setUInt8(key, 0);
    }
  }
  SUPLA_LOG_ERROR("Unknown config type");
  return false;
}

bool Config::isChannelConfigChangeFlagSet(int channelNo, int configType) {
  switch (configType) {
    case 0: {
      char key[SUPLA_CONFIG_MAX_KEY_SIZE] = {};
      generateKey(
          key, channelNo, Supla::ConfigTag::ChannelConfigChangedFlagTag);
      uint8_t result = 0;
      getUInt8(key, &result);
      return result == 1;
    }
  }
  SUPLA_LOG_ERROR("Unknown config type");
  return false;
}

#ifndef ARDUINO_ARCH_AVR
void Config::generateSaltPassword(const char* password,
                                  Supla::SaltPassword* result) {
  if (password == nullptr || result == nullptr) {
    return;
  }

  // "while" is used, becuase first byte of salt can't be empty
  while (result->isSaltEmpty()) {
    Supla::fillRandom(result->salt, sizeof(result->salt));
  }

  Supla::Crypto::pbkdf2Sha256(password,
                              result->salt,
                              sizeof(result->salt),
                              5000,
                              result->passwordSha,
                              sizeof(result->passwordSha));
}
#endif  // !ARDUINO_ARCH_AVR

bool Config::setCfgModeSaltPassword(const Supla::SaltPassword& saltPassword) {
  return setBlob("cfgpass",
                 reinterpret_cast<const char*>(&saltPassword),
                 sizeof(Supla::SaltPassword));
}

bool Config::getCfgModeSaltPassword(Supla::SaltPassword* result) {
  return getBlob(
      "cfgpass", reinterpret_cast<char*>(result), sizeof(Supla::SaltPassword));
}

void Supla::SaltPassword::copySalt(const SaltPassword& other) {
  memcpy(salt, other.salt, sizeof(salt));
}

bool Supla::SaltPassword::operator==(const SaltPassword& other) const {
  return memcmp(salt, other.salt, sizeof(salt)) == 0 &&
         memcmp(passwordSha, other.passwordSha, sizeof(passwordSha)) == 0;
}

bool Supla::SaltPassword::isPasswordStrong(const char* password) const {
  int len = strlen(password);
  if (len < 8) {
    return false;
  }

  bool hasUpper = false;
  bool hasLower = false;
  bool hasNumber = false;

  for (int i = 0; i < len; i++) {
    if (password[i] >= 'a' && password[i] <= 'z')
      hasLower = true;
    else if (password[i] >= 'A' && password[i] <= 'Z')
      hasUpper = true;
    else if (password[i] >= '0' && password[i] <= '9')
      hasNumber = true;
  }

  return hasUpper && hasLower && hasNumber;
}

void Supla::SaltPassword::clear() {
  memset(salt, 0, sizeof(salt));
  memset(passwordSha, 0, sizeof(passwordSha));
}

Supla::AutoUpdatePolicy Config::getAutoUpdatePolicy() {
  uint8_t otaPolicy = 0;
  if (getUInt8(Supla::ConfigTag::OtaModeTag, &otaPolicy)) {
    if (otaPolicy <= SUPLA_FIRMWARE_UPDATE_POLICY_ALL_ENABLED) {
      return static_cast<Supla::AutoUpdatePolicy>(otaPolicy);
    }
  }
  return Supla::AutoUpdatePolicy::SecurityOnly;
}

void Supla::Config::setAutoUpdatePolicy(Supla::AutoUpdatePolicy policy) {
  switch (policy) {
    case Supla::AutoUpdatePolicy::SecurityOnly: {
      setUInt8(Supla::ConfigTag::OtaModeTag,
               SUPLA_FIRMWARE_UPDATE_POLICY_SECURITY_ONLY);
      break;
    }
    case Supla::AutoUpdatePolicy::AllUpdates: {
      setUInt8(Supla::ConfigTag::OtaModeTag,
               SUPLA_FIRMWARE_UPDATE_POLICY_ALL_ENABLED);
      break;
    }
    case Supla::AutoUpdatePolicy::Disabled: {
      setUInt8(Supla::ConfigTag::OtaModeTag,
               SUPLA_FIRMWARE_UPDATE_POLICY_DISABLED);
      break;
    }
    case Supla::AutoUpdatePolicy::ForcedOff: {
      setUInt8(Supla::ConfigTag::OtaModeTag,
               SUPLA_FIRMWARE_UPDATE_POLICY_FORCED_OFF);
      break;
    }
  }
}

bool Supla::Config::isEncryptionEnabled() {
  return false;
}

bool Supla::Config::isDeviceDataPartitionDeclared() {
  return false;
}

bool Supla::Config::isDeviceDataPartitionAvailable() {
  return false;
}

int32_t Config::getChannelFunction(int channelNo) {
  if (channelNo < 0) {
    return -1;
  }
  char key[SUPLA_CONFIG_MAX_KEY_SIZE] = {};
  generateKey(key, channelNo, Supla::ConfigTag::ChannelFunctionTag);
  int32_t channelFunc = -1;
  getInt32(key, &channelFunc);
  return channelFunc;
}

bool Config::setChannelFunction(int channelNo, int32_t channelFunction) {
  if (channelNo < 0) {
    return false;
  }
  char key[SUPLA_CONFIG_MAX_KEY_SIZE] = {};
  generateKey(key, channelNo, Supla::ConfigTag::ChannelFunctionTag);
  return setInt32(key, channelFunction);
}

bool Config::getInitResult() const {
  return initResult;
}

}  // namespace Supla
