// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "linux_yaml_config.h"

#include <arpa/inet.h>

#include <supla-common/proto.h>
#include <supla/suplan/suplan_server_identity.h>
#include <supla/control/action_trigger.h>
#include <supla/control/action_trigger_parsed.h>
#include <supla/control/button_parsed.h>
#include <supla/control/cmd_relay.h>
#include <supla/control/cmd_roller_shutter.h>
#include <supla/control/cmd_valve.h>
#include <supla/control/control_payload.h>
#include <supla/control/custom_relay.h>
#include <supla/control/relay.h>
#include <supla/control/rgbcct_parsed.h>
#include <supla/control/rgbcct_remote.h>
#include <supla/control/roller_shutter_interface.h>
#include <supla/control/virtual_relay.h>
#include <supla/custom_channel.h>
#include <supla/element.h>
#include <supla/device/register_device.h>
#include <supla/log_wrapper.h>
#include <supla/network/ip_address.h>
#include <supla/output/cmd.h>
#include <supla/output/file.h>
#include <supla/output/mqtt.h>
#include <supla/output/output.h>
#include <supla/parser/json.h>
#include <supla/parser/parser.h>
#include <supla/parser/simple.h>
#include <supla/payload/json.h>
#include <supla/payload/simple.h>
#include <supla/pv/afore.h>
#include <supla/pv/fronius.h>
#include <supla/pv/solaredge.h>
#include <supla/sensor/binary_parsed.h>
#include <supla/sensor/container_parsed.h>
#include <supla/sensor/distance_parsed.h>
#include <supla/sensor/electricity_meter_parsed.h>
#include <supla/sensor/general_purpose_measurement_parsed.h>
#include <supla/sensor/general_purpose_meter_parsed.h>
#include <supla/sensor/general_purpose_text_parsed.h>
#include <supla/sensor/humidity_parsed.h>
#include <supla/sensor/impulse_counter_parsed.h>
#include <supla/sensor/pressure_parsed.h>
#include <supla/sensor/rain_parsed.h>
#include <supla/sensor/thermometer_parsed.h>
#include <supla/sensor/weight_parsed.h>
#include <supla/sensor/wind_parsed.h>
#include <supla/source/cmd.h>
#include <supla/source/file.h>
#ifdef SUPLA_LINUX_HTTP_SOURCE_ENABLED
#include <supla/source/http.h>
#endif
#include <SuplaDevice.h>
#include <supla/source/mqtt_src.h>
#include <supla/source/source.h>
#include <supla/tools.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <climits>
#include <optional>
#include <set>
#include <cstring>
#include <filesystem>  // NOLINT(build/c++17)
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "linux_channel_factory.h"
#include "linux_extension_init.h"
#include "linux_secure_file.h"
#include "supla/control/custom_hvac.h"
#include "supla/control/hvac_parsed.h"
#include "supla/control/hvac_remote.h"
#include "supla/sensor/sensor_parsed.h"
#include "supla/sensor/therm_hygro_meter_parsed.h"
#include "supla/storage/key_value.h"

namespace Supla {
const char Multiplier[] = "multiplier";
const char MultiplierTemp[] = "multiplier_temp";
const char MultiplierHumi[] = "multiplier_humi";
const char InitialCaption[] = "initial_caption";
const char ChannelType[] = "channel_type";
const char DefaultFunction[] = "default_function";
const char DefaultFunctionNumber[] = "default_function_number";
const char Value[] = "value";
const char ManufacturerId[] = "manufacturer_id";
const char ProductId[] = "product_id";

const char GuidAuthFileName[] = "/guid_auth.yaml";
const char ReadWriteConfigStorage[] = "/config_storage.bin";
const char GuidKey[] = "guid";
const char AuthKeyKey[] = "authkey";
};  // namespace Supla

#define SUPLA_LINUX_CONFIG_BUF_SIZE (1024 * 1024)

namespace {

// Added after all channels, so availability is applied after their
// iterateAlways() and before the SDK sends their state in the same loop.
class ChannelAvailabilityElement : public Supla::Element {
 public:
  explicit ChannelAvailabilityElement(Supla::LinuxYamlConfig *config)
      : config(config) {}
  void iterateAlways() override { config->iterateChannelAvailability(); }

 private:
  Supla::LinuxYamlConfig *config;
};

bool readBoundedInteger(const YAML::Node &node,
                        const char *parameter,
                        int minimum,
                        int maximum,
                        int *value) {
  if (!node) {
    return true;
  }
  int decoded = 0;
  if (!YAML::convert<int>::decode(node, decoded) ||
      decoded < minimum || decoded > maximum) {
    SUPLA_LOG_ERROR("Config: %s must be an integer in %d..%d",
                    parameter, minimum, maximum);
    return false;
  }
  *value = decoded;
  return true;
}

bool parseUnlockSensorEdge(const YAML::Node& node, uint8_t* edge) {
  if (!node.IsScalar()) return false;
  const auto value = node.as<std::string>();
  if (value == "none") *edge = SUPLA_AT_SENSOR_EDGE_NONE;
  else if (value == "rising") *edge = SUPLA_AT_SENSOR_EDGE_RISING;
  else if (value == "falling") *edge = SUPLA_AT_SENSOR_EDGE_FALLING;
  else if (value == "both") *edge = SUPLA_AT_SENSOR_EDGE_BOTH;
  else return false;
  return true;
}
bool validateParserField(Supla::Parser::Parser *parser,
                         const YAML::Node &field,
                         const char *parameter) {
  if (!parser || !field.IsScalar()) {
    SUPLA_LOG_ERROR("Config: %s requires a parser and a scalar field",
                    parameter);
    return false;
  }
  if (parser->isBasedOnIndex() && field.as<int>(-1) < 0) {
    SUPLA_LOG_ERROR("Config: %s requires a nonnegative line index", parameter);
    return false;
  }
  if (field.Scalar().empty()) {
    SUPLA_LOG_ERROR("Config: invalid %s parser field", parameter);
    return false;
  }
  return true;
}

bool addParserField(Supla::Parser::Parser *parser,
                    const YAML::Node &field,
                    const char *parameter,
                    std::string *key) {
  if (!validateParserField(parser, field, parameter)) {
    return false;
  }
  *key = field.Scalar();
  const int index = parser->isBasedOnIndex() ? field.as<int>() : 0;
  parser->addOptionalKey(*key, index);
  return true;
}

int availabilityCode(const Supla::Parser::NumberOrText &value) {
  if (const auto *number = std::get_if<double>(&value)) {
    if (*number >= 0 && *number <= SUPLA_CHANNEL_OFFLINE_FLAG_MAX &&
        std::trunc(*number) == *number) {
      return static_cast<int>(*number);
    }
    return -1;
  }
  const auto *text = std::get_if<std::string>(&value);
  if (!text) {
    return -1;
  }
  const char *const names[] = {
      "online",
      "offline",
      "online_but_not_available",
      "offline_remote_wakeup_not_supported",
      "firmware_update_ongoing",
  };
  for (int code = 0; code < static_cast<int>(std::size(names)); ++code) {
    if (*text == names[code] ||
        (text->size() == 1 && (*text)[0] == '0' + code)) {
      return code;
    }
  }
  return -1;
}

void applyAvailability(Supla::Channel *channel, int code) {
  if (!channel) {
    return;
  }
  switch (code) {
    case SUPLA_CHANNEL_OFFLINE_FLAG_ONLINE:
      channel->setStateOnline();
      break;
    case SUPLA_CHANNEL_OFFLINE_FLAG_OFFLINE:
      channel->setStateOffline();
      break;
    case SUPLA_CHANNEL_OFFLINE_FLAG_ONLINE_BUT_NOT_AVAILABLE:
      channel->setStateOnlineAndNotAvailable();
      break;
    case SUPLA_CHANNEL_OFFLINE_FLAG_OFFLINE_REMOTE_WAKEUP_NOT_SUPPORTED:
      channel->setStateOfflineRemoteWakeupNotSupported();
      break;
    case SUPLA_CHANNEL_OFFLINE_FLAG_FIRMWARE_UPDATE_ONGOING:
      channel->setStateFirmwareUpdateOngoing();
      break;
  }
}

}  // namespace

Supla::LinuxYamlConfig::LinuxYamlConfig(const std::string& file) : file(file) {
}

Supla::LinuxYamlConfig::~LinuxYamlConfig() {
  // Parsers and payloads keep non-owning pointers to sources and outputs.
  // Destroy those dependants before releasing the objects they reference.
  for (const auto& entry : payloads) {
    delete entry.second;
  }
  for (const auto& entry : parsers) {
    delete entry.second;
  }
  for (const auto& entry : outputs) {
    delete entry.second;
  }
  for (const auto& entry : sources) {
    delete entry.second;
  }
}

void Supla::LinuxYamlConfig::markChannelParameterUsed() {
  untrackedChannelParameterCount++;
}

YAML::Node Supla::LinuxYamlConfig::getAndMarkChannelParameter(
    const YAML::Node& channel, const char* parameter) {
  YAML::Node value = channel[parameter];
  if (value) {
    usedChannelParameters.insert(parameter);
  }
  return value;
}

bool Supla::LinuxYamlConfig::addCommonChannelParameters(
    const YAML::Node& ch, Supla::Element* element) {
  return addCommonParameters(ch, element);
}

void Supla::LinuxYamlConfig::logError(const std::string& filename,
                                      const YAML::Exception& ex) const {
  if (ex.mark.line >= 0 && ex.mark.column >= 0) {
    SUPLA_LOG_ERROR("Config file YAML error in '%s' at line %d, column %d: %s",
                    filename.c_str(),
                    ex.mark.line + 1,
                    ex.mark.column + 1,
                    ex.what());
  } else {
    SUPLA_LOG_ERROR(
        "Config file YAML error in '%s': %s", filename.c_str(), ex.what());
  }
}

bool Supla::LinuxYamlConfig::init() {
  if (initDone) {
    return true;
  }

  initDone = true;
  if (config.size() == 0) {
    try {
      config = YAML::LoadFile(file);
      if (config["security_level"]) {
        int securityLevel = config["security_level"].as<int>();
        if (securityLevel == 1) {
          SUPLA_LOG_ERROR(
              "Config: security_level 1 (custom CA) is not supported on "
              "sd4linux");
          return false;
        }
        if (securityLevel != 0 && securityLevel != 2) {
          SUPLA_LOG_ERROR(
              "Config: unsupported security_level %d (allowed values: 0, 2)",
              securityLevel);
          return false;
        }
      }
      if (config["log_level"]) {
        std::string logLevel = config["log_level"].as<std::string>();
        if (logLevel != "info" && logLevel != "debug" &&
            logLevel != "verbose" && logLevel != "warning" &&
            logLevel != "error") {
          SUPLA_LOG_ERROR("Config: unsupported log_level \"%s\"",
                          logLevel.c_str());
          return false;
        }
      }
      if (config[Supla::ManufacturerId]) {
        auto manufacturerId = config[Supla::ManufacturerId].as<int>();
        if (manufacturerId < 0 ||
            manufacturerId > std::numeric_limits<int16_t>::max()) {
          SUPLA_LOG_ERROR("Config: manufacturer_id out of range");
          return false;
        }
        Supla::RegisterDevice::setManufacturerId(
            static_cast<int16_t>(manufacturerId));
      }
      if (config[Supla::ProductId]) {
        auto productId = config[Supla::ProductId].as<int>();
        if (productId < 0 || productId > std::numeric_limits<int16_t>::max()) {
          SUPLA_LOG_ERROR("Config: product_id out of range");
          return false;
        }
        Supla::RegisterDevice::setProductId(static_cast<int16_t>(productId));
      }
      loadGuidAuthFromPath(getStateFilesPath());
    } catch (const YAML::Exception& ex) {
      logError(file, ex);
      return false;
    }
  }
  // check if KeyValue was initialized earlier
  if (first) {
    SUPLA_LOG_WARNING("init called on non empty database. Aborting");
    // init can be done only on empty storage
    return false;
  }

  std::string readWriteConfigFilePath =
      getStateFilesPath() + Supla::ReadWriteConfigStorage;

  std::error_code existsError;
  const bool rwConfigExists =
      std::filesystem::exists(readWriteConfigFilePath, existsError);
  if (existsError) {
    SUPLA_LOG_ERROR("Read write config: failed to access '%s': %s",
                    readWriteConfigFilePath.c_str(),
                    existsError.message().c_str());
    return false;
  }
  if (rwConfigExists) {
    SUPLA_LOG_INFO("Read write config storage file: %s",
                   readWriteConfigFilePath.c_str());

    std::ifstream rwConfigFile(readWriteConfigFilePath,
                               std::ifstream::in | std::ios::binary);

    if (!rwConfigFile.is_open()) {
      SUPLA_LOG_ERROR("Read write config: failed to open '%s'",
                      readWriteConfigFilePath.c_str());
      return false;
    }

    // One extra byte lets us tell a file of exactly the maximum size from
    // an oversized one.
    std::vector<uint8_t> buf(SUPLA_LINUX_CONFIG_BUF_SIZE + 1);
    rwConfigFile.read(reinterpret_cast<char*>(buf.data()),
                      static_cast<std::streamsize>(buf.size()));
    const auto bytesRead = static_cast<size_t>(rwConfigFile.gcount());
    if (rwConfigFile.bad()) {
      SUPLA_LOG_ERROR("Read write config: failed to read '%s'",
                      readWriteConfigFilePath.c_str());
      return false;
    }
    if (bytesRead > SUPLA_LINUX_CONFIG_BUF_SIZE) {
      SUPLA_LOG_ERROR("Read write config: buffer overflow - file is too big");
      return false;
    }

    if (bytesRead == 0) {
      SUPLA_LOG_INFO(
          "Read write config: config file empty, starting with empty database");
      return true;
    }

    SUPLA_LOG_INFO("Read write config: initializing storage from file...");
    if (!initFromMemory(buf.data(), bytesRead)) {
      SUPLA_LOG_ERROR("Read write config: invalid storage data in '%s' "
                      "(%zu bytes)",
                      readWriteConfigFilePath.c_str(),
                      bytesRead);
      return false;
    }
  } else {
    SUPLA_LOG_INFO(
        "Read write config: config file missing, starting with empty database");
  }

  return true;
}

bool Supla::LinuxYamlConfig::isDebug() {
  try {
    if (config["log_level"]) {
      auto logLevel = config["log_level"].as<std::string>();
      if (logLevel == "debug") {
        return true;
      }
    }
  } catch (const YAML::Exception& ex) {
    logError(file, ex);
  }
  return false;
}

bool Supla::LinuxYamlConfig::isVerbose() {
  try {
    if (config["log_level"]) {
      auto logLevel = config["log_level"].as<std::string>();
      if (logLevel == "verbose") {
        return true;
      }
    }
  } catch (const YAML::Exception& ex) {
    logError(file, ex);
  }
  return false;
}

bool Supla::LinuxYamlConfig::isWarning() {
  try {
    if (config["log_level"]) {
      auto logLevel = config["log_level"].as<std::string>();
      if (logLevel == "warning") {
        return true;
      }
    }
  } catch (const YAML::Exception& ex) {
    logError(file, ex);
  }
  return false;
}

bool Supla::LinuxYamlConfig::isError() {
  try {
    if (config["log_level"]) {
      auto logLevel = config["log_level"].as<std::string>();
      if (logLevel == "error") {
        return true;
      }
    }
  } catch (const YAML::Exception& ex) {
    logError(file, ex);
  }
  return false;
}

bool Supla::LinuxYamlConfig::isProtoVerboseLog() {
  try {
    if (config["proto_verbose_log"]) {
      return config["proto_verbose_log"].as<bool>();
    }
  } catch (const YAML::Exception& ex) {
    logError(file, ex);
  }
  return false;
}

bool Supla::LinuxYamlConfig::generateGuidAndAuthkey() {
  char guid[SUPLA_GUID_SIZE] = {};
  char authkey[SUPLA_AUTHKEY_SIZE] = {};

  Supla::fillRandom(reinterpret_cast<uint8_t*>(guid), SUPLA_GUID_SIZE);
  Supla::fillRandom(reinterpret_cast<uint8_t*>(authkey), SUPLA_AUTHKEY_SIZE);

  if (isArrayEmpty(guid, SUPLA_GUID_SIZE)) {
    SUPLA_LOG_ERROR("Failed to generate GUID");
    return false;
  }
  if (isArrayEmpty(authkey, SUPLA_AUTHKEY_SIZE)) {
    SUPLA_LOG_ERROR("Failed to generate AUTHKEY");
    return false;
  }

  setGUID(guid);
  setAuthKey(authkey);

  return saveGuidAuth(getStateFilesPath());
}

// Currently "security_level" is read from yaml config and for all other
// parameters we fallback to KeyValue getUInt8.
// This method will first look for param in yaml, and if it is missing, it
// will look for it in KeyValue storage
bool Supla::LinuxYamlConfig::getUInt8(const char* key, uint8_t* result) {
  try {
    if (config[key]) {
      *result = static_cast<uint8_t>(config[key].as<unsigned int>());
      return true;
    } else {
      return Supla::KeyValue::getUInt8(key, result);
    }
  } catch (const YAML::Exception& ex) {
    logError(file, ex);
  }
  return false;
}

bool Supla::LinuxYamlConfig::commit() {
  std::vector<uint8_t> buf(SUPLA_LINUX_CONFIG_BUF_SIZE);

  bool serialized = false;
  const size_t dataSize =
      serializeToMemory(buf.data(), buf.size(), &serialized);
  if (!serialized) {
    SUPLA_LOG_ERROR(
        "Config: failed to serialize read/write config storage, keeping the "
        "previous file");
    return false;
  }

  if (!Supla::Linux::writeSecureFileAtomic(
          getStateFilesPath() + Supla::ReadWriteConfigStorage,
          buf.data(),
          dataSize)) {
    SUPLA_LOG_ERROR("Config: failed to write read/write config storage file");
    return false;
  }
  return true;
}

bool Supla::LinuxYamlConfig::setDeviceName(const char* name) {
  (void)name;
  SUPLA_LOG_WARNING("setDeviceName is not supported on this platform");
  return false;
}

bool Supla::LinuxYamlConfig::setSuplaCommProtocolEnabled(bool enabled) {
  (void)enabled;
  SUPLA_LOG_WARNING(
      "setSuplaCommProtocolEnabled is not supported on this platform");
  return false;
}

bool Supla::LinuxYamlConfig::setSuplaServerPort(int32_t port) {
  (void)port;
  SUPLA_LOG_WARNING("setSuplaServerPort is not supported on this platform");
  return false;
}

bool Supla::LinuxYamlConfig::setEmail(const char* email) {
  (void)email;
  SUPLA_LOG_WARNING("setEmail is not supported on this platform");
  return false;
}

bool Supla::LinuxYamlConfig::getDeviceName(char* result) {
  try {
    if (config["name"]) {
      auto deviceName = config["name"].as<std::string>();
      strncpy(result, deviceName.c_str(), SUPLA_DEVICE_NAME_MAXSIZE);
      return true;
    }
  } catch (const YAML::Exception& ex) {
    logError(file, ex);
  }
  return false;
}

bool Supla::LinuxYamlConfig::isSuplaCommProtocolEnabled() {
  return true;
}

bool Supla::LinuxYamlConfig::getSuplaServer(char* result) {
  try {
    if (config["supla"] && config["supla"]["server"]) {
      auto server = config["supla"]["server"].as<std::string>();
      // Stage the explicit YAML service before first identity persistence.
      // Discovery may replace endpoints later, but never this provenance.
      if (getBlobSize("sl-identity") < 0 && getBlobSize("sl-migration") < 0)
        setString("sl-service", server.c_str());
      if (!Supla::Device::ServerIdentity::configuredService(this,
                                                           server.c_str()))
        return false;
      strncpy(result, server.c_str(), SUPLA_SERVER_NAME_MAXSIZE);
      char tmp[SUPLA_SERVER_NAME_MAXSIZE] = {};
      if (Supla::Config::getSuplaServer(tmp)) {
        SUPLA_LOG_DEBUG("Cleaning Config Supla server name: %s", tmp);
        setSuplaServerFromDiscovery("");
        saveWithDelay(1000);
      }
      return true;
    }
  } catch (const YAML::Exception& ex) {
    logError(file, ex);
  }
  return Supla::Config::getSuplaServer(result);
}

int32_t Supla::LinuxYamlConfig::getSuplaServerPort() {
  // sd4linux uses only the TLS SUPLA endpoint.  Keep the shared Config API
  // intact for other platforms, but do not expose a configurable port here.
  return 2016;
}

bool Supla::LinuxYamlConfig::getEmail(char* result) {
  try {
    if (config["supla"] && config["supla"]["mail"]) {
      auto mail = config["supla"]["mail"].as<std::string>();
      strncpy(result, mail.c_str(), SUPLA_EMAIL_MAXSIZE);
      return true;
    }
  } catch (const YAML::Exception& ex) {
    logError(file, ex);
  }
  return false;
}

int Supla::LinuxYamlConfig::getProtoVersion() {
  try {
    if (config["supla"] && config["supla"]["proto"]) {
      auto version = config["supla"]["proto"].as<int>();
      if (version < 23) {
        return 23;
      }
      if (version > SUPLA_PROTO_VERSION) {
        return SUPLA_PROTO_VERSION;
      }
      return version;
    }
  } catch (const YAML::Exception& ex) {
    logError(file, ex);
  }
  return 27;
}

bool Supla::LinuxYamlConfig::getSupLanConfig(
    Supla::LinuxSupLanConfig* result) const {
  if (result == nullptr) {
    return false;
  }
  *result = {};
  result->remotes = remoteChannels;
  const YAML::Node section = config["suplan"];
  if (!section) {
    return true;
  }
  if (!section.IsMap()) {
    SUPLA_LOG_ERROR("Config: \"suplan\" section has to be a map");
    return false;
  }

  try {
    if (section["enabled"]) {
      result->enabled = section["enabled"].as<bool>();
    }
    if (section["mode"] || section["role"]) {
      SUPLA_LOG_ERROR("Config: remove suplan.mode and suplan.role. "
                      "Use suplan.enabled and supla.proto %u",
                      static_cast<unsigned>(SUPLA_SUPLAN_MIN_PROTO_VERSION));
      return false;
    }
    if (section["bind_address"]) {
      result->bindAddress = section["bind_address"].as<std::string>();
      in_addr address = {};
      if (inet_pton(AF_INET, result->bindAddress.c_str(), &address) != 1) {
        SUPLA_LOG_ERROR("Config: suplan.bind_address must be an IPv4 address");
        return false;
      }
    }
    if (section["unicast_port"]) {
      const int port = section["unicast_port"].as<int>();
      if (port < 1 || port > UINT16_MAX) {
        SUPLA_LOG_ERROR("Config: suplan.unicast_port must be 1..65535");
        return false;
      }
      result->unicastPort = static_cast<uint16_t>(port);
    }
  } catch (const YAML::Exception& ex) {
    logError(file, ex);
    return false;
  }

  return true;
}

bool Supla::LinuxYamlConfig::setGUID(const char* guidRaw) {
  char guidHex[SUPLA_GUID_HEXSIZE] = {};
  generateHexString(guidRaw, guidHex, SUPLA_GUID_SIZE);
  guid = std::string(guidHex);
  return true;
}

bool Supla::LinuxYamlConfig::getGUID(char* result) {
  if (guid.length()) {
    return hexStringToArray(guid.c_str(), result, SUPLA_GUID_SIZE);
  }
  return false;
}

bool Supla::LinuxYamlConfig::setAuthKey(const char* authkeyRaw) {
  char authkeyHex[SUPLA_AUTHKEY_HEXSIZE] = {};
  generateHexString(authkeyRaw, authkeyHex, SUPLA_AUTHKEY_SIZE);
  authkey = std::string(authkeyHex);
  return true;
}

bool Supla::LinuxYamlConfig::getAuthKey(char* result) {
  if (authkey.length()) {
    return hexStringToArray(authkey.c_str(), result, SUPLA_AUTHKEY_SIZE);
  }
  return false;
}

bool Supla::LinuxYamlConfig::getMqttClientHost(char* result) const {
  try {
    if (config["mqtt"] && config["mqtt"]["host"]) {
      auto mqtt_host = config["mqtt"]["host"].as<std::string>();
      std::copy(mqtt_host.begin(), mqtt_host.end(), result);
      result[mqtt_host.size()] = '\0';
      return true;
    }
  } catch (const YAML::Exception& ex) {
    logError(file, ex);
  }
  return false;
}

bool Supla::LinuxYamlConfig::isValidMqttConfig() const {
  const auto mqtt = config["mqtt"];
  if (!mqtt || !mqtt.IsMap()) {
    SUPLA_LOG_ERROR("Config: mqtt.use_ssl is required (true/false)");
    return false;
  }
  bool useSsl = false;
  for (const char* key : {"use_ssl", "verify_ca"}) {
    const auto value = mqtt[key];
    if (!value) {
      if (std::string(key) == "use_ssl") {
        SUPLA_LOG_ERROR("Config: mqtt.use_ssl is required (true/false)");
        return false;
      }
      if (useSsl) {
        SUPLA_LOG_ERROR(
            "Config: mqtt.verify_ca is required when mqtt.use_ssl=true");
        return false;
      }
      continue;
    }
    bool enabled = false;
    // Quoted scalars and explicit string tags are strings, not YAML booleans.
    const auto tag = value.Tag();
    if (!value.IsScalar() ||
        (!tag.empty() && tag != "?" && tag != "tag:yaml.org,2002:bool") ||
        !YAML::convert<bool>::decode(value, enabled)) {
      SUPLA_LOG_ERROR("Config: mqtt.%s must be a boolean (true/false)", key);
      return false;
    }
    if (std::string(key) == "use_ssl") {
      useSsl = enabled;
    }
  }
  if (mqtt["port"]) {
    int port = 0;
    try {
      port = mqtt["port"].as<int>();
    } catch (const YAML::Exception&) {
      SUPLA_LOG_ERROR("Config: mqtt.port must be an integer");
      return false;
    }
    if (!useSsl && port == 8883) {
      SUPLA_LOG_ERROR(
          "Config: mqtt.use_ssl=false conflicts with mqtt.port=8883");
      return false;
    }
  }
  return true;
}

int32_t Supla::LinuxYamlConfig::getMqttClientPort() const {
  try {
    if (config["mqtt"] && config["mqtt"]["port"]) {
      auto mqtt_port = config["mqtt"]["port"].as<int>();
      return mqtt_port;
    }
  } catch (const YAML::Exception& ex) {
    logError(file, ex);
  }
  return getMqttClientUseSSL() ? 8883 : 1883;
}

bool Supla::LinuxYamlConfig::getMqttClientUsername(char* result) const {
  try {
    if (config["mqtt"] && config["mqtt"]["username"]) {
      auto mqtt_username = config["mqtt"]["username"].as<std::string>("");
      std::copy(mqtt_username.begin(), mqtt_username.end(), result);
      result[mqtt_username.size()] = '\0';
      return true;
    }
  } catch (const YAML::Exception& ex) {
    logError(file, ex);
  }
  return false;
}

bool Supla::LinuxYamlConfig::getMqttClientPassword(char* result) const {
  try {
    if (config["mqtt"] && config["mqtt"]["password"]) {
      auto mqtt_password = config["mqtt"]["password"].as<std::string>("");
      std::copy(mqtt_password.begin(), mqtt_password.end(), result);
      result[mqtt_password.size()] = '\0';
      return true;
    }
  } catch (const YAML::Exception& ex) {
    logError(file, ex);
  }
  return false;
}

bool Supla::LinuxYamlConfig::getMqttClientName(char* result) const {
  try {
    if (config["mqtt"] && config["mqtt"]["client_name"]) {
      auto mqtt_client_name = config["mqtt"]["client_name"].as<std::string>();
      std::copy(mqtt_client_name.begin(), mqtt_client_name.end(), result);
      result[mqtt_client_name.size()] = '\0';
      return true;
    }
  } catch (const YAML::Exception& ex) {
    logError(file, ex);
  }
  return false;
}

bool Supla::LinuxYamlConfig::getMqttClientUseSSL() const {
  return config["mqtt"]["use_ssl"].as<bool>();
}

bool Supla::LinuxYamlConfig::getMqttClientVerifyCA() const {
  if (!getMqttClientUseSSL() && !config["mqtt"]["verify_ca"]) {
    return false;
  }
  return config["mqtt"]["verify_ca"].as<bool>();
}

bool Supla::LinuxYamlConfig::getMqttClientFileCA(char* result) const {
  try {
    if (config["mqtt"] && config["mqtt"]["ca_file"]) {
      auto mqtt_ca_file = config["mqtt"]["ca_file"].as<std::string>("");
      std::copy(mqtt_ca_file.begin(), mqtt_ca_file.end(), result);
      result[mqtt_ca_file.size()] = '\0';
      return true;
    }
  } catch (const YAML::Exception& ex) {
    logError(file, ex);
  }
  return false;
}

bool Supla::LinuxYamlConfig::loadRemoteChannels() {
  remoteChannels.clear();
  const YAML::Node entries = config["remote_channels"];
  if (!entries) return true;
  LinuxSupLanConfig lan;
  if (!entries.IsMap() || !entries.size() || !getSupLanConfig(&lan) ||
      !lan.enabled || getProtoVersion() < SUPLA_SUPLAN_MIN_PROTO_VERSION) {
    SUPLA_LOG_ERROR("Config: remote_channels requires a nonempty map, "
                    "suplan.enabled and supla.proto >= %u",
                    static_cast<unsigned>(SUPLA_SUPLAN_MIN_PROTO_VERSION));
    return false;
  }
  std::set<std::string> names;
  std::set<std::string> files;
  for (const auto& entry : entries) {
    const auto name = entry.first.as<std::string>();
    const YAML::Node node = entry.second;
    auto fail = [&](const char* reason) {
      SUPLA_LOG_ERROR("Config: remote_channels.%s: %s", name.c_str(), reason);
      return false;
    };
    if (name.empty() || !names.insert(name).second ||
        name.find_first_not_of("0123456789") == std::string::npos ||
        name.find_first_not_of("abcdefghijklmnopqrstuvwxyz"
                               "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") !=
            std::string::npos) {
      return fail("expected unique nonnumeric name using A-Z a-z 0-9 _ . -");
    }
    if (!node.IsMap()) return fail("expected a map");
    std::set<std::string> fields;
    for (const auto& item : node) {
      auto key = item.first.as<std::string>();
      if (!fields.insert(key).second ||
          (key != "channel_id" && key != "delivery" && key != "output"))
        return fail("duplicate or unknown field");
    }
    const auto id = node["channel_id"].as<int64_t>(0);
    if (id <= 0 || id > INT32_MAX) return fail("invalid channel_id");
    const auto mode = node["delivery"].as<std::string>("");
    if (mode != "ServerStream" && mode != "SupLanPeer")
      return fail("delivery must be ServerStream or SupLanPeer");
    LinuxRemoteConfig remote{name, {static_cast<uint32_t>(id),
        mode == "ServerStream" ? RemoteDelivery::ServerStream
                               : RemoteDelivery::SupLanPeer}};
    const auto output = node["output"];
    if (output) {
      if (!output.IsMap()) return fail("expected an output map");
      const auto type = output["type"].as<std::string>("");
      remote.mqtt = type == "MQTT";
      if (!remote.mqtt && type != "File")
        return fail("output must be File or MQTT");
      fields.clear();
      for (const auto& item : output) {
        auto key = item.first.as<std::string>();
        if (!fields.insert(key).second ||
            (key != "type" && (remote.mqtt
                ? key != "control_topic" && key != "qos" : key != "file")))
          return fail("duplicate or unknown output field");
      }
      const auto targetNode = output[remote.mqtt ? "control_topic" : "file"];
      if (!targetNode || !targetNode.IsScalar())
        return fail("expected file or control_topic");
      const auto target = targetNode.as<std::string>();
      if (target.empty() || target.find('\0') != std::string::npos)
        return fail("missing or invalid output target");
      if (remote.mqtt && output["qos"] && output["qos"].as<int>(-1) < 0)
        return fail("expected integer qos in 0..2");
      if (remote.mqtt && target.find_first_of("+#") != std::string::npos)
        return fail("MQTT publish topic cannot contain wildcards");
      if (!remote.mqtt && !files.insert(target).second)
        return fail("duplicate remote output file");
      remote.output = addOutput(output);
      if (!remote.output) return fail("invalid output");
    }
    remoteChannels.push_back(remote);
  }
  return true;
}

bool Supla::LinuxYamlConfig::loadChannels() {
  channelNames.clear();
  lightingButtonChannels.clear();
  try {
    Supla::Linux::initExtensions();
    if (!loadTopLevelSources(config["sources"])) {
      return false;
    }
    if (!loadTopLevelParsers(config["parsers"])) {
      return false;
    }
    if (!loadRemoteChannels()) return false;
    if (config["channels"]) {
      auto channels = config["channels"];
      if (!channels.IsSequence()) {
        SUPLA_LOG_ERROR("Config: channels must be a list");
        return false;
      }
      int channelCount = 0;
      for (auto it : channels) {
        usedChannelParameters.clear();
        untrackedChannelParameterCount = 0;
        // parseChannel and channel handlers mark used parameters
        if (!parseChannel(it, channelCount)) {
          SUPLA_LOG_ERROR("Config: parsing channel %d failed", channelCount);
          return false;
        }
        if (!checkUnrecognizedParameters(it, "Channel", channelCount)) {
          return false;
        }
        channelCount++;
      }
      if (channelCount == 0 && remoteChannels.empty()) {
        SUPLA_LOG_ERROR("Config: \"channels\" section missing in file");
        return false;
      }
      if (!resolveActionTriggerRelatedChannels()) {
        return false;
      }
      if (!loadButtons(config["buttons"])) {
        return false;
      }
      if (!channelAvailability.empty()) {
        new ChannelAvailabilityElement(this);
      }
      return true;
    } else {
      if (!remoteChannels.empty()) return loadButtons(config["buttons"]);
      SUPLA_LOG_ERROR("Config: \"channels\" section missing in file");
      return false;
    }
  } catch (const std::invalid_argument& ex) {
    SUPLA_LOG_ERROR("Config: %s", ex.what());
  } catch (const YAML::Exception& ex) {
    logError(file, ex);
  }
  return false;
}

bool Supla::LinuxYamlConfig::checkUnrecognizedParameters(
    const YAML::Node& node, const char* kind, int index) {
  if (untrackedChannelParameterCount == 0) {
    bool unrecognizedParameterFound = false;
    for (const auto& parameter : node) {
      const auto parameterName = parameter.first.as<std::string>();
      if (!usedChannelParameters.count(parameterName)) {
        const auto line = parameter.first.Mark().line;
        SUPLA_LOG_ERROR(
            "%s[%d] config: unrecognized parameter \"%s\" at line %d",
            kind,
            index,
            parameterName.c_str(),
            line >= 0 ? line + 1 : 0);
        unrecognizedParameterFound = true;
      }
    }
    return !unrecognizedParameterFound;
  }
  if (node.size() >
      usedChannelParameters.size() + untrackedChannelParameterCount) {
    SUPLA_LOG_ERROR(
        "%s[%d] config contains unrecognized parameters", kind, index);
    return false;
  }
  return true;
}

bool Supla::LinuxYamlConfig::addSourceAndParser(
    const YAML::Node& node,
    Supla::Source::Source** source,
    Supla::Parser::Parser** parser) {
  if (auto sourceParameter = getAndMarkChannelParameter(node, "source")) {
    if (sourceParameter.IsScalar()) {
      *source = findSource(sourceParameter.as<std::string>());
      if (!*source) {
        SUPLA_LOG_ERROR("Config: can't find source with \"name\"=\"%s\"",
                        sourceParameter.as<std::string>().c_str());
        return false;
      }
    } else if (!(*source = addSource(sourceParameter))) {
      SUPLA_LOG_ERROR("Adding source failed");
      return false;
    }
  }

  if (auto parserParameter = getAndMarkChannelParameter(node, "parser")) {
    if (parserParameter.IsScalar()) {
      *parser = findParser(parserParameter.as<std::string>());
      if (!*parser) {
        SUPLA_LOG_ERROR("Config: can't find parser with \"name\"=\"%s\"",
                        parserParameter.as<std::string>().c_str());
        return false;
      }
    } else if (!(*parser = addParser(parserParameter, *source))) {
      SUPLA_LOG_ERROR("Adding parser failed");
      return false;
    }
  }
  return true;
}

bool Supla::LinuxYamlConfig::loadButtons(const YAML::Node& buttonsNode) {
  if (!buttonsNode) {
    return true;
  }
  if (!buttonsNode.IsSequence()) {
    SUPLA_LOG_ERROR("Config: \"buttons\" section has to be a list");
    return false;
  }
  int buttonIndex = 0;
  for (const auto& btn : buttonsNode) {
    usedChannelParameters.clear();
    untrackedChannelParameterCount = 0;
    if (!btn.IsMap() || !parseButton(btn, buttonIndex)) {
      SUPLA_LOG_ERROR("Config: parsing button %d failed", buttonIndex);
      return false;
    }
    if (!checkUnrecognizedParameters(btn, "Button", buttonIndex)) {
      return false;
    }
    buttonIndex++;
  }
  return true;
}

bool Supla::LinuxYamlConfig::parseButton(const YAML::Node& btn,
                                         int buttonIndex) {
  Supla::Source::Source* source = nullptr;
  Supla::Parser::Parser* parser = nullptr;
  if (!addSourceAndParser(btn, &source, &parser)) {
    return false;
  }
  if (!parser) {
    SUPLA_LOG_ERROR("Button[%d] config: missing parser", buttonIndex);
    return false;
  }
  // Parser default refresh time (5 s) is useless for a button. Use a short one
  // for an inline parser unless it is configured explicitly. A named parser
  // may be shared, so it is left as configured. Only cheap sources (File,
  // MQTT) get 20 ms - e.g. Cmd would spawn a process 50 times per second.
  auto parserParameter = btn["parser"];
  if (parserParameter && !parserParameter.IsScalar() &&
      !parserParameter["refresh_time_ms"]) {
    if (dynamic_cast<Supla::Source::File*>(source) ||
        dynamic_cast<Supla::Source::Mqtt*>(source)) {
      parser->setRefreshTime(20);
    } else {
      SUPLA_LOG_WARNING(
          "Button[%d] config: parser without \"refresh_time_ms\" for this "
          "source type, using parser default (5000 ms)",
          buttonIndex);
    }
  }

  std::string name;
  if (auto nameParameter = getAndMarkChannelParameter(btn, "name")) {
    name = nameParameter.as<std::string>();
  }

  auto button = new Supla::Control::ButtonParsed(parser, name);
  SUPLA_LOG_INFO("Button[%d] config: adding ButtonParsed \"%s\"",
                 button->getButtonNumber(),
                 name.c_str());

  if (!addStateParser(btn, button, parser, true)) {
    return false;
  }

  if (auto typeParameter = getAndMarkChannelParameter(btn, "type")) {
    const auto type = typeParameter.as<std::string>();
    if (type == "monostable") {
      button->setButtonType(Supla::Control::Button::ButtonType::MONOSTABLE);
    } else if (type == "bistable") {
      button->setButtonType(Supla::Control::Button::ButtonType::BISTABLE);
    } else if (type == "motion_sensor") {
      button->setButtonType(
          Supla::Control::Button::ButtonType::MOTION_SENSOR);
    } else if (type == "central") {
      button->setButtonType(
          Supla::Control::Button::ButtonType::CENTRAL_CONTROL);
    } else {
      SUPLA_LOG_ERROR(
          "Button[%d] config: unknown type \"%s\" (monostable, bistable, "
          "motion_sensor, central)",
          buttonIndex,
          type.c_str());
      return false;
    }
  }

  if (auto invertParameter = getAndMarkChannelParameter(btn, "invert_logic")) {
    button->setInvertLogic(invertParameter.as<bool>());
  }

  int holdTimeMs = 700;
  if (auto parameter = getAndMarkChannelParameter(btn, "hold_time_ms")) {
    holdTimeMs = parameter.as<int>();
  }
  int multiclickTimeMs = 300;
  if (auto parameter = getAndMarkChannelParameter(btn, "multiclick_time_ms")) {
    multiclickTimeMs = parameter.as<int>();
  }
  if (holdTimeMs < 0 || multiclickTimeMs < 0) {
    SUPLA_LOG_ERROR("Button[%d] config: times can't be negative", buttonIndex);
    return false;
  }
  button->setHoldTime(holdTimeMs);
  button->setMulticlickTime(multiclickTimeMs);

  if (auto attachParameter = getAndMarkChannelParameter(btn, "attach")) {
    if (attachParameter.IsMap()) {
      return attachButton(attachParameter, button, buttonIndex);
    }
    if (!attachParameter.IsSequence()) {
      SUPLA_LOG_ERROR("Button[%d] config: \"attach\" has to be a map or a list",
                      buttonIndex);
      return false;
    }
    for (const auto& entry : attachParameter) {
      if (!attachButton(entry, button, buttonIndex)) {
        return false;
      }
    }
  }
  return true;
}

bool Supla::LinuxYamlConfig::attachButton(const YAML::Node& attachNode,
                                          Supla::Control::Button* button,
                                          int buttonIndex) {
  if (!attachNode.IsMap() || !attachNode["channel"].IsScalar()) {
    SUPLA_LOG_ERROR("Button[%d] config: attach entry requires \"channel\"",
                    buttonIndex);
    return false;
  }
  for (const auto& parameter : attachNode) {
    const auto key = parameter.first.as<std::string>();
    if (key != "channel" && key != "direction" && key != "internal" &&
        key != "button_control") {
      SUPLA_LOG_ERROR(
          "Button[%d] config: unrecognized attach parameter \"%s\"",
          buttonIndex,
          key.c_str());
      return false;
    }
  }

  const auto channelName = attachNode["channel"].as<std::string>();
  const auto target = channelNames.find(channelName);
  if (target == channelNames.end() || target->second < 0) {
    SUPLA_LOG_ERROR(
        "Button[%d] config: unknown or ambiguous channel \"%s\"",
        buttonIndex,
        channelName.c_str());
    return false;
  }
  auto element = Supla::Element::getElementByChannelNumber(target->second);
  auto light = dynamic_cast<Supla::Control::LightingPwmBase*>(element);
  const auto buttonControl = attachNode["button_control"];
  auto rgb = dynamic_cast<Supla::Control::LinuxLighting*>(light);
  if (buttonControl && !rgb) {
    SUPLA_LOG_ERROR("Button[%d] config: button_control requires a Linux light",
                    buttonIndex);
    return false;
  }

  if (auto rs = dynamic_cast<Supla::Control::RollerShutterInterface*>(
          element)) {
    if (!attachNode["direction"]) {
      SUPLA_LOG_ERROR(
          "Button[%d] config: roller shutter \"%s\" requires \"direction\" "
          "(up/down)",
          buttonIndex,
          channelName.c_str());
      return false;
    }
    const auto direction = attachNode["direction"].as<std::string>();
    if (direction != "up" && direction != "down") {
      SUPLA_LOG_ERROR("Button[%d] config: invalid direction \"%s\" (up/down)",
                      buttonIndex,
                      direction.c_str());
      return false;
    }
    bool internal = true;
    if (attachNode["internal"]) {
      internal = attachNode["internal"].as<bool>();
    }
    rs->attach(button, direction == "up", internal);
    return true;
  }

  if (attachNode["direction"] || attachNode["internal"]) {
    SUPLA_LOG_ERROR(
        "Button[%d] config: \"direction\" and \"internal\" are valid only for "
        "roller shutters",
        buttonIndex);
    return false;
  }

  if (auto relay = dynamic_cast<Supla::Control::Relay*>(element)) {
    relay->attach(button);
    return true;
  }

  if (light) {
    using Lighting = Supla::Control::LightingPwmBase;
    if (lightingButtonChannels.count(target->second)) {
      SUPLA_LOG_ERROR("Button[%d] config: lighting channel %s already has "
                      "an attached button", buttonIndex, channelName.c_str());
      return false;
    }
    if (buttonControl) {
      const auto mode = buttonControl.as<std::string>("");
      if (mode == "all") {
        rgb->setButtonControl(Lighting::BUTTON_FOR_RGBW);
      } else if (mode == "rgb") {
        rgb->setButtonControl(Lighting::BUTTON_FOR_RGB);
      } else if (mode == "white") {
        rgb->setButtonControl(Lighting::BUTTON_FOR_W);
      } else if (mode == "disabled") {
        rgb->setButtonControl(Lighting::BUTTON_NOT_USED);
      } else {
        SUPLA_LOG_ERROR("Button[%d] config: button_control must be "
                        "all, rgb, white or disabled", buttonIndex);
        return false;
      }
    }
    lightingButtonChannels.insert(target->second);
    light->attach(button);
    return true;
  }

  SUPLA_LOG_ERROR(
      "Button[%d] config: channel \"%s\" doesn't support button attachment",
      buttonIndex,
      channelName.c_str());
  return false;
}

bool Supla::LinuxYamlConfig::loadTopLevelSources(
    const YAML::Node& sourcesNode) {
  if (!sourcesNode) {
    return true;
  }
  if (!sourcesNode.IsMap()) {
    SUPLA_LOG_ERROR("Config: \"sources\" section has to be a map");
    return false;
  }

  for (const auto& sourceEntry : sourcesNode) {
    std::string name = sourceEntry.first.as<std::string>();
    if (name.empty()) {
      SUPLA_LOG_ERROR("Config: empty source name in \"sources\" section");
      return false;
    }
    if (!sourceEntry.second.IsMap()) {
      SUPLA_LOG_ERROR("Config: source \"%s\" has to be a map", name.c_str());
      return false;
    }
    if (!addSourceWithName(sourceEntry.second, name)) {
      SUPLA_LOG_ERROR("Config: adding source \"%s\" failed", name.c_str());
      return false;
    }
  }

  return true;
}

bool Supla::LinuxYamlConfig::loadTopLevelParsers(
    const YAML::Node& parsersNode) {
  if (!parsersNode) {
    return true;
  }
  if (!parsersNode.IsMap()) {
    SUPLA_LOG_ERROR("Config: \"parsers\" section has to be a map");
    return false;
  }

  for (const auto& parserEntry : parsersNode) {
    std::string name = parserEntry.first.as<std::string>();
    if (name.empty()) {
      SUPLA_LOG_ERROR("Config: empty parser name in \"parsers\" section");
      return false;
    }
    if (!parserEntry.second.IsMap()) {
      SUPLA_LOG_ERROR("Config: parser \"%s\" has to be a map", name.c_str());
      return false;
    }
    if (parserEntry.second["name"]) {
      SUPLA_LOG_ERROR("Config: parser \"%s\" can't define \"name\" parameter",
                      name.c_str());
      return false;
    }
    if (parserEntry.second["use"]) {
      SUPLA_LOG_ERROR("Config: parser \"%s\" can't define \"use\" parameter",
                      name.c_str());
      return false;
    }
    if (!parserEntry.second["source"]) {
      SUPLA_LOG_ERROR("Config: parser \"%s\" has no \"source\" parameter",
                      name.c_str());
      return false;
    }
    if (!parserEntry.second["source"].IsScalar()) {
      SUPLA_LOG_ERROR("Config: parser \"%s\" source has to be a source name",
                      name.c_str());
      return false;
    }

    std::string sourceName = parserEntry.second["source"].as<std::string>();
    auto source = findSource(sourceName);
    if (!source) {
      SUPLA_LOG_ERROR("Config: parser \"%s\" references unknown source \"%s\"",
                      name.c_str(),
                      sourceName.c_str());
      return false;
    }

    YAML::Node parser = YAML::Clone(parserEntry.second);
    parser.remove("source");
    if (!addParserWithName(parser, name, source)) {
      SUPLA_LOG_ERROR("Config: adding parser \"%s\" failed", name.c_str());
      return false;
    }
  }

  return true;
}

bool Supla::LinuxYamlConfig::parseChannel(const YAML::Node& ch,
                                          int channelIndex) {
  if (channelIndex >= SUPLA_CHANNELMAXCOUNT) {
    SUPLA_LOG_ERROR("Config: too many channels (max %d)",
                    SUPLA_CHANNELMAXCOUNT);
    return false;
  }
  if (auto typeParameter = getAndMarkChannelParameter(ch, "type")) {
    std::string type = typeParameter.as<std::string>();

    Supla::Source::Source* source = nullptr;
    Supla::Parser::Parser* parser = nullptr;
    Supla::Output::Output* output = nullptr;
    Supla::Payload::Payload* payload = nullptr;

    if (!addSourceAndParser(ch, &source, &parser)) {
      return false;
    }
    currentChannelParser = parser;

    if (auto outputParameter = getAndMarkChannelParameter(ch, "output")) {
      if (!(output = addOutput(outputParameter))) {
        SUPLA_LOG_ERROR("Adding output failed");
        return false;
      }
    }

    if (auto payloadParameter = getAndMarkChannelParameter(ch, "payload")) {
      if (!(payload = addPayload(payloadParameter, output))) {
        SUPLA_LOG_ERROR("Adding payload failed");
        return false;
      }
      payloadCount++;
    } else if (output && (type == "RgbCctParsed" || type == "RgbCctRemote" ||
                         type == "CmdRollerShutter")) {
      payload = new Supla::Payload::Json(output);
      payloads[payloadCount++] = payload;
    }

    int channelNumber = -1;
    bool channelNumberConfigured = false;
    if (auto channelNumberParameter =
            getAndMarkChannelParameter(ch, "channel_number")) {
      channelNumberConfigured = true;
      channelNumber = channelNumberParameter.as<int>();
      if (channelNumber < 0 || channelNumber >= SUPLA_CHANNELMAXCOUNT) {
        SUPLA_LOG_ERROR(
            "Config: channel_number has to be in range 0..%d",
            SUPLA_CHANNELMAXCOUNT - 1);
        return false;
      }
    }
    if (channelNumber == -1) {
      channelNumber = channelIndex;
    }
    if (channelNumberConfigured &&
        !Supla::RegisterDevice::isChannelNumberFree(channelNumber)) {
      SUPLA_LOG_ERROR("Config: channel_number %d is already in use",
                      channelNumber);
      return false;
    }

    getAndMarkChannelParameter(ch, "name");

    if (type == "VirtualRelay") {
      return addVirtualRelay(ch, channelNumber);
    } else if (type == "CmdRelay") {
      return addCmdRelay(ch, channelNumber, parser);
    } else if (type == "CustomRelay") {
      return addCustomRelay(ch, channelNumber, parser, payload);
    } else if (type == "CmdValve") {
      return addCmdValve(ch, channelNumber, parser);
    } else if (type == "CmdRollerShutter") {
      return addCmdRollerShutter(ch, channelNumber, parser, payload);
    } else if (type == "RgbCctParsed") {
      return addRgbCctParsed(ch, channelNumber, parser, payload);
    } else if (type == "RgbCctRemote") {
      return addRgbCctRemote(ch, channelNumber, parser, payload);
    } else if (type == "Fronius") {
      return addFronius(ch, channelNumber);
    } else if (type == "SolarEdge") {
      return addSolarEdge(ch, channelNumber);
    } else if (type == "Afore") {
      return addAfore(ch, channelNumber);
    } else if (type == "Hvac") {
      return addHvac(ch, channelNumber);
    } else if (type == "HvacRemote") {
      return addHvacRemote(ch, channelNumber, parser, output);
    } else if (type == "CustomHvac") {
      return addCustomHvac(ch, channelNumber, payload);
    } else if (type == "ThermometerParsed") {
      if (!parser) {
        SUPLA_LOG_ERROR("Channel[%d] config: missing parser", channelNumber);
        return false;
      }
      return addThermometerParsed(ch, channelNumber, parser);
    } else if (type == "GeneralPurposeMeasurementParsed") {
      if (!parser) {
        SUPLA_LOG_ERROR("Channel[%d] config: missing parser", channelNumber);
        return false;
      }
      return addGeneralPurposeMeasurementParsed(ch, channelNumber, parser);
    } else if (type == "GeneralPurposeMeterParsed") {
      if (!parser) {
        SUPLA_LOG_ERROR("Channel[%d] config: missing parser", channelNumber);
        return false;
      }
      return addGeneralPurposeMeterParsed(ch, channelNumber, parser);
    } else if (type == "GeneralPurposeTextParsed") {
      if (!parser) {
        SUPLA_LOG_ERROR("Channel[%d] config: missing parser", channelNumber);
        return false;
      }
      return addGeneralPurposeTextParsed(ch, channelNumber, parser);
    } else if (type == "ImpulseCounterParsed") {
      if (!parser) {
        SUPLA_LOG_ERROR("Channel[%d] config: missing parser", channelNumber);
        return false;
      }
      return addImpulseCounterParsed(ch, channelNumber, parser);
    } else if (type == "ElectricityMeterParsed") {
      if (!parser) {
        SUPLA_LOG_ERROR("Channel[%d] config: missing parser", channelNumber);
        return false;
      }
      return addElectricityMeterParsed(ch, channelNumber, parser);
    } else if (type == "BinaryParsed") {
      if (!parser) {
        SUPLA_LOG_ERROR("Channel[%d] config: missing parser", channelNumber);
        return false;
      }
      return addBinaryParsed(ch, channelNumber, parser);
    } else if (type == "HumidityParsed") {
      if (!parser) {
        SUPLA_LOG_ERROR("Channel[%d] config: missing parser", channelNumber);
        return false;
      }
      return addHumidityParsed(ch, channelNumber, parser);
    } else if (type == "PressureParsed") {
      if (!parser) {
        SUPLA_LOG_ERROR("Channel[%d] config: missing parser", channelNumber);
        return false;
      }
      return addPressureParsed(ch, channelNumber, parser);
    } else if (type == "WindParsed") {
      if (!parser) {
        SUPLA_LOG_ERROR("Channel[%d] config: missing parser", channelNumber);
        return false;
      }
      return addWindParsed(ch, channelNumber, parser);
    } else if (type == "RainParsed") {
      if (!parser) {
        SUPLA_LOG_ERROR("Channel[%d] config: missing parser", channelNumber);
        return false;
      }
      return addRainParsed(ch, channelNumber, parser);
    } else if (type == "WeightParsed") {
      if (!parser) {
        SUPLA_LOG_ERROR("Channel[%d] config: missing parser", channelNumber);
        return false;
      }
      return addWeightParsed(ch, channelNumber, parser);
    } else if (type == "ContainerParsed") {
      if (!parser) {
        SUPLA_LOG_ERROR("Channel[%d] config: missing parser", channelNumber);
        return false;
      }
      return addContainerParsed(ch, channelNumber, parser);
    } else if (type == "DistanceParsed") {
      if (!parser) {
        SUPLA_LOG_ERROR("Channel[%d] config: missing parser", channelNumber);
        return false;
      }
      return addDistanceParsed(ch, channelNumber, parser);
    } else if (type == "ThermHygroMeterParsed") {
      if (!parser) {
        SUPLA_LOG_ERROR("Channel[%d] config: missing parser", channelNumber);
        return false;
      }
      return addThermHygroMeterParsed(ch, channelNumber, parser);
    } else if (type == "ActionTriggerParsed") {
      return addActionTriggerParsed(ch, channelNumber);
    } else if (type == "CustomChannel") {
      return addCustomChannel(ch, channelNumber, parser);
    } else {
      auto factory =
          Supla::Linux::ChannelFactoryRegistry::instance().findByType(type);
      if (factory) {
        Supla::Linux::ChannelFactoryContext context{
            *this,
            ch,
            channelNumber,
            source,
            parser,
            output,
            payload,
        };
        return factory->factory(context);
      }
      SUPLA_LOG_ERROR("Channel[%d] config: unknown type \"%s\"",
                      channelNumber,
                      type.c_str());
      return false;
    }
  } else {
    SUPLA_LOG_ERROR("Channel[%d] config: missing mandatory \"type\" parameter",
                    channelIndex);
  }
  return false;
}

bool Supla::LinuxYamlConfig::addVirtualRelay(const YAML::Node& ch,
                                             int channelNumber) {
  std::string initialState;
  if (auto initialStateParameter =
          getAndMarkChannelParameter(ch, "initial_state")) {
    initialState = initialStateParameter.as<std::string>();
    if (initialState != "on" && initialState != "off" &&
        initialState != "restore") {
      SUPLA_LOG_ERROR("Channel[%d] config: unknown initial state \"%s\"",
                      channelNumber,
                      initialState.c_str());
      return false;
    }
  }

  SUPLA_LOG_INFO("Channel[%d] config: adding VirtualRelay", channelNumber);
  auto vr = new Supla::Control::VirtualRelay();
  if (!initialState.empty()) {
    if (initialState == "on") {
      vr->setDefaultStateOn();
    } else if (initialState == "off") {
      vr->setDefaultStateOff();
    } else if (initialState == "restore") {
      vr->setDefaultStateRestore();
    }
  }
  if (!addRelayDefaultFunction(ch, vr)) {
    return false;
  }
  return addCommonParameters(ch, vr);
}

bool Supla::LinuxYamlConfig::addCmdRelay(const YAML::Node& ch,
                                         int channelNumber,
                                         Supla::Parser::Parser* parser) {
  std::string initialState;
  if (auto initialStateParameter =
          getAndMarkChannelParameter(ch, "initial_state")) {
    initialState = initialStateParameter.as<std::string>();
    if (initialState != "on" && initialState != "off" &&
        initialState != "restore") {
      SUPLA_LOG_ERROR("Channel[%d] config: unknown initial state \"%s\"",
                      channelNumber,
                      initialState.c_str());
      return false;
    }
  }

  SUPLA_LOG_INFO("Channel[%d] config: adding CmdRelay", channelNumber);
  auto cr = new Supla::Control::CmdRelay(parser);
  if (!initialState.empty()) {
    if (initialState == "on") {
      cr->setDefaultStateOn();
    } else if (initialState == "off") {
      cr->setDefaultStateOff();
    } else if (initialState == "restore") {
      cr->setDefaultStateRestore();
    }
  }

  if (auto offlineParameter =
          getAndMarkChannelParameter(ch, "offline_on_invalid_state")) {
    auto useOfflineOnInvalidState = offlineParameter.as<bool>();
    cr->setUseOfflineOnInvalidState(useOfflineOnInvalidState);
  }

  if (auto cmdOnParameter = getAndMarkChannelParameter(ch, "cmd_on")) {
    auto cmdOn = cmdOnParameter.as<std::string>();
    cr->setCmdOn(cmdOn);
  }
  if (auto cmdOffParameter = getAndMarkChannelParameter(ch, "cmd_off")) {
    auto cmdOff = cmdOffParameter.as<std::string>();
    cr->setCmdOff(cmdOff);
  }

  if (!addStateParser(ch, cr, parser, false)) {
    return false;
  }

  if (!addActionTriggerActions(ch, cr, false)) {
    return false;
  }

  if (!addRelayDefaultFunction(ch, cr)) {
    return false;
  }
  return addCommonParametersParsed(ch, cr, parser);
}

bool Supla::LinuxYamlConfig::addCmdValve(const YAML::Node& ch,
                                         int channelNumber,
                                         Supla::Parser::Parser* parser) {
  SUPLA_LOG_INFO("Channel[%d] config: adding CmdValve", channelNumber);
  auto cv = new Supla::Control::CmdValve(parser);

  if (auto closeType = getAndMarkChannelParameter(ch, "close_on_flood")) {
    auto value = closeType.as<std::string>();
    if (value == "always") {
      cv->setDefaultCloseValveOnFloodType(
          SUPLA_VALVE_CLOSE_ON_FLOOD_TYPE_ALWAYS);
    } else if (value == "on_change") {
      cv->setDefaultCloseValveOnFloodType(
          SUPLA_VALVE_CLOSE_ON_FLOOD_TYPE_ON_CHANGE);
    } else {
      SUPLA_LOG_ERROR("CmdValve[%d]: invalid close_on_flood", channelNumber);
      return false;
    }
  }

  if (auto cmdOpenParameter = getAndMarkChannelParameter(ch, "cmd_open")) {
    auto cmdOpen = cmdOpenParameter.as<std::string>();
    cv->setCmdOpen(cmdOpen);
  } else {
    SUPLA_LOG_ERROR("CmdValve[%d] missing \"cmd_open\" parameter",
                    channelNumber);
    return false;
  }
  if (auto cmdCloseParameter = getAndMarkChannelParameter(ch, "cmd_close")) {
    auto cmdClose = cmdCloseParameter.as<std::string>();
    cv->setCmdClose(cmdClose);
  } else {
    SUPLA_LOG_ERROR("CmdValve[%d] missing \"cmd_close\" parameter",
                    channelNumber);
    return false;
  }

  if (!addStateParser(ch, cv, parser, true)) {
    return false;
  }

  return addCommonParametersParsed(ch, cv, parser);
}

bool Supla::LinuxYamlConfig::configureLighting(
    const YAML::Node &ch, int channelNumber, Control::LinuxLighting *lighting) {
  if (auto layout = getAndMarkChannelParameter(ch, "layout")) {
    static constexpr struct {
      const char *name;
      uint32_t function;
    } layouts[] = {
        {"dimmer", SUPLA_CHANNELFNC_DIMMER},
        {"rgb", SUPLA_CHANNELFNC_RGBLIGHTING},
        {"rgbw", SUPLA_CHANNELFNC_DIMMERANDRGBLIGHTING},
        {"cct", SUPLA_CHANNELFNC_DIMMER_CCT},
        {"rgbcct", SUPLA_CHANNELFNC_DIMMER_CCT_AND_RGB},
    };
    const auto name = layout.as<std::string>("");
    const auto found = std::find_if(std::begin(layouts), std::end(layouts),
        [&name](const auto &entry) { return entry.name == name; });
    if (found == std::end(layouts)) {
      SUPLA_LOG_ERROR("Lighting[%d] layout must be dimmer, rgb, rgbw, cct "
                      "or rgbcct. Use two cct channels for 2xCCT.",
                      channelNumber);
      return false;
    }
    lighting->setLayout(found->function);
    if (auto function = ch[DefaultFunctionNumber]) {
      const auto number = function.as<int>(-1);
      if (number < 0 || !lighting->supportsFunction(number)) {
        SUPLA_LOG_ERROR("Lighting[%d] default_function_number is "
                        "incompatible with layout %s",
                        channelNumber, name.c_str());
        return false;
      }
    }
  }

  if (auto initial = getAndMarkChannelParameter(ch, "initial_state")) {
    const auto state = initial.as<std::string>("");
    if (state == "on") {
      lighting->setDefaultStateOn();
    } else if (state == "off") {
      lighting->setDefaultStateOff();
    } else if (state != "restore") {
      SUPLA_LOG_ERROR("Lighting[%d] initial_state must be on, off "
                      "or restore",
                      channelNumber);
      return false;
    }
  }
  return true;
}

bool Supla::LinuxYamlConfig::addRgbCctRemote(
    const YAML::Node &ch, int channelNumber, Parser::Parser *parser,
    Payload::Payload *payload) {
  if (!payload) {
    SUPLA_LOG_ERROR("RgbCctRemote[%d] requires output", channelNumber);
    return false;
  }

  int interval = 100;
  if (!readBoundedInteger(getAndMarkChannelParameter(ch, "output_interval_ms"),
                          "output_interval_ms", 10, 10000, &interval)) {
    return false;
  }
  int syncTimeout = std::max(2000, interval);
  if (!readBoundedInteger(getAndMarkChannelParameter(ch, "sync_timeout_ms"),
                          "sync_timeout_ms", interval, 60000, &syncTimeout)) {
    return false;
  }

  Control::RgbCctRemote::Fields fields;
  for (size_t i = 0; i < fields.size(); ++i) {
    const auto name = Control::RgbCctRemote::fieldNames[i];
    if (auto field = getAndMarkChannelParameter(ch, name)) {
      if (!addParserField(parser, field, name, &fields[i])) {
        return false;
      }
    }
  }

  auto light = std::make_unique<Control::RgbCctRemote>(
      parser, *payload, std::move(fields), interval, syncTimeout);
  if (!configureLighting(ch, channelNumber, light.get()) ||
      !addCommonParametersParsed(ch, light.get(), parser)) {
    return false;
  }
  light.release();
  return true;
}

bool Supla::LinuxYamlConfig::addRgbCctParsed(const YAML::Node& ch,
                                             int channelNumber,
                                             Supla::Parser::Parser* parser,
                                             Payload::Payload* payload) {
  SUPLA_LOG_INFO("Channel[%d] config: adding RgbCctParsed", channelNumber);
  auto rgb = std::make_unique<Supla::Control::RgbCctParsed>(parser);
  if (!configureLighting(ch, channelNumber, rgb.get())) {
    return false;
  }

  int resolution = 10;
  int interval = 250;
  const auto intervalParameter =
      getAndMarkChannelParameter(ch, "output_interval_ms");
  if (!readBoundedInteger(getAndMarkChannelParameter(ch, "pwm_resolution_bits"),
                          "pwm_resolution_bits", 1, 15, &resolution) ||
      !readBoundedInteger(intervalParameter, "output_interval_ms", 10, 60000,
                          &interval)) {
    return false;
  }
  if (intervalParameter && !payload) {
    SUPLA_LOG_ERROR("RgbCctParsed[%d] output_interval_ms requires output",
                    channelNumber);
    return false;
  }
  rgb->setPwmResolutionBits(resolution);
  rgb->setPwmOutput(payload, interval);

  if (auto offlineParameter =
          getAndMarkChannelParameter(ch, "offline_on_invalid_state")) {
    auto useOfflineOnInvalidState = offlineParameter.as<bool>();
    rgb->setUseOfflineOnInvalidState(useOfflineOnInvalidState);
  }
  if (auto fadeEffectParameter =
          getAndMarkChannelParameter(ch, "fade_effect_ms")) {
    auto fadeEffectMs = fadeEffectParameter.as<int>();
    rgb->setFadeEffectTime(fadeEffectMs);
  }
  if (!addStateParser(ch, rgb.get(), parser, false) ||
      !addCommonParametersParsed(ch, rgb.get(), parser)) {
    return false;
  }

  rgb.release();
  return true;
}

bool Supla::LinuxYamlConfig::addCmdRollerShutter(
    const YAML::Node& ch, int channelNumber, Supla::Parser::Parser* parser,
    Payload::Payload* payload) {
  SUPLA_LOG_INFO("Channel[%d] config: adding CmdRollerShutter", channelNumber);
  auto cr = std::make_unique<Supla::Control::CmdRollerShutter>(parser);
  int commandTimeout = 1000;
  if (!readBoundedInteger(
          getAndMarkChannelParameter(ch, "motor_command_timeout_ms"),
          "motor_command_timeout_ms", 10, 10000, &commandTimeout)) {
    return false;
  }
  cr->setMotorCommandTimeoutMs(commandTimeout);
  int interval = 250;
  const auto intervalParameter =
      getAndMarkChannelParameter(ch, "output_interval_ms");
  if (!readBoundedInteger(intervalParameter, "output_interval_ms", 10, 60000,
                          &interval)) {
    return false;
  }
  if (intervalParameter && !payload) {
    SUPLA_LOG_ERROR("CmdRollerShutter[%d] output_interval_ms requires output",
                    channelNumber);
    return false;
  }
  cr->setStateOutput(payload, interval);

  const auto opening = getAndMarkChannelParameter(ch, "opening_time_ms");
  const auto closing = getAndMarkChannelParameter(ch, "closing_time_ms");
  const auto tilting = getAndMarkChannelParameter(ch, "tilting_time_ms");
  const auto tiltControl = getAndMarkChannelParameter(ch, "tilt_control_type");
  if (opening || closing || tilting || tiltControl) {
    int openMs = 0;
    int closeMs = 0;
    int tiltMs = 0;
    int control = 0;
    if (!opening || !closing) {
      SUPLA_LOG_ERROR("CmdRollerShutter[%d] timing requires opening_time_ms "
                      "and closing_time_ms", channelNumber);
      return false;
    }
    if (!readBoundedInteger(opening, "opening_time_ms", 1,
                            RS_MAX_OPERATION_TIME_MS, &openMs) ||
        !readBoundedInteger(closing, "closing_time_ms", 1,
                            RS_MAX_OPERATION_TIME_MS, &closeMs) ||
        !readBoundedInteger(tilting, "tilting_time_ms", 1,
                            RS_MAX_OPERATION_TIME_MS, &tiltMs) ||
        !readBoundedInteger(tiltControl, "tilt_control_type", 1, 3, &control)) {
      return false;
    }
    if (tilting || tiltControl) {
      if (!tilting || !tiltControl || !addDefaultFunctionNumber(ch, cr.get()) ||
          !cr->applyFacadeBlindTimingConfig(
              openMs, closeMs, tiltMs, control, false)) {
        SUPLA_LOG_ERROR("CmdRollerShutter[%d] tilt timing requires a facade "
                        "or vertical blind and valid tilting_time_ms and "
                        "tilt_control_type", channelNumber);
        return false;
      }
    } else {
      cr->setOpenCloseTime(closeMs, openMs);
    }
  }

  if (auto offlineParameter =
          getAndMarkChannelParameter(ch, "offline_on_invalid_state")) {
    auto useOfflineOnInvalidState = offlineParameter.as<bool>();
    cr->setUseOfflineOnInvalidState(useOfflineOnInvalidState);
  }

  if (auto cmdUpOnParameter = getAndMarkChannelParameter(ch, "cmd_up_on")) {
    auto cmdUpOn = cmdUpOnParameter.as<std::string>();
    cr->setCmdUpOn(cmdUpOn);
  } else {
    SUPLA_LOG_ERROR(
        "CmdRollerShutter[%d] missing \"cmd_up_on\" parameter",
        channelNumber);
    return false;
  }
  if (auto cmdUpOffParameter = getAndMarkChannelParameter(ch, "cmd_up_off")) {
    auto cmdUpOff = cmdUpOffParameter.as<std::string>();
    cr->setCmdUpOff(cmdUpOff);
  } else {
    SUPLA_LOG_ERROR(
        "CmdRollerShutter[%d] missing \"cmd_up_off\" parameter",
        channelNumber);
    return false;
  }

  if (auto cmdDownOnParameter = getAndMarkChannelParameter(ch, "cmd_down_on")) {
    auto cmdDownOn = cmdDownOnParameter.as<std::string>();
    cr->setCmdDownOn(cmdDownOn);
  } else {
    SUPLA_LOG_ERROR(
        "CmdRollerShutter[%d] missing \"cmd_down_on\" parameter",
        channelNumber);
    return false;
  }
  if (auto cmdDownOffParameter =
          getAndMarkChannelParameter(ch, "cmd_down_off")) {
    auto cmdDownOff = cmdDownOffParameter.as<std::string>();
    cr->setCmdDownOff(cmdDownOff);
  } else {
    SUPLA_LOG_ERROR(
        "CmdRollerShutter[%d] missing \"cmd_down_off\" parameter",
        channelNumber);
    return false;
  }

  if (!addCommonParametersParsed(ch, cr.get(), parser)) {
    return false;
  }
  cr.release();
  return true;
}

bool Supla::LinuxYamlConfig::addCustomRelay(const YAML::Node& ch,
                                            int channelNumber,
                                            Parser::Parser* parser,
                                            Payload::Payload* payload) {
  std::string initialState;
  if (auto initialStateParameter =
          getAndMarkChannelParameter(ch, "initial_state")) {
    initialState = initialStateParameter.as<std::string>();
    if (initialState != "on" && initialState != "off" &&
        initialState != "restore") {
      SUPLA_LOG_ERROR("Channel[%d] config: unknown initial state \"%s\"",
                      channelNumber,
                      initialState.c_str());
      return false;
    }
  }

  SUPLA_LOG_INFO("Channel[%d] config: adding CustomRelay", channelNumber);
  if (payload == nullptr) {
    SUPLA_LOG_ERROR(
        "Channel[%d] config: CustomRelay requires output and payload",
        channelNumber);
    return false;
  }
  auto cr = new Supla::Control::CustomRelay(parser, payload);
  if (!initialState.empty()) {
    if (initialState == "on") {
      cr->setDefaultStateOn();
    } else if (initialState == "off") {
      cr->setDefaultStateOff();
    } else if (initialState == "restore") {
      cr->setDefaultStateRestore();
    }
  }

  if (auto offlineParameter =
          getAndMarkChannelParameter(ch, "offline_on_invalid_state")) {
    auto useOfflineOnInvalidState = offlineParameter.as<bool>();
    cr->setUseOfflineOnInvalidState(useOfflineOnInvalidState);
  }

  if (auto turnOnParameter =
          getAndMarkChannelParameter(ch, "turn_on_payload")) {
    auto turnOnPayload = turnOnParameter.as<std::string>();
    cr->setSetOnValue(turnOnPayload);
  }
  if (auto turnOffParameter =
          getAndMarkChannelParameter(ch, "turn_off_payload")) {
    auto turnOffPayload = turnOffParameter.as<std::string>();
    cr->setSetOffValue(turnOffPayload);
  }

  if (!addStateParser(ch, cr, parser, false)) {
    return false;
  }

  if (!addStatePayload(ch, cr, payload, !payload->isBasedOnIndex())) {
    return false;
  }

  if (!addActionTriggerActions(ch, cr, false)) {
    return false;
  }

  if (!addRelayDefaultFunction(ch, cr)) {
    return false;
  }
  return addCommonParametersParsed(ch, cr, parser);
}

bool Supla::LinuxYamlConfig::addFronius(const YAML::Node& ch,
                                        int channelNumber) {
  int port = 80;
  int deviceId = 1;
  int deviceType = 0;
  if (auto portParameter = getAndMarkChannelParameter(ch, "port")) {
    port = portParameter.as<int>();
  }
  if (auto deviceIdParameter = getAndMarkChannelParameter(ch, "device_id")) {
    deviceId = deviceIdParameter.as<int>();
  }
  if (auto deviceTypeParameter =
          getAndMarkChannelParameter(ch, "device_type")) {
    deviceType = deviceTypeParameter.as<int>();
    if (!Supla::PV::Fronius::isDeviceTypeSupported(deviceType)) {
      SUPLA_LOG_ERROR("Channel[%d] config: unsupported Fronius device_type: %d",
                      channelNumber,
                      deviceType);
      return false;
    }
  }

  if (auto ipParameter = getAndMarkChannelParameter(ch, "ip")) {
    std::string ip = ipParameter.as<std::string>();
    SUPLA_LOG_INFO(
        "Channel[%d] config: adding Fronius with IP %s, port: %d, deviceId: %d",
        channelNumber,
        ip.c_str(),
        port,
        deviceId);

    IPAddress ipAddr(ip);
    auto fronius = new Supla::PV::Fronius(ipAddr, port, deviceId, deviceType);
    return addCommonParameters(ch, fronius);
  } else {
    SUPLA_LOG_ERROR("Channel[%d] config: missing mandatory \"ip\" parameter",
                    channelNumber);
    return false;
  }

  return true;
}

bool Supla::LinuxYamlConfig::addSolarEdge(const YAML::Node& ch,
                                          int channelNumber) {
  std::string apiKey;
  std::string siteId;
  std::string inverterSerialNumber;

  if (auto apiKeyParameter = getAndMarkChannelParameter(ch, "api_key")) {
    apiKey = apiKeyParameter.as<std::string>();
  } else {
    SUPLA_LOG_ERROR(
        "Channel[%d] config: missing mandatory \"api_key\" parameter",
        channelNumber);
    return false;
  }

  if (auto siteIdParameter = getAndMarkChannelParameter(ch, "site_id")) {
    siteId = siteIdParameter.as<std::string>();
  } else {
    SUPLA_LOG_ERROR(
        "Channel[%d] config: missing mandatory \"site_id\" parameter",
        channelNumber);
    return false;
  }

  if (auto inverterSerialParameter =
          getAndMarkChannelParameter(ch, "inverter_serial_number")) {
    inverterSerialNumber = inverterSerialParameter.as<std::string>();
  } else {
    SUPLA_LOG_ERROR(
        "Channel[%d] config: missing mandatory "
        "\"inverter_serial_number\" parameter",
        channelNumber);
    return false;
  }

  auto clock = SuplaDevice.getClock();
  if (!clock) {
    SUPLA_LOG_ERROR("Channel[%d] config: SolarEdge requires a configured clock",
                    channelNumber);
    return false;
  }

  SUPLA_LOG_INFO(
      "Channel[%d] config: adding SolarEdge with site_id %s, inverter "
      "serial %s",
      channelNumber,
      siteId.c_str(),
      inverterSerialNumber.c_str());

  auto solarEdge = new Supla::PV::SolarEdge(
      apiKey.c_str(), siteId.c_str(), inverterSerialNumber.c_str(), clock);
  return addCommonParameters(ch, solarEdge);
}

bool Supla::LinuxYamlConfig::addAfore(const YAML::Node& ch, int channelNumber) {
  int port = 80;
  if (auto portParameter = getAndMarkChannelParameter(ch, "port")) {
    port = portParameter.as<int>();
  }

  std::string loginAndPassword;

  if (auto loginParameter =
          getAndMarkChannelParameter(ch, "login_and_password")) {
    loginAndPassword = loginParameter.as<std::string>();
  } else {
    SUPLA_LOG_ERROR(
        "Channel[%d] config: missing mandatory"
        " \"login_and_password\" parameter",
        channelNumber);
    return false;
  }

  if (auto ipParameter = getAndMarkChannelParameter(ch, "ip")) {
    std::string ip = ipParameter.as<std::string>();
    SUPLA_LOG_INFO(
        "Channel[%d] config: adding Afore with IP %s, port: %d",
        channelNumber,
        ip.c_str(),
        port);

    IPAddress ipAddr(ip);
    auto afore = new Supla::PV::Afore(ipAddr, port, loginAndPassword.c_str());
    return addCommonParameters(ch, afore);
  } else {
    SUPLA_LOG_ERROR("Channel[%d] config: missing mandatory \"ip\" parameter",
                    channelNumber);
    return false;
  }

  return true;
}

bool Supla::LinuxYamlConfig::addHvac(const YAML::Node& ch, int channelNumber) {
  SUPLA_LOG_INFO("Channel[%d] config: adding Hvac", channelNumber);
  int mainThermometerChannelNo = -1;
  int auxThermometerChannelNo = -1;
  int binarySensorChannelNo = -1;
  std::string cmdOn;
  std::string cmdOff;
  std::string cmdOnSecondary;
  std::string cmdOffSecondary;
  if (auto cmdOnParameter = getAndMarkChannelParameter(ch, "cmd_on")) {
    cmdOn = cmdOnParameter.as<std::string>();
  } else {
    SUPLA_LOG_ERROR(
        "Channel[%d] config: missing mandatory \"cmd_on\" parameter",
        channelNumber);
    return false;
  }
  if (auto cmdOffParameter = getAndMarkChannelParameter(ch, "cmd_off")) {
    cmdOff = cmdOffParameter.as<std::string>();
  } else {
    SUPLA_LOG_ERROR(
        "Channel[%d] config: missing mandatory \"cmd_off\" parameter",
        channelNumber);
    return false;
  }
  if (auto cmdOnSecondaryParameter =
          getAndMarkChannelParameter(ch, "cmd_on_secondary")) {
    cmdOnSecondary = cmdOnSecondaryParameter.as<std::string>();
  }
  if (auto cmdOffSecondaryParameter =
          getAndMarkChannelParameter(ch, "cmd_off_secondary")) {
    cmdOffSecondary = cmdOffSecondaryParameter.as<std::string>();
  }
  if (auto mainThermometerParameter =
          getAndMarkChannelParameter(ch, "main_thermometer_channel_no")) {
    mainThermometerChannelNo = mainThermometerParameter.as<int>();
  } else {
    SUPLA_LOG_ERROR(
        "Channel[%d] config: missing mandatory \"main_thermometer_channel_no\" "
        "parameter",
        channelNumber);
    return false;
  }
  if (auto auxThermometerParameter =
          getAndMarkChannelParameter(ch, "aux_thermometer_channel_no")) {
    auxThermometerChannelNo = auxThermometerParameter.as<int>();
  }

  if (auto binarySensorParameter =
          getAndMarkChannelParameter(ch, "binary_sensor_channel_no")) {
    binarySensorChannelNo = binarySensorParameter.as<int>();
  }

  auto hvac = new Supla::Control::HvacParsed(
      cmdOn, cmdOff, cmdOnSecondary, cmdOffSecondary);
  hvac->setMainThermometerChannelNo(mainThermometerChannelNo);
  hvac->setAuxThermometerChannelNo(auxThermometerChannelNo);
  if (binarySensorChannelNo >= 0) {
    hvac->setBinarySensorChannelNo(binarySensorChannelNo);
  }
  hvac->setAuxThermometerType(SUPLA_HVAC_AUX_THERMOMETER_TYPE_NOT_SET);
  if (hvac->getChannelNumber() != auxThermometerChannelNo) {
    hvac->setAuxThermometerType(SUPLA_HVAC_AUX_THERMOMETER_TYPE_FLOOR);
  }
  hvac->setTemperatureHisteresisMin(20);        // 0.2 degree
  hvac->setTemperatureHisteresisMax(1000);      // 10 degree
  hvac->setTemperatureHeatCoolOffsetMin(200);   // 2 degrees
  hvac->setTemperatureHeatCoolOffsetMax(1000);  // 10 degrees
  hvac->setTemperatureAuxMin(500);              // 5 degrees
  hvac->setTemperatureAuxMax(7500);             // 75 degrees
  hvac->addAvailableAlgorithm(SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE);

  hvac->setTemperatureHisteresis(40);

  if (auto defaultFunctionParameter =
          getAndMarkChannelParameter(ch, Supla::DefaultFunction)) {
    std::string function = defaultFunctionParameter.as<std::string>();
    if (function == "heat") {
      hvac->getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
      hvac->setDefaultSubfunction(SUPLA_HVAC_SUBFUNCTION_HEAT);
    } else if (function == "cool") {
      hvac->getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
      hvac->setDefaultSubfunction(SUPLA_HVAC_SUBFUNCTION_COOL);
    } else if (function == "heat_cool") {
      if (cmdOnSecondary.empty() || cmdOffSecondary.empty()) {
        SUPLA_LOG_ERROR(
            "Channel[%d] config: missing mandatory \"cmd_on_secondary\" or "
            "\"cmd_off_secondary\" parameter when setting \"heat_cool\" "
            "function",
            channelNumber);
        return false;
      }
      hvac->getChannel()->setDefaultFunction(
          SUPLA_CHANNELFNC_HVAC_THERMOSTAT_HEAT_COOL);
    } else if (function == "dhw") {
      hvac->enableDomesticHotWaterFunctionSupport();
      hvac->getChannel()->setDefaultFunction(
          SUPLA_CHANNELFNC_HVAC_DOMESTIC_HOT_WATER);
    } else if (function == "diff") {
      hvac->enableDifferentialFunctionSupport();
      hvac->getChannel()->setDefaultFunction(
          SUPLA_CHANNELFNC_HVAC_THERMOSTAT_DIFFERENTIAL);
    } else {
      SUPLA_LOG_ERROR("Channel[%d] config: unknown default function \"%s\"",
                      channelNumber,
                      function.c_str());
      return false;
    }
  }
  return addCommonParameters(ch, hvac);
}

bool Supla::LinuxYamlConfig::addHvacRemote(const YAML::Node& ch,
                                          int channelNumber,
                                          Supla::Parser::Parser *parser,
                                          Supla::Output::Output *output) {
  if (!parser || !output) {
    SUPLA_LOG_ERROR("Channel[%d] HvacRemote requires parser and output",
                    channelNumber);
    return false;
  }
  const auto thermometer = getAndMarkChannelParameter(
      ch, "main_thermometer_channel_no");
  if (!thermometer) {
    SUPLA_LOG_ERROR("Channel[%d] HvacRemote requires "
                    "main_thermometer_channel_no",
                    channelNumber);
    return false;
  }
  int thermometerNumber = 0;
  if (!YAML::convert<int>::decode(thermometer, thermometerNumber)) {
    SUPLA_LOG_ERROR("Channel[%d] HvacRemote: main_thermometer_channel_no "
                    "must be an integer", channelNumber);
    return false;
  }

  const auto functionNode = getAndMarkChannelParameter(ch, DefaultFunction);
  const auto function = functionNode ? functionNode.as<std::string>() : "heat";
  const bool heatCool = function == "heat_cool";
  const bool coolingOnly = function == "cool";
  if (!heatCool && !coolingOnly && function != "heat") {
    SUPLA_LOG_ERROR("Channel[%d] HvacRemote: invalid default_function",
                    channelNumber);
    return false;
  }

  Supla::Control::HvacRemote::Fields fields;
  const auto heatingOpening = getAndMarkChannelParameter(ch, "heating_opening");
  const auto heatingActive = getAndMarkChannelParameter(ch, "heating_active");
  const auto coolingActive = getAndMarkChannelParameter(ch, "cooling_active");
  const bool proportionalHeat = static_cast<bool>(heatingOpening);
  const bool binaryHeat = static_cast<bool>(heatingActive);
  const bool binaryCool = static_cast<bool>(coolingActive);
  if ((coolingOnly && (proportionalHeat || binaryHeat)) ||
      (!coolingOnly && proportionalHeat == binaryHeat) ||
      (binaryCool != (heatCool || coolingOnly))) {
    SUPLA_LOG_ERROR("Channel[%d] HvacRemote: output fields do not match "
                    "default_function", channelNumber);
    return false;
  }
  if (heatingOpening &&
      !addParserField(parser, heatingOpening, "heating_opening",
                      &fields.heating)) {
    return false;
  }
  if (heatingActive &&
      !addParserField(parser, heatingActive, "heating_active",
                      &fields.heating)) {
    return false;
  }
  if (coolingActive &&
      !addParserField(parser, coolingActive, "cooling_active",
                      &fields.cooling)) {
    return false;
  }
  auto readback = [&](const char *name, std::string *key) {
    auto field = getAndMarkChannelParameter(ch, name);
    return !field || addParserField(parser, field, name, key);
  };
  if (!readback("mode", &fields.mode) ||
      !readback("setpoint_heat", &fields.setpointHeat) ||
      !readback("setpoint_cool", &fields.setpointCool)) {
    return false;
  }

  auto hvac = std::make_unique<Supla::Control::HvacRemote>(
      *parser, *output, std::move(fields), binaryHeat, heatCool);
  hvac->getChannel()->setDefaultFunction(heatCool
      ? SUPLA_CHANNELFNC_HVAC_THERMOSTAT_HEAT_COOL
      : SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
  hvac->setDefaultSubfunction(coolingOnly
      ? SUPLA_HVAC_SUBFUNCTION_COOL : SUPLA_HVAC_SUBFUNCTION_HEAT);
  hvac->parameterFlags.SubfunctionReadonly = 1;
  hvac->setMainThermometerChannelNo(thermometerNumber);
  if (!addCommonParametersParsed(ch, hvac.get(), parser)) {
    return false;
  }
  hvac.release();
  return true;
}

bool Supla::LinuxYamlConfig::addCustomHvac(const YAML::Node& ch,
                                           int channelNumber,
                                           Payload::Payload* payload) {
  if (payload == nullptr) {
    SUPLA_LOG_ERROR("Channel[%d] config: CustomHvac requires a valid payload",
                    channelNumber);
    return false;
  }

  SUPLA_LOG_INFO("Channel[%d] config: adding CustomHvac", channelNumber);
  int mainThermometerChannelNo = -1;
  int auxThermometerChannelNo = -1;
  int binarySensorChannelNo = -1;
  auto hvac = new Supla::Control::CustomHvac(payload);
  if (auto turnOnParameter =
          getAndMarkChannelParameter(ch, "turn_on_payload")) {
    auto turnOnPayload = turnOnParameter.as<std::string>();
    hvac->setSetOnValue(turnOnPayload);
  }
  if (auto turnOffParameter =
          getAndMarkChannelParameter(ch, "turn_off_payload")) {
    auto turnOffPayload = turnOffParameter.as<std::string>();
    hvac->setSetOffValue(turnOffPayload);
  }
  if (auto stateParameter =
          getAndMarkChannelParameter(ch, Supla::Payload::HvacState)) {
    if (payload->isBasedOnIndex()) {
      int index = stateParameter.as<int>();
      hvac->setMapping(Supla::Payload::HvacState, index);
    } else {
      std::string key = stateParameter.as<std::string>();
      hvac->setMapping(Supla::Payload::HvacState, key);
    }
  }
  if (auto mainThermometerParameter =
          getAndMarkChannelParameter(ch, "main_thermometer_channel_no")) {
    mainThermometerChannelNo = mainThermometerParameter.as<int>();
  } else {
    SUPLA_LOG_ERROR(
        "Channel[%d] config: missing mandatory \"main_thermometer_channel_no\" "
        "parameter",
        channelNumber);
    return false;
  }
  if (auto auxThermometerParameter =
          getAndMarkChannelParameter(ch, "aux_thermometer_channel_no")) {
    auxThermometerChannelNo = auxThermometerParameter.as<int>();
  }

  if (auto binarySensorParameter =
          getAndMarkChannelParameter(ch, "binary_sensor_channel_no")) {
    binarySensorChannelNo = binarySensorParameter.as<int>();
  }

  hvac->setMainThermometerChannelNo(mainThermometerChannelNo);
  hvac->setAuxThermometerChannelNo(auxThermometerChannelNo);
  if (binarySensorChannelNo >= 0) {
    hvac->setBinarySensorChannelNo(binarySensorChannelNo);
  }
  hvac->setAuxThermometerType(SUPLA_HVAC_AUX_THERMOMETER_TYPE_NOT_SET);
  if (hvac->getChannelNumber() != auxThermometerChannelNo) {
    hvac->setAuxThermometerType(SUPLA_HVAC_AUX_THERMOMETER_TYPE_FLOOR);
  }
  hvac->setTemperatureHisteresisMin(20);        // 0.2 degree
  hvac->setTemperatureHisteresisMax(1000);      // 10 degree
  hvac->setTemperatureHeatCoolOffsetMin(200);   // 2 degrees
  hvac->setTemperatureHeatCoolOffsetMax(1000);  // 10 degrees
  hvac->setTemperatureAuxMin(500);              // 5 degrees
  hvac->setTemperatureAuxMax(7500);             // 75 degrees
  hvac->addAvailableAlgorithm(SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE);

  hvac->setTemperatureHisteresis(40);

  if (auto defaultFunctionParameter =
          getAndMarkChannelParameter(ch, Supla::DefaultFunction)) {
    std::string function = defaultFunctionParameter.as<std::string>();
    if (function == "heat") {
      hvac->getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
      hvac->setDefaultSubfunction(SUPLA_HVAC_SUBFUNCTION_HEAT);
    } else if (function == "cool") {
      hvac->getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
      hvac->setDefaultSubfunction(SUPLA_HVAC_SUBFUNCTION_COOL);
    } else if (function == "heat_cool") {
      hvac->getChannel()->setDefaultFunction(
          SUPLA_CHANNELFNC_HVAC_THERMOSTAT_HEAT_COOL);
    } else if (function == "dhw") {
      hvac->enableDomesticHotWaterFunctionSupport();
      hvac->getChannel()->setDefaultFunction(
          SUPLA_CHANNELFNC_HVAC_DOMESTIC_HOT_WATER);
    } else if (function == "diff") {
      hvac->enableDifferentialFunctionSupport();
      hvac->getChannel()->setDefaultFunction(
          SUPLA_CHANNELFNC_HVAC_THERMOSTAT_DIFFERENTIAL);
    } else {
      SUPLA_LOG_ERROR("Channel[%d] config: unknown default function \"%s\"",
                      channelNumber,
                      function.c_str());
      return false;
    }
  }
  return addCommonParameters(ch, hvac);
}

bool Supla::LinuxYamlConfig::addThermometerParsed(
    const YAML::Node& ch, int channelNumber, Supla::Parser::Parser* parser) {
  SUPLA_LOG_INFO("Channel[%d] config: adding ThremometerParsed", channelNumber);
  auto therm = new Supla::Sensor::ThermometerParsed(parser);
  therm->setRefreshIntervalMs(200);
  if (auto temperatureParameter =
          getAndMarkChannelParameter(ch, Supla::Parser::Temperature)) {
    if (parser->isBasedOnIndex()) {
      int index = temperatureParameter.as<int>();
      therm->setMapping(Supla::Parser::Temperature, index);
    } else {
      std::string key = temperatureParameter.as<std::string>();
      therm->setMapping(Supla::Parser::Temperature, key);
    }
  } else {
    SUPLA_LOG_ERROR("Channel[%d] config: missing \"%s\" parameter",
                    channelNumber,
                    Supla::Parser::Temperature);
    return false;
  }
  if (auto multiplierParameter =
          getAndMarkChannelParameter(ch, Supla::Multiplier)) {
    double multiplier = multiplierParameter.as<double>();
    therm->setMultiplier(Supla::Parser::Temperature, multiplier);
  } else if (auto multiplierParameter =
                 getAndMarkChannelParameter(ch, Supla::MultiplierTemp)) {
    double multiplier = multiplierParameter.as<double>();
    therm->setMultiplier(Supla::Parser::Temperature, multiplier);
  }

  return addCommonParametersParsed(ch, therm, parser);
}

bool Supla::LinuxYamlConfig::addGeneralPurposeMeasurementParsed(
    const YAML::Node& ch, int channelNumber, Supla::Parser::Parser* parser) {
  SUPLA_LOG_INFO("Channel[%d] config: adding GeneralPurposeMeasurement",
                 channelNumber);
  auto gpm = new Supla::Sensor::GeneralPurposeMeasurementParsed(parser);
  if (auto valueParameter =
          getAndMarkChannelParameter(ch, Supla::Parser::Value)) {
    if (parser->isBasedOnIndex()) {
      int index = valueParameter.as<int>();
      gpm->setMapping(Supla::Parser::Value, index);
    } else {
      std::string key = valueParameter.as<std::string>();
      gpm->setMapping(Supla::Parser::Value, key);
    }
  } else {
    SUPLA_LOG_ERROR("Channel[%d] config: missing \"%s\" parameter",
                    channelNumber,
                    Supla::Parser::Value);
    return false;
  }
  if (auto multiplierParameter =
          getAndMarkChannelParameter(ch, Supla::Multiplier)) {
    double multiplier = multiplierParameter.as<double>();
    gpm->setMultiplier(Supla::Parser::Value, multiplier);
  }
  if (auto multiplierParameter =
          getAndMarkChannelParameter(ch, "default_value_multiplier")) {
    int64_t multiplier = std::lround(1000 * multiplierParameter.as<double>());
    if (multiplier > INT32_MAX || multiplier < INT32_MIN) {
      SUPLA_LOG_ERROR(
          "Channel[%d] config: default_value_multiplier out of range",
          channelNumber);
      return false;
    }
    gpm->setDefaultValueMultiplier(multiplier);
  }
  if (auto dividerParameter =
          getAndMarkChannelParameter(ch, "default_value_divider")) {
    int64_t divider = std::lround(1000 * dividerParameter.as<double>());
    if (divider > INT32_MAX || divider < INT32_MIN) {
      SUPLA_LOG_ERROR("Channel[%d] config: default_value_divider out of range",
                      channelNumber);
      return false;
    }
    gpm->setDefaultValueDivider(divider);
  }
  if (auto addedParameter =
          getAndMarkChannelParameter(ch, "default_value_added")) {
    double added = addedParameter.as<double>();
    gpm->setDefaultValueAdded(std::lround(added * 1000));
  }
  if (auto precisionParameter =
          getAndMarkChannelParameter(ch, "default_value_precision")) {
    int precision = precisionParameter.as<int>();
    if (precision > 4 || precision < 0) {
      SUPLA_LOG_ERROR(
          "Channel[%d] config: default_value_precision out of range",
          channelNumber);
      return false;
    }
    gpm->setDefaultValuePrecision(precision);
  }
  if (auto unitParameter =
          getAndMarkChannelParameter(ch, "default_unit_before_value")) {
    std::string unit = unitParameter.as<std::string>();
    if (unit.length() > 14) {
      SUPLA_LOG_ERROR("Channel[%d] config: default_unit_before_value too long",
                      channelNumber);
      return false;
    }
    gpm->setDefaultUnitBeforeValue(unit.c_str());
  }
  if (auto unitParameter =
          getAndMarkChannelParameter(ch, "default_unit_after_value")) {
    std::string unit = unitParameter.as<std::string>();
    if (unit.length() > 14) {
      SUPLA_LOG_ERROR("Channel[%d] config: default_unit_after_value too long",
                      channelNumber);
      return false;
    }
    gpm->setDefaultUnitAfterValue(unit.c_str());
  }

  if (!addStateParser(ch, gpm, parser, false)) {
    return false;
  }

  return addCommonParametersParsed(ch, gpm, parser);
}

bool Supla::LinuxYamlConfig::addGeneralPurposeMeterParsed(
    const YAML::Node& ch, int channelNumber, Supla::Parser::Parser* parser) {
  SUPLA_LOG_INFO("Channel[%d] config: adding GeneralPurposeMeter",
                 channelNumber);
  auto gpm = new Supla::Sensor::GeneralPurposeMeterParsed(parser);
  if (auto valueParameter =
          getAndMarkChannelParameter(ch, Supla::Parser::Value)) {
    if (parser->isBasedOnIndex()) {
      int index = valueParameter.as<int>();
      gpm->setMapping(Supla::Parser::Value, index);
    } else {
      std::string key = valueParameter.as<std::string>();
      gpm->setMapping(Supla::Parser::Value, key);
    }
  } else {
    SUPLA_LOG_ERROR("Channel[%d] config: missing \"%s\" parameter",
                    channelNumber,
                    Supla::Parser::Value);
    return false;
  }
  if (auto multiplierParameter =
          getAndMarkChannelParameter(ch, Supla::Multiplier)) {
    double multiplier = multiplierParameter.as<double>();
    gpm->setMultiplier(Supla::Parser::Value, multiplier);
  }
  if (auto multiplierParameter =
          getAndMarkChannelParameter(ch, "default_value_multiplier")) {
    int64_t multiplier = std::lround(1000 * multiplierParameter.as<double>());
    if (multiplier > INT32_MAX || multiplier < INT32_MIN) {
      SUPLA_LOG_ERROR(
          "Channel[%d] config: default_value_multiplier out of range",
          channelNumber);
      return false;
    }
    gpm->setDefaultValueMultiplier(multiplier);
  }
  if (auto dividerParameter =
          getAndMarkChannelParameter(ch, "default_value_divider")) {
    int64_t divider = std::lround(1000 * dividerParameter.as<double>());
    if (divider > INT32_MAX || divider < INT32_MIN) {
      SUPLA_LOG_ERROR("Channel[%d] config: default_value_divider out of range",
                      channelNumber);
      return false;
    }
    gpm->setDefaultValueDivider(divider);
  }
  if (auto addedParameter =
          getAndMarkChannelParameter(ch, "default_value_added")) {
    double added = addedParameter.as<double>();
    gpm->setDefaultValueAdded(std::lround(added * 1000));
  }
  if (auto precisionParameter =
          getAndMarkChannelParameter(ch, "default_value_precision")) {
    int precision = precisionParameter.as<int>();
    if (precision > 4 || precision < 0) {
      SUPLA_LOG_ERROR(
          "Channel[%d] config: default_value_precision out of range",
          channelNumber);
      return false;
    }
    gpm->setDefaultValuePrecision(precision);
  }
  if (auto unitParameter =
          getAndMarkChannelParameter(ch, "default_unit_before_value")) {
    std::string unit = unitParameter.as<std::string>();
    if (unit.length() > 14) {
      SUPLA_LOG_ERROR("Channel[%d] config: default_unit_before_value too long",
                      channelNumber);
      return false;
    }
    gpm->setDefaultUnitBeforeValue(unit.c_str());
  }
  if (auto unitParameter =
          getAndMarkChannelParameter(ch, "default_unit_after_value")) {
    std::string unit = unitParameter.as<std::string>();
    if (unit.length() > 14) {
      SUPLA_LOG_ERROR("Channel[%d] config: default_unit_after_value too long",
                      channelNumber);
      return false;
    }
    gpm->setDefaultUnitAfterValue(unit.c_str());
  }

  return addCommonParametersParsed(ch, gpm, parser);
}

bool Supla::LinuxYamlConfig::addGeneralPurposeTextParsed(
    const YAML::Node& ch, int channelNumber, Supla::Parser::Parser* parser) {
  SUPLA_LOG_INFO("Channel[%d] config: adding GeneralPurposeText",
                 channelNumber);
  auto gpt = new Supla::Sensor::GeneralPurposeTextParsed(parser);
  auto valueParameter =
      getAndMarkChannelParameter(ch, Supla::Parser::Value);
  if (valueParameter) {
    if (parser->isBasedOnIndex()) {
      int index = valueParameter.as<int>();
      gpt->setMapping(Supla::Parser::Value, index);
    } else {
      std::string key = valueParameter.as<std::string>();
      gpt->setMapping(Supla::Parser::Value, key);
    }
  } else {
    SUPLA_LOG_ERROR("Channel[%d] config: missing \"%s\" parameter",
                    channelNumber,
                    Supla::Parser::Value);
    return false;
  }

  return addCommonParametersParsed(ch, gpt, parser);
}

bool Supla::LinuxYamlConfig::addImpulseCounterParsed(
    const YAML::Node& ch, int channelNumber, Supla::Parser::Parser* parser) {
  SUPLA_LOG_INFO("Channel[%d] config: adding ImpulseCounterParsed",
                 channelNumber);
  auto ic = new Supla::Sensor::ImpulseCounterParsed(parser);
  if (auto counterParameter =
          getAndMarkChannelParameter(ch, Supla::Parser::Counter)) {
    if (parser->isBasedOnIndex()) {
      int index = counterParameter.as<int>();
      ic->setMapping(Supla::Parser::Counter, index);
    } else {
      std::string key = counterParameter.as<std::string>();
      ic->setMapping(Supla::Parser::Counter, key);
    }
  } else {
    SUPLA_LOG_ERROR("Channel[%d] config: missing \"%s\" parameter",
                    channelNumber,
                    Supla::Parser::Counter);
    return false;
  }
  if (auto multiplierParameter =
          getAndMarkChannelParameter(ch, Supla::Multiplier)) {
    double multiplier = multiplierParameter.as<double>();
    ic->setMultiplier(Supla::Parser::Counter, multiplier);
  }
  if (auto impulsesParameter =
          getAndMarkChannelParameter(ch, "default_impulses_per_unit")) {
    auto impulsesPerUnit = impulsesParameter.as<uint32_t>();
    if (impulsesPerUnit == 0 ||
        impulsesPerUnit > Supla::Sensor::VirtualImpulseCounter::
                              MaxImpulsesPerUnit) {
      SUPLA_LOG_ERROR(
          "Channel[%d] config: default_impulses_per_unit has to be 1..%d",
          channelNumber, Supla::Sensor::VirtualImpulseCounter::
                             MaxImpulsesPerUnit);
      return false;
    }
    ic->setDefaultImpulsesPerUnit(impulsesPerUnit);
  }
  if (auto defaultFunctionParameter =
          getAndMarkChannelParameter(ch, Supla::DefaultFunction)) {
    std::string function = defaultFunctionParameter.as<std::string>();
    if (function == "electricity_meter" || function == "energy_meter") {
      ic->getChannel()->setDefaultFunction(
          SUPLA_CHANNELFNC_IC_ELECTRICITY_METER);
    } else if (function == "gas_meter") {
      ic->getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_IC_GAS_METER);
    } else if (function == "water_meter") {
      ic->getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_IC_WATER_METER);
    } else if (function == "heat_meter") {
      ic->getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_IC_HEAT_METER);
    } else if (function == "events") {
      ic->getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_IC_EVENTS);
    } else if (function == "seconds") {
      ic->getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_IC_SECONDS);
    } else {
      SUPLA_LOG_ERROR("Channel[%d] config: unknown default function \"%s\"",
                      channelNumber,
                      function.c_str());
      return false;
    }
  }
  return addCommonParametersParsed(ch, ic, parser);
}

bool Supla::LinuxYamlConfig::addElectricityMeterParsed(
    const YAML::Node& ch, int channelNumber, Supla::Parser::Parser* parser) {
  SUPLA_LOG_INFO("Channel[%d] config: adding ElectricityMeterParsed",
                 channelNumber);
  auto em = std::make_unique<Supla::Sensor::ElectricityMeterParsed>(parser);
  std::array<bool, 3> supported = {true, true, true};
  if (const auto phases = getAndMarkChannelParameter(ch, "supported_phases")) {
    if (!phases.IsSequence() || phases.size() == 0) {
      SUPLA_LOG_ERROR("ElectricityMeterParsed[%d] supported_phases "
                      "requires a nonempty list", channelNumber);
      return false;
    }
    supported.fill(false);
    for (const auto &phase : phases) {
      const int number = phase.as<int>(0);
      if (number < 1 || number > 3 || supported[number - 1]) {
        SUPLA_LOG_ERROR("ElectricityMeterParsed[%d] supported_phases "
                        "requires distinct phase numbers 1..3", channelNumber);
        return false;
      }
      supported[number - 1] = true;
    }
  }
  if (const auto offline = getAndMarkChannelParameter(
          ch, "offline_on_invalid_measurements")) {
    bool enabled = false;
    if (!YAML::convert<bool>::decode(offline, enabled)) {
      SUPLA_LOG_ERROR("ElectricityMeterParsed[%d] "
                      "offline_on_invalid_measurements must be a boolean",
                      channelNumber);
      return false;
    }
    em->setOfflineOnInvalidMeasurements(enabled);
  }

  // set not phase releated parameters (currently only frequency)
  if (auto frequencyParameter =
          getAndMarkChannelParameter(ch, Supla::Parser::Frequency)) {
    if (parser->isBasedOnIndex()) {
      int index = frequencyParameter.as<int>();
      em->setMapping(Supla::Parser::Frequency, index);
    } else {
      std::string key = frequencyParameter.as<std::string>();
      em->setMapping(Supla::Parser::Frequency, key);
    }
    if (auto multiplierParameter =
            getAndMarkChannelParameter(ch, Supla::Multiplier)) {
      double multiplier = multiplierParameter.as<double>();
      em->setMultiplier(Supla::Parser::Frequency, multiplier);
    }
  }

  const std::map<std::string, int> phases = {
      {"phase_1", 1}, {"phase_2", 2}, {"phase_3", 3}};

  for (auto i : phases) {
    if (auto phaseParameter = getAndMarkChannelParameter(ch, i.first.c_str())) {
      auto phaseParameters = phaseParameter;
      int phaseId = i.second;

      for (auto param : phaseParameters) {
        std::string paramName;
        for (const char* name : {"voltage",
                                 "current",
                                 "fwd_act_energy",
                                 "rvr_act_energy",
                                 "fwd_react_energy",
                                 "rvr_react_energy",
                                 "power_active",
                                 "rvr_power_active",
                                 "power_reactive",
                                 "power_apparent",
                                 "phase_angle",
                                 "power_factor"}) {
          if (param[name]) {
            if (!supported[phaseId - 1]) {
              SUPLA_LOG_ERROR("ElectricityMeterParsed[%d] measurement %s "
                              "configured for unsupported phase %d",
                              channelNumber, name, phaseId);
              return false;
            }
            paramName = std::string{name} + "_" +  // NOLINT(whitespace/braces)
                        std::to_string(phaseId);
            if (parser->isBasedOnIndex()) {
              int index = param[name].as<int>();
              em->setMapping(paramName, index);
            } else {
              std::string key = param[name].as<std::string>();
              em->setMapping(paramName, key);
            }
            if (param[Supla::Multiplier]) {
              double multiplier = param[Supla::Multiplier].as<double>();
              em->setMultiplier(paramName, multiplier);
            }
          }
        }
      }
    }
  }

  const uint64_t unsupportedFlags[] = {
      SUPLA_CHANNEL_FLAG_PHASE1_UNSUPPORTED,
      SUPLA_CHANNEL_FLAG_PHASE2_UNSUPPORTED,
      SUPLA_CHANNEL_FLAG_PHASE3_UNSUPPORTED,
  };
  for (size_t i = 0; i < supported.size(); ++i) {
    if (!supported[i]) {
      em->getChannel()->setFlag(unsupportedFlags[i]);
    }
  }
  if (!addCommonParametersParsed(ch, em.get(), parser)) {
    return false;
  }
  em.release();
  return true;
}

bool Supla::LinuxYamlConfig::addBinaryParsed(const YAML::Node& ch,
                                             int channelNumber,
                                             Supla::Parser::Parser* parser) {
  SUPLA_LOG_INFO("Channel[%d] config: adding BinaryParsed", channelNumber);
  auto binary = new Supla::Sensor::BinaryParsed(parser);

  if (!addStateParser(ch, binary, parser, true)) {
    return false;
  }

  if (!addActionTriggerActions(ch, binary, false)) {
    return false;
  }

  if (auto defaultFunctionParameter =
          getAndMarkChannelParameter(ch, Supla::DefaultFunction)) {
    std::string function = defaultFunctionParameter.as<std::string>();
    if (function == "no_liquid") {
      binary->getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_NOLIQUIDSENSOR);
    } else if (function == "opening_door") {
      binary->getChannel()->setDefaultFunction(
          SUPLA_CHANNELFNC_OPENINGSENSOR_DOOR);
    } else if (function == "opening_window") {
      binary->getChannel()->setDefaultFunction(
          SUPLA_CHANNELFNC_OPENINGSENSOR_WINDOW);
    } else if (function == "hotel_card") {
      binary->getChannel()->setDefaultFunction(
          SUPLA_CHANNELFNC_HOTELCARDSENSOR);
    } else if (function == "alarm_armament") {
      binary->getChannel()->setDefaultFunction(
          SUPLA_CHANNELFNC_ALARMARMAMENTSENSOR);
    } else if (function == "mail") {
      binary->getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_MAILSENSOR);
    } else if (function == "opening_roller_shutter") {
      binary->getChannel()->setDefaultFunction(
          SUPLA_CHANNELFNC_OPENINGSENSOR_ROLLERSHUTTER);
    } else if (function == "opening_roof_window") {
      binary->getChannel()->setDefaultFunction(
          SUPLA_CHANNELFNC_OPENINGSENSOR_ROOFWINDOW);
    } else if (function == "opening_garag_edoor") {
      binary->getChannel()->setDefaultFunction(
          SUPLA_CHANNELFNC_OPENINGSENSOR_GARAGEDOOR);
    } else if (function == "opening_gate") {
      binary->getChannel()->setDefaultFunction(
          SUPLA_CHANNELFNC_OPENINGSENSOR_GATE);
    } else if (function == "opening_gateway") {
      binary->getChannel()->setDefaultFunction(
          SUPLA_CHANNELFNC_OPENINGSENSOR_GATEWAY);
    } else if (function == "container_level") {
      binary->getChannel()->setDefaultFunction(
          SUPLA_CHANNELFNC_CONTAINER_LEVEL_SENSOR);
    } else if (function == "flood") {
      binary->getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_FLOOD_SENSOR);
    } else if (function == "binary") {
      binary->getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_BINARY_SENSOR);
    } else if (function == "motion") {
      binary->getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_MOTION_SENSOR);
    } else {
      SUPLA_LOG_ERROR("Channel[%d] config: unknown default function \"%s\"",
                      channelNumber,
                      function.c_str());
      return false;
    }
  }

  if (auto timeoutParameter = getAndMarkChannelParameter(ch, "timeout_s")) {
    double timeoutS = timeoutParameter.as<double>();
    if (timeoutS < 0.0 || timeoutS > 3600.0) {
      SUPLA_LOG_ERROR("Channel[%d] config: timeout_s out of range",
                      channelNumber);
      return false;
    }
    int64_t timeoutDs = std::lround(timeoutS * 10.0);
    if (timeoutDs > 0) {
      binary->setTimeoutDs(static_cast<uint16_t>(timeoutDs), false);
    }
  }

  if (auto offlineParameter =
          getAndMarkChannelParameter(ch, "offline_on_invalid_state")) {
    auto useOfflineOnInvalidState = offlineParameter.as<bool>();
    binary->setUseOfflineOnInvalidState(useOfflineOnInvalidState);
  }

  return addCommonParametersParsed(ch, binary, parser);
}

Supla::Source::Source* Supla::LinuxYamlConfig::findSource(
    const std::string& name) {
  if (sourceNames.count(name)) {
    return sources[sourceNames[name]];
  }
  return nullptr;
}

Supla::Parser::Parser* Supla::LinuxYamlConfig::findParser(
    const std::string& name) {
  if (parserNames.count(name)) {
    return parsers[parserNames[name]];
  }
  return nullptr;
}

Supla::Source::Source* Supla::LinuxYamlConfig::addSourceWithName(
    const YAML::Node& source, const std::string& name) {
  if (source["name"]) {
    SUPLA_LOG_ERROR("Config: source \"%s\" can't define \"name\" parameter",
                    name.c_str());
    return nullptr;
  }
  if (source["use"]) {
    SUPLA_LOG_ERROR("Config: source \"%s\" can't define \"use\" parameter",
                    name.c_str());
    return nullptr;
  }
  if (sourceNames.count(name)) {
    SUPLA_LOG_ERROR("Config: duplicated source name \"%s\"", name.c_str());
    return nullptr;
  }

  YAML::Node namedSource = YAML::Clone(source);
  namedSource["name"] = name;
  return addSource(namedSource);
}

Supla::Parser::Parser* Supla::LinuxYamlConfig::addParserWithName(
    const YAML::Node& parser,
    const std::string& name,
    Supla::Source::Source* src) {
  if (parser["name"]) {
    SUPLA_LOG_ERROR("Config: parser \"%s\" can't define \"name\" parameter",
                    name.c_str());
    return nullptr;
  }
  if (parser["use"]) {
    SUPLA_LOG_ERROR("Config: parser \"%s\" can't define \"use\" parameter",
                    name.c_str());
    return nullptr;
  }
  if (parserNames.count(name)) {
    SUPLA_LOG_ERROR("Config: duplicated parser name \"%s\"", name.c_str());
    return nullptr;
  }

  YAML::Node namedParser = YAML::Clone(parser);
  namedParser["name"] = name;
  return addParser(namedParser, src);
}

Supla::Parser::Parser* Supla::LinuxYamlConfig::addParser(
    const YAML::Node& parser, Supla::Source::Source* src) {
  Supla::Parser::Parser* prs = nullptr;
  if (parser["use"]) {
    std::string use = parser["use"].as<std::string>();
    prs = findParser(use);
    if (!prs) {
      SUPLA_LOG_ERROR("Config: can't find parser with \"name\"=\"%s\"",
                      use.c_str());
      return nullptr;
    }
    if (parser["name"]) {
      SUPLA_LOG_ERROR(
          "Config: can't use \"name\" for parser with \"use\" parameter");
      return nullptr;
    }
    return prs;
  }

  std::string name;
  if (parser["name"]) {
    name = parser["name"].as<std::string>();
    if (parserNames.count(name)) {
      SUPLA_LOG_ERROR("Config: duplicated parser name \"%s\"", name.c_str());
      return nullptr;
    }
  }

  if (!src) {
    SUPLA_LOG_ERROR("Config: parser used without source");
    return nullptr;
  }

  if (parser["type"]) {
    std::string type = parser["type"].as<std::string>();
    if (type == "Simple") {
      prs = new Supla::Parser::Simple(src);
    } else if (type == "Json") {
      prs = new Supla::Parser::Json(
          src, parser["multi_document"] ?
              parser["multi_document"].as<bool>() : false);
    } else {
      SUPLA_LOG_ERROR("Config: unknown parser type \"%s\"", type.c_str());
      return nullptr;
    }
    if (parser["refresh_time_ms"]) {
      int timeMs = parser["refresh_time_ms"].as<int>();
      prs->setRefreshTime(timeMs);
    }
  } else {
    SUPLA_LOG_ERROR("Config: type not defined for parser");
    return nullptr;
  }

  parsers[parserCount] = prs;
  if (!name.empty()) {
    parserNames[name] = parserCount;
  }
  parserCount++;
  return prs;
}

Supla::Payload::Payload* Supla::LinuxYamlConfig::addPayload(
    const YAML::Node& payload, Supla::Output::Output* out) {
  Supla::Payload::Payload* tmpl = nullptr;
  if (payload["use"]) {
    auto use = payload["use"].as<std::string>();
    if (payloadNames.count(use)) {
      tmpl = payloads[payloadNames[use]];
    }
    if (!tmpl) {
      SUPLA_LOG_ERROR("Config: can't find payload with \"name\"=\"%s\"",
                      use.c_str());
      return nullptr;
    }
    if (payload["name"]) {
      SUPLA_LOG_ERROR(
          "Config: can't use \"name\" for payload with \"use\" parameter");
      return nullptr;
    }
    return tmpl;
  }

  if (payload["name"]) {
    std::string name = payload["name"].as<std::string>();
    payloadNames[name] = payloadCount;
  }

  if (!out) {
    SUPLA_LOG_ERROR("Config: payload used without output");
    return nullptr;
  }

  if (payload["type"]) {
    std::string type = payload["type"].as<std::string>();
    if (type == "Simple") {
      tmpl = new Supla::Payload::Simple(out);
    } else if (type == "Json") {
      tmpl = new Supla::Payload::Json(out);
    } else {
      SUPLA_LOG_ERROR("Config: unknown payload type \"%s\"", type.c_str());
      return nullptr;
    }
  } else {
    SUPLA_LOG_ERROR("Config: type not defined for payload");
    return nullptr;
  }

  payloads[payloadCount] = tmpl;
  payloadCount++;
  return tmpl;
}

Supla::Source::Source* Supla::LinuxYamlConfig::addSource(
    const YAML::Node& source) {
  Supla::Source::Source* src = nullptr;
  if (source["qos"]) {
    SUPLA_LOG_ERROR("Config: unrecognized parameter \"qos\" for source");
    return nullptr;
  }
  if (source["use"]) {
    std::string use = source["use"].as<std::string>();
    src = findSource(use);
    if (!src) {
      SUPLA_LOG_ERROR("Config: can't find source with \"name\"=\"%s\"",
                      use.c_str());
      return nullptr;
    }
    if (source["name"]) {
      SUPLA_LOG_ERROR(
          "Config: can't use \"name\" for source with \"use\" parameter");
      return nullptr;
    }
    return src;
  }

  std::string name;
  if (source["name"]) {
    name = source["name"].as<std::string>();
    if (sourceNames.count(name)) {
      SUPLA_LOG_ERROR("Config: duplicated source name \"%s\"", name.c_str());
      return nullptr;
    }
  }

  if (source["type"]) {
    std::string type = source["type"].as<std::string>();
    if (type == "File") {
      std::string fileName = source["file"].as<std::string>();
      int expirationTimeSec = 10 * 60;
      if (source["expiration_time_sec"]) {
        expirationTimeSec = source["expiration_time_sec"].as<int>();
      }
      src = new Supla::Source::File(fileName.c_str(), expirationTimeSec);
    } else if (type == "Cmd") {
      if (!source["command"]) {
        SUPLA_LOG_ERROR("Config: 'command' not defined for 'Cmd' source");
        return nullptr;
      }
      std::string cmd = source["command"].as<std::string>();
      src = new Supla::Source::Cmd(cmd.c_str());
    } else if (type == "MQTT") {
      if (!isValidMqttConfig()) {
        return nullptr;
      }
      auto base_state_topic = source["state_topic"].as<std::string>();
      std::vector<std::string> allSubTopics;
      std::vector<std::string> documentIds;
      unsigned int expirationTimeSec = 0;
      if (source["expiration_time_sec"]) {
        const auto expiration = source["expiration_time_sec"].as<int64_t>();
        if (expiration < 0 ||
            expiration > Supla::Source::Mqtt::MaximumExpirationTimeSec) {
          SUPLA_LOG_ERROR("Config: MQTT expiration_time_sec out of range");
          return nullptr;
        }
        expirationTimeSec = static_cast<unsigned int>(expiration);
      }
      if (source["sub_topics"] && source["sub_topics"].size() > 0) {
        auto sub_topics = source["sub_topics"].as<std::vector<std::string>>();
        std::set<std::string> seen;
        for (auto& sub_topic : sub_topics) {
          if (sub_topic.empty() || !seen.insert(sub_topic).second) {
            SUPLA_LOG_ERROR("Config: empty or duplicate MQTT sub_topics id");
            return nullptr;
          }
          documentIds.push_back(sub_topic);
          std::string state_topic = base_state_topic;
          state_topic.append("/").append(sub_topic);
          allSubTopics.push_back(state_topic);
        }
      } else {
        allSubTopics.push_back(base_state_topic);
      }
      for (const auto& topic : allSubTopics) {
        if (topic.find_first_of("+#") != std::string::npos) {
          SUPLA_LOG_ERROR("Config: MQTT source topic cannot contain wildcards");
          return nullptr;
        }
      }
      src = new Supla::Source::Mqtt(*this, allSubTopics, documentIds,
                                    expirationTimeSec);
    } else if (type == "HTTP") {
#ifndef SUPLA_LINUX_HTTP_SOURCE_ENABLED
      SUPLA_LOG_ERROR(
          "Config: HTTP source support was not built. Install libcurl "
          "development package and enable SUPLA_LINUX_ENABLE_HTTP_SOURCE.");
      return nullptr;
#else
      if (!source["url"]) {
        SUPLA_LOG_ERROR("Config: 'url' not defined for 'HTTP' source");
        return nullptr;
      }

      std::string method = source["method"].as<std::string>("GET");
      if (method != "GET") {
        SUPLA_LOG_ERROR("Config: unsupported HTTP source method \"%s\"",
                        method.c_str());
        return nullptr;
      }

      std::string url = source["url"].as<std::string>();
      if (url.empty()) {
        SUPLA_LOG_ERROR("Config: empty 'url' for 'HTTP' source");
        return nullptr;
      }

      std::map<std::string, std::string> headers;
      if (source["headers"]) {
        headers = source["headers"].as<std::map<std::string, std::string>>();
      }

      std::string authType = "none";
      std::string tokenFile;
      if (source["auth"]) {
        authType = source["auth"]["type"].as<std::string>("none");
        if (authType == "bearer_file") {
          if (!source["auth"]["token_file"]) {
            SUPLA_LOG_ERROR(
                "Config: 'token_file' not defined for HTTP bearer_file auth");
            return nullptr;
          }
          tokenFile = source["auth"]["token_file"].as<std::string>();
          if (tokenFile.empty()) {
            SUPLA_LOG_ERROR("Config: empty HTTP bearer token_file");
            return nullptr;
          }
        } else if (authType != "none") {
          SUPLA_LOG_ERROR("Config: unsupported HTTP auth type \"%s\"",
                          authType.c_str());
          return nullptr;
        }
      }

      int refreshTimeMs = source["refresh_time_ms"].as<int>(30000);
      if (refreshTimeMs < 10) {
        SUPLA_LOG_ERROR("Config: HTTP refresh_time_ms has to be >= 10");
        return nullptr;
      }

      int timeoutMs = source["timeout_ms"].as<int>(10000);
      if (timeoutMs <= 0) {
        SUPLA_LOG_ERROR("Config: HTTP timeout_ms has to be > 0");
        return nullptr;
      }

      int expirationTimeSec = source["expiration_time_sec"].as<int>(10 * 60);
      if (expirationTimeSec < 0) {
        SUPLA_LOG_ERROR("Config: HTTP expiration_time_sec has to be >= 0");
        return nullptr;
      }

      int maxBodySizeBytes = source["max_body_size_bytes"].as<int>(
          Supla::Source::HTTP_SOURCE_DEFAULT_MAX_BODY_SIZE_BYTES);
      if (maxBodySizeBytes <= 0) {
        SUPLA_LOG_ERROR("Config: HTTP max_body_size_bytes has to be > 0");
        return nullptr;
      }

      src =
          new Supla::Source::Http(method,
                                  url,
                                  headers,
                                  authType,
                                  tokenFile,
                                  static_cast<unsigned int>(refreshTimeMs),
                                  static_cast<unsigned int>(timeoutMs),
                                  static_cast<unsigned int>(expirationTimeSec),
                                  static_cast<unsigned int>(maxBodySizeBytes));
#endif
    } else {
      SUPLA_LOG_ERROR("Config: unknown source type \"%s\"", type.c_str());
      return nullptr;
    }

  } else {
    SUPLA_LOG_ERROR("Config: type not defined for source");
    return nullptr;
  }

  sources[sourceCount] = src;
  if (!name.empty()) {
    sourceNames[name] = sourceCount;
  }
  sourceCount++;

  return src;
}

Supla::Output::Output* Supla::LinuxYamlConfig::addOutput(
    const YAML::Node& output) {
  Supla::Output::Output* out = nullptr;
  if (output["use"]) {
    std::string use = output["use"].as<std::string>();
    if (outputNames.count(use)) {
      out = outputs[outputNames[use]];
    }
    if (!out) {
      SUPLA_LOG_ERROR("Config: can't find output with \"name\"=\"%s\"",
                      use.c_str());
      return nullptr;
    }
    if (output["name"]) {
      SUPLA_LOG_ERROR(
          "Config: can't use \"name\" for output with \"use\" parameter");
      return nullptr;
    }
    return out;
  }

  if (output["name"]) {
    std::string name = output["name"].as<std::string>();
    outputNames[name] = outputCount;
  }

  if (output["type"]) {
    auto type = output["type"].as<std::string>();
    if (type == "Cmd") {
      if (!output["command"]) {
        SUPLA_LOG_ERROR("Config: 'command' not defined for output");
        return nullptr;
      }
      std::string cmd = output["command"].as<std::string>();
      out = new Supla::Output::Cmd(cmd);
    } else if (type == "File") {
      std::string fileName = output["file"].as<std::string>();
      out = new Supla::Output::File(fileName.c_str());
    } else if (type == "MQTT") {
      if (!isValidMqttConfig()) {
        return nullptr;
      }
      std::string controlTopic = output["control_topic"].as<std::string>();
      int qos = output["qos"].as<int>(0);
      if (qos < 0 || qos > 2) {
        SUPLA_LOG_ERROR(
            "Config: MQTT output qos has to be in range 0..2 (got %d)",
            qos);
        return nullptr;
      }
      out = new Supla::Output::Mqtt(*this, controlTopic.c_str(), qos);
    } else {
      SUPLA_LOG_ERROR("Config: unknown output type \"%s\"", type.c_str());
      return nullptr;
    }

  } else {
    SUPLA_LOG_ERROR("Config: type not defined for output");
    return nullptr;
  }

  outputs[outputCount] = out;
  outputCount++;

  return out;
}

std::string Supla::LinuxYamlConfig::getStateFilesPath() {
  std::string path;
  try {
    if (config["state_files_path"]) {
      path = config["state_files_path"].as<std::string>();
    }
  } catch (const YAML::Exception& ex) {
    logError(file, ex);
  }
  if (path.empty()) {
    SUPLA_LOG_DEBUG("Config: missing state files path - using default");
    path = "var/lib/supla-device";
  }
  return path;
}

void Supla::LinuxYamlConfig::loadGuidAuthFromPath(const std::string& path) {
  try {
    std::string file = path + Supla::GuidAuthFileName;
    SUPLA_LOG_INFO("GUID and AUTHKEY: loading from file %s", file.c_str());
    auto guidAuthYaml = YAML::LoadFile(file);
    std::string guidHex;
    std::string authHex;
    if (guidAuthYaml[Supla::GuidKey]) {
      guidHex = guidAuthYaml[Supla::GuidKey].as<std::string>();
      if (guidHex.length() != SUPLA_GUID_HEXSIZE - 1) {
        SUPLA_LOG_WARNING("GUID: invalid guid value length");
        guidHex = "";
      }
      guid = guidHex;
    } else {
      SUPLA_LOG_WARNING("GUID: missing guid key in yaml file");
    }
    if (guidAuthYaml[Supla::AuthKeyKey]) {
      authHex = guidAuthYaml[Supla::AuthKeyKey].as<std::string>();
      if (authHex.length() != SUPLA_AUTHKEY_HEXSIZE - 1) {
        SUPLA_LOG_WARNING("AUTHKEY: invalid authkey value length");
        authHex = "";
      }
      authkey = authHex;
    } else {
      SUPLA_LOG_WARNING("AUTHKEY: missing authkey key in yaml file");
    }
  } catch (const YAML::Exception& ex) {
    SUPLA_LOG_ERROR("Guid/auth file YAML error: %s", ex.what());
  }
}

bool Supla::LinuxYamlConfig::saveGuidAuth(const std::string& path) {
  if (!std::filesystem::exists(path)) {
    std::error_code err;
    if (!std::filesystem::create_directories(path, err)) {
      SUPLA_LOG_WARNING("Config: failed to create folder for state files");
      return false;
    }
  }
  YAML::Node outputYaml;
  outputYaml[Supla::GuidKey] = guid;
  outputYaml[Supla::AuthKeyKey] = authkey;

  std::ostringstream output;
  output << outputYaml;
  const std::string outputString = output.str();
  const std::string filePath = path + Supla::GuidAuthFileName;
  if (!Supla::Linux::writeSecureFile(
          filePath, outputString.data(), outputString.size(), false)) {
    SUPLA_LOG_ERROR("Config: failed to write guid/authkey to file");
    return false;
  }

  return true;
}

bool Supla::LinuxYamlConfig::isConfigModeSupported() {
  return false;
}

bool Supla::LinuxYamlConfig::addThermHygroMeterParsed(
    const YAML::Node& ch, int channelNumber, Supla::Parser::Parser* parser) {
  SUPLA_LOG_INFO("Channel[%d] config: adding ThermHygroMeterParsed",
                 channelNumber);
  auto thermHumi = new Supla::Sensor::ThermHygroMeterParsed(parser);
  if (auto humidityParameter =
          getAndMarkChannelParameter(ch, Supla::Parser::Humidity)) {
    if (parser->isBasedOnIndex()) {
      int index = humidityParameter.as<int>();
      thermHumi->setMapping(Supla::Parser::Humidity, index);
    } else {
      std::string key = humidityParameter.as<std::string>();
      thermHumi->setMapping(Supla::Parser::Humidity, key);
    }
  } else {
    SUPLA_LOG_ERROR("Channel[%d] config: missing \"%s\" parameter",
                    channelNumber,
                    Supla::Parser::Humidity);
    return false;
  }

  if (auto multiplierParameter =
          getAndMarkChannelParameter(ch, Supla::MultiplierHumi)) {
    double multiplier = multiplierParameter.as<double>();
    thermHumi->setMultiplier(Supla::Parser::Humidity, multiplier);
  }

  if (auto temperatureParameter =
          getAndMarkChannelParameter(ch, Supla::Parser::Temperature)) {
    if (parser->isBasedOnIndex()) {
      int index = temperatureParameter.as<int>();
      thermHumi->setMapping(Supla::Parser::Temperature, index);
    } else {
      std::string key = temperatureParameter.as<std::string>();
      thermHumi->setMapping(Supla::Parser::Temperature, key);
    }
  } else {
    SUPLA_LOG_ERROR("Channel[%d] config: missing \"%s\" parameter",
                    channelNumber,
                    Supla::Parser::Temperature);
    return false;
  }

  if (auto multiplierParameter =
          getAndMarkChannelParameter(ch, Supla::MultiplierTemp)) {
    double multiplier = multiplierParameter.as<double>();
    thermHumi->setMultiplier(Supla::Parser::Temperature, multiplier);
  }

  return addCommonParametersParsed(ch, thermHumi, parser);
}

bool Supla::LinuxYamlConfig::addHumidityParsed(const YAML::Node& ch,
                                               int channelNumber,
                                               Supla::Parser::Parser* parser) {
  SUPLA_LOG_INFO("Channel[%d] config: adding HumidityParsed", channelNumber);
  auto humi = new Supla::Sensor::HumidityParsed(parser);
  if (auto humidityParameter =
          getAndMarkChannelParameter(ch, Supla::Parser::Humidity)) {
    if (parser->isBasedOnIndex()) {
      int index = humidityParameter.as<int>();
      humi->setMapping(Supla::Parser::Humidity, index);
    } else {
      std::string key = humidityParameter.as<std::string>();
      humi->setMapping(Supla::Parser::Humidity, key);
    }
  } else {
    SUPLA_LOG_ERROR("Channel[%d] config: missing \"%s\" parameter",
                    channelNumber,
                    Supla::Parser::Humidity);
    return false;
  }
  if (auto multiplierParameter =
          getAndMarkChannelParameter(ch, Supla::Multiplier)) {
    double multiplier = multiplierParameter.as<double>();
    humi->setMultiplier(Supla::Parser::Humidity, multiplier);
  }

  return addCommonParametersParsed(ch, humi, parser);
}

bool Supla::LinuxYamlConfig::addPressureParsed(const YAML::Node& ch,
                                               int channelNumber,
                                               Supla::Parser::Parser* parser) {
  SUPLA_LOG_INFO("Channel[%d] config: adding PressureParsed", channelNumber);
  auto pressure = new Supla::Sensor::PressureParsed(parser);
  if (auto pressureParameter =
          getAndMarkChannelParameter(ch, Supla::Parser::Pressure)) {
    if (parser->isBasedOnIndex()) {
      int index = pressureParameter.as<int>();
      pressure->setMapping(Supla::Parser::Pressure, index);
    } else {
      std::string key = pressureParameter.as<std::string>();
      pressure->setMapping(Supla::Parser::Pressure, key);
    }
  } else {
    SUPLA_LOG_ERROR("Channel[%d] config: missing \"%s\" parameter",
                    channelNumber,
                    Supla::Parser::Pressure);
    return false;
  }
  if (auto multiplierParameter =
          getAndMarkChannelParameter(ch, Supla::Multiplier)) {
    double multiplier = multiplierParameter.as<double>();
    pressure->setMultiplier(Supla::Parser::Pressure, multiplier);
  }

  return addCommonParametersParsed(ch, pressure, parser);
}

bool Supla::LinuxYamlConfig::addWindParsed(const YAML::Node& ch,
                                           int channelNumber,
                                           Supla::Parser::Parser* parser) {
  SUPLA_LOG_INFO("Channel[%d] config: adding WindParsed", channelNumber);
  auto wind = new Supla::Sensor::WindParsed(parser);
  if (auto windParameter =
          getAndMarkChannelParameter(ch, Supla::Parser::Wind)) {
    if (parser->isBasedOnIndex()) {
      int index = windParameter.as<int>();
      wind->setMapping(Supla::Parser::Wind, index);
    } else {
      std::string key = windParameter.as<std::string>();
      wind->setMapping(Supla::Parser::Wind, key);
    }
  } else {
    SUPLA_LOG_ERROR("Channel[%d] config: missing \"%s\" parameter",
                    channelNumber,
                    Supla::Parser::Wind);
    return false;
  }
  if (auto multiplierParameter =
          getAndMarkChannelParameter(ch, Supla::Multiplier)) {
    double multiplier = multiplierParameter.as<double>();
    wind->setMultiplier(Supla::Parser::Wind, multiplier);
  }

  return addCommonParametersParsed(ch, wind, parser);
}

bool Supla::LinuxYamlConfig::addRainParsed(const YAML::Node& ch,
                                           int channelNumber,
                                           Supla::Parser::Parser* parser) {
  SUPLA_LOG_INFO("Channel[%d] config: adding RainParsed", channelNumber);
  auto rain = new Supla::Sensor::RainParsed(parser);
  if (auto rainParameter =
          getAndMarkChannelParameter(ch, Supla::Parser::Rain)) {
    if (parser->isBasedOnIndex()) {
      int index = rainParameter.as<int>();
      rain->setMapping(Supla::Parser::Rain, index);
    } else {
      std::string key = rainParameter.as<std::string>();
      rain->setMapping(Supla::Parser::Rain, key);
    }
  } else {
    SUPLA_LOG_ERROR("Channel[%d] config: missing \"%s\" parameter",
                    channelNumber,
                    Supla::Parser::Rain);
    return false;
  }
  if (auto multiplierParameter =
          getAndMarkChannelParameter(ch, Supla::Multiplier)) {
    double multiplier = multiplierParameter.as<double>();
    rain->setMultiplier(Supla::Parser::Rain, multiplier);
  }

  return addCommonParametersParsed(ch, rain, parser);
}

bool Supla::LinuxYamlConfig::addStateParser(
    const YAML::Node& ch,
    Supla::Sensor::SensorParsedBase* sensor,
    Supla::Parser::Parser* parser,
    bool mandatory) {
  if (parser == nullptr && ch[Supla::Parser::State]) {
    SUPLA_LOG_ERROR("Channel config: missing parser");
    return false;
  }

  if (auto stateParameter =
          getAndMarkChannelParameter(ch, Supla::Parser::State)) {
    if (parser->isBasedOnIndex()) {
      int index = stateParameter.as<int>();
      sensor->setMapping(Supla::Parser::State, index);
    } else {
      std::string key = stateParameter.as<std::string>();
      sensor->setMapping(Supla::Parser::State, key);
    }
    if (auto stateOnValuesParameter =
            getAndMarkChannelParameter(ch, Supla::Parser::StateOnValues)) {
      std::vector<std::variant<int, bool, std::string>> onValues;
      for (const auto& val : stateOnValuesParameter) {
        onValues.push_back(parseStateValue(val));
      }
      sensor->setOnValues(onValues);
    }
  } else {
    if (mandatory) {
      SUPLA_LOG_ERROR("Channel config: missing \"%s\" parameter",
                      Supla::Parser::State);
      return false;
    }
  }
  return true;
}

bool Supla::LinuxYamlConfig::addStatePayload(
    const YAML::Node& ch,
    Supla::Payload::ControlPayloadBase* control,
    Supla::Payload::Payload* payload,
    bool mandatory) {
  if (payload == nullptr && ch[Supla::Payload::State]) {
    SUPLA_LOG_ERROR("Channel config: missing payload");
    return false;
  }

  if (auto stateParameter =
          getAndMarkChannelParameter(ch, Supla::Payload::State)) {
    if (payload->isBasedOnIndex()) {
      int index = stateParameter.as<int>();
      control->setMapping(Supla::Payload::State, index);
    } else {
      auto key = stateParameter.as<std::string>();
      control->setMapping(Supla::Payload::State, key);
    }
    if (auto turnOnParameter =
            getAndMarkChannelParameter(ch, Supla::Payload::TurnOnPayload)) {
      std::variant<int, bool, std::string> setOnValue;
      YAML::Node node = turnOnParameter;

      if (node.IsScalar()) {
        auto value = node.as<std::string>();
        try {
          setOnValue = std::stoi(value);
        } catch (const std::invalid_argument& e) {
          if (value == "true") {
            setOnValue = true;
          } else if (value == "false") {
            setOnValue = false;
          } else {
            setOnValue = value;
          }
        }
      } else if (node.IsNull()) {
        setOnValue = int();
      }
      control->setSetOnValue(setOnValue);
    }
    if (auto turnOffParameter =
            getAndMarkChannelParameter(ch, Supla::Payload::TurnOffPayload)) {
      std::variant<int, bool, std::string> setOffValue;
      YAML::Node node = turnOffParameter;

      if (node.IsScalar()) {
        auto value = node.as<std::string>();
        try {
          setOffValue = std::stoi(value);
        } catch (const std::invalid_argument& e) {
          if (value == "true") {
            setOffValue = true;
          } else if (value == "false") {
            setOffValue = false;
          } else {
            setOffValue = value;
          }
        }
      } else if (node.IsNull()) {
        setOffValue = int();
      }
      control->setSetOffValue(setOffValue);
    }
  } else {
    if (mandatory) {
      SUPLA_LOG_ERROR("Channel config: missing \"%s\" parameter",
                      Supla::Payload::State);
      return false;
    }
  }
  return true;
}

bool Supla::LinuxYamlConfig::addActionTriggerActions(
    const YAML::Node& ch,
    Supla::Sensor::SensorParsedBase* sensor,
    bool mandatory) {
  if (mandatory && !ch[Supla::Parser::ActionTrigger]) {
    SUPLA_LOG_ERROR("Channel config: mandatory \"%s\" parameter missing",
                    Supla::Parser::ActionTrigger);
    return false;
  }

  if (auto actionTriggerParameter =
          getAndMarkChannelParameter(ch, Supla::Parser::ActionTrigger)) {
    bool atNameFound = false;
    for (const auto& el : actionTriggerParameter) {
      if (el["on_state"]) {
        if (!sensor->addAtOnState(el["on_state"].as<std::vector<int>>())) {
          return false;
        }
      } else if (el["on_value"]) {
        if (!sensor->addAtOnValue(el["on_value"].as<std::vector<int>>())) {
          return false;
        }
      } else if (el["on_value_change"]) {
        if (!sensor->addAtOnValueChange(
                el["on_value_change"].as<std::vector<int>>())) {
          return false;
        }
      } else if (el["on_state_change"]) {
        if (!sensor->addAtOnStateChange(
                el["on_state_change"].as<std::vector<int>>())) {
          return false;
        }
      } else if (el["use"]) {
        SUPLA_LOG_INFO("Channel[%d] config: using action trigger \"%s\"",
                       sensor->getChannel()
                           ? sensor->getChannel()->getChannelNumber() : -1,
                       el["use"].as<std::string>().c_str());
        sensor->setAtName(el["use"].as<std::string>());
        atNameFound = true;
      }
    }
    if (!atNameFound) {
      SUPLA_LOG_ERROR(
          "Channel config: mandatory \"use\" parameter missing with "
          "ActionTrigger name");
      return false;
    }
  }
  return true;
}

bool Supla::LinuxYamlConfig::addActionTriggerParsed(const YAML::Node& ch,
                                                    int channelNumber) {
  SUPLA_LOG_INFO("Channel[%d] config: adding ActionTriggerParsed",
                 channelNumber);
  if (auto related = getAndMarkChannelParameter(ch, "related_channel")) {
    if (!related.IsScalar() || related.as<std::string>().empty()) {
      SUPLA_LOG_ERROR("Channel[%d] related_channel must be a channel name",
          channelNumber);
      return false;
    }
  }
  std::optional<uint32_t> temporaryUnlockDuration;
  const auto sensor =
      getAndMarkChannelParameter(ch, "temporary_unlock_sensor");
  const auto edge =
      getAndMarkChannelParameter(ch, "temporary_unlock_sensor_edge");
  uint8_t sensorEdge = SUPLA_AT_SENSOR_EDGE_NONE;
  if ((sensor && (!sensor.IsScalar() || sensor.as<std::string>().empty())) ||
      (edge && !parseUnlockSensorEdge(edge, &sensorEdge)) ||
      (sensor && !edge) ||
      (edge && ((sensorEdge != SUPLA_AT_SENSOR_EDGE_NONE) !=
                static_cast<bool>(sensor)))) {
    SUPLA_LOG_ERROR(
        "Channel[%d] temporary unlock needs a sensor name and edge "
        "rising/falling/both, or edge none without a sensor",
        channelNumber);
    return false;
  }
  if (auto parameter =
          getAndMarkChannelParameter(ch, "temporary_unlock_duration_sec")) {
    int64_t seconds = -1;
    try {
      seconds = parameter.as<int64_t>();
    } catch (const YAML::Exception&) {
      SUPLA_LOG_ERROR(
          "Channel[%d] temporary_unlock_duration_sec must be an integer",
          channelNumber);
      return false;
    }
    if (seconds < 0 || seconds > Supla::Control::ActionTriggerParsed::
                                   MaximumTemporaryUnlockDurationSec) {
      SUPLA_LOG_ERROR(
          "Channel[%d] temporary_unlock_duration_sec must be in 0..64800",
          channelNumber);
      return false;
    }
    temporaryUnlockDuration = static_cast<uint32_t>(seconds);
  }
  if (auto nameParameter = getAndMarkChannelParameter(ch, "name")) {
    auto name = nameParameter.as<std::string>();
    const auto factoryDefaults =
        getAndMarkChannelParameter(ch, "temporary_unlock_factory_defaults");
    const bool useFactoryDefaults =
        factoryDefaults && factoryDefaults.as<bool>();
    if (useFactoryDefaults && !temporaryUnlockDuration.has_value() && !edge) {
      SUPLA_LOG_ERROR(
          "Channel[%d] factory defaults require a temporary unlock setting",
          channelNumber);
      return false;
    }
    auto at = new Supla::Control::ActionTriggerParsed(name);
    if (useFactoryDefaults) {
      at->useFactoryTemporaryUnlockDefaults();
    }
    if (temporaryUnlockDuration.has_value()) {
      at->setTemporaryUnlockDurationSec(*temporaryUnlockDuration);
    }
    return addCommonParameters(ch, at);
  } else {
    SUPLA_LOG_ERROR("Channel[%d] config: mandatory \"name\" parameter missing",
                    channelNumber);
    return false;
  }
}

bool Supla::LinuxYamlConfig::resolveActionTriggerRelatedChannels() {
  std::vector<std::pair<Supla::Control::ActionTrigger*, Supla::Channel*>> links;
  struct UnlockLink {
    Supla::Control::ActionTriggerParsed* at;
    uint8_t channel;
    uint8_t edge;
  };
  std::vector<UnlockLink> unlockLinks;
  for (const auto& entry : config["channels"]) {
    if (entry["type"].as<std::string>() != "ActionTriggerParsed" ||
        (!entry["related_channel"] && !entry["temporary_unlock_sensor_edge"])) {
      continue;
    }
    const auto sourceName = entry["name"].as<std::string>();
    auto source = channelNames.find(sourceName);
    if (source == channelNames.end() || source->second < 0) {
      SUPLA_LOG_ERROR("AT: unknown or ambiguous trigger name \"%s\"",
          sourceName.c_str());
      return false;
    }
    auto element = Supla::Element::getElementByChannelNumber(source->second);
    auto at = dynamic_cast<Supla::Control::ActionTriggerParsed*>(element);
    if (!at) {
      SUPLA_LOG_ERROR("AT \"%s\": channel is not an ActionTriggerParsed",
          sourceName.c_str());
      return false;
    }
    auto resolve = [&](const char* parameter) -> Supla::Channel* {
      const auto targetName = entry[parameter].as<std::string>();
      const auto target = channelNames.find(targetName);
      if (target == channelNames.end() || target->second < 0) {
        SUPLA_LOG_ERROR("AT \"%s\": unknown or ambiguous %s \"%s\"",
            sourceName.c_str(), parameter, targetName.c_str());
        return nullptr;
      }
      auto channel = Supla::Channel::GetByChannelNumber(target->second);
      if (!channel || target->second >= 255 ||
          source->second == target->second) {
        SUPLA_LOG_ERROR("AT \"%s\": invalid %s \"%s\"",
            sourceName.c_str(),
            strcmp(parameter, "related_channel") == 0
                ? "related channel" : parameter,
            targetName.c_str());
        return nullptr;
      }
      return channel;
    };
    if (entry["related_channel"]) {
      auto channel = resolve("related_channel");
      if (!channel) return false;
      links.emplace_back(at, channel);
    }
    if (entry["temporary_unlock_sensor_edge"]) {
      uint8_t sensorEdge = SUPLA_AT_SENSOR_EDGE_NONE;
      if (!parseUnlockSensorEdge(entry["temporary_unlock_sensor_edge"],
                                 &sensorEdge)) return false;
      uint8_t sensorNumber = 255;
      if (sensorEdge != SUPLA_AT_SENSOR_EDGE_NONE) {
        auto channel = resolve("temporary_unlock_sensor");
        if (!channel || channel->getChannelType() !=
                            SUPLA_CHANNELTYPE_BINARYSENSOR) {
          SUPLA_LOG_ERROR("AT \"%s\": temporary_unlock_sensor must be binary",
                          sourceName.c_str());
          return false;
        }
        sensorNumber = channel->getChannelNumber();
      }
      unlockLinks.push_back({at, sensorNumber, sensorEdge});
    }
  }
  // Validate every reference before applying any relationship.
  for (const auto& link : links) {
    link.first->setRelatedChannel(link.second);
  }
  for (const auto& link : unlockLinks) {
    link.at->setTemporaryUnlockSensor(link.channel, link.edge);
  }
  return true;
}

bool Supla::LinuxYamlConfig::addWeightParsed(const YAML::Node& ch,
                                             int channelNumber,
                                             Supla::Parser::Parser* parser) {
  SUPLA_LOG_INFO("Channel[%d] config: adding WeightParsed", channelNumber);
  auto weight = new Supla::Sensor::WeightParsed(parser);
  if (auto weightParameter =
          getAndMarkChannelParameter(ch, Supla::Parser::Weight)) {
    if (parser->isBasedOnIndex()) {
      int index = weightParameter.as<int>();
      weight->setMapping(Supla::Parser::Weight, index);
    } else {
      std::string key = weightParameter.as<std::string>();
      weight->setMapping(Supla::Parser::Weight, key);
    }
  } else {
    SUPLA_LOG_ERROR("Channel[%d] config: missing \"%s\" parameter",
                    channelNumber,
                    Supla::Parser::Weight);
    return false;
  }
  if (auto multiplierParameter =
          getAndMarkChannelParameter(ch, Supla::Multiplier)) {
    double multiplier = multiplierParameter.as<double>();
    weight->setMultiplier(Supla::Parser::Weight, multiplier);
  }

  return addCommonParametersParsed(ch, weight, parser);
}

bool Supla::LinuxYamlConfig::addContainerParsed(const YAML::Node& ch,
                                                int channelNumber,
                                                Supla::Parser::Parser* parser) {
  SUPLA_LOG_INFO("Channel[%d] config: adding ContainerParsed", channelNumber);
  auto container = new Supla::Sensor::ContainerParsed(parser);
  if (auto levelParameter =
          getAndMarkChannelParameter(ch, Supla::Parser::Level)) {
    if (parser->isBasedOnIndex()) {
      int index = levelParameter.as<int>();
      container->setMapping(Supla::Parser::Level, index);
    } else {
      std::string key = levelParameter.as<std::string>();
      container->setMapping(Supla::Parser::Level, key);
    }
    container->setInternalLevelReporting(true);
    if (auto multiplierParameter =
            getAndMarkChannelParameter(ch, Supla::Multiplier)) {
      double multiplier = multiplierParameter.as<double>();
      container->setMultiplier(Supla::Parser::Level, multiplier);
    }
  }
  return addCommonParametersParsed(ch, container, parser);
}

bool Supla::LinuxYamlConfig::addCustomChannel(const YAML::Node& ch,
                                              int channelNumber,
                                              Supla::Parser::Parser* parser) {
  SUPLA_LOG_INFO("Channel[%d] config: adding CustomChannel", channelNumber);
  auto custom = new Supla::CustomChannel(parser);
  if (auto channelTypeParameter =
          getAndMarkChannelParameter(ch, Supla::ChannelType)) {
    uint32_t type = channelTypeParameter.as<uint32_t>();
    custom->setChannelType(type);
  } else {
    SUPLA_LOG_ERROR("Channel[%d] config: missing \"%s\" parameter",
                    channelNumber,
                    Supla::ChannelType);
    return false;
  }

  if (auto valueParameter = getAndMarkChannelParameter(ch, Supla::Value)) {
    custom->setValue(valueParameter.as<std::string>());
  }

  return addCommonParametersParsed(ch, custom, parser);
}

bool Supla::LinuxYamlConfig::addDistanceParsed(const YAML::Node& ch,
                                               int channelNumber,
                                               Supla::Parser::Parser* parser) {
  SUPLA_LOG_INFO("Channel[%d] config: adding DistanceParsed", channelNumber);
  auto distance = new Supla::Sensor::DistanceParsed(parser);
  if (auto distanceParameter =
          getAndMarkChannelParameter(ch, Supla::Parser::Distance)) {
    if (parser->isBasedOnIndex()) {
      int index = distanceParameter.as<int>();
      distance->setMapping(Supla::Parser::Distance, index);
    } else {
      std::string key = distanceParameter.as<std::string>();
      distance->setMapping(Supla::Parser::Distance, key);
    }
  } else {
    SUPLA_LOG_ERROR("Channel[%d] config: missing \"%s\" parameter",
                    channelNumber,
                    Supla::Parser::Distance);
    return false;
  }
  if (auto multiplierParameter =
          getAndMarkChannelParameter(ch, Supla::Multiplier)) {
    double multiplier = multiplierParameter.as<double>();
    distance->setMultiplier(Supla::Parser::Distance, multiplier);
  }

  return addCommonParametersParsed(ch, distance, parser);
}

bool Supla::LinuxYamlConfig::addCommonParametersParsed(
    const YAML::Node& ch,
    Supla::Sensor::SensorParsedBase* sensor,
    Supla::Parser::Parser* parser) {
  bool channelStateInfoAdded = false;
  if (ch[Supla::Sensor::BatteryLevel]) {
    if (parser == nullptr) {
      SUPLA_LOG_ERROR(
          "Channel config: missing \"parser\" parameter for battery_level");
      return false;
    }
    channelStateInfoAdded = true;
    auto batteryLevelParameter =
        getAndMarkChannelParameter(ch, Supla::Sensor::BatteryLevel);
    if (parser->isBasedOnIndex()) {
      int index = batteryLevelParameter.as<int>();
      sensor->setMapping(Supla::Sensor::BatteryLevel, index);
    } else {
      std::string key = batteryLevelParameter.as<std::string>();
      sensor->setMapping(Supla::Sensor::BatteryLevel, key);
    }
  }
  if (auto multiplierParameter = getAndMarkChannelParameter(
          ch, Supla::Sensor::MultiplierBatteryLevel)) {
    double multiplier = multiplierParameter.as<double>();
    sensor->setMultiplier(Supla::Sensor::BatteryLevel, multiplier);
  }
  if (auto applyToWholeDeviceParameter = getAndMarkChannelParameter(
          ch, Supla::Sensor::BatteryLevelAppliesToWholeDevice)) {
    sensor->setBatteryLevelAppliesToWholeDevice(
        applyToWholeDeviceParameter.as<bool>());
  }

  for (const char *parameter : {Supla::Sensor::WifiRSSI,
                                Supla::Sensor::WifiSignalStrength,
                                Supla::Sensor::BridgeNodeSignalStrength,
                                Supla::Sensor::SwitchCycleCount}) {
    if (auto field = getAndMarkChannelParameter(ch, parameter)) {
      if (!validateParserField(parser, field, parameter)) {
        return false;
      }
      if (parser->isBasedOnIndex()) {
        sensor->setMapping(parameter, field.as<int>());
      } else {
        sensor->setMapping(parameter, field.Scalar());
      }
    }
  }
  if (ch[Supla::Sensor::BridgeNodeSignalStrength]) {
    channelStateInfoAdded = true;
  }

  if (ch[Supla::Sensor::BatteryPowered]) {
    if (parser == nullptr) {
      SUPLA_LOG_ERROR(
          "Channel config: missing \"parser\" parameter for battery_powered");
      return false;
    }
    channelStateInfoAdded = true;
    auto batteryPoweredParameter =
        getAndMarkChannelParameter(ch, Supla::Sensor::BatteryPowered);
    if (parser->isBasedOnIndex()) {
      int index = batteryPoweredParameter.as<int>();
      sensor->setMapping(Supla::Sensor::BatteryPowered, index);
    } else {
      std::string key = batteryPoweredParameter.as<std::string>();
      sensor->setMapping(Supla::Sensor::BatteryPowered, key);
    }
  }
  if (ch[Supla::Sensor::BatteryState]) {
    if (parser == nullptr) {
      SUPLA_LOG_ERROR(
          "Channel config: missing \"parser\" parameter for battery_state");
      return false;
    }
    channelStateInfoAdded = true;
    auto batteryStateParameter =
        getAndMarkChannelParameter(ch, Supla::Sensor::BatteryState);
    if (parser->isBasedOnIndex()) {
      int index = batteryStateParameter.as<int>();
      sensor->setMapping(Supla::Sensor::BatteryState, index);
    } else {
      std::string key = batteryStateParameter.as<std::string>();
      sensor->setMapping(Supla::Sensor::BatteryState, key);
    }
  }
  if (auto applyToWholeDeviceParameter = getAndMarkChannelParameter(
          ch, Supla::Sensor::BatteryStateAppliesToWholeDevice)) {
    sensor->setBatteryStateAppliesToWholeDevice(
        applyToWholeDeviceParameter.as<bool>());
  }
  if (auto forceBatteryPoweredParameter =
          getAndMarkChannelParameter(ch, Supla::Sensor::ForceBatteryPowered)) {
    auto forceBatteryPowered = forceBatteryPoweredParameter.as<bool>();
    if (forceBatteryPowered) {
      channelStateInfoAdded = true;
    }
    sensor->setForceBatteryPowered(forceBatteryPowered);
  }
  if (auto initialCaptionParameter =
          getAndMarkChannelParameter(ch, Supla::InitialCaption)) {
    sensor->setInitialCaption(
        initialCaptionParameter.as<std::string>().c_str());
  }
  if (auto channelNumberParameter =
          getAndMarkChannelParameter(ch, "channel_number")) {  // optional
    int channelNumber = channelNumberParameter.as<int>();
    if (channelNumber < 0 || channelNumber >= SUPLA_CHANNELMAXCOUNT) {
      SUPLA_LOG_ERROR(
          "Channel config: channel_number has to be in range 0..%d",
          SUPLA_CHANNELMAXCOUNT - 1);
      return false;
    }
    auto ch = sensor->getChannel();
    if (ch) {
      if (ch->getChannelNumber() != channelNumber &&
          !Supla::RegisterDevice::isChannelNumberFree(channelNumber)) {
        SUPLA_LOG_ERROR("Channel config: channel_number %d is already in use",
                        channelNumber);
        return false;
      }
      if (!ch->setChannelNumber(channelNumber)) {
        SUPLA_LOG_ERROR("Failed to set channel number: %d", channelNumber);
        return false;
      }
    }
  }
  if (auto iconIdParameter =
          getAndMarkChannelParameter(ch, "icon_id")) {  // optional
    int iconId = iconIdParameter.as<int>();
    if (iconId < 0 || iconId > 255) {
      SUPLA_LOG_ERROR(
          "Channel config: icon_id has to be in range 0..255");
      return false;
    }
    auto ch = sensor->getChannel();
    if (ch) {
      ch->setDefaultIcon(static_cast<uint8_t>(iconId));
    }
  }
  if (channelStateInfoAdded) {
    sensor->updateParsedChannelInfo();
  }
  if (!addWeeklyScheduleParameter(ch, dynamic_cast<Supla::Element*>(sensor))) {
    return false;
  }
  auto element = dynamic_cast<Supla::Element*>(sensor);
  if (!addDefaultFunctionNumber(ch, element)) {
    return false;
  }
  registerChannelName(ch, element);
  return addAvailability(ch, element);
}

bool Supla::LinuxYamlConfig::addCommonParameters(const YAML::Node& ch,
                                                 Supla::Element* element) {
  if (!addWeeklyScheduleParameter(ch, element)) {
    return false;
  }
  if (auto initialCaptionParameter =
          getAndMarkChannelParameter(ch, Supla::InitialCaption)) {
    element->setInitialCaption(
        initialCaptionParameter.as<std::string>().c_str());
  }
  if (auto channelNumberParameter =
          getAndMarkChannelParameter(ch, "channel_number")) {  // optional
    int channelNumber = channelNumberParameter.as<int>();
    if (channelNumber < 0 || channelNumber >= SUPLA_CHANNELMAXCOUNT) {
      SUPLA_LOG_ERROR(
          "Channel config: channel_number has to be in range 0..%d",
          SUPLA_CHANNELMAXCOUNT - 1);
      return false;
    }
    auto ch = element->getChannel();
    if (ch) {
      if (ch->getChannelNumber() != channelNumber &&
          !Supla::RegisterDevice::isChannelNumberFree(channelNumber)) {
        SUPLA_LOG_ERROR("Channel config: channel_number %d is already in use",
                        channelNumber);
        return false;
      }
      if (!ch->setChannelNumber(channelNumber)) {
        SUPLA_LOG_ERROR("Failed to set channel number: %d", channelNumber);
        return false;
      }
    }
  }
  if (auto iconIdParameter =
          getAndMarkChannelParameter(ch, "icon_id")) {  // optional
    int iconId = iconIdParameter.as<int>();
    if (iconId < 0 || iconId > 255) {
      SUPLA_LOG_ERROR(
          "Channel config: icon_id has to be in range 0..255");
      return false;
    }
    auto ch = element->getChannel();
    if (ch) {
      ch->setDefaultIcon(static_cast<uint8_t>(iconId));
    }
  }
  if (!addDefaultFunctionNumber(ch, element)) {
    return false;
  }
  registerChannelName(ch, element);
  return addAvailability(ch, element);
}

bool Supla::LinuxYamlConfig::addAvailability(const YAML::Node& ch,
                                             Supla::Element *element) {
  const auto parameter = getAndMarkChannelParameter(ch, "availability");
  if (!parameter) {
    return true;
  }
  if (!element || !element->getChannel()) {
    SUPLA_LOG_ERROR("Config: availability requires an element with a channel");
    return false;
  }

  auto *parser = currentChannelParser;
  std::string key;
  if (parameter.IsMap()) {
    const auto parserName = parameter["parser"];
    if (!parserName.IsScalar() || !parameter["field"] ||
        parameter.size() != 2) {
      SUPLA_LOG_ERROR("Config: availability requires parser and field");
      return false;
    }
    parser = findParser(parserName.as<std::string>());
    if (!addParserField(parser, parameter["field"], "availability", &key)) {
      return false;
    }
  } else if (!addParserField(parser, parameter, "availability", &key)) {
    return false;
  }

  channelAvailability.push_back({
      element, parser, std::move(key),
      dynamic_cast<Supla::Sensor::SensorParsedBase *>(element)});
  return true;
}

void Supla::LinuxYamlConfig::iterateChannelAvailability() {
  for (auto &entry : channelAvailability) {
    int code = SUPLA_CHANNEL_OFFLINE_FLAG_OFFLINE;
    if (entry.parser->isSourceConnected()) {
      entry.parser->refreshParserSource();
      const auto revision = entry.parser->getRefreshRevision();
      if (entry.readRevision != revision) {
        const auto raw = entry.parser->getNumberOrText(entry.key);
        entry.parsedCode = raw ? availabilityCode(*raw) : -1;
        entry.readRevision = revision;
      }
      code = entry.parsedCode;
    }

    auto *primary = entry.element->getChannel();
    if (!primary) {
      continue;
    }
    auto *secondary = entry.element->getSecondaryChannel();
    if (code >= 0) {
      if (!entry.overridden) {
        entry.primaryState = primary->getOfflineFlag();
        if (secondary) {
          entry.secondaryState = secondary->getOfflineFlag();
        }
        if (entry.sensor) {
          entry.sensor->setAvailabilityOverrideActive(true);
        }
        entry.overridden = true;
      }
      applyAvailability(primary, code);
      applyAvailability(secondary, code);
    } else if (entry.overridden) {
      entry.overridden = false;
      const auto deferred = entry.sensor
          ? entry.sensor->setAvailabilityOverrideActive(false) : std::nullopt;
      if (deferred) {
        entry.sensor->setChannelStateOnline(*deferred);
      } else {
        applyAvailability(primary, entry.primaryState);
        applyAvailability(secondary, entry.secondaryState);
      }
    }
  }
}

void Supla::LinuxYamlConfig::registerChannelName(const YAML::Node& ch,
                                                Supla::Element* element) {
  if (auto name = getAndMarkChannelParameter(ch, "name")) {
    auto channel = element ? element->getChannel() : nullptr;
    if (channel) {
      // Record the final channel number, including explicit numbering and
      // channels created by elements with more than one channel.
      auto result = channelNames.emplace(name.as<std::string>(),
          channel->getChannelNumber());
      if (!result.second &&
          result.first->second != channel->getChannelNumber()) {
        result.first->second = -1;  // Ambiguous name; reject references to it.
      }
    }
  }
}

bool Supla::LinuxYamlConfig::addWeeklyScheduleParameter(
    const YAML::Node& ch, Supla::Element* element) {
  auto parameter = getAndMarkChannelParameter(ch, "weekly_schedule");
  if (!parameter) {
    return true;
  }

  const bool available = parameter.as<bool>();
  if (auto relay = dynamic_cast<Supla::Control::Relay*>(element)) {
    relay->setWeeklyScheduleAvailable(available);
    return true;
  }
  if (auto actionTrigger =
          dynamic_cast<Supla::Control::ActionTrigger*>(element)) {
    actionTrigger->setWeeklyScheduleAvailable(available);
    return true;
  }

  SUPLA_LOG_ERROR(
      "Channel config: weekly_schedule is supported only for Relay and "
      "ActionTrigger channels");
  return false;
}

bool Supla::LinuxYamlConfig::addDefaultFunctionNumber(
    const YAML::Node& ch, Supla::Element* element) {
  if (auto parameter =
          getAndMarkChannelParameter(ch, Supla::DefaultFunctionNumber)) {
    if (element == nullptr || element->getChannel() == nullptr) {
      SUPLA_LOG_ERROR(
          "Channel config: default_function_number requires a channel");
      return false;
    }
    int32_t functionNumber = parameter.as<int32_t>();
    element->setRuntimeFunction(functionNumber);
  }
  return true;
}

bool Supla::LinuxYamlConfig::addRelayDefaultFunction(
    const YAML::Node& ch, Supla::Control::Relay* relay) {
  auto parameter = getAndMarkChannelParameter(ch, Supla::DefaultFunction);
  if (!parameter) {
    return true;
  }

  struct RelayFunction {
    const char* name;
    uint32_t function;
  };
  static constexpr RelayFunction relayFunctions[] = {
      {"gateway_lock", SUPLA_CHANNELFNC_CONTROLLINGTHEGATEWAYLOCK},
      {"gate", SUPLA_CHANNELFNC_CONTROLLINGTHEGATE},
      {"garage_door", SUPLA_CHANNELFNC_CONTROLLINGTHEGARAGEDOOR},
      {"door_lock", SUPLA_CHANNELFNC_CONTROLLINGTHEDOORLOCK},
      {"power_switch", SUPLA_CHANNELFNC_POWERSWITCH},
      {"light_switch", SUPLA_CHANNELFNC_LIGHTSWITCH},
      {"staircase_timer", SUPLA_CHANNELFNC_STAIRCASETIMER},
  };

  std::string function = parameter.as<std::string>();
  for (const auto& item : relayFunctions) {
    if (function == item.name) {
      relay->setRuntimeFunction(item.function);
      return true;
    }
  }

  SUPLA_LOG_ERROR("Channel[%d] config: unknown relay default function \"%s\"",
                  relay->getChannelNumber(),
                  function.c_str());
  return false;
}

std::variant<int, bool, std::string> Supla::LinuxYamlConfig::parseStateValue(
    const YAML::Node& node) {
  if (node.Type() == YAML::NodeType::Scalar) {
    try {
      return node.as<int>();
    } catch (...) {
      std::string strVal = node.Scalar();
      if (strVal == "true" || strVal == "false")
        return node.as<bool>();
      else
        return strVal;
    }
  }
  return 0;
}
