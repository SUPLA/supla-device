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
#include <supla/sensor/electricity_meter.h>
#include <supla/storage/config.h>
#include <supla/time.h>
#include <supla/tools.h>

namespace Supla {
namespace Protocol {

void RegisterImpulseCounterMqttIfLinked() __attribute__((weak));

}  // namespace Protocol
}  // namespace Supla

using Supla::Protocol::Mqtt;

namespace {
bool isRollerShutterFunction(uint32_t function) {
  switch (function) {
    case SUPLA_CHANNELFNC_VERTICAL_BLIND:
    case SUPLA_CHANNELFNC_CONTROLLINGTHEFACADEBLIND:
    case SUPLA_CHANNELFNC_CURTAIN:
    case SUPLA_CHANNELFNC_PROJECTOR_SCREEN:
    case SUPLA_CHANNELFNC_ROLLER_GARAGE_DOOR:
    case SUPLA_CHANNELFNC_TERRACE_AWNING:
    case SUPLA_CHANNELFNC_CONTROLLINGTHEROOFWINDOW:
    case SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER:
      return true;
    default:
      return false;
  }
}

bool isTiltFunction(uint32_t function) {
  return function == SUPLA_CHANNELFNC_CONTROLLINGTHEFACADEBLIND ||
         function == SUPLA_CHANNELFNC_VERTICAL_BLIND;
}

bool parsePercentage(const char *payload, int *percentage) {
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
}  // namespace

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

const char *Supla::Protocol::Mqtt::getHAAvailability(
    const Supla::Channel *channel) {
  if (channel == nullptr) {
    haAvailability[0] = 0;
    return haAvailability;
  }

  if (sdc->isSleepingDeviceEnabled()) {
    snprintf(haAvailability,
             sizeof(haAvailability),
             "\"avty\":[{\"t\":\"%s/channels/%i/state/available\","
             "\"pl_avail\":\"true\",\"pl_not_avail\":\"false\"}],",
             prefix,
             channel->getChannelNumber());
  } else {
    snprintf(haAvailability,
             sizeof(haAvailability),
             "\"avty\":[{\"t\":\"%s/state/connected\","
             "\"pl_avail\":\"true\",\"pl_not_avail\":\"false\"},"
             "{\"t\":\"%s/channels/%i/state/available\","
             "\"pl_avail\":\"true\",\"pl_not_avail\":\"false\"}],"
             "\"avty_mode\":\"all\",",
             prefix,
             prefix,
             channel->getChannelNumber());
  }
  return haAvailability;
}

void Supla::Protocol::Mqtt::getHAExpireAfter(const Supla::Channel *channel,
                                             char *result,
                                             size_t resultSize) const {
  if (result == nullptr || resultSize == 0) {
    return;
  }
  result[0] = 0;
  if (channel != nullptr && channel->isSleepingEnabled()) {
    snprintf(result,
             resultSize,
             "\"expire_after\":%" PRIu32 ",",
             channel->getValidityTimeSec());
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

void Supla::Protocol::Mqtt::publishChannelState(int channel) {
  SUPLA_LOG_DEBUG("Mqtt: publish channel %d state", channel);
  if (channel < 0 || static_cast<unsigned int>(channel) >= channelsCount) {
    SUPLA_LOG_WARNING("Mqtt: invalid channel %d for publish", channel);
    return;
  }

  auto topic = MqttTopic("channels") / channel / "state";

  auto element = Supla::Element::getElementByChannelNumber(channel);
  if (element == nullptr) {
    SUPLA_LOG_DEBUG("Mqtt: can't find element for channel %d", channel);
    return;
  }
  auto ch = element->getChannelByChannelNumber(channel);
  if (ch == nullptr) {
    SUPLA_LOG_DEBUG("Mqtt: failed to load channel object");
    return;
  }
  if (!ch->isStateOnline()) {
    return;
  }
  if (ch->isStateOnlineAndNotAvailable()) {
    clearStateForChannel(ch);
    return;
  }

  const int sensorStateRetain = ch->isSleepingEnabled() ? 0 : 1;

  switch (ch->getChannelType()) {
    case SUPLA_CHANNELTYPE_RELAY: {
      // publish relay state
      switch (ch->getDefaultFunction()) {
        case SUPLA_CHANNELFNC_VERTICAL_BLIND:
        case SUPLA_CHANNELFNC_CONTROLLINGTHEFACADEBLIND: {
          publishInt((topic / "tilt").c_str(), ch->getValueTilt(), -1, 1);
          [[fallthrough]];
        }
        case SUPLA_CHANNELFNC_CURTAIN:
        case SUPLA_CHANNELFNC_PROJECTOR_SCREEN:
        case SUPLA_CHANNELFNC_ROLLER_GARAGE_DOOR:
        case SUPLA_CHANNELFNC_TERRACE_AWNING:
        case SUPLA_CHANNELFNC_CONTROLLINGTHEROOFWINDOW:
        case SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER: {
          clearRelayAlternativeStateTopics(ch, true);
          publishBool((topic / "is_calibrating").c_str(),
                      ch->getValueIsCalibrating(),
                      -1,
                      1);
          publishInt(
              (topic / "shut").c_str(), ch->getValueClosingPercentage(), -1, 1);
          break;
        }

        case SUPLA_CHANNELFNC_CONTROLLINGTHEGATE:
        case SUPLA_CHANNELFNC_CONTROLLINGTHEGARAGEDOOR:
        case SUPLA_CHANNELFNC_CONTROLLINGTHEDOORLOCK:
        case SUPLA_CHANNELFNC_CONTROLLINGTHEGATEWAYLOCK: {
          clearRelayAlternativeStateTopics(ch, false);
          publish((topic / "on").c_str(), "closed", -1, 1);
          break;
        }
        default: {
          clearRelayAlternativeStateTopics(ch, false);
          publishBool((topic / "on").c_str(), ch->getValueBool(), -1, 1);
          break;
        }
      }
      break;
    }
    case SUPLA_CHANNELTYPE_THERMOMETER: {
      // publish thermometer state
      if (ch->getValueDouble() > -273) {
        publishDouble(
            (topic / "temperature").c_str(),
            ch->getValueDouble(),
            -1,
            sensorStateRetain);
      }
      break;
    }
    case SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR: {
      // publish thermometer state
      if (ch->getValueDoubleFirst() > -273) {
        publishDouble(
            (topic / "temperature").c_str(),
            ch->getValueDoubleFirst(),
            -1,
            sensorStateRetain);
      }
      if (ch->getValueDoubleSecond() >= 0) {
        publishDouble(
            (topic / "humidity").c_str(),
            ch->getValueDoubleSecond(),
            -1,
            sensorStateRetain);
      }
      break;
    }
    case SUPLA_CHANNELTYPE_IMPULSE_COUNTER: {
      if (auto handler = findChannelHandler(ch->getChannelType())) {
        handler->mqttPublishChannelState(this, element);
      }
      break;
    }
    case SUPLA_CHANNELTYPE_ELECTRICITY_METER: {
      // Data for EM is published by publishExtendedChannelState method
      break;
    }
    case SUPLA_CHANNELTYPE_DIMMER: {
      // publish dimmer state
      publishInt(
          (topic / "brightness").c_str(), ch->getValueBrightness(), -1, 1);
      publishBool((topic / "on").c_str(), ch->getValueBrightness() > 0, -1, 1);
      break;
    }
    case SUPLA_CHANNELTYPE_RGBLEDCONTROLLER: {
      // publish RGB LED state
      publishInt((topic / "color_brightness").c_str(),
                 ch->getValueColorBrightness(),
                 -1,
                 1);
      publishBool(
          (topic / "on").c_str(), ch->getValueColorBrightness() > 0, -1, 1);
      publishColor((topic / "color").c_str(),
                   ch->getValueRed(),
                   ch->getValueGreen(),
                   ch->getValueBlue(),
                   -1,
                   1);
      break;
    }

    case SUPLA_CHANNELTYPE_DIMMERANDRGBLED: {
      // publish dimmer and RGB LED state
      publishInt(
          (topic / "brightness").c_str(), ch->getValueBrightness(), -1, 1);
      publishInt((topic / "color_brightness").c_str(),
                 ch->getValueColorBrightness(),
                 -1,
                 1);
      publishBool((topic / "rgb" / "on").c_str(),
                  ch->getValueColorBrightness() > 0,
                  -1,
                  1);
      publishBool((topic / "dimmer" / "on").c_str(),
                  ch->getValueBrightness() > 0,
                  -1,
                  1);
      publishColor((topic / "color").c_str(),
                   ch->getValueRed(),
                   ch->getValueGreen(),
                   ch->getValueBlue(),
                   -1,
                   1);
      break;
    }

    case SUPLA_CHANNELTYPE_HVAC: {
      auto handler = findChannelHandler(SUPLA_CHANNELTYPE_HVAC);
      if (handler != nullptr) {
        handler->mqttPublishChannelState(this, element);
      } else {
        SUPLA_LOG_WARNING("Mqtt: publish channel state: HVAC handler missing");
      }
      break;
    }

    case SUPLA_CHANNELTYPE_BINARYSENSOR: {
      if (ch->getDefaultFunction() == 0) {
        return;
      }
      // publish binary sensor state
      if (isOpenClosedBinarySensorFunction(ch->getDefaultFunction())) {
        publishOpenClosed(
            (topic).c_str(), ch->getValueBool(), -1, sensorStateRetain);
      } else {
        publishOnOff(
            (topic).c_str(), ch->getValueBool(), -1, sensorStateRetain);
      }
      break;
    }

    case SUPLA_CHANNELTYPE_ACTIONTRIGGER: {
      // nothing to publish
      break;
    }

    default:
      SUPLA_LOG_WARNING(
          "Mqtt: publish channel state: channel type %d not supported",
          ch->getChannelType());
      break;
  }
}

bool Mqtt::isOpenClosedBinarySensorFunction(int channelFunction) const {
  switch (channelFunction) {
    case SUPLA_CHANNELFNC_OPENINGSENSOR_GATEWAY:
    case SUPLA_CHANNELFNC_OPENINGSENSOR_GATE:
    case SUPLA_CHANNELFNC_OPENINGSENSOR_GARAGEDOOR:
    case SUPLA_CHANNELFNC_OPENINGSENSOR_DOOR:
    case SUPLA_CHANNELFNC_OPENINGSENSOR_ROLLERSHUTTER:
    case SUPLA_CHANNELFNC_OPENINGSENSOR_ROOFWINDOW:
    case SUPLA_CHANNELFNC_OPENINGSENSOR_WINDOW: {
      return true;
    }
    case SUPLA_CHANNELFNC_NOLIQUIDSENSOR:
    case SUPLA_CHANNELFNC_HOTELCARDSENSOR:
    case SUPLA_CHANNELFNC_ALARMARMAMENTSENSOR:
    case SUPLA_CHANNELFNC_MAILSENSOR:
    case SUPLA_CHANNELFNC_FLOOD_SENSOR:
    case SUPLA_CHANNELFNC_BINARY_SENSOR:
    case SUPLA_CHANNELFNC_MOTION_SENSOR:
    default: {
      return false;
    }
  }
}

using Supla::Sensor::ElectricityMeter;

void Supla::Protocol::Mqtt::publishExtendedChannelState(int channel) {
  SUPLA_LOG_DEBUG("Mqtt: publish extended channel %d state", channel);
  if (channel < 0 || static_cast<unsigned int>(channel) >= channelsCount) {
    SUPLA_LOG_WARNING("Mqtt: invalid channel %d for publish", channel);
    return;
  }
  auto element = Supla::Element::getElementByChannelNumber(channel);
  if (element == nullptr) {
    SUPLA_LOG_DEBUG("Mqtt: can't find element for channel %d", channel);
    return;
  }
  auto ch = element->getChannelByChannelNumber(channel);
  if (ch == nullptr) {
    SUPLA_LOG_DEBUG("Mqtt: failed to load channel object");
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

  auto topic = MqttTopic("channels") / channel / "state";
  const int extendedStateRetain = ch->isSleepingEnabled() ? 0 : -1;

  switch (ch->getChannelType()) {
    case SUPLA_CHANNELTYPE_ELECTRICITY_METER: {
      TElectricityMeter_ExtendedValue_V3 extEMValue = {};
      if (!ch->getExtValueAsElectricityMeter(&extEMValue)) {
        SUPLA_LOG_DEBUG("Mqtt: failed to obtain ext EM value");
        return;
      }

      if (ElectricityMeter::isFwdActEnergyUsed(extEMValue)) {
        publishDouble(
            (topic / "total_forward_active_energy").c_str(),
            ElectricityMeter::getTotalFwdActEnergy(extEMValue) / 100000.0,
            -1,
            extendedStateRetain,
            4);
      }

      if (ElectricityMeter::isRvrActEnergyUsed(extEMValue)) {
        publishDouble(
            (topic / "total_reverse_active_energy").c_str(),
            ElectricityMeter::getTotalRvrActEnergy(extEMValue) / 100000.0,
            -1,
            extendedStateRetain,
            4);
      }

      if (ElectricityMeter::isFwdBalancedActEnergyUsed(extEMValue)) {
        publishDouble(
            (topic / "total_forward_balanced_active_energy").c_str(),
            ElectricityMeter::getFwdBalancedActEnergy(extEMValue) / 100000.0,
            -1,
            extendedStateRetain,
            4);
      }

      if (ElectricityMeter::isRvrBalancedActEnergyUsed(extEMValue)) {
        publishDouble(
            (topic / "total_reverse_balanced_active_energy").c_str(),
            ElectricityMeter::getRvrBalancedActEnergy(extEMValue) / 100000.0,
            -1,
            extendedStateRetain,
            4);
      }

      if (ElectricityMeter::isVoltagePhaseAngle12Used(extEMValue)) {
        publishDouble(
            (topic / "voltage_phase_angle_12").c_str(),
            ElectricityMeter::getVoltagePhaseAngle12(extEMValue) / 10.0,
            -1,
            extendedStateRetain,
            1);
      }
      if (ElectricityMeter::isVoltagePhaseAngle13Used(extEMValue)) {
        publishDouble(
            (topic / "voltage_phase_angle_13").c_str(),
            ElectricityMeter::getVoltagePhaseAngle13(extEMValue) / 10.0,
            -1,
            extendedStateRetain,
            1);
      }
      if (ElectricityMeter::isVoltagePhaseSequenceSet(extEMValue)) {
        publishBool(
            (topic / "voltage_phase_sequence_clockwise").c_str(),
            ElectricityMeter::isVoltagePhaseSequenceClockwise(extEMValue),
            -1,
            extendedStateRetain);
      }
      if (ElectricityMeter::isCurrentPhaseSequenceSet(extEMValue)) {
        publishBool(
            (topic / "current_phase_sequence_clockwise").c_str(),
            ElectricityMeter::isCurrentPhaseSequenceClockwise(extEMValue),
            -1,
            extendedStateRetain);
      }

      for (int phase = 0; phase < MAX_PHASES; phase++) {
        if ((phase == 0 &&
             ch->getFlags() & SUPLA_CHANNEL_FLAG_PHASE1_UNSUPPORTED) ||
            (phase == 1 &&
             ch->getFlags() & SUPLA_CHANNEL_FLAG_PHASE2_UNSUPPORTED) ||
            (phase == 2 &&
             ch->getFlags() & SUPLA_CHANNEL_FLAG_PHASE3_UNSUPPORTED)) {
          SUPLA_LOG_DEBUG("Mqtt: phase %d disabled, skipping", phase);
          continue;
        }
        auto phaseTopic = topic / "phases" / (phase + 1);
        if (ElectricityMeter::isFwdActEnergyUsed(extEMValue)) {
          publishDouble(
              (phaseTopic / "total_forward_active_energy").c_str(),
              ElectricityMeter::getFwdActEnergy(extEMValue, phase) / 100000.0,
              -1,
              extendedStateRetain,
              4);
        }

        if (ElectricityMeter::isRvrActEnergyUsed(extEMValue)) {
          publishDouble(
              (phaseTopic / "total_reverse_active_energy").c_str(),
              ElectricityMeter::getRvrActEnergy(extEMValue, phase) / 100000.0,
              -1,
              extendedStateRetain,
              4);
        }

        if (ElectricityMeter::isFwdReactEnergyUsed(extEMValue)) {
          publishDouble(
              (phaseTopic / "total_forward_reactive_energy").c_str(),
              ElectricityMeter::getFwdReactEnergy(extEMValue, phase) / 100000.0,
              -1,
              extendedStateRetain,
              4);
        }

        if (ElectricityMeter::isRvrReactEnergyUsed(extEMValue)) {
          publishDouble(
              (phaseTopic / "total_reverse_reactive_energy").c_str(),
              ElectricityMeter::getRvrReactEnergy(extEMValue, phase) / 100000.0,
              -1,
              extendedStateRetain,
              4);
        }

        if (ElectricityMeter::isVoltageUsed(extEMValue)) {
          publishDouble(
              (phaseTopic / "voltage").c_str(),
              ElectricityMeter::getVoltage(extEMValue, phase) / 100.0,
              -1,
              extendedStateRetain);
        }
        if (ElectricityMeter::isCurrentUsed(extEMValue)) {
          publishDouble(
              (phaseTopic / "current").c_str(),
              ElectricityMeter::getCurrent(extEMValue, phase) / 1000.0,
              -1,
              extendedStateRetain,
              3);
        }
        if (ElectricityMeter::isPowerActiveUsed(extEMValue)) {
          publishDouble(
              (phaseTopic / "power_active").c_str(),
              ElectricityMeter::getPowerActive(extEMValue, phase) / 100000.0,
              -1,
              extendedStateRetain,
              3);
        }
        if (ElectricityMeter::isPowerReactiveUsed(extEMValue)) {
          publishDouble(
              (phaseTopic / "power_reactive").c_str(),
              ElectricityMeter::getPowerReactive(extEMValue, phase) / 100000.0,
              -1,
              extendedStateRetain,
              3);
        }
        if (ElectricityMeter::isPowerApparentUsed(extEMValue)) {
          publishDouble(
              (phaseTopic / "power_apparent").c_str(),
              ElectricityMeter::getPowerApparent(extEMValue, phase) / 100000.0,
              -1,
              extendedStateRetain,
              3);
        }
        if (ElectricityMeter::isPowerFactorUsed(extEMValue)) {
          publishDouble(
              (phaseTopic / "power_factor").c_str(),
              ElectricityMeter::getPowerFactor(extEMValue, phase) / 1000.0,
              -1,
              extendedStateRetain);
        }
        if (ElectricityMeter::isPhaseAngleUsed(extEMValue)) {
          publishDouble(
              (phaseTopic / "phase_angle").c_str(),
              ElectricityMeter::getPhaseAngle(extEMValue, phase) / 10.0,
              -1,
              extendedStateRetain,
              1);
        }
        if (ElectricityMeter::isFreqUsed(extEMValue)) {
          publishDouble((phaseTopic / "frequency").c_str(),
                        ElectricityMeter::getFreq(extEMValue) / 100.0,
                        -1,
                        extendedStateRetain);
        }
      }

      break;
    }
    default:
      SUPLA_LOG_WARNING(
          "Mqtt: channel type %d not supported for extended value",
          ch->getChannelType());
      break;
  }
}

void Supla::Protocol::Mqtt::subscribeChannel(int channel) {
  SUPLA_LOG_DEBUG("Mqtt: subscribe channel %d", channel);
  if (channel < 0 || static_cast<unsigned int>(channel) >= channelsCount) {
    SUPLA_LOG_WARNING("Mqtt: invalid channel %d for subscribe", channel);
    return;
  }

  auto topic = MqttTopic("channels") / channel;

  auto element = Supla::Element::getElementByChannelNumber(channel);
  if (element == nullptr) {
    SUPLA_LOG_DEBUG("Mqtt: can't find element for channel %d", channel);
    return;
  }
  auto ch = element->getChannelByChannelNumber(channel);
  if (ch == nullptr) {
    SUPLA_LOG_DEBUG("Mqtt: failed to load channel object");
    return;
  }
  if (!ch->isStateOnline() || ch->isStateOnlineAndNotAvailable()) {
    return;
  }

  switch (ch->getChannelType()) {
    case SUPLA_CHANNELTYPE_RELAY: {
      if (isRollerShutterFunction(ch->getDefaultFunction())) {
        subscribe((topic / "set" / "closing_percentage").c_str());
        if (isTiltFunction(ch->getDefaultFunction())) {
          subscribe((topic / "set" / "tilt").c_str());
        }
      } else {
        subscribe((topic / "set" / "on").c_str());
      }
      subscribe((topic / "execute_action").c_str());
      break;
    }
    case SUPLA_CHANNELTYPE_DIMMER: {
      subscribe((topic / "execute_action").c_str());
      subscribe((topic / "set" / "brightness").c_str());
      break;
    }
    case SUPLA_CHANNELTYPE_RGBLEDCONTROLLER: {
      subscribe((topic / "execute_action").c_str());
      subscribe((topic / "set" / "color_brightness").c_str());
      subscribe((topic / "set" / "color").c_str());
      break;
    }
    case SUPLA_CHANNELTYPE_DIMMERANDRGBLED: {
      subscribe((topic / "execute_action" / "rgb").c_str());
      subscribe((topic / "execute_action" / "dimmer").c_str());
      subscribe((topic / "set" / "brightness").c_str());
      subscribe((topic / "set" / "color_brightness").c_str());
      subscribe((topic / "set" / "color").c_str());
      break;
    }
    case SUPLA_CHANNELTYPE_HVAC: {
      auto handler = findChannelHandler(SUPLA_CHANNELTYPE_HVAC);
      if (handler != nullptr) {
        handler->mqttSubscribeChannel(this, element);
      }
      break;
    }
    case SUPLA_CHANNELTYPE_THERMOMETER:
    case SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR:
    case SUPLA_CHANNELTYPE_ACTIONTRIGGER:
    case SUPLA_CHANNELTYPE_ELECTRICITY_METER:
    case SUPLA_CHANNELTYPE_IMPULSE_COUNTER:
    case SUPLA_CHANNELTYPE_BINARYSENSOR: {
      // no subscriptions
      break;
    }

    default:
      SUPLA_LOG_WARNING("Mqtt: subscribe: channel type %d not supported",
                        ch->getChannelType());
      break;
  }
}

void Supla::Protocol::Mqtt::unsubscribeChannel(int channel) {
  SUPLA_LOG_DEBUG("Mqtt: unsubscribe channel %d", channel);
  if (channel < 0 || static_cast<unsigned int>(channel) >= channelsCount) {
    SUPLA_LOG_WARNING("Mqtt: invalid channel %d for unsubscribe", channel);
    return;
  }

  auto element = Supla::Element::getElementByChannelNumber(channel);
  if (element == nullptr) {
    SUPLA_LOG_DEBUG("Mqtt: can't find element for channel %d", channel);
    return;
  }
  auto ch = element->getChannelByChannelNumber(channel);
  if (ch == nullptr) {
    SUPLA_LOG_DEBUG("Mqtt: failed to load channel object");
    return;
  }

  auto topic = MqttTopic("channels") / channel;
  switch (ch->getChannelType()) {
    case SUPLA_CHANNELTYPE_RELAY: {
      unsubscribe((topic / "set" / "on").c_str());
      unsubscribe((topic / "set" / "closing_percentage").c_str());
      unsubscribe((topic / "set" / "tilt").c_str());
      unsubscribe((topic / "execute_action").c_str());
      break;
    }
    case SUPLA_CHANNELTYPE_DIMMER: {
      unsubscribe((topic / "execute_action").c_str());
      unsubscribe((topic / "set" / "brightness").c_str());
      break;
    }
    case SUPLA_CHANNELTYPE_RGBLEDCONTROLLER: {
      unsubscribe((topic / "execute_action").c_str());
      unsubscribe((topic / "set" / "color_brightness").c_str());
      unsubscribe((topic / "set" / "color").c_str());
      break;
    }
    case SUPLA_CHANNELTYPE_DIMMERANDRGBLED: {
      unsubscribe((topic / "execute_action" / "rgb").c_str());
      unsubscribe((topic / "execute_action" / "dimmer").c_str());
      unsubscribe((topic / "set" / "brightness").c_str());
      unsubscribe((topic / "set" / "color_brightness").c_str());
      unsubscribe((topic / "set" / "color").c_str());
      break;
    }
    case SUPLA_CHANNELTYPE_HVAC: {
      auto handler = findChannelHandler(SUPLA_CHANNELTYPE_HVAC);
      if (handler != nullptr) {
        handler->mqttUnsubscribeChannel(this, element);
      }
      break;
    }
    default:
      break;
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
  auto element = Supla::Element::getElementByChannelNumber(channel);
  if (element == nullptr) {
    SUPLA_LOG_DEBUG("Mqtt: can't find element for channel %d", channel);
    return false;
  }

  part = strtok_r(nullptr, "", &savePtr);
  if (part == nullptr) {
    return false;
  }

  auto ch = element->getChannelByChannelNumber(channel);
  if (ch == nullptr) {
    SUPLA_LOG_DEBUG("Mqtt: failed to load channel object");
    return false;
  }
  if (!ch->isStateOnline() || ch->isStateOnlineAndNotAvailable()) {
    SUPLA_LOG_DEBUG("Mqtt: channel %d is not available", channel);
    return false;
  }
  switch (ch->getChannelType()) {
    // Relay
    case SUPLA_CHANNELTYPE_RELAY: {
      if (isRollerShutterFunction(ch->getDefaultFunction())) {
        processRollerShutterRequest(part, payload, element, channel);
      } else {
        processRelayRequest(part, payload, element, ch);
      }
      break;
    }
    case SUPLA_CHANNELTYPE_DIMMER: {
      processDimmerRequest(part, payload, element, channel);
      break;
    }
    case SUPLA_CHANNELTYPE_RGBLEDCONTROLLER: {
      processRGBRequest(part, payload, element, channel);
      break;
    }
    case SUPLA_CHANNELTYPE_DIMMERANDRGBLED: {
      processRGBWRequest(part, payload, element, channel);
      break;
    }
    case SUPLA_CHANNELTYPE_HVAC: {
      auto handler = findChannelHandler(SUPLA_CHANNELTYPE_HVAC);
      if (handler != nullptr) {
        handler->mqttProcessData(this, part, payload, element);
      }
      break;
    }
    // TODO(klew): add here more channel types

    // Not supported
    default:
      SUPLA_LOG_WARNING("Mqtt: processData: channel type %d not supported",
                        ch->getChannelType());
      break;
  }
  return true;
}

bool Supla::Protocol::Mqtt::isPayloadOn(const char *payload) {
  if (payload == nullptr) {
    return false;
  }

  // compare 2 bytes, i.e. it has to match "1\0"
  if (strncmpInsensitive(payload, "1", 2) == 0) {
    return true;
  }

  if (strncmpInsensitive(payload, "yes", 4) == 0) {
    return true;
  }

  if (strncmpInsensitive(payload, "true", 5) == 0) {
    return true;
  }

  return false;
}

void Supla::Protocol::Mqtt::publishHADiscovery(int channel) {
  SUPLA_LOG_DEBUG("Mqtt: publish HA discovery for channel %d", channel);
  if (channel < 0 || static_cast<unsigned int>(channel) >= channelsCount) {
    SUPLA_LOG_WARNING("Mqtt: invalid channel %d for publish", channel);
    return;
  }

  auto element = Supla::Element::getElementByChannelNumber(channel);
  if (element == nullptr) {
    SUPLA_LOG_DEBUG("Mqtt: can't find element for channel %d", channel);
    return;
  }
  auto ch = element->getChannelByChannelNumber(channel);
  if (ch == nullptr) {
    SUPLA_LOG_DEBUG("Mqtt: failed to load channel object");
    return;
  }
  if (ch->isStateOnlineAndNotAvailable()) {
    clearHADiscoveryForChannel(ch);
    return;
  }

  switch (ch->getChannelType()) {
    case SUPLA_CHANNELTYPE_RELAY: {
      // publish relay state
      if (isRollerShutterFunction(ch->getDefaultFunction())) {
        publishHADiscoveryRollerShutter(element);
      } else {
        publishHADiscoveryRelay(element, ch);
      }
      break;
    }
    case SUPLA_CHANNELTYPE_THERMOMETER: {
      publishHADiscoveryThermometer(element);
      break;
    }
    case SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR: {
      publishHADiscoveryThermometer(element);
      publishHADiscoveryHumidity(element);
      break;
    }
    case SUPLA_CHANNELTYPE_ACTIONTRIGGER: {
      publishHADiscoveryActionTrigger(element);
      break;
    }
    case SUPLA_CHANNELTYPE_IMPULSE_COUNTER: {
      if (auto handler = findChannelHandler(ch->getChannelType())) {
        handler->mqttPublishHADiscovery(this, element);
      }
      break;
    }
    case SUPLA_CHANNELTYPE_ELECTRICITY_METER: {
      publishHADiscoveryEM(element);
      break;
    }
    case SUPLA_CHANNELTYPE_DIMMER: {
      publishHADiscoveryDimmer(element);
      break;
    }
    case SUPLA_CHANNELTYPE_RGBLEDCONTROLLER: {
      publishHADiscoveryRGB(element);
      break;
    }
    case SUPLA_CHANNELTYPE_DIMMERANDRGBLED: {
      publishHADiscoveryDimmer(element);
      publishHADiscoveryRGB(element);
      break;
    }
    case SUPLA_CHANNELTYPE_HVAC: {
      auto handler = findChannelHandler(SUPLA_CHANNELTYPE_HVAC);
      if (handler != nullptr) {
        handler->mqttPublishHADiscovery(this, element);
      }
      break;
    }
    case SUPLA_CHANNELTYPE_BINARYSENSOR: {
      publishHADiscoveryBinarySensor(element);
      break;
    }

    // TODO(klew): add more channels here
    default:
      SUPLA_LOG_WARNING(
          "Mqtt: publishHADiscovery: channel type %d not supported",
          ch->getChannelType());
      break;
  }
}

void Mqtt::publishHADiscoveryBinarySensor(Supla::Element *element) {
  if (element == nullptr) {
    return;
  }

  auto ch = element->getChannel();
  if (ch == nullptr) {
    return;
  }

  if (ch->getDefaultFunction() == 0) {
    return;
  }

  char objectId[30] = {};
  generateObjectId(objectId, element->getChannelNumber(), 0);

  auto chFunction = ch->getDefaultFunction();
  HADeviceClass deviceClass = HADeviceClass_None;
  switch (chFunction) {
    case SUPLA_CHANNELFNC_OPENINGSENSOR_GATEWAY:
    case SUPLA_CHANNELFNC_OPENINGSENSOR_DOOR: {
      deviceClass = HADeviceClass_Door;
      break;
    }
    case SUPLA_CHANNELFNC_OPENINGSENSOR_GATE:
    case SUPLA_CHANNELFNC_OPENINGSENSOR_GARAGEDOOR: {
      deviceClass = HADeviceClass_GarageDoor;
      break;
    }
    case SUPLA_CHANNELFNC_FLOOD_SENSOR:
    case SUPLA_CHANNELFNC_NOLIQUIDSENSOR: {
      deviceClass = HADeviceClass_Moisture;
      break;
    }
    case SUPLA_CHANNELFNC_OPENINGSENSOR_ROLLERSHUTTER:
    case SUPLA_CHANNELFNC_OPENINGSENSOR_ROOFWINDOW:
    case SUPLA_CHANNELFNC_OPENINGSENSOR_WINDOW: {
      deviceClass = HADeviceClass_Window;
      break;
    }
    case SUPLA_CHANNELFNC_HOTELCARDSENSOR:
    case SUPLA_CHANNELFNC_ALARMARMAMENTSENSOR:
    case SUPLA_CHANNELFNC_MAILSENSOR:
    case SUPLA_CHANNELFNC_CONTAINER_LEVEL_SENSOR:
    default: {
      deviceClass = HADeviceClass_None;
      break;
    }
  }

  MqttTopic topic = getHADiscoveryTopic("binary_sensor", objectId);

  static const char cfg[] SUPLA_MQTT_PROGMEM =
      "{"
      "%s"
      "\"~\":\"%s/channels/%i\","
      "\"dev\":{"
      "\"ids\":\"%s\","
      "\"mf\":\"%s\","
      "\"name\":\"%s\","
      "\"sw\":\"%s\""
      "},"
      "\"name\":\"#%i %s\","
      "\"uniq_id\":\"supla_%s\","
      "\"qos\":0,"
      "\"ret\":false,"
      "%s"  // expire_after
      "\"opt\":false,"
      "\"stat_t\":\"~/state\""
      "%s"  // dev_cla
      "%s"  // payload_on and payload_off for open/closed functions
      "}";

  char expireAfter[40] = {};
  getHAExpireAfter(ch, expireAfter, sizeof(expireAfter));

  size_t bufferSize = 0;
  char *payload = {};

  for (int i = 0; i < 2; i++) {
    const int written =
        SUPLA_MQTT_SNPRINTF(
            payload,
            bufferSize,
            cfg,
            getHAAvailability(ch),
            prefix,
            ch->getChannelNumber(),
            hostname,
            getManufacturer(Supla::RegisterDevice::getManufacturerId()),
            Supla::RegisterDevice::getName(),
            Supla::RegisterDevice::getSoftVer(),
            element->getChannelNumber(),
            Supla::getBinarySensorChannelName(chFunction),
            objectId,
            expireAfter,
            getDeviceClassStr(deviceClass),
            isOpenClosedBinarySensorFunction(chFunction)
                ? ",\"payload_on\":\"open\",\"payload_off\":\"closed\""
                : "");

    if (written < 0 ||
        (i != 0 && static_cast<size_t>(written) >= bufferSize)) {
      delete[] payload;
      return;
    }

    if (i == 0) {
      bufferSize = static_cast<size_t>(written) + 1;
      payload = new char[bufferSize];
      if (payload == nullptr) {
        return;
      }
    }
  }

  publish(topic.c_str(), payload, -1, 1, true);

  delete[] payload;
}

void Mqtt::publishHADiscoveryRelayImpulse(Supla::Element *element) {
  if (element == nullptr) {
    return;
  }

  auto ch = element->getChannel();
  publishHADiscoveryRelayImpulse(element, ch);
}

void Mqtt::publishHADiscoveryRelayImpulse(Supla::Element *element,
                                          Supla::Channel *ch) {
  if (element == nullptr) {
    return;
  }

  if (ch == nullptr) {
    return;
  }

  clearHADiscoveryRelayAlternativeTypes(ch, "cover");

  char objectId[30] = {};
  generateObjectId(objectId, ch->getChannelNumber(), 0);

  MqttTopic topic;
  auto chFunction = ch->getDefaultFunction();
  HADeviceClass deviceClass = HADeviceClass_None;
  switch (chFunction) {
    case SUPLA_CHANNELFNC_CONTROLLINGTHEGATE: {
      deviceClass = HADeviceClass_Gate;
      topic = getHADiscoveryTopic("cover", objectId);
      break;
    }
    case SUPLA_CHANNELFNC_CONTROLLINGTHEGARAGEDOOR: {
      deviceClass = HADeviceClass_Garage;
      topic = getHADiscoveryTopic("cover", objectId);
      break;
    }
    case SUPLA_CHANNELFNC_CONTROLLINGTHEDOORLOCK: {
      deviceClass = HADeviceClass_Door;
      topic = getHADiscoveryTopic("cover", objectId);
      break;
    }
    case SUPLA_CHANNELFNC_CONTROLLINGTHEGATEWAYLOCK: {
      deviceClass = HADeviceClass_Door;
      topic = getHADiscoveryTopic("cover", objectId);
      break;
    }
    default: {
      SUPLA_LOG_WARNING("Mqtt: channel function %d not supported", chFunction);
      return;
    }
  }

  static const char cfg[] SUPLA_MQTT_PROGMEM =
      "{"
      "%s"
      "\"~\":\"%s/channels/%i\","
      "\"dev\":{"
      "\"ids\":\"%s\","
      "\"mf\":\"%s\","
      "\"name\":\"%s\","
      "\"sw\":\"%s\""
      "},"
      "\"name\":\"#%i %s\","
      "\"uniq_id\":\"supla_%s\","
      "\"qos\":0,"
      "\"ret\":false,"
      "\"opt\":false,"
      "\"stat_t\":\"~/state/on\","
      "\"cmd_t\":\"~/set/on\","
      "\"payload_open\":\"true\","
      "\"payload_close\":null,"  // button disabled in HA
      "\"payload_stop\":null"    // button disabled in HA
      "%s"                       // dev_cla
      "}";

  size_t bufferSize = 0;
  char *payload = {};

  for (int i = 0; i < 2; i++) {
    const int written =
        SUPLA_MQTT_SNPRINTF(
            payload,
            bufferSize,
            cfg,
            getHAAvailability(ch),
            prefix,
            ch->getChannelNumber(),
            hostname,
            getManufacturer(Supla::RegisterDevice::getManufacturerId()),
            Supla::RegisterDevice::getName(),
            Supla::RegisterDevice::getSoftVer(),
            ch->getChannelNumber(),
            Supla::getRelayChannelName(chFunction),
            objectId,
            getDeviceClassStr(deviceClass));

    if (written < 0 ||
        (i != 0 && static_cast<size_t>(written) >= bufferSize)) {
      delete[] payload;
      return;
    }

    if (i == 0) {
      bufferSize = static_cast<size_t>(written) + 1;
      payload = new char[bufferSize];
      if (payload == nullptr) {
        return;
      }
    }
  }

  publish(topic.c_str(), payload, -1, 1, true);

  delete[] payload;
}

void Supla::Protocol::Mqtt::publishHADiscoveryRelay(Supla::Element *element) {
  if (element == nullptr) {
    return;
  }

  auto ch = element->getChannel();
  publishHADiscoveryRelay(element, ch);
}

void Supla::Protocol::Mqtt::publishHADiscoveryRelay(Supla::Element *element,
                                                    Supla::Channel *ch) {
  if (element == nullptr) {
    return;
  }

  if (ch == nullptr) {
    return;
  }

  char objectId[30] = {};
  generateObjectId(objectId, ch->getChannelNumber(), 0);

  MqttTopic topic;
  auto chFunction = ch->getDefaultFunction();
  const char *currentType = "light";
  HADeviceClass deviceClass = HADeviceClass_None;
  switch (chFunction) {
    case SUPLA_CHANNELFNC_CONTROLLINGTHEGATE:
    case SUPLA_CHANNELFNC_CONTROLLINGTHEGARAGEDOOR:
    case SUPLA_CHANNELFNC_CONTROLLINGTHEDOORLOCK:
    case SUPLA_CHANNELFNC_CONTROLLINGTHEGATEWAYLOCK: {
      publishHADiscoveryRelayImpulse(element, ch);
      return;
    }
    case SUPLA_CHANNELFNC_HEATORCOLDSOURCESWITCH:
    case SUPLA_CHANNELFNC_PUMPSWITCH:
    case SUPLA_CHANNELFNC_POWERSWITCH: {
      currentType = "switch";
      topic = getHADiscoveryTopic("switch", objectId);
      break;
    }
    default: {
      topic = getHADiscoveryTopic("light", objectId);
      break;
    }
  }
  clearHADiscoveryRelayAlternativeTypes(ch, currentType);

  static const char cfg[] SUPLA_MQTT_PROGMEM =
      "{"
      "%s"
      "\"~\":\"%s/channels/%i\","
      "\"dev\":{"
      "\"ids\":\"%s\","
      "\"mf\":\"%s\","
      "\"name\":\"%s\","
      "\"sw\":\"%s\""
      "},"
      "\"name\":\"#%i %s\","
      "\"uniq_id\":\"supla_%s\","
      "\"qos\":0,"
      "\"ret\":false,"
      "\"opt\":false,"
      "\"stat_t\":\"~/state/on\","
      "\"cmd_t\":\"~/set/on\","
      "\"pl_on\":\"true\","
      "\"pl_off\":\"false\""
      "%s"  // dev_cla
      "}";

  size_t bufferSize = 0;
  char *payload = {};

  for (int i = 0; i < 2; i++) {
    const int written =
        SUPLA_MQTT_SNPRINTF(
            payload,
            bufferSize,
            cfg,
            getHAAvailability(ch),
            prefix,
            ch->getChannelNumber(),
            hostname,
            getManufacturer(Supla::RegisterDevice::getManufacturerId()),
            Supla::RegisterDevice::getName(),
            Supla::RegisterDevice::getSoftVer(),
            ch->getChannelNumber(),
            Supla::getRelayChannelName(chFunction),
            objectId,
            getDeviceClassStr(deviceClass));

    if (written < 0 ||
        (i != 0 && static_cast<size_t>(written) >= bufferSize)) {
      delete[] payload;
      return;
    }

    if (i == 0) {
      bufferSize = static_cast<size_t>(written) + 1;
      payload = new char[bufferSize];
      if (payload == nullptr) {
        return;
      }
    }
  }

  publish(topic.c_str(), payload, -1, 1, true);

  delete[] payload;
}

void Supla::Protocol::Mqtt::publishHADiscoveryRollerShutter(
    Supla::Element *element) {
  if (element == nullptr) {
    return;
  }

  auto ch = element->getChannel();
  if (ch == nullptr) {
    return;
  }

  clearHADiscoveryRelayAlternativeTypes(ch, "cover");

  char objectId[30] = {};
  generateObjectId(objectId, element->getChannelNumber(), 0);

  MqttTopic topic;
  auto chFunction = ch->getDefaultFunction();
  HADeviceClass deviceClass = HADeviceClass_Shutter;
  bool addTiltSupport = false;
  switch (chFunction) {
    case SUPLA_CHANNELFNC_VERTICAL_BLIND:
    case SUPLA_CHANNELFNC_CONTROLLINGTHEFACADEBLIND: {
      deviceClass = HADeviceClass_Shutter;
      addTiltSupport = true;
      break;
    }
    case SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER: {
      deviceClass = HADeviceClass_Shutter;
      break;
    }
    case SUPLA_CHANNELFNC_CONTROLLINGTHEROOFWINDOW: {
      deviceClass = HADeviceClass_Window;
      break;
    }
    case SUPLA_CHANNELFNC_TERRACE_AWNING: {
      deviceClass = HADeviceClass_Awning;
      break;
    }
    case SUPLA_CHANNELFNC_ROLLER_GARAGE_DOOR: {
      deviceClass = HADeviceClass_Garage;
      break;
    }
    case SUPLA_CHANNELFNC_CURTAIN: {
      deviceClass = HADeviceClass_Curtain;
      break;
    }
    case SUPLA_CHANNELFNC_PROJECTOR_SCREEN: {
      deviceClass = HADeviceClass_Shade;
      break;
    }
  }

  topic = getHADiscoveryTopic("cover", objectId);

  static const char cfg[] SUPLA_MQTT_PROGMEM =
      "{"
      "%s"
      "\"~\":\"%s/channels/%i\","
      "\"dev\":{"
      "\"ids\":\"%s\","
      "\"mf\":\"%s\","
      "\"name\":\"%s\","
      "\"sw\":\"%s\""
      "},"
      "\"name\":\"#%i %s\","
      "\"uniq_id\":\"supla_%s\","
      "\"qos\":0,"
      "\"ret\":false,"
      "\"opt\":false,"
      "\"cmd_t\":\"~/execute_action\","
      "\"pl_open\":\"REVEAL\","
      "\"pl_cls\":\"SHUT\","
      "\"pl_stop\":\"STOP\","
      "\"set_pos_t\":\"~/set/closing_percentage\","
      "\"pos_t\":\"~/state/shut\","
      "\"pos_open\":0,"
      "\"pos_clsd\":100,"
      "\"pos_tpl\":\""
      "{%% if value is defined %%}"
      "{%% if value | int < 0 %%}"
      "0"
      "{%% elif value | int > 100 %%}"
      "100"
      "{%% else %%}"
      "{{value | int}}"
      "{%% endif %%}"
      "{%% else %%}"
      "0"
      "{%% endif %%}\""
      "%s"  // tilt support
      "%s"  // dev_cla
      "}";

  size_t bufferSize = 0;
  char *payload = {};

  for (int i = 0; i < 2; i++) {
    const int written =
        SUPLA_MQTT_SNPRINTF(
            payload,
            bufferSize,
            cfg,
            getHAAvailability(ch),
            prefix,
            ch->getChannelNumber(),
            hostname,
            getManufacturer(Supla::RegisterDevice::getManufacturerId()),
            Supla::RegisterDevice::getName(),
            Supla::RegisterDevice::getSoftVer(),
            element->getChannelNumber(),
            Supla::getRelayChannelName(chFunction),
            objectId,
            addTiltSupport ? ",\"tilt_cmd_t\":\"~/set/tilt\","
                             "\"tilt_status_t\":\"~/state/tilt\","
                             "\"tilt_min\":100,\"tilt_max\":0,"
                             "\"tilt_opened_value\":0,"
                             "\"tilt_closed_value\":100,"
                             "\"tilt_status_tpl\":\""
                             "{% if int(value, default=0) <= 0 %}0"
                             "{% elif value | int > 100 %}100"
                             "{% else %}{{value | int}}{% endif %}\""
                           : "",
            getDeviceClassStr(deviceClass));

    if (written < 0 ||
        (i != 0 && static_cast<size_t>(written) >= bufferSize)) {
      delete[] payload;
      return;
    }

    if (i == 0) {
      bufferSize = static_cast<size_t>(written) + 1;
      payload = new char[bufferSize];
      if (payload == nullptr) {
        return;
      }
    }
  }

  publish(topic.c_str(), payload, -1, 1, true);

  delete[] payload;
}

void Supla::Protocol::Mqtt::clearHADiscoveryRelayAlternativeTypes(
    Supla::Channel *channel,
    const char *currentType) {
  if (channel == nullptr || currentType == nullptr ||
      !channel->isRollerShutterRelayType()) {
    return;
  }

  char objectId[30] = {};
  generateObjectId(objectId, channel->getChannelNumber(), 0);

  const char *types[] = {"cover", "light", "switch"};
  for (const auto *type : types) {
    if (strcmp(type, currentType) == 0) {
      continue;
    }
    auto topic = getHADiscoveryTopic(type, objectId);
    publish(topic.c_str(), "", -1, 1, true);
  }
}

void Supla::Protocol::Mqtt::clearHADiscoveryForChannel(
    Supla::Channel *channel) {
  if (channel == nullptr) {
    return;
  }

  char objectId[30] = {};
  generateObjectId(objectId, channel->getChannelNumber(), 0);

  switch (channel->getChannelType()) {
    case SUPLA_CHANNELTYPE_RELAY: {
      const char *types[] = {"cover", "light", "switch"};
      for (const auto *type : types) {
        auto topic = getHADiscoveryTopic(type, objectId);
        publish(topic.c_str(), "", -1, 1, true);
      }
      break;
    }
    case SUPLA_CHANNELTYPE_IMPULSE_COUNTER: {
      if (auto handler = findChannelHandler(channel->getChannelType())) {
        handler->mqttClearHADiscovery(this, channel);
      }
      break;
    }
    case SUPLA_CHANNELTYPE_THERMOMETER: {
      auto topic = getHADiscoveryTopic("sensor", objectId);
      publish(topic.c_str(), "", -1, 1, true);
      break;
    }
    case SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR: {
      for (int subId = 0; subId < 2; subId++) {
        generateObjectId(objectId, channel->getChannelNumber(), subId);
        auto topic = getHADiscoveryTopic("sensor", objectId);
        publish(topic.c_str(), "", -1, 1, true);
      }
      break;
    }
    case SUPLA_CHANNELTYPE_ACTIONTRIGGER: {
      for (int actionIdx = 0; actionIdx < 8; actionIdx++) {
        generateObjectId(objectId, channel->getChannelNumber(), actionIdx);
        auto topic = getHADiscoveryTopic("device_automation", objectId);
        publish(topic.c_str(), "", -1, 1, true);
      }
      break;
    }
    case SUPLA_CHANNELTYPE_ELECTRICITY_METER: {
      for (int parameterId = 1; parameterId <= 64; parameterId++) {
        generateObjectId(objectId, channel->getChannelNumber(), parameterId);
        auto topic = getHADiscoveryTopic("sensor", objectId);
        publish(topic.c_str(), "", -1, 1, true);
      }
      break;
    }
    case SUPLA_CHANNELTYPE_DIMMER:
    case SUPLA_CHANNELTYPE_RGBLEDCONTROLLER: {
      auto topic = getHADiscoveryTopic("light", objectId);
      publish(topic.c_str(), "", -1, 1, true);
      break;
    }
    case SUPLA_CHANNELTYPE_DIMMERANDRGBLED: {
      for (int subId = 0; subId < 2; subId++) {
        generateObjectId(objectId, channel->getChannelNumber(), subId);
        auto topic = getHADiscoveryTopic("light", objectId);
        publish(topic.c_str(), "", -1, 1, true);
      }
      break;
    }
    case SUPLA_CHANNELTYPE_HVAC: {
      auto topic = getHADiscoveryTopic("climate", objectId);
      publish(topic.c_str(), "", -1, 1, true);
      break;
    }
    case SUPLA_CHANNELTYPE_BINARYSENSOR: {
      auto topic = getHADiscoveryTopic("binary_sensor", objectId);
      publish(topic.c_str(), "", -1, 1, true);
      break;
    }
    default:
      break;
  }
}

void Supla::Protocol::Mqtt::clearRelayAlternativeStateTopics(
    Supla::Channel *channel,
    bool currentIsRoller) {
  if (channel == nullptr || !channel->isRollerShutterRelayType()) {
    return;
  }

  auto topic = MqttTopic("channels") / channel->getChannelNumber() / "state";
  if (currentIsRoller) {
    publish((topic / "on").c_str(), "", -1, 1);
  } else {
    publish((topic / "tilt").c_str(), "", -1, 1);
    publish((topic / "is_calibrating").c_str(), "", -1, 1);
    publish((topic / "shut").c_str(), "", -1, 1);
  }
}

void Supla::Protocol::Mqtt::clearStateForChannel(Supla::Channel *channel) {
  if (channel == nullptr) {
    return;
  }

  switch (channel->getChannelType()) {
    case SUPLA_CHANNELTYPE_RELAY: {
      auto topic = MqttTopic("channels") / channel->getChannelNumber() /
                   "state";
      publish((topic / "on").c_str(), "", -1, 1);
      publish((topic / "tilt").c_str(), "", -1, 1);
      publish((topic / "is_calibrating").c_str(), "", -1, 1);
      publish((topic / "shut").c_str(), "", -1, 1);
      break;
    }
    case SUPLA_CHANNELTYPE_IMPULSE_COUNTER: {
      if (auto handler = findChannelHandler(channel->getChannelType())) {
        handler->mqttClearChannelState(this, channel);
      }
      break;
    }
    default:
      break;
  }
}

void Supla::Protocol::Mqtt::publishHADiscoveryThermometer(
    Supla::Element *element) {
  if (element == nullptr) {
    return;
  }

  auto ch = element->getChannel();
  if (ch == nullptr) {
    return;
  }

  char objectId[30] = {};
  int subId =
      ch->getChannelType() == SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR ? 1 : 0;
  generateObjectId(objectId, element->getChannelNumber(), subId);

  auto topic = getHADiscoveryTopic("sensor", objectId);

  static const char cfg[] SUPLA_MQTT_PROGMEM =
      "{"
      "%s"
      "\"~\":\"%s/channels/%i\","
      "\"dev\":{"
      "\"ids\":\"%s\","
      "\"mf\":\"%s\","
      "\"name\":\"%s\","
      "\"sw\":\"%s\""
      "},"
      "\"name\":\"#%i Temperature\","
      "\"uniq_id\":\"supla_%s\","
      "\"dev_cla\":\"temperature\","
      "\"unit_of_meas\":\"°C\","
      "\"stat_cla\":\"measurement\","
      "%s"
      "\"qos\":0,"
      "\"ret\":false,"
      "\"opt\":false,"
      "\"stat_t\":\"~/state/temperature\""
      "}";

  char expireAfter[40] = {};
  getHAExpireAfter(ch, expireAfter, sizeof(expireAfter));

  size_t bufferSize = 0;
  char *payload = {};

  for (int i = 0; i < 2; i++) {
    const int written =
        SUPLA_MQTT_SNPRINTF(
            payload,
            bufferSize,
            cfg,
            getHAAvailability(ch),
            prefix,
            ch->getChannelNumber(),
            hostname,
            getManufacturer(Supla::RegisterDevice::getManufacturerId()),
            Supla::RegisterDevice::getName(),
            Supla::RegisterDevice::getSoftVer(),
            element->getChannelNumber(),

            objectId,
            expireAfter);

    if (written < 0 ||
        (i != 0 && static_cast<size_t>(written) >= bufferSize)) {
      delete[] payload;
      return;
    }

    if (i == 0) {
      bufferSize = static_cast<size_t>(written) + 1;
      payload = new char[bufferSize];
      if (payload == nullptr) {
        return;
      }
    }
  }

  publish(topic.c_str(), payload, -1, 1, true);

  delete[] payload;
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
  // "homeassistant/%s/supla/%02x%02x%02x%02x%02x%02x_%i_%i/config";
  MqttTopic topic("homeassistant");
  topic = topic / type / "supla" / objectId / "config";
  return topic;
}

void Supla::Protocol::Mqtt::publishHADiscoveryHumidity(
    Supla::Element *element) {
  if (element == nullptr) {
    return;
  }

  auto ch = element->getChannel();
  if (ch == nullptr) {
    return;
  }

  char objectId[30] = {};
  generateObjectId(objectId, element->getChannelNumber(), 0);

  auto topic = getHADiscoveryTopic("sensor", objectId);

  static const char cfg[] SUPLA_MQTT_PROGMEM =
      "{"
      "%s"
      "\"~\":\"%s/channels/%i\","
      "\"dev\":{"
      "\"ids\":\"%s\","
      "\"mf\":\"%s\","
      "\"name\":\"%s\","
      "\"sw\":\"%s\""
      "},"
      "\"name\":\"#%i Humidity\","
      "\"dev_cla\":\"humidity\","
      "\"stat_cla\":\"measurement\","
      "\"unit_of_meas\":\"%%\","
      "\"uniq_id\":\"supla_%s\","
      "%s"
      "\"qos\":0,"
      "\"ret\":false,"
      "\"opt\":false,"
      "\"stat_t\":\"~/state/humidity\""
      "}";

  char expireAfter[40] = {};
  getHAExpireAfter(ch, expireAfter, sizeof(expireAfter));

  size_t bufferSize = 0;
  char *payload = {};

  for (int i = 0; i < 2; i++) {
    const int written =
        SUPLA_MQTT_SNPRINTF(
            payload,
            bufferSize,
            cfg,
            getHAAvailability(ch),
            prefix,
            ch->getChannelNumber(),
            hostname,
            getManufacturer(Supla::RegisterDevice::getManufacturerId()),
            Supla::RegisterDevice::getName(),
            Supla::RegisterDevice::getSoftVer(),
            element->getChannelNumber(),
            objectId,
            expireAfter);

    if (written < 0 ||
        (i != 0 && static_cast<size_t>(written) >= bufferSize)) {
      delete[] payload;
      return;
    }

    if (i == 0) {
      bufferSize = static_cast<size_t>(written) + 1;
      payload = new char[bufferSize];
      if (payload == nullptr) {
        return;
      }
    }
  }

  publish(topic.c_str(), payload, -1, 1, true);

  delete[] payload;
}

const char *Supla::Protocol::Mqtt::getActionTriggerType(uint8_t actionIdx) {
  switch (actionIdx) {
    case 0:
      return "button_long_press";
    case 1:
      return "button_short_press";
    case 2:
      return "button_double_press";
    case 3:
      return "button_triple_press";
    case 4:
      return "button_quadruple_press";
    case 5:
      return "button_quintuple_press";
    case 6:
      return "button_turn_on";
    case 7:
      return "button_turn_off";
    default:
      return "undefined";
  }
}

bool Supla::Protocol::Mqtt::isActionTriggerEnabled(Supla::Channel *ch,
                                                   uint8_t actionIdx) {
  if (ch == nullptr) {
    return false;
  }
  if (actionIdx > 7) {
    return false;
  }

  auto atCaps = ch->getActionTriggerCaps();

  switch (actionIdx) {
    case 0:
      return (atCaps & SUPLA_ACTION_CAP_HOLD);
    case 1:
      return (atCaps & SUPLA_ACTION_CAP_TOGGLE_x1) ||
             (atCaps & SUPLA_ACTION_CAP_SHORT_PRESS_x1);
    case 2:
      return (atCaps & SUPLA_ACTION_CAP_TOGGLE_x2) ||
             (atCaps & SUPLA_ACTION_CAP_SHORT_PRESS_x2);
    case 3:
      return (atCaps & SUPLA_ACTION_CAP_TOGGLE_x3) ||
             (atCaps & SUPLA_ACTION_CAP_SHORT_PRESS_x3);
    case 4:
      return (atCaps & SUPLA_ACTION_CAP_TOGGLE_x4) ||
             (atCaps & SUPLA_ACTION_CAP_SHORT_PRESS_x4);
    case 5:
      return (atCaps & SUPLA_ACTION_CAP_TOGGLE_x5) ||
             (atCaps & SUPLA_ACTION_CAP_SHORT_PRESS_x5);
    case 6:
      return (atCaps & SUPLA_ACTION_CAP_TURN_ON);
    case 7:
      return (atCaps & SUPLA_ACTION_CAP_TURN_OFF);
  }
  return false;
}

void Supla::Protocol::Mqtt::publishHADiscoveryActionTrigger(
    Supla::Element *element) {
  if (element == nullptr) {
    return;
  }

  auto ch = element->getChannel();
  if (ch == nullptr) {
    return;
  }

  buttonNumber++;

  for (int actionIdx = 0; actionIdx < 8; actionIdx++) {
    char objectId[30] = {};
    generateObjectId(objectId, element->getChannelNumber(), actionIdx);

    auto topic = getHADiscoveryTopic("device_automation", objectId);

    bool enabled = isActionTriggerEnabled(ch, actionIdx);

    if (enabled) {
      static const char cfg[] SUPLA_MQTT_PROGMEM =
          "{"
          "\"dev\":{"
          "\"ids\":\"%s\","
          "\"mf\":\"%s\","
          "\"name\":\"%s\","
          "\"sw\":\"%s\""
          "},"
          "\"automation_type\":\"trigger\","
          "\"topic\":\"%s/channels/%i/%s\","
          "\"type\":\"%s\","
          "\"subtype\":\"button_%i\","
          "\"payload\":\"%s\","
          "\"qos\":0,"
          "\"ret\":false"
          "}";

      size_t bufferSize = 0;
      char *payload = {};
      const char *atType = getActionTriggerType(actionIdx);

      for (int i = 0; i < 2; i++) {
        const int written =
            SUPLA_MQTT_SNPRINTF(
                payload,
                bufferSize,
                cfg,
                hostname,
                getManufacturer(Supla::RegisterDevice::getManufacturerId()),
                Supla::RegisterDevice::getName(),
                Supla::RegisterDevice::getSoftVer(),
                prefix,
                ch->getChannelNumber(),
                atType,
                atType,
                buttonNumber,
                atType);

        if (written < 0 ||
            (i != 0 && static_cast<size_t>(written) >= bufferSize)) {
          delete[] payload;
          return;
        }

        if (i == 0) {
          bufferSize = static_cast<size_t>(written) + 1;
          payload = new char[bufferSize];
          if (payload == nullptr) {
            return;
          }
        }
      }

      publish(topic.c_str(), payload, -1, 1, true);

      delete[] payload;
    } else {
      // disabled action
      publish(topic.c_str(), "", -1, 1, true);
    }
  }
}

bool Supla::Protocol::Mqtt::isUpdatePending() {
  return Supla::Element::IsAnyUpdatePending();
}

void Supla::Protocol::Mqtt::sendActionTrigger(uint8_t channelNumber,
                                              uint32_t actionId) {
  if (!isRegisteredAndReady()) {
    return;
  }

  uint8_t actionIdx = 0;
  switch (actionId) {
    case SUPLA_ACTION_CAP_HOLD:
      actionIdx = 0;
      break;
    case SUPLA_ACTION_CAP_TOGGLE_x1:
    case SUPLA_ACTION_CAP_SHORT_PRESS_x1:
      actionIdx = 1;
      break;
    case SUPLA_ACTION_CAP_TOGGLE_x2:
    case SUPLA_ACTION_CAP_SHORT_PRESS_x2:
      actionIdx = 2;
      break;
    case SUPLA_ACTION_CAP_TOGGLE_x3:
    case SUPLA_ACTION_CAP_SHORT_PRESS_x3:
      actionIdx = 3;
      break;
    case SUPLA_ACTION_CAP_TOGGLE_x4:
    case SUPLA_ACTION_CAP_SHORT_PRESS_x4:
      actionIdx = 4;
      break;
    case SUPLA_ACTION_CAP_TOGGLE_x5:
    case SUPLA_ACTION_CAP_SHORT_PRESS_x5:
      actionIdx = 5;
      break;
    case SUPLA_ACTION_CAP_TURN_ON:
      actionIdx = 6;
      break;
    case SUPLA_ACTION_CAP_TURN_OFF:
      actionIdx = 7;
      break;

    default:
      SUPLA_LOG_WARNING("Mqtt: invalid actionId %d", actionId);
      actionIdx = 8;
      break;
  }
  const char *actionString = getActionTriggerType(actionIdx);
  auto topic = MqttTopic("channels") / channelNumber / actionString;
  publish(topic.c_str(), actionString, -1, 0);
}

void Supla::Protocol::Mqtt::publishHADiscoveryEMParameter(
    Supla::Element *element,
    int parameterId,
    const char *parameterName,
    const char *units,
    Supla::Protocol::HAStateClass stateClass,
    Supla::Protocol::HADeviceClass deviceClass) {
  if (element == nullptr) {
    return;
  }
  auto ch = element->getChannel();
  if (ch == nullptr) {
    return;
  }

  int phase = (parameterId + 12 - 5) / 12;

  char phaseStr[11] = {};  // " - Phase x" - 10 chars + null byte
  if (phase > 0 && phase < 4) {
    snprintf(phaseStr, sizeof(phaseStr), " - Phase %d", phase);
  }

  char humanReadableParameterName[200] = {};
  snprintf(humanReadableParameterName,
           sizeof(humanReadableParameterName),
           "%s%s",
           parameterName,
           phaseStr);
  humanReadableParameterName[0] -= 32;  // capitalize first char in name
  for (int i = 0; humanReadableParameterName[i] != 0; i++) {
    if (humanReadableParameterName[i] == '_') {
      humanReadableParameterName[i] = ' ';
    }
  }

  char phaseTopicPart[10] = {};  // "phases/x/" - 9 chars + null byte
  if (phase > 0 && phase < 4) {
    snprintf(phaseTopicPart, sizeof(phaseTopicPart), "phases/%d/", phase);
  }

  char objectId[30] = {};
  generateObjectId(objectId, element->getChannelNumber(), parameterId);

  auto topic = getHADiscoveryTopic("sensor", objectId);

  static const char cfg[] SUPLA_MQTT_PROGMEM =
      "{"
      "%s"
      "\"~\":\"%s/channels/%i\","
      "\"dev\":{"
      "\"ids\":\"%s\","
      "\"mf\":\"%s\","
      "\"name\":\"%s\","
      "\"sw\":\"%s\""
      "},"
      "\"name\":\"#%i Electricity Meter (%s)\","
      "\"uniq_id\":\"supla_%s\","
      "\"qos\":0,"
      "\"unit_of_meas\": \"%s\","
      "%s"
      "\"stat_t\":\"~/state/%s%s\""
      "%s%s"
      "}";

  char expireAfter[40] = {};
  getHAExpireAfter(ch, expireAfter, sizeof(expireAfter));

  size_t bufferSize = 0;
  char *payload = {};

  for (int i = 0; i < 2; i++) {
    const int written =
        SUPLA_MQTT_SNPRINTF(
            payload,
            bufferSize,
            cfg,
            getHAAvailability(ch),
            prefix,
            ch->getChannelNumber(),
            hostname,
            getManufacturer(Supla::RegisterDevice::getManufacturerId()),
            Supla::RegisterDevice::getName(),
            Supla::RegisterDevice::getSoftVer(),
            element->getChannelNumber(),
            humanReadableParameterName,
            objectId,
            units,
            expireAfter,
            phaseTopicPart,
            parameterName,
            getStateClassStr(stateClass),
            getDeviceClassStr(deviceClass));

    if (written < 0 ||
        (i != 0 && static_cast<size_t>(written) >= bufferSize)) {
      delete[] payload;
      return;
    }

    if (i == 0) {
      bufferSize = static_cast<size_t>(written) + 1;
      payload = new char[bufferSize];
      if (payload == nullptr) {
        return;
      }
    }
  }

  publish(topic.c_str(), payload, -1, 1, true);

  delete[] payload;
}

void Supla::Protocol::Mqtt::publishHADiscoveryEM(Supla::Element *element) {
  if (element == nullptr) {
    return;
  }

  auto ch = element->getChannel();
  if (ch == nullptr) {
    return;
  }

  TElectricityMeter_ExtendedValue_V3 extEMValue = {};

  if (!ch->getExtValueAsElectricityMeter(&extEMValue)) {
    SUPLA_LOG_DEBUG("Mqtt: failed to obtain ext EM value");
    return;
  }

  int parameterId = 1;
  if (ElectricityMeter::isFwdActEnergyUsed(extEMValue)) {
    publishHADiscoveryEMParameter(element,
                                  parameterId,
                                  "total_forward_active_energy",
                                  "kWh",
                                  Supla::Protocol::HAStateClass_TotalIncreasing,
                                  Supla::Protocol::HADeviceClass_Energy);
  }

  parameterId++;
  if (ElectricityMeter::isRvrActEnergyUsed(extEMValue)) {
    publishHADiscoveryEMParameter(element,
                                  parameterId,
                                  "total_reverse_active_energy",
                                  "kWh",
                                  Supla::Protocol::HAStateClass_TotalIncreasing,
                                  Supla::Protocol::HADeviceClass_Energy);
  }

  parameterId++;
  if (ElectricityMeter::isFwdBalancedActEnergyUsed(extEMValue)) {
    publishHADiscoveryEMParameter(element,
                                  parameterId,
                                  "total_forward_balanced_active_energy",
                                  "kWh",
                                  Supla::Protocol::HAStateClass_TotalIncreasing,
                                  Supla::Protocol::HADeviceClass_Energy);
  }

  parameterId++;
  if (ElectricityMeter::isRvrBalancedActEnergyUsed(extEMValue)) {
    publishHADiscoveryEMParameter(element,
                                  parameterId,
                                  "total_reverse_balanced_active_energy",
                                  "kWh",
                                  Supla::Protocol::HAStateClass_TotalIncreasing,
                                  Supla::Protocol::HADeviceClass_Energy);
  }

  for (int phase = 0; phase < MAX_PHASES; phase++) {
    if ((phase == 0 &&
         ch->getFlags() & SUPLA_CHANNEL_FLAG_PHASE1_UNSUPPORTED) ||
        (phase == 1 &&
         ch->getFlags() & SUPLA_CHANNEL_FLAG_PHASE2_UNSUPPORTED) ||
        (phase == 2 &&
         ch->getFlags() & SUPLA_CHANNEL_FLAG_PHASE3_UNSUPPORTED)) {
      SUPLA_LOG_DEBUG("Mqtt: phase %d disabled, skipping", phase);
      parameterId += 12;
      continue;
    }

    parameterId++;
    if (ElectricityMeter::isFwdActEnergyUsed(extEMValue)) {
      publishHADiscoveryEMParameter(
          element,
          parameterId,
          "total_forward_active_energy",
          "kWh",
          Supla::Protocol::HAStateClass_TotalIncreasing,
          Supla::Protocol::HADeviceClass_Energy);
    }

    parameterId++;
    if (ElectricityMeter::isRvrActEnergyUsed(extEMValue)) {
      publishHADiscoveryEMParameter(
          element,
          parameterId,
          "total_reverse_active_energy",
          "kWh",
          Supla::Protocol::HAStateClass_TotalIncreasing,
          Supla::Protocol::HADeviceClass_Energy);
    }

    parameterId++;
    if (ElectricityMeter::isFwdReactEnergyUsed(extEMValue)) {
      publishHADiscoveryEMParameter(
          element,
          parameterId,
          "total_forward_reactive_energy",
          "kvarh",
          Supla::Protocol::HAStateClass_TotalIncreasing,
          Supla::Protocol::HADeviceClass_ReactiveEnergy);
    }

    parameterId++;
    if (ElectricityMeter::isRvrReactEnergyUsed(extEMValue)) {
      publishHADiscoveryEMParameter(
          element,
          parameterId,
          "total_reverse_reactive_energy",
          "kvarh",
          Supla::Protocol::HAStateClass_TotalIncreasing,
          Supla::Protocol::HADeviceClass_ReactiveEnergy);
    }

    parameterId++;
    if (ElectricityMeter::isFreqUsed(extEMValue)) {
      publishHADiscoveryEMParameter(element,
                                    parameterId,
                                    "frequency",
                                    "Hz",
                                    Supla::Protocol::HAStateClass_Measurement,
                                    Supla::Protocol::HADeviceClass_Frequency);
    }

    parameterId++;
    if (ElectricityMeter::isVoltageUsed(extEMValue)) {
      publishHADiscoveryEMParameter(element,
                                    parameterId,
                                    "voltage",
                                    "V",
                                    Supla::Protocol::HAStateClass_Measurement,
                                    Supla::Protocol::HADeviceClass_Voltage);
    }

    parameterId++;
    if (ElectricityMeter::isCurrentUsed(extEMValue)) {
      publishHADiscoveryEMParameter(element,
                                    parameterId,
                                    "current",
                                    "A",
                                    Supla::Protocol::HAStateClass_Measurement,
                                    Supla::Protocol::HADeviceClass_Current);
    }

    parameterId++;
    if (ElectricityMeter::isPowerActiveUsed(extEMValue)) {
      publishHADiscoveryEMParameter(element,
                                    parameterId,
                                    "power_active",
                                    "W",
                                    Supla::Protocol::HAStateClass_Measurement,
                                    Supla::Protocol::HADeviceClass_Power);
    }

    parameterId++;
    if (ElectricityMeter::isPowerReactiveUsed(extEMValue)) {
      publishHADiscoveryEMParameter(
          element,
          parameterId,
          "power_reactive",
          "var",
          Supla::Protocol::HAStateClass_Measurement,
          Supla::Protocol::HADeviceClass_ReactivePower);
    }

    parameterId++;
    if (ElectricityMeter::isPowerApparentUsed(extEMValue)) {
      publishHADiscoveryEMParameter(
          element,
          parameterId,
          "power_apparent",
          "VA",
          Supla::Protocol::HAStateClass_Measurement,
          Supla::Protocol::HADeviceClass_ApparentPower);
    }

    parameterId++;
    if (ElectricityMeter::isPowerFactorUsed(extEMValue)) {
      publishHADiscoveryEMParameter(element,
                                    parameterId,
                                    "power_factor",
                                    "",
                                    Supla::Protocol::HAStateClass_Measurement,
                                    Supla::Protocol::HADeviceClass_PowerFactor);
    }

    parameterId++;
    if (ElectricityMeter::isPhaseAngleUsed(extEMValue)) {
      publishHADiscoveryEMParameter(element,
                                    parameterId,
                                    "phase_angle",
                                    "°",
                                    Supla::Protocol::HAStateClass_Measurement,
                                    Supla::Protocol::HADeviceClass_None);
    }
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

  auto element = Supla::Element::getElementByChannelNumber(channelNumber);
  if (element == nullptr) {
    return;
  }
  auto ch = element->getChannelByChannelNumber(channelNumber);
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

  auto element = Supla::Element::getElementByChannelNumber(channelNumber);
  if (element == nullptr) {
    return;
  }
  auto ch = element->getChannelByChannelNumber(channelNumber);
  if (ch == nullptr || !ch->isStateOnline() ||
      ch->isStateOnlineAndNotAvailable()) {
    return;
  }

  publishExtendedChannelState(channelNumber);
}

const char *Supla::Protocol::Mqtt::getStateClassStr(
    Supla::Protocol::HAStateClass stateClass) {
  switch (stateClass) {
    case HAStateClass_Measurement:
      return ",\"stat_cla\":\"measurement\"";
    case HAStateClass_Total:
      return ",\"stat_cla\":\"total\"";
    case HAStateClass_TotalIncreasing:
      return ",\"stat_cla\":\"total_increasing\"";
    case HAStateClass_None:
    default:
      return "";
  }
}

const char *Supla::Protocol::Mqtt::getDeviceClassStr(
    Supla::Protocol::HADeviceClass deviceClass) {
  switch (deviceClass) {
    case HADeviceClass_Energy:
      return ",\"dev_cla\":\"energy\"";
    case HADeviceClass_ReactiveEnergy:
      return ",\"dev_cla\":\"reactive_energy\"";
    case HADeviceClass_ApparentPower:
      return ",\"dev_cla\":\"apparent_power\"";
    case HADeviceClass_Voltage:
      return ",\"dev_cla\":\"voltage\"";
    case HADeviceClass_Current:
      return ",\"dev_cla\":\"current\"";
    case HADeviceClass_Frequency:
      return ",\"dev_cla\":\"frequency\"";
    case HADeviceClass_PowerFactor:
      return ",\"dev_cla\":\"power_factor\"";
    case HADeviceClass_Power:
      return ",\"dev_cla\":\"power\"";
    case HADeviceClass_ReactivePower:
      return ",\"dev_cla\":\"reactive_power\"";
    case HADeviceClass_Outlet:
      return ",\"dev_cla\":\"outlet\"";
    case HADeviceClass_Gate:
      return ",\"dev_cla\":\"gate\"";
    case HADeviceClass_Door:
      return ",\"dev_cla\":\"door\"";
    case HADeviceClass_Garage:
      return ",\"dev_cla\":\"garage\"";
    case HADeviceClass_GarageDoor:
      return ",\"dev_cla\":\"garage_door\"";
    case HADeviceClass_Moisture:
      return ",\"dev_cla\":\"moisture\"";
    case HADeviceClass_Window:
      return ",\"dev_cla\":\"window\"";
    case HADeviceClass_Awning:
      return ",\"dev_cla\":\"awning\"";
    case HADeviceClass_Blind:
      return ",\"dev_cla\":\"blind\"";
    case HADeviceClass_Curtain:
      return ",\"dev_cla\":\"curtain\"";
    case HADeviceClass_Shutter:
      return ",\"dev_cla\":\"shutter\"";
    case HADeviceClass_Shade:
      return ",\"dev_cla\":\"shade\"";
    case HADeviceClass_None:
      return "";
  }
  return "";
}

void Mqtt::publishHADiscoveryRGB(Supla::Element *element) {
  if (element == nullptr) {
    return;
  }

  auto ch = element->getChannel();
  if (ch == nullptr) {
    return;
  }

  char objectId[30] = {};
  int subId = ch->getChannelType() == SUPLA_CHANNELTYPE_DIMMERANDRGBLED ? 1 : 0;
  generateObjectId(objectId, element->getChannelNumber(), subId);

  auto topic = getHADiscoveryTopic("light", objectId);

  static const char cfg[] SUPLA_MQTT_PROGMEM =
      "{"
      "%s"
      "\"~\":\"%s/channels/%i\","
      "\"dev\":{"
      "\"ids\":\"%s\","
      "\"mf\":\"%s\","
      "\"name\":\"%s\","
      "\"sw\":\"%s\""
      "},"
      "\"name\":\"RGB Lighting\","
      "\"uniq_id\":\"supla_%s\","
      "\"qos\":0,"
      "\"ret\":false,"
      "\"opt\":false,"
      "\"stat_t\":\"~/state%s/on\","
      "\"cmd_t\":\"~/execute_action%s\","
      "\"pl_on\":\"TURN_ON\","
      "\"pl_off\":\"TURN_OFF\","
      "\"stat_val_tpl\":\"{%% if value == \\\"true\\\" %%}TURN_ON{%% else "
      "%%}TURN_OFF{%% endif %%}\","
      "\"on_cmd_type\":\"last\","
      "\"bri_cmd_t\":\"~/set/color_brightness\","
      "\"bri_scl\":100,"
      "\"bri_stat_t\":\"~/state/color_brightness\","
      "\"rgb_stat_t\":\"~/state/color\","
      "\"rgb_cmd_t\":\"~/set/color\""
      "}";

  size_t bufferSize = 0;
  char *payload = {};

  for (int i = 0; i < 2; i++) {
    const int written =
        SUPLA_MQTT_SNPRINTF(
            payload,
            bufferSize,
            cfg,
            getHAAvailability(ch),
            prefix,
            ch->getChannelNumber(),
            hostname,
            getManufacturer(Supla::RegisterDevice::getManufacturerId()),
            Supla::RegisterDevice::getName(),
            Supla::RegisterDevice::getSoftVer(),
            objectId,
            subId == 1 ? "/rgb" : "",
            subId == 1 ? "/rgb" : "");

    if (written < 0 ||
        (i != 0 && static_cast<size_t>(written) >= bufferSize)) {
      delete[] payload;
      return;
    }

    if (i == 0) {
      bufferSize = static_cast<size_t>(written) + 1;
      payload = new char[bufferSize];
      if (payload == nullptr) {
        return;
      }
    }
  }

  publish(topic.c_str(), payload, -1, 1, true);

  delete[] payload;
}

void Mqtt::publishHADiscoveryDimmer(Supla::Element *element) {
  if (element == nullptr) {
    return;
  }

  auto ch = element->getChannel();
  if (ch == nullptr) {
    return;
  }

  bool subchannels = ch->getChannelType() == SUPLA_CHANNELTYPE_DIMMERANDRGBLED;
  char objectId[30] = {};
  generateObjectId(objectId, element->getChannelNumber(), 0);

  auto topic = getHADiscoveryTopic("light", objectId);

  static const char cfg[] SUPLA_MQTT_PROGMEM =
      "{"
      "%s"
      "\"~\":\"%s/channels/%i\","
      "\"dev\":{"
      "\"ids\":\"%s\","
      "\"mf\":\"%s\","
      "\"name\":\"%s\","
      "\"sw\":\"%s\""
      "},"
      "\"name\":\"Dimmer\","
      "\"uniq_id\":\"supla_%s\","
      "\"qos\":0,"
      "\"ret\":false,"
      "\"opt\":false,"
      "\"stat_t\":\"~/state%s/on\","
      "\"cmd_t\":\"~/execute_action%s\","
      "\"pl_on\":\"TURN_ON\","
      "\"pl_off\":\"TURN_OFF\","
      "\"stat_val_tpl\":\"{%% if value == \\\"true\\\" %%}TURN_ON{%% else "
      "%%}TURN_OFF{%% endif %%}\","
      "\"on_cmd_type\":\"last\","
      "\"bri_cmd_t\":\"~/set/brightness\","
      "\"bri_scl\":100,"
      "\"bri_stat_t\":\"~/state/brightness\""
      "}";

  size_t bufferSize = 0;
  char *payload = {};

  for (int i = 0; i < 2; i++) {
    const int written =
        SUPLA_MQTT_SNPRINTF(
            payload,
            bufferSize,
            cfg,
            getHAAvailability(ch),
            prefix,
            ch->getChannelNumber(),
            hostname,
            getManufacturer(Supla::RegisterDevice::getManufacturerId()),
            Supla::RegisterDevice::getName(),
            Supla::RegisterDevice::getSoftVer(),
            objectId,
            subchannels ? "/dimmer" : "",
            subchannels ? "/dimmer" : "");

    if (written < 0 ||
        (i != 0 && static_cast<size_t>(written) >= bufferSize)) {
      delete[] payload;
      return;
    }

    if (i == 0) {
      bufferSize = static_cast<size_t>(written) + 1;
      payload = new char[bufferSize];
      if (payload == nullptr) {
        return;
      }
    }
  }

  publish(topic.c_str(), payload, -1, 1, true);

  delete[] payload;
}

void Mqtt::processRelayRequest(const char *part,
                               const char *payload,
                               Supla::Element *element,
                               Supla::Channel *channel) {
  TSD_SuplaChannelNewValue newValue = {};
  if (channel != nullptr) {
    newValue.ChannelNumber = channel->getChannelNumber();
  }
  element->fillSuplaChannelNewValue(&newValue);

  if (strcmp(part, "set/on") == 0) {
    if (isPayloadOn(payload)) {
      newValue.value[0] = 1;
    } else {
      newValue.value[0] = 0;
    }
    element->handleNewValueFromServer(&newValue);
  } else if (strcmp(part, "execute_action") == 0) {
    if (strncmpInsensitive(payload, "turn_on", 8) == 0) {
      newValue.value[0] = 1;
      element->handleNewValueFromServer(&newValue);
    } else if (strncmpInsensitive(payload, "turn_off", 9) == 0) {
      newValue.value[0] = 0;
      element->handleNewValueFromServer(&newValue);
    } else if (strncmpInsensitive(payload, "toggle", 7) == 0) {
      newValue.value[0] =
          channel != nullptr && channel->getValueBool() ? 0 : 1;
      element->handleNewValueFromServer(&newValue);
    } else {
      SUPLA_LOG_DEBUG("Mqtt: unsupported action %s", payload);
    }
  } else {
    SUPLA_LOG_DEBUG("Mqtt: received unsupported topic %s", part);
  }
}

void Mqtt::processRollerShutterRequest(const char *part,
                                       const char *payload,
                                       Supla::Element *element,
                                       int channelNumber) {
  TSD_SuplaChannelNewValue newValue = {};
  newValue.ChannelNumber = channelNumber;
  element->fillSuplaChannelNewValue(&newValue);

  newValue.value[0] = -1;  // position setting (-1 ignores it)
  newValue.value[1] = -1;  // tilt setting (-1 ignores it)

  if (strcmp(part, "set/closing_percentage") == 0) {
    int closingPercentage = stringToInt(payload);
    if (closingPercentage >= 0 && closingPercentage <= 100) {
      newValue.value[0] = closingPercentage + 10;
    }
    element->handleNewValueFromServer(&newValue);
  } else if (strcmp(part, "set/tilt") == 0) {
    int tilt = 0;
    if (parsePercentage(payload, &tilt)) {
      newValue.value[1] = tilt + 10;
      element->handleNewValueFromServer(&newValue);
    } else {
      SUPLA_LOG_WARNING("Mqtt: invalid roller shutter tilt value");
    }
  } else if (strcmp(part, "execute_action") == 0) {
    if (strncmpInsensitive(payload, "stop", 5) == 0) {
      newValue.value[0] = 0;  // STOP
      element->handleNewValueFromServer(&newValue);
    } else if (strncmpInsensitive(payload, "reveal", 7) == 0) {
      newValue.value[0] = 10;  // set position to 0
      element->handleNewValueFromServer(&newValue);
    } else if (strncmpInsensitive(payload, "shut", 5) == 0) {
      newValue.value[0] = 110;  // set position to 100
      element->handleNewValueFromServer(&newValue);
    } else if (strncmpInsensitive(payload, "calibrate", 10) == 0 ||
               strncmpInsensitive(payload, "recalibrate", 12) == 0) {
      // recalibrate
      TSD_DeviceCalCfgRequest request = {};
      request.ChannelNumber = channelNumber;
      request.Command = SUPLA_CALCFG_CMD_RECALIBRATE;
      // MQTT broker credentials and ACLs are the authorization boundary here.
      // CALCFG requires this flag for recalibration, so it is set intentionally
      // for the locally generated MQTT request.
      request.SuperUserAuthorized = 1;
      element->handleCalcfgFromServer(&request);
    } else {
      SUPLA_LOG_DEBUG("Mqtt: unsupported action %s", payload);
    }
  } else {
    SUPLA_LOG_DEBUG("Mqtt: received unsupported topic %s", part);
  }
}

void Mqtt::processRGBWRequest(const char *part,
                              const char *payload,
                              Supla::Element *element,
                              int channelNumber) {
  TSD_SuplaChannelNewValue newValue = {};
  newValue.ChannelNumber = channelNumber;
  element->fillSuplaChannelNewValue(&newValue);

  if (strcmp(part, "set/color_brightness") == 0) {
    int brightness = stringToInt(payload);
    if (brightness >= 0 && brightness <= 100) {
      newValue.value[1] = brightness;
      newValue.value[6] = RGBW_COMMAND_SET_COLOR_BRIGHTNESS_WITHOUT_TURN_ON;
      element->handleNewValueFromServer(&newValue);
    }
  } else if (strcmp(part, "set/brightness") == 0) {
    int brightness = stringToInt(payload);
    if (brightness >= 0 && brightness <= 100) {
      newValue.value[0] = brightness;
      newValue.value[6] = RGBW_COMMAND_SET_BRIGHTNESS_WITHOUT_TURN_ON;
      element->handleNewValueFromServer(&newValue);
    }
  } else if (strcmp(part, "execute_action/rgb") == 0) {
    if (strncmpInsensitive(payload, "turn_on", 8) == 0) {
      newValue.value[6] = RGBW_COMMAND_TURN_ON_RGB;
    } else if (strncmpInsensitive(payload, "turn_off", 9) == 0) {
      newValue.value[6] = RGBW_COMMAND_TURN_OFF_RGB;
    } else if (strncmpInsensitive(payload, "toggle", 7) == 0) {
      newValue.value[6] = RGBW_COMMAND_TOGGLE_RGB;
    } else {
      SUPLA_LOG_DEBUG("Mqtt: unsupported action %s", payload);
      return;
    }
    element->handleNewValueFromServer(&newValue);
  } else if (strcmp(part, "execute_action/dimmer") == 0) {
    if (strncmpInsensitive(payload, "turn_on", 8) == 0) {
      newValue.value[6] = RGBW_COMMAND_TURN_ON_DIMMER;
    } else if (strncmpInsensitive(payload, "turn_off", 9) == 0) {
      newValue.value[6] = RGBW_COMMAND_TURN_OFF_DIMMER;
    } else if (strncmpInsensitive(payload, "toggle", 7) == 0) {
      newValue.value[6] = RGBW_COMMAND_TOGGLE_DIMMER;
    } else {
      SUPLA_LOG_DEBUG("Mqtt: unsupported action %s", payload);
      return;
    }
    element->handleNewValueFromServer(&newValue);
  } else if (strcmp(part, "set/color") == 0) {
    SUPLA_LOG_DEBUG("PAYLOAD %s", payload);
    uint8_t red = 0;
    uint8_t green = 0;
    uint8_t blue = 0;
    if (stringToColor(payload, &red, &green, &blue)) {
      newValue.value[2] = blue;
      newValue.value[3] = green;
      newValue.value[4] = red;
      newValue.value[6] = RGBW_COMMAND_SET_RGB_WITHOUT_TURN_ON;
      element->handleNewValueFromServer(&newValue);
    }
  }
}

void Mqtt::processRGBRequest(const char *part,
                             const char *payload,
                             Supla::Element *element,
                             int channelNumber) {
  TSD_SuplaChannelNewValue newValue = {};
  newValue.ChannelNumber = channelNumber;
  element->fillSuplaChannelNewValue(&newValue);

  if (strcmp(part, "set/color_brightness") == 0) {
    int brightness = stringToInt(payload);
    if (brightness >= 0 && brightness <= 100) {
      newValue.value[1] = brightness;
      newValue.value[6] = RGBW_COMMAND_SET_COLOR_BRIGHTNESS_WITHOUT_TURN_ON;
      element->handleNewValueFromServer(&newValue);
    }
  } else if (strcmp(part, "execute_action") == 0) {
    if (strncmpInsensitive(payload, "turn_on", 8) == 0) {
      newValue.value[6] = RGBW_COMMAND_TURN_ON_RGB;
    } else if (strncmpInsensitive(payload, "turn_off", 9) == 0) {
      newValue.value[6] = RGBW_COMMAND_TURN_OFF_RGB;
    } else if (strncmpInsensitive(payload, "toggle", 7) == 0) {
      newValue.value[6] = RGBW_COMMAND_TOGGLE_RGB;
    } else {
      SUPLA_LOG_DEBUG("Mqtt: unsupported action %s", payload);
      return;
    }
    element->handleNewValueFromServer(&newValue);
  } else if (strcmp(part, "set/color") == 0) {
    SUPLA_LOG_DEBUG("PAYLOAD %s", payload);
    uint8_t red = 0;
    uint8_t green = 0;
    uint8_t blue = 0;
    if (stringToColor(payload, &red, &green, &blue)) {
      newValue.value[2] = blue;
      newValue.value[3] = green;
      newValue.value[4] = red;
      newValue.value[6] = RGBW_COMMAND_SET_RGB_WITHOUT_TURN_ON;
      element->handleNewValueFromServer(&newValue);
    }
  }
}

void Mqtt::processDimmerRequest(const char *part,
                                const char *payload,
                                Supla::Element *element,
                                int channelNumber) {
  TSD_SuplaChannelNewValue newValue = {};
  newValue.ChannelNumber = channelNumber;
  element->fillSuplaChannelNewValue(&newValue);

  if (strcmp(part, "set/brightness") == 0) {
    int brightness = stringToInt(payload);
    if (brightness >= 0 && brightness <= 100) {
      newValue.value[0] = brightness;
      newValue.value[6] = RGBW_COMMAND_SET_BRIGHTNESS_WITHOUT_TURN_ON;
      element->handleNewValueFromServer(&newValue);
    }
  } else if (strcmp(part, "execute_action") == 0) {
    if (strncmpInsensitive(payload, "turn_on", 8) == 0) {
      newValue.value[6] = RGBW_COMMAND_TURN_ON_DIMMER;
    } else if (strncmpInsensitive(payload, "turn_off", 9) == 0) {
      newValue.value[6] = RGBW_COMMAND_TURN_OFF_DIMMER;
    } else if (strncmpInsensitive(payload, "toggle", 7) == 0) {
      newValue.value[6] = RGBW_COMMAND_TOGGLE_DIMMER;
    } else {
      SUPLA_LOG_DEBUG("Mqtt: unsupported action %s", payload);
      return;
    }
    element->handleNewValueFromServer(&newValue);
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
  if (Supla::Element::getElementByChannelNumber(channelNumber) == nullptr) {
    configChangedBit[channelNumber / 8] &= ~(1U << (channelNumber % 8));
    return;
  }
  publishChannelAvailability(channelNumber, true);
  publishHADiscovery(channelNumber);
  auto element = Supla::Element::getElementByChannelNumber(channelNumber);
  auto channel = element == nullptr
                     ? nullptr
                     : element->getChannelByChannelNumber(channelNumber);
  if (channel != nullptr && channel->isStateOnlineAndNotAvailable()) {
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
