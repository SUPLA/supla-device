// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef ARDUINO_ARCH_AVR

#include "lighting_mqtt.h"

#include <stdio.h>
#include <string.h>
#include <supla/channels/channel.h>
#include <supla/device/register_device.h>
#include <supla/element.h>
#include <supla/protocol/mqtt.h>
#include <supla/protocol/mqtt_handler_registry.h>
#include <supla/tools.h>

#include <initializer_list>
#include <new>

namespace Supla {
namespace Protocol {
namespace {

struct Capabilities {
  bool dimmer;
  bool rgb;
  bool cct;
};

Capabilities getCapabilities(const Channel *channel) {
  switch (channel->getDefaultFunction()) {
    case SUPLA_CHANNELFNC_DIMMER:
      return {true, false, false};
    case SUPLA_CHANNELFNC_DIMMER_CCT:
      return {true, false, true};
    case SUPLA_CHANNELFNC_RGBLIGHTING:
      return {false, true, false};
    case SUPLA_CHANNELFNC_DIMMERANDRGBLIGHTING:
      return {true, true, false};
    case SUPLA_CHANNELFNC_DIMMER_CCT_AND_RGB:
      return {true, true, true};
    default:
      return {};
  }
}

bool usesLegacyTopic(const Channel *channel, bool rgb) {
  return channel->getChannelType() == (rgb ? SUPLA_CHANNELTYPE_RGBLEDCONTROLLER
                                          : SUPLA_CHANNELTYPE_DIMMER);
}

const char *onTopic(const Channel *channel, bool rgb) {
  if (usesLegacyTopic(channel, rgb)) {
    return "on";
  }
  return rgb ? "rgb/on" : "dimmer/on";
}

const char *actionTopic(const Channel *channel, bool rgb) {
  if (usesLegacyTopic(channel, rgb)) {
    return "execute_action";
  }
  return rgb ? "execute_action/rgb" : "execute_action/dimmer";
}

int getSubId(const Channel *channel, bool rgb) {
  // A legacy channel keeps its original entity at 0. Combined channels
  // reserve 0 for white and 1 for RGB even when only one is active.
  if (rgb) {
    return usesLegacyTopic(channel, true) ? 0 : 1;
  }
  return usesLegacyTopic(channel, true) ? 1 : 0;
}

void updateSubscriptions(Mqtt *mqtt,
                         Channel *channel,
                         Capabilities capabilities,
                         bool subscribe) {
  auto topic = MqttTopic("channels") / channel->getChannelNumber();
  auto update = [&](const char *suffix) {
    auto command = topic / suffix;
    if (subscribe) {
      mqtt->subscribe(command.c_str());
    } else {
      mqtt->unsubscribe(command.c_str());
    }
  };

  if (capabilities.dimmer) {
    update(actionTopic(channel, false));
    update("set/brightness");
  }
  if (capabilities.rgb) {
    update(actionTopic(channel, true));
    update("set/color_brightness");
    update("set/color");
  }
  if (capabilities.cct) {
    update("set/white_temperature");
  }
}

void clearInactiveState(Mqtt *mqtt,
                        Channel *channel,
                        Capabilities capabilities) {
  auto topic = MqttTopic("channels") / channel->getChannelNumber() / "state";
  if (!capabilities.dimmer) {
    mqtt->publish((topic / "brightness").c_str(), "", -1, 1);
    mqtt->publish((topic / onTopic(channel, false)).c_str(), "", -1, 1);
  }
  if (!capabilities.rgb) {
    mqtt->publish((topic / "color_brightness").c_str(), "", -1, 1);
    mqtt->publish((topic / "color").c_str(), "", -1, 1);
    mqtt->publish((topic / onTopic(channel, true)).c_str(), "", -1, 1);
  }
  if (!capabilities.cct) {
    mqtt->publish((topic / "white_temperature").c_str(), "", -1, 1);
  }
}

}  // namespace

class LightingMqttHandler : public MqttChannelHandler {
 public:
  int mqttHandledChannelType() const override {
    return SUPLA_CHANNELTYPE_DIMMERANDRGBLED;
  }

  bool mqttHandlesChannelType(int channelType) const override {
    return channelType == SUPLA_CHANNELTYPE_DIMMERANDRGBLED ||
           channelType == SUPLA_CHANNELTYPE_DIMMER ||
           channelType == SUPLA_CHANNELTYPE_RGBLEDCONTROLLER;
  }

  void mqttPublishChannelState(Mqtt *mqtt, Element *element) override {
    auto channel = element->getChannel();
    const auto capabilities = getCapabilities(channel);
    auto topic = MqttTopic("channels") / channel->getChannelNumber() / "state";
    if (capabilities.dimmer) {
      int brightness = channel->getValueBrightness();
      mqtt->publishInt((topic / "brightness").c_str(), brightness, -1, 1);
      mqtt->publishBool((topic / onTopic(channel, false)).c_str(),
                        brightness > 0,
                        -1,
                        1);
    }
    if (capabilities.rgb) {
      int brightness = channel->getValueColorBrightness();
      mqtt->publishInt((topic / "color_brightness").c_str(), brightness, -1, 1);
      mqtt->publishBool((topic / onTopic(channel, true)).c_str(),
                        brightness > 0,
                        -1,
                        1);
      mqtt->publishColor((topic / "color").c_str(),
                         channel->getValueRed(),
                         channel->getValueGreen(),
                         channel->getValueBlue(),
                         -1,
                         1);
    }
    if (capabilities.cct) {
      mqtt->publishInt((topic / "white_temperature").c_str(),
                       channel->getValueWhiteTemperature(),
                       -1,
                       1);
    }
  }

  void mqttSubscribeChannel(Mqtt *mqtt, Element *element) override {
    auto channel = element->getChannel();
    updateSubscriptions(mqtt, channel, getCapabilities(channel), true);
  }

  void mqttUnsubscribeChannel(Mqtt *mqtt, Element *element) override {
    updateSubscriptions(mqtt, element->getChannel(), {true, true, true}, false);
  }

  bool mqttProcessData(Mqtt *,
                       const char *part,
                       const char *payload,
                       Element *element) override {
    auto channel = element->getChannel();
    const auto capabilities = getCapabilities(channel);
    TSD_SuplaChannelNewValue newValue = {};
    newValue.ChannelNumber = channel->getChannelNumber();
    element->fillSuplaChannelNewValue(&newValue);

    const bool rgbAction =
        capabilities.rgb && strcmp(part, actionTopic(channel, true)) == 0;
    const bool whiteAction =
        capabilities.dimmer && strcmp(part, actionTopic(channel, false)) == 0;
    if (rgbAction || whiteAction) {
      if (strncmpInsensitive(payload, "turn_on", sizeof("turn_on")) == 0) {
        newValue.value[6] = rgbAction ? RGBW_COMMAND_TURN_ON_RGB
                                      : RGBW_COMMAND_TURN_ON_DIMMER;
      } else if (strncmpInsensitive(payload, "turn_off", sizeof("turn_off")) ==
                 0) {
        newValue.value[6] = rgbAction ? RGBW_COMMAND_TURN_OFF_RGB
                                      : RGBW_COMMAND_TURN_OFF_DIMMER;
      } else if (strncmpInsensitive(payload, "toggle", sizeof("toggle")) == 0) {
        newValue.value[6] = rgbAction ? RGBW_COMMAND_TOGGLE_RGB
                                      : RGBW_COMMAND_TOGGLE_DIMMER;
      } else {
        return false;
      }
    } else if (capabilities.dimmer && strcmp(part, "set/brightness") == 0) {
      int brightness = 0;
      if (!Mqtt::parsePercentage(payload, &brightness)) {
        return false;
      }
      newValue.value[0] = brightness;
      newValue.value[6] = RGBW_COMMAND_SET_BRIGHTNESS_WITHOUT_TURN_ON;
    } else if (capabilities.rgb && strcmp(part, "set/color_brightness") == 0) {
      int brightness = 0;
      if (!Mqtt::parsePercentage(payload, &brightness)) {
        return false;
      }
      newValue.value[1] = brightness;
      newValue.value[6] = RGBW_COMMAND_SET_COLOR_BRIGHTNESS_WITHOUT_TURN_ON;
    } else if (capabilities.rgb && strcmp(part, "set/color") == 0) {
      uint8_t red = 0;
      uint8_t green = 0;
      uint8_t blue = 0;
      if (!stringToColor(payload, &red, &green, &blue)) {
        return false;
      }
      newValue.value[2] = blue;
      newValue.value[3] = green;
      newValue.value[4] = red;
      newValue.value[6] = RGBW_COMMAND_SET_RGB_WITHOUT_TURN_ON;
    } else if (capabilities.cct && strcmp(part, "set/white_temperature") == 0) {
      int temperature = 0;
      if (!Mqtt::parsePercentage(payload, &temperature)) {
        return false;
      }
      newValue.value[7] = temperature;
      newValue.value[6] = RGBW_COMMAND_SET_WHITE_TEMPERATURE_WITHOUT_TURN_ON;
    } else {
      return false;
    }

    element->handleNewValueFromServer(&newValue);
    return true;
  }

  void mqttPublishHADiscovery(Mqtt *mqtt, Element *element) override {
    auto channel = element->getChannel();
    const auto capabilities = getCapabilities(channel);
    if (capabilities.dimmer) {
      publishLightDiscovery(mqtt, channel, false, capabilities.cct);
    }
    if (capabilities.rgb) {
      publishLightDiscovery(mqtt, channel, true, false);
    }
  }

  void mqttClearChannelState(Mqtt *mqtt, Channel *channel) override {
    clearInactiveState(mqtt, channel, {});
  }

  void mqttClearHADiscovery(Mqtt *mqtt, Channel *channel) override {
    clearInactiveDiscovery(mqtt, channel, {});
  }

  void mqttReconcileChannel(Mqtt *mqtt, Channel *channel) override {
    const auto capabilities = getCapabilities(channel);
    updateSubscriptions(mqtt, channel, {true, true, true}, false);
    clearInactiveState(mqtt, channel, capabilities);
    clearInactiveDiscovery(mqtt, channel, capabilities);
  }

 private:
  static void clearInactiveDiscovery(Mqtt *mqtt,
                                     Channel *channel,
                                     Capabilities capabilities) {
    for (bool rgb : {false, true}) {
      if (rgb ? capabilities.rgb : capabilities.dimmer) {
        continue;
      }
      char objectId[30] = {};
      mqtt->generateObjectId(
          objectId, channel->getChannelNumber(), getSubId(channel, rgb));
      auto topic = mqtt->getHADiscoveryTopic("light", objectId);
      mqtt->publish(topic.c_str(), "", -1, 1, true);
    }
  }

  static void publishLightDiscovery(Mqtt *mqtt,
                                    Channel *channel,
                                    bool rgb,
                                    bool cct) {
    constexpr int minKelvin = SUPLA_MQTT_CCT_MIN_KELVIN;
    constexpr int maxKelvin = SUPLA_MQTT_CCT_MAX_KELVIN;
    static_assert(minKelvin > 0 && maxKelvin > minKelvin,
                  "Invalid MQTT color temperature range");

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
        "\"name\":\"%s\","
        "\"uniq_id\":\"supla_%s\","
        "\"qos\":0,"
        "\"ret\":false,"
        "\"opt\":false,"
        "\"stat_t\":\"~/state/%s\","
        "\"cmd_t\":\"~/%s\","
        "\"pl_on\":\"TURN_ON\","
        "\"pl_off\":\"TURN_OFF\","
        "\"stat_val_tpl\":\"{%% if value == \\\"true\\\" %%}TURN_ON{%% else "
        "%%}TURN_OFF{%% endif %%}\","
        "\"on_cmd_type\":\"last\","
        "\"bri_cmd_t\":\"~/set/%s\","
        "\"bri_scl\":100,"
        "\"bri_stat_t\":\"~/state/%s\"";
    static const char rgbCfg[] SUPLA_MQTT_PROGMEM =
        ",\"rgb_stat_t\":\"~/state/color\","
        "\"rgb_cmd_t\":\"~/set/color\"}";
    static const char cctCfg[] SUPLA_MQTT_PROGMEM =
        ",\"color_temp_kelvin\":true,"
        "\"min_kelvin\":%d,"
        "\"max_kelvin\":%d,"
        "\"color_temp_state_topic\":\"~/state/white_temperature\","
        "\"color_temp_command_topic\":\"~/set/white_temperature\","
        "\"color_temp_value_template\":"
        "\"{{ (%d + (value | int) * %d / 100) | round(0) | int "
        "if value != '' else '' }}\","
        "\"color_temp_command_template\":"
        "\"{{ [0, [100, (((value | int) - %d) * 100 / %d) "
        "| round(0) | int] | min] | max }}\"}";

    char objectId[30] = {};
    mqtt->generateObjectId(
        objectId, channel->getChannelNumber(), getSubId(channel, rgb));
    const char *availability = mqtt->getHAAvailability(channel);
    const char *manufacturer =
        getManufacturer(RegisterDevice::getManufacturerId());
    const char *brightness = rgb ? "color_brightness" : "brightness";
    auto writeBase = [&](char *payload, size_t size) {
      return SUPLA_MQTT_SNPRINTF(payload,
                                size,
                                cfg,
                                availability,
                                mqtt->getPrefix(),
                                channel->getChannelNumber(),
                                mqtt->getHostname(),
                                manufacturer,
                                RegisterDevice::getName(),
                                RegisterDevice::getSoftVer(),
                                rgb ? "RGB Lighting" : (cct ? "CCT" : "Dimmer"),
                                objectId,
                                onTopic(channel, rgb),
                                actionTopic(channel, rgb),
                                brightness,
                                brightness);
    };
    auto writeCct = [&](char *payload, size_t size) {
      return SUPLA_MQTT_SNPRINTF(payload,
                                size,
                                cctCfg,
                                minKelvin,
                                maxKelvin,
                                minKelvin,
                                maxKelvin - minKelvin,
                                minKelvin,
                                maxKelvin - minKelvin);
    };

    const int baseSize = writeBase(nullptr, 0);
    const int suffixSize = rgb ? static_cast<int>(sizeof(rgbCfg) - 1)
                               : (cct ? writeCct(nullptr, 0) : 1);
    if (baseSize < 0 || suffixSize < 0) {
      return;
    }
    const size_t size = baseSize + suffixSize + 1U;
    auto payload = new (std::nothrow) char[size];
    if (payload == nullptr) {
      return;
    }
    if (writeBase(payload, baseSize + 1U) == baseSize) {
      char *suffix = payload + baseSize;
      if (rgb) {
        SUPLA_MQTT_SNPRINTF(suffix, suffixSize + 1U, rgbCfg);
      } else if (cct) {
        writeCct(suffix, suffixSize + 1U);
      } else {
        suffix[0] = '}';
        suffix[1] = '\0';
      }
      auto topic = mqtt->getHADiscoveryTopic("light", objectId);
      mqtt->publish(topic.c_str(), payload, -1, 1, true);
    }
    delete[] payload;
  }
};

void RegisterLightingMqttHandler() {
  static LightingMqttHandler handler;
  MqttHandlerRegistry::instance().registerHandler(&handler);
}

}  // namespace Protocol
}  // namespace Supla

#endif  // ARDUINO_ARCH_AVR
