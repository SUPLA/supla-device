// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef ARDUINO_ARCH_AVR

#include "mqtt.h"

#include <SuplaDevice.h>
#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <supla/auto_lock.h>
#include <supla/channel.h>
#include <supla/device/register_device.h>
#include <supla/element.h>
#include <supla/log_wrapper.h>
#include <supla/mutex.h>
#include <supla/network/network.h>
#include <supla/protocol/mqtt_topic.h>
#include <supla/protocol/mqtt_handler_registry.h>
#include <supla/storage/config.h>
#include <supla/time.h>
#include <supla/tools.h>

namespace Supla {
namespace Protocol {

// Weak references bind to bridges in the channel-owning SDK objects.
void RegisterImpulseCounterMqttIfLinked() __attribute__((weak));
void RegisterLightingMqttIfLinked() __attribute__((weak));
void RegisterHvacMqttIfLinked() __attribute__((weak));
void RegisterRelayMqttIfLinked() __attribute__((weak));
void RegisterRollerShutterMqttIfLinked() __attribute__((weak));
void RegisterBinarySensorMqttIfLinked() __attribute__((weak));
void RegisterThermometerMqttIfLinked() __attribute__((weak));
void RegisterThermoHygroMqttIfLinked() __attribute__((weak));
void RegisterSolarEdgeThermometerMqttIfLinked() __attribute__((weak));
void RegisterActionTriggerMqttIfLinked() __attribute__((weak));
void RegisterElectricityMeterMqttIfLinked() __attribute__((weak));

}  // namespace Protocol
}  // namespace Supla

using Supla::Protocol::Mqtt;

bool Mqtt::parsePercentage(const char *payload, int *percentage) {
  if (payload == nullptr || percentage == nullptr || payload[0] == 0) {
    return false;
  }
  int result = 0;
  for (const char *current = payload; *current != 0; current++) {
    if (*current < '0' || *current > '9') {
      return false;
    }
    result = result * 10 + (*current - '0');
    if (result > 100) {
      return false;
    }
  }
  *percentage = result;
  return true;
}

Supla::Protocol::Mqtt::Mqtt(SuplaDeviceClass *sdc)
    : Supla::Protocol::ProtocolLayer(sdc) {
}

Supla::Protocol::Mqtt::~Mqtt() {
  if (prefix) {
    delete[] prefix;
    prefix = nullptr;
    prefixLen = 0;
  }
}

bool Supla::Protocol::Mqtt::isMqtt() const {
  return true;
}

const char *Supla::Protocol::Mqtt::getPrefix() const {
  return prefix;
}

const char *Supla::Protocol::Mqtt::getHostname() const {
  return hostname;
}

Supla::Protocol::MqttChannelHandler *Supla::Protocol::Mqtt::findChannelHandler(
    int channelType) const {
  return MqttHandlerRegistry::instance().findHandler(channelType);
}

bool Supla::Protocol::Mqtt::onLoadConfig() {
  // MQTT protocol specific config
  auto cfg = Supla::Storage::ConfigInstance();

  if (cfg == nullptr) {
    return false;
  }

  bool configComplete = true;

  if (cfg->isMqttCommProtocolEnabled()) {
    enabled = true;
    if (!cfg->getMqttServer(server) || strlen(server) <= 0) {
      SUPLA_LOG_INFO("Config incomplete: missing MQTT server");
      configComplete = false;
    } else {
      configEmpty = false;
    }

    useTls = cfg->isMqttTlsEnabled();
    port = cfg->getMqttServerPort();
    retainCfg = cfg->isMqttRetainEnabled();
    qosCfg = cfg->getMqttQos();
    useAuth = cfg->isMqttAuthEnabled();

    if (useAuth) {
      if (!cfg->getMqttUser(user) || strlen(user) <= 0) {
        SUPLA_LOG_INFO("Config incomplete: missing MQTT username");
        configComplete = false;
      } else {
        configEmpty = false;
      }
      if (!cfg->getMqttPassword(password) || strlen(password) <= 0) {
        SUPLA_LOG_INFO("Config incomplete: missing MQTT password");
        configComplete = false;
      }
    }
  } else {
    enabled = false;
  }

  SUPLA_LOG_DEBUG(
      "MQTT: Protocol %s, broker \"%s\", port %d, TLS %s, retain %s, QoS %d, "
      "auth %s, "
      "user %s, password %s",
      enabled ? "enabled" : "disabled",
      server,
      port,
      useTls ? "enabled" : "disabled",
      retainCfg ? "enabled" : "disabled",
      qosCfg,
      useAuth ? "enabled" : "disabled",
      strlen(user) > 0 ? "SET" : "NOT SET",
      strlen(password) > 0 ? "SET" : "NOT SET");

  return configComplete;
}

bool Supla::Protocol::Mqtt::verifyConfig() {
  auto cfg = Supla::Storage::ConfigInstance();

  if (cfg && !cfg->isMqttCommProtocolEnabled()) {
    // skip verification of Mqtt protocol if it is disabled
    return true;
  }

  if (strlen(server) <= 0) {
    sdc->status(STATUS_UNKNOWN_SERVER_ADDRESS,
                F("MQTT: Missing server address"));
    if (sdc->getDeviceMode() != Supla::DEVICE_MODE_CONFIG) {
      return false;
    }
  }

  if (useAuth) {
    if (strlen(user) <= 0) {
      sdc->status(STATUS_MISSING_CREDENTIALS, F("MQTT: Missing username"));
      if (sdc->getDeviceMode() != Supla::DEVICE_MODE_CONFIG) {
        return false;
      }
    }
    if (strlen(password) <= 0) {
      sdc->status(STATUS_MISSING_CREDENTIALS, F("MQTT: Missing password"));
      if (sdc->getDeviceMode() != Supla::DEVICE_MODE_CONFIG) {
        return false;
      }
    }
  }
  return true;
}

bool Supla::Protocol::Mqtt::isNetworkRestartRequested() {
  return false;
}

uint32_t Supla::Protocol::Mqtt::getConnectionFailTime() {
  return 0;
}

// By default MQTT protocol is enabled.
// It can be disabled if we have config class instance and when it is
// disabled there.
bool Supla::Protocol::Mqtt::isEnabled() {
  return enabled;
}

bool Supla::Protocol::Mqtt::isConnectionError() {
  return error;
}

bool Supla::Protocol::Mqtt::isConnecting() {
  return connecting;
}

void Supla::Protocol::Mqtt::generateClientId(
    char result[MQTT_CLIENTID_MAX_SIZE]) {
  memset(result, 0, MQTT_CLIENTID_MAX_SIZE);

  const char *guid = Supla::RegisterDevice::getGUID();
  // GUID is truncated here, because of client_id parameter limitation
  snprintf(result,
           MQTT_CLIENTID_MAX_SIZE,
           "SUPLA-%02X%02X%02X%02X%02X%02X%02X%02X",
           static_cast<unsigned char>(guid[0]),
           static_cast<unsigned char>(guid[1]),
           static_cast<unsigned char>(guid[2]),
           static_cast<unsigned char>(guid[3]),
           static_cast<unsigned char>(guid[4]),
           static_cast<unsigned char>(guid[5]),
           static_cast<unsigned char>(guid[6]),
           static_cast<unsigned char>(guid[7]));
}

void Supla::Protocol::Mqtt::onInit() {
  if (!enabled) {
    return;
  }

  if (RegisterImpulseCounterMqttIfLinked) {
    RegisterImpulseCounterMqttIfLinked();
  }
  if (RegisterLightingMqttIfLinked) {
    RegisterLightingMqttIfLinked();
  }
  if (RegisterHvacMqttIfLinked) {
    RegisterHvacMqttIfLinked();
  }
  if (RegisterRelayMqttIfLinked) {
    RegisterRelayMqttIfLinked();
  }
  if (RegisterRollerShutterMqttIfLinked) {
    RegisterRollerShutterMqttIfLinked();
  }
  if (RegisterBinarySensorMqttIfLinked) {
    RegisterBinarySensorMqttIfLinked();
  }
  if (RegisterThermometerMqttIfLinked) {
    RegisterThermometerMqttIfLinked();
  }
  if (RegisterThermoHygroMqttIfLinked) {
    RegisterThermoHygroMqttIfLinked();
  }
  if (RegisterSolarEdgeThermometerMqttIfLinked) {
    RegisterSolarEdgeThermometerMqttIfLinked();
  }
  if (RegisterActionTriggerMqttIfLinked) {
    RegisterActionTriggerMqttIfLinked();
  }
  if (RegisterElectricityMeterMqttIfLinked) {
    RegisterElectricityMeterMqttIfLinked();
  }

  auto cfg = Supla::Storage::ConfigInstance();

  char customPrefix[49] = {};
  if (cfg != nullptr) {
    cfg->getMqttPrefix(customPrefix);
  }
  int customPrefixLength = strnlen(customPrefix, 48);
  if (customPrefixLength > 0) {
    customPrefixLength++;  // add one char for '/'
  }
  const int mqttMacSuffixSize = 3;
  sdc->generateHostname(hostname, mqttMacSuffixSize);
  // MQTT hostname is generated based on first network interface
  auto net = Network::FirstInstance();
  if (net) {
    net->generateHostname(hostname, mqttMacSuffixSize, hostname);
  }
  for (int i = 0; i < 32; i++) {
    hostname[i] = static_cast<char>(tolower(hostname[i]));
  }
  int hostnameLength = strlen(hostname);
  char suplaTopic[] = "supla/devices/";
  int length = customPrefixLength + hostnameLength + strlen(suplaTopic) + 1;
  if (prefix) {
    delete[] prefix;
    prefix = nullptr;
    prefixLen = 0;
  }
  prefix = new char[length];
  prefixLen = length - 1;
  if (prefix) {
    snprintf(prefix,
             length,
             "%s%s%s%s",
             customPrefix,
             customPrefixLength > 0 ? "/" : "",
             suplaTopic,
             hostname);
    SUPLA_LOG_DEBUG("Mqtt: generated prefix (%d) \"%s\"", prefixLen, prefix);
  } else {
    SUPLA_LOG_ERROR("Mqtt: failed to generate prefix");
  }

  // channel numbers may have gaps, so use the highest number instead of count
  channelsCount = Supla::RegisterDevice::getMaxChannelNumberUsed() + 1;
}

void Supla::Protocol::Mqtt::publishDeviceStatus(bool onRegistration) {
  buttonNumber = 0;
  TDSC_ChannelState channelState = {};

  if (onRegistration) {
    resetChannelAvailabilityCache();
  }

  // TODO(klew): esp-idf MQTT currently doesn't provide interface to obtain
  // connection source IP address. Fix it later
  // For now we fill it with IP address of any network
  for (auto network = Supla::Network::FirstInstance();
       network && channelState.IPv4 == 0;
       network = Supla::Network::NextInstance(network)) {
    network->fillStateData(&channelState);
  }

  if (onRegistration) {
    publishBool("state/connected", true, -1, 1);
    uint8_t mac[6] = {};
    char macStr[12 + 6] = {};
    if (Supla::Network::GetMainMacAddr(mac)) {
      generateHexString(mac, macStr, 6, ':');
    }

    publish("state/mac", macStr);

    char ipStr[17] = {};
    uint8_t ip[4] = {};
    memcpy(ip, &channelState.IPv4, 4);
    snprintf(ipStr, sizeof(ipStr), "%d.%d.%d.%d", ip[0], ip[1], ip[2], ip[3]);
    publish("state/ip", ipStr);
  }

  publishInt("state/uptime", uptime.getUptime());
  if (!sdc->isSleepingDeviceEnabled()) {
    publishInt("state/connection_uptime", uptime.getConnectionUptime());
  }

  if (channelState.Fields & SUPLA_CHANNELSTATE_FIELD_WIFIRSSI) {
    int8_t rssi = 0;
    memcpy(&rssi, &channelState.WiFiRSSI, 1);
    publishInt("state/rssi", rssi);
  }
  if (channelState.Fields & SUPLA_CHANNELSTATE_FIELD_WIFISIGNALSTRENGTH) {
    publishInt("state/wifi_signal_strength", channelState.WiFiSignalStrength);
  }
}

bool Supla::Protocol::Mqtt::isChannelAvailableForHa(
    const Supla::Channel *channel) const {
  return channel != nullptr && channel->isStateOnline() &&
         !channel->isStateOnlineAndNotAvailable();
}

void Supla::Protocol::Mqtt::resetChannelAvailabilityCache() {
  memset(channelAvailabilityKnownBit,
         0,
         sizeof(channelAvailabilityKnownBit));
  memset(channelAvailabilityValueBit,
         0,
         sizeof(channelAvailabilityValueBit));
  memset(channelOnlineButNotAvailableBit,
         0,
         sizeof(channelOnlineButNotAvailableBit));
}

void Supla::Protocol::Mqtt::publishChannelAvailability(int channelNumber,
                                                        bool force) {
  if (channelNumber < 0 || channelNumber >= SUPLA_CHANNELMAXCOUNT) {
    return;
  }

  auto element = Supla::Element::getElementByChannelNumber(channelNumber);
  if (element == nullptr) {
    return;
  }
  auto channel = element->getChannelByChannelNumber(channelNumber);
  if (channel == nullptr) {
    return;
  }

  const bool available = isChannelAvailableForHa(channel);
  const bool onlineButNotAvailable = channel->isStateOnlineAndNotAvailable();
  const uint8_t mask = 1U << (channelNumber % 8);
  const size_t byte = channelNumber / 8;
  const bool known = channelAvailabilityKnownBit[byte] & mask;
  const bool previousValue = channelAvailabilityValueBit[byte] & mask;
  if (force || !known || previousValue != available) {
    auto topic = MqttTopic("channels") / channelNumber / "state" / "available";
    publishBool(topic.c_str(), available, -1, 1);
    channelAvailabilityKnownBit[byte] |= mask;
    if (available) {
      channelAvailabilityValueBit[byte] |= mask;
    } else {
      channelAvailabilityValueBit[byte] &= ~mask;
    }
  }
  if (onlineButNotAvailable) {
    channelOnlineButNotAvailableBit[byte] |= mask;
  } else {
    channelOnlineButNotAvailableBit[byte] &= ~mask;
  }
}

void Supla::Protocol::Mqtt::publish(const char *topic,
                                    const char *payload,
                                    int qos,
                                    int retain,
                                    bool ignorePrefix) {
  if (prefix == nullptr) {
    SUPLA_LOG_ERROR("Mqtt: publish error, prefix not initialized");
    return;
  }

  bool retainValue = retain == 1 ? true : false;
  if (retain == -1) {
    retainValue = retainCfg;
  }

  if (qos == -1) {
    qos = qosCfg;
  }

  MqttTopic mqttTopic;
  if (!ignorePrefix) {
    mqttTopic.append(prefix);
    mqttTopic = mqttTopic / topic;
  } else {
    mqttTopic.append(topic);
  }

  if (verboseLog) {
    SUPLA_LOG_VERBOSE("MQTT publish(qos: %d, retain: %d): \"%s\" - \"%s\"",
                      qos,
                      retainValue,
                      mqttTopic.c_str(),
                      payload);
  }
  publishImp(mqttTopic.c_str(), payload, qos, retainValue);
}

void Supla::Protocol::Mqtt::publishInt(const char *topic,
                                       int payload,
                                       int qos,
                                       int retain) {
  char buf[100] = {};
  snprintf(buf, sizeof(buf), "%d", payload);
  publish(topic, buf, qos, retain);
}

void Supla::Protocol::Mqtt::publishBool(const char *topic,
                                        bool payload,
                                        int qos,
                                        int retain) {
  char buf[6] = {};
  snprintf(buf, sizeof(buf), "%s", payload ? "true" : "false");
  publish(topic, buf, qos, retain);
}

// payload true -> on
// payload false -> off
void Supla::Protocol::Mqtt::publishOnOff(const char *topic,
                                         bool payload,
                                         int qos,
                                         int retain) {
  char buf[6] = {};
  snprintf(buf, sizeof(buf), "%s", payload ? "ON" : "OFF");
  publish(topic, buf, qos, retain);
}

// For open/closed we send opposite payload to HA, because of different state
// interpretation used.
// payload true -> closed
// payload false -> open
void Supla::Protocol::Mqtt::publishOpenClosed(const char *topic,
                                              bool payload,
                                              int qos,
                                              int retain) {
  char buf[7] = {};
  snprintf(buf, sizeof(buf), "%s", payload ? "closed" : "open");
  publish(topic, buf, qos, retain);
}

void Supla::Protocol::Mqtt::publishDouble(
    const char *topic, double payload, int qos, int retain, int precision) {
  char buf[100] = {};
  snprintf(buf, sizeof(buf), "%.*f", precision, payload);
  publish(topic, buf, qos, retain);
}

void Mqtt::publishColor(const char *topic,
                        uint8_t red,
                        uint8_t green,
                        uint8_t blue,
                        int qos,
                        int retain) {
  char buf[12] = {};
  snprintf(buf, sizeof(buf), "%d,%d,%d", red, green, blue);
  publish(topic, buf, qos, retain);
}

void Supla::Protocol::Mqtt::subscribe(const char *topic, int qos) {
  if (prefix == nullptr) {
    SUPLA_LOG_ERROR("Mqtt: publish error, prefix not initialized");
    return;
  }

  if (qos == -1) {
    qos = qosCfg;
  }

  MqttTopic mqttTopic(prefix);
  mqttTopic = mqttTopic / topic;
  SUPLA_LOG_DEBUG("MQTT subscribe(qos: %d): \"%s\"", qos, mqttTopic.c_str());
  subscribeImp(mqttTopic.c_str(), qos);
}

void Supla::Protocol::Mqtt::unsubscribe(const char *topic) {
  if (prefix == nullptr) {
    SUPLA_LOG_ERROR("Mqtt: unsubscribe error, prefix not initialized");
    return;
  }

  MqttTopic mqttTopic(prefix);
  mqttTopic = mqttTopic / topic;
  SUPLA_LOG_DEBUG("MQTT unsubscribe: \"%s\"", mqttTopic.c_str());
  unsubscribeImp(mqttTopic.c_str());
}

Supla::Channel *Mqtt::getChannel(int number, Supla::Element **owner) const {
  auto element = Supla::Element::getElementByChannelNumber(number);
  if (element == nullptr) {
    SUPLA_LOG_DEBUG("Mqtt: can't find element for channel %d", number);
    return nullptr;
  }
  auto channel = element->getChannelByChannelNumber(number);
  if (channel == nullptr) {
    SUPLA_LOG_DEBUG("Mqtt: failed to load channel object");
    return nullptr;
  }
  if (owner != nullptr) {
    *owner = element;
  }
  return channel;
}

void Supla::Protocol::Mqtt::publishChannelState(int channel) {
  SUPLA_LOG_DEBUG("Mqtt: publish channel %d state", channel);
  if (channel < 0 || static_cast<unsigned int>(channel) >= channelsCount) {
    SUPLA_LOG_WARNING("Mqtt: invalid channel %d for publish", channel);
    return;
  }

  Supla::Element *element = nullptr;
  auto ch = getChannel(channel, &element);
  if (ch == nullptr) {
    return;
  }
  if (!ch->isStateOnline()) {
    return;
  }
  if (ch->isStateOnlineAndNotAvailable()) {
    clearStateForChannel(ch);
    return;
  }

  if (auto handler = findChannelHandler(ch->getChannelType())) {
    handler->mqttPublishChannelState(this, element, ch);
  } else {
    SUPLA_LOG_WARNING(
        "Mqtt: publish channel state: channel type %d not supported",
        ch->getChannelType());
  }
}

void Supla::Protocol::Mqtt::publishExtendedChannelState(int channel) {
  SUPLA_LOG_DEBUG("Mqtt: publish extended channel %d state", channel);
  if (channel < 0 || static_cast<unsigned int>(channel) >= channelsCount) {
    SUPLA_LOG_WARNING("Mqtt: invalid channel %d for publish", channel);
    return;
  }
  auto ch = getChannel(channel);
  if (ch == nullptr) {
    return;
  }
  if (!ch->isStateOnline() || ch->isStateOnlineAndNotAvailable()) {
    return;
  }
  auto extCh = ch->getExtValue();
  if (extCh == nullptr) {
    SUPLA_LOG_DEBUG("Mqtt: failed to load extended channel object");
    return;
  }

  if (auto handler = findChannelHandler(ch->getChannelType())) {
    handler->mqttPublishExtendedChannelState(this, ch);
  } else {
    SUPLA_LOG_WARNING(
        "Mqtt: channel type %d not supported for extended value",
        ch->getChannelType());
  }
}

void Supla::Protocol::Mqtt::subscribeChannel(int channel) {
  SUPLA_LOG_DEBUG("Mqtt: subscribe channel %d", channel);
  if (channel < 0 || static_cast<unsigned int>(channel) >= channelsCount) {
    SUPLA_LOG_WARNING("Mqtt: invalid channel %d for subscribe", channel);
    return;
  }

  auto ch = getChannel(channel);
  if (ch == nullptr) {
    return;
  }
  if (!ch->isStateOnline() || ch->isStateOnlineAndNotAvailable()) {
    return;
  }

  if (auto handler = findChannelHandler(ch->getChannelType())) {
    handler->mqttSubscribeChannel(this, ch);
  } else {
    SUPLA_LOG_WARNING(
        "Mqtt: subscribe: channel type %d not supported",
        ch->getChannelType());
  }
}

void Supla::Protocol::Mqtt::unsubscribeChannel(int channel) {
  SUPLA_LOG_DEBUG("Mqtt: unsubscribe channel %d", channel);
  if (channel < 0 || static_cast<unsigned int>(channel) >= channelsCount) {
    SUPLA_LOG_WARNING("Mqtt: invalid channel %d for unsubscribe", channel);
    return;
  }

  auto ch = getChannel(channel);
  if (ch == nullptr) {
    return;
  }

  if (auto handler = findChannelHandler(ch->getChannelType())) {
    handler->mqttUnsubscribeChannel(this, ch);
  }
}

bool Supla::Protocol::Mqtt::processData(const char *topic,
                                        const char *payload) {
  if (topic == nullptr) {
    return false;
  }

  if (payload == nullptr) {
    return false;
  }

  size_t topicLen = strnlen(topic, MAX_TOPIC_LEN);
  if (topicLen >= MAX_TOPIC_LEN ||
      strnlen(payload, MQTT_MAX_PAYLOAD_LEN) >= MQTT_MAX_PAYLOAD_LEN) {
    SUPLA_LOG_WARNING("Mqtt: ignoring oversized topic or payload");
    return false;
  }

  SUPLA_LOG_DEBUG(
      "Mqtt data received, topic: \"%s\", payload: \"%s\"", topic, payload);

  char channelsString[] = "/channels/";
  size_t channelsStringLen = strlen(channelsString);

  if (topicLen <= prefixLen || strncmp(topic, prefix, prefixLen) != 0) {
    SUPLA_LOG_DEBUG("Mqtt: topic doesn't match device's prefix");
    return false;
  }

  if (topicLen <= prefixLen + channelsStringLen ||
      strncmp(topic + prefixLen, channelsString, channelsStringLen) != 0) {
    SUPLA_LOG_DEBUG("Mqtt: topic doesn't contain channels path");
    return false;
  }

  char topicCopy[MAX_TOPIC_LEN] = {};
  memcpy(topicCopy, topic, topicLen);
  topicCopy[topicLen] = '\0';

  char *savePtr;
  char *part =
      strtok_r(topicCopy + prefixLen + channelsStringLen, "/", &savePtr);
  int channel = -1;
  if (part == nullptr) {
    return false;
  }
  channel = stringToInt(part);
  part = strtok_r(nullptr, "", &savePtr);
  if (part == nullptr) {
    return false;
  }

  Supla::Element *element = nullptr;
  auto ch = getChannel(channel, &element);
  if (ch == nullptr) {
    return false;
  }
  if (!ch->isStateOnline() || ch->isStateOnlineAndNotAvailable()) {
    SUPLA_LOG_DEBUG("Mqtt: channel %d is not available", channel);
    return false;
  }
  if (auto handler = findChannelHandler(ch->getChannelType())) {
    return handler->mqttProcessData(this, part, payload, element, ch);
  }
  SUPLA_LOG_WARNING("Mqtt: processData: channel type %d not supported",
                    ch->getChannelType());
  return true;
}

void Supla::Protocol::Mqtt::publishHADiscovery(int channel) {
  SUPLA_LOG_DEBUG("Mqtt: publish HA discovery for channel %d", channel);
  if (channel < 0 || static_cast<unsigned int>(channel) >= channelsCount) {
    SUPLA_LOG_WARNING("Mqtt: invalid channel %d for publish", channel);
    return;
  }

  Supla::Element *element = nullptr;
  auto ch = getChannel(channel, &element);
  if (ch == nullptr) {
    return;
  }
  if (ch->isStateOnlineAndNotAvailable()) {
    clearHADiscoveryForChannel(ch);
    return;
  }

  if (auto handler = findChannelHandler(ch->getChannelType())) {
    handler->mqttPublishHADiscovery(this, element, ch);
  } else {
    SUPLA_LOG_WARNING(
        "Mqtt: publishHADiscovery: channel type %d not supported",
        ch->getChannelType());
  }
}

void Mqtt::clearHADiscoveryForChannel(Supla::Channel *channel) {
  if (channel != nullptr) {
    if (auto handler = findChannelHandler(channel->getChannelType())) {
      handler->mqttClearHADiscovery(this, channel);
    }
  }
}

void Mqtt::clearStateForChannel(Supla::Channel *channel) {
  if (channel != nullptr) {
    if (auto handler = findChannelHandler(channel->getChannelType())) {
      handler->mqttClearChannelState(this, channel);
    }
  }
}

void Supla::Protocol::Mqtt::generateObjectId(char *result,
                                             int channelNumber,
                                             int subId) {
  uint8_t mac[6] = {};
  if (channelNumber >= SUPLA_CHANNELMAXCOUNT || subId >= 100 ||
      channelNumber < 0 || subId < 0) {
    SUPLA_LOG_DEBUG("Mqtt: invalid channel number");
    return;
  }
  Supla::Network::GetMainMacAddr(mac);
  generateHexString(mac, result, 6);
  for (int i = 0; i < 12; i++) {
    result[i] = static_cast<char>(tolower(result[i]));
  }
  int size = 8;

  snprintf(result + 12, size, "_%d_%d", channelNumber, subId);
}

Supla::Protocol::MqttTopic Supla::Protocol::Mqtt::getHADiscoveryTopic(
    const char *type, char *objectId) {
  MqttTopic topic("homeassistant/");
  topic.append(type);
  topic.append("/supla/");
  topic.append(objectId);
  topic.append("/config");
  return topic;
}

bool Supla::Protocol::Mqtt::isUpdatePending() {
  return Supla::Element::IsAnyUpdatePending();
}

void Supla::Protocol::Mqtt::sendActionTrigger(uint8_t channelNumber,
                                              uint32_t actionId) {
  if (!isRegisteredAndReady()) {
    return;
  }

  if (auto handler = findChannelHandler(SUPLA_CHANNELTYPE_ACTIONTRIGGER)) {
    handler->mqttSendActionTrigger(this, channelNumber, actionId);
  }
}

bool Supla::Protocol::Mqtt::isRegisteredAndReady() {
  return connected;
}

void Supla::Protocol::Mqtt::sendChannelValueChanged(uint8_t channelNumber,
                                                    int8_t *value,
                                                    unsigned char offline,
                                                    uint32_t validityTimeSec) {
  (void)(value);
  (void)(offline);
  (void)(validityTimeSec);
  if (!isRegisteredAndReady()) {
    return;
  }
  if (channelNumber >= SUPLA_CHANNELMAXCOUNT) {
    return;
  }

  auto ch = getChannel(channelNumber);
  if (ch == nullptr) {
    return;
  }

  const uint8_t mask = 1U << (channelNumber % 8);
  const size_t byte = channelNumber / 8;
  const bool wasKnown = channelAvailabilityKnownBit[byte] & mask;
  const bool wasAvailable = channelAvailabilityValueBit[byte] & mask;
  const bool wasOnlineButNotAvailable =
      channelOnlineButNotAvailableBit[byte] & mask;
  const bool available = isChannelAvailableForHa(ch);
  const bool onlineButNotAvailable = ch->isStateOnlineAndNotAvailable();
  const bool availabilityChanged = !wasKnown || wasAvailable != available;
  publishChannelAvailability(channelNumber);

  if (onlineButNotAvailable) {
    if (!wasKnown || !wasOnlineButNotAvailable) {
      clearHADiscoveryForChannel(ch);
      unsubscribeChannel(channelNumber);
    }
    clearStateForChannel(ch);
    return;
  }
  if (!ch->isStateOnline()) {
    return;
  }

  if (availabilityChanged) {
    publishHADiscovery(channelNumber);
    subscribeChannel(channelNumber);
  }
  publishChannelState(channelNumber);
}

void Supla::Protocol::Mqtt::sendExtendedChannelValueChanged(
    uint8_t channelNumber, TSuplaChannelExtendedValue *value) {
  (void)(value);
  if (!isRegisteredAndReady()) {
    return;
  }

  publishExtendedChannelState(channelNumber);
}

void Mqtt::notifyChannelFunctionChange(const Supla::Channel &channel) {
  if (prefix != nullptr) {
    auto handler = findChannelHandler(channel.getChannelType());
    if (handler != nullptr && handler->mqttRefreshOnFunctionChange()) {
      notifyConfigChange(channel.getChannelNumber());
    }
  }
}

void Mqtt::notifyConfigChange(int channelNumber) {
  if (channelNumber >= 0 && channelNumber < SUPLA_CHANNELMAXCOUNT) {
    configChangedBit[channelNumber / 8] |= (1U << (channelNumber % 8));
  }
}
void Mqtt::publishChannelSetup(int channelNumber) {
  if (channelNumber < 0 ||
      static_cast<unsigned int>(channelNumber) >= channelsCount) {
    return;
  }
  auto channel = getChannel(channelNumber);
  if (channel == nullptr) {
    configChangedBit[channelNumber / 8] &= ~(1U << (channelNumber % 8));
    return;
  }
  publishChannelAvailability(channelNumber, true);
  const bool unavailable = channel->isStateOnlineAndNotAvailable();
  if (!unavailable) {
    if (auto handler = findChannelHandler(channel->getChannelType())) {
      handler->mqttReconcileChannel(this, channel);
    }
  }
  publishHADiscovery(channelNumber);
  if (unavailable) {
    unsubscribeChannel(channelNumber);
  } else {
    subscribeChannel(channelNumber);
  }
  publishChannelState(channelNumber);
  configChangedBit[channelNumber / 8] &= ~(1U << (channelNumber % 8));
}

void Mqtt::processConfigChanges() {
  bool anyConfigChanged = false;
  for (size_t i = 0; i < sizeof(configChangedBit); i++) {
    if (configChangedBit[i] != 0) {
      anyConfigChanged = true;
      break;
    }
  }
  if (!anyConfigChanged) {
    return;
  }

  for (uint16_t channel = 0; channel < channelsCount; channel++) {
    if (configChangedBit[channel / 8] & (1U << (channel % 8))) {
      publishChannelSetup(channel);
    }
  }
}

#endif  // ARDUINO_ARCH_AVR
