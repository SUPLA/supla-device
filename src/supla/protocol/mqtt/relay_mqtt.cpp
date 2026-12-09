// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef ARDUINO_ARCH_AVR

#include "relay_mqtt.h"

#include <string.h>
#include <supla/channels/channel.h>
#include <supla/log_wrapper.h>
#include <supla/protocol/mqtt.h>
#include <supla/protocol/mqtt_handler_registry.h>
#include <supla/tools.h>

namespace Supla {
namespace Protocol {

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

constexpr int kImpulseButtonSubId = 1;

const char *impulseButtonName(uint32_t function) {
  switch (function) {
    case SUPLA_CHANNELFNC_CONTROLLINGTHEGATE:
    case SUPLA_CHANNELFNC_CONTROLLINGTHEGARAGEDOOR:
      return "SBS";
    case SUPLA_CHANNELFNC_CONTROLLINGTHEDOORLOCK:
    case SUPLA_CHANNELFNC_CONTROLLINGTHEGATEWAYLOCK:
      return "Open";
    default:
      return nullptr;
  }
}

}  // namespace

class RelayMqttHandler : public MqttChannelHandler {
 public:
  int mqttHandledChannelType() const override {
    return SUPLA_CHANNELTYPE_RELAY;
  }

  void mqttPublishChannelState(Mqtt *mqtt, Element *, Channel *ch) override {
    auto topic = MqttTopic("channels") / ch->getChannelNumber() / "state";
    switch (ch->getDefaultFunction()) {
      case SUPLA_CHANNELFNC_VERTICAL_BLIND:
      case SUPLA_CHANNELFNC_CONTROLLINGTHEFACADEBLIND: {
        mqtt->publishInt((topic / "tilt").c_str(), ch->getValueTilt(), -1, 1);
        [[fallthrough]];
      }
      case SUPLA_CHANNELFNC_CURTAIN:
      case SUPLA_CHANNELFNC_PROJECTOR_SCREEN:
      case SUPLA_CHANNELFNC_ROLLER_GARAGE_DOOR:
      case SUPLA_CHANNELFNC_TERRACE_AWNING:
      case SUPLA_CHANNELFNC_CONTROLLINGTHEROOFWINDOW:
      case SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER: {
        clearRelayAlternativeStateTopics(mqtt, ch, true);
        mqtt->publishBool((topic / "is_calibrating").c_str(),
                          ch->getValueIsCalibrating(), -1, 1);
        mqtt->publishInt((topic / "shut").c_str(),
                         ch->getValueClosingPercentage(), -1, 1);
        break;
      }

      case SUPLA_CHANNELFNC_CONTROLLINGTHEGATE:
      case SUPLA_CHANNELFNC_CONTROLLINGTHEGARAGEDOOR:
      case SUPLA_CHANNELFNC_CONTROLLINGTHEDOORLOCK:
      case SUPLA_CHANNELFNC_CONTROLLINGTHEGATEWAYLOCK: {
        clearRelayAlternativeStateTopics(mqtt, ch, false);
        mqtt->publish((topic / "on").c_str(), "closed", -1, 1);
        break;
      }
      default: {
        clearRelayAlternativeStateTopics(mqtt, ch, false);
        mqtt->publishBool((topic / "on").c_str(), ch->getValueBool(), -1, 1);
        break;
      }
    }
  }

  void mqttSubscribeChannel(Mqtt *mqtt, Channel *ch) override {
    const auto function = ch->getDefaultFunction();
    const uint8_t commands = isRollerShutterFunction(function)
        ? kClosingCommand | (isTiltFunction(function) ? kTiltCommand : 0)
        : kOnCommand;
    updateSubscriptions(mqtt, ch, commands | kActionCommand);
  }

  void mqttUnsubscribeChannel(Mqtt *mqtt, Channel *ch) override {
    updateSubscriptions(mqtt, ch, 0);
  }

  bool mqttProcessData(Mqtt *mqtt,
                       const char *part,
                       const char *payload,
                       Element *element,
                       Channel *ch) override {
    if (isRollerShutterFunction(ch->getDefaultFunction())) {
      mqtt->processRollerShutterRequest(part, payload, element,
                                        ch->getChannelNumber());
    } else {
      mqtt->processRelayRequest(part, payload, element, ch);
    }
    return true;
  }

  void mqttPublishHADiscovery(Mqtt *mqtt, Element *, Channel *ch) override {
    if (const char *name = impulseButtonName(ch->getDefaultFunction())) {
      publishHADiscoveryRelayImpulse(mqtt, ch);
      DiscoveryJson::publish(
          *mqtt, *ch, "button", kImpulseButtonSubId,
          DiscoveryJson::Kind::Entity,
          [&](DiscoveryJson &json) {
            json.numberedName(ch->getChannelNumber(), name);
            json.literal(SUPLA_DISCOVERY_FLASH(
                ",\"cmd_t\":\"~/execute_action\",\"pl_prs\":\"OPEN_CLOSE\""));
          });
      return;
    }

    DiscoveryJson::clear(*mqtt, *ch, "button", kImpulseButtonSubId);
    if (isRollerShutterFunction(ch->getDefaultFunction())) {
      publishHADiscoveryRollerShutter(mqtt, ch);
    } else {
      publishHADiscoveryRelay(mqtt, ch);
    }
  }

  void mqttClearHADiscovery(Mqtt *mqtt, Channel *ch) override {
    clearRelayDiscovery(mqtt, ch, nullptr);
    DiscoveryJson::clear(*mqtt, *ch, "button", kImpulseButtonSubId);
  }

  void mqttClearChannelState(Mqtt *mqtt, Channel *ch) override {
    auto topic = MqttTopic("channels") / ch->getChannelNumber() / "state";
    mqtt->publish((topic / "on").c_str(), "", -1, 1);
    mqtt->publish((topic / "tilt").c_str(), "", -1, 1);
    mqtt->publish((topic / "is_calibrating").c_str(), "", -1, 1);
    mqtt->publish((topic / "shut").c_str(), "", -1, 1);
  }

 private:
  static constexpr uint8_t kOnCommand = 1U << 0;
  static constexpr uint8_t kClosingCommand = 1U << 1;
  static constexpr uint8_t kTiltCommand = 1U << 2;
  static constexpr uint8_t kActionCommand = 1U << 3;

  static void updateSubscriptions(Mqtt *mqtt, Channel *ch, uint8_t desired) {
    const int number = ch->getChannelNumber();
    auto &subscriptions = mqtt->relaySubscriptions[number / 2];
    const int shift = 4 * (number % 2);
    const uint8_t previous = (subscriptions >> shift) & 0x0F;
    // On channel removal, also clear topics from earlier broker sessions.
    const uint8_t changed = desired == 0 ? 0x0F : previous ^ desired;
    if (changed == 0) {
      return;
    }

    auto topic = MqttTopic("channels") / number;
    const char *const commands[] = {
        "set/on", "set/closing_percentage", "set/tilt", "execute_action"};
    for (unsigned int i = 0; i < sizeof(commands) / sizeof(commands[0]); ++i) {
      const uint8_t bit = 1U << i;
      if (!(changed & bit)) {
        continue;
      }

      auto command = topic / commands[i];
      if (desired & bit) {
        if (mqtt->subscribe(command.c_str())) {
          subscriptions |= bit << shift;
        }
      } else if (mqtt->unsubscribe(command.c_str())) {
        subscriptions &= ~(bit << shift);
      }
    }
  }

  static void clearRelayDiscovery(Mqtt *mqtt,
                                  Channel *ch,
                                  const char *currentType) {
    char objectId[30] = {};
    mqtt->generateObjectId(objectId, ch->getChannelNumber(), 0);
    const char *types[] = {"cover", "light", "switch"};
    for (const auto *type : types) {
      if (currentType == nullptr || strcmp(type, currentType) != 0) {
        auto topic = mqtt->getHADiscoveryTopic(type, objectId);
        mqtt->publish(topic.c_str(), "", -1, 1, true);
      }
    }
  }

  static void clearRelayAlternativeStateTopics(Mqtt *mqtt,
                                               Channel *channel,
                                               bool currentIsRoller) {
    if (channel == nullptr || !channel->isRollerShutterRelayType()) {
      return;
    }

    auto topic = MqttTopic("channels") / channel->getChannelNumber() / "state";
    if (currentIsRoller) {
      mqtt->publish((topic / "on").c_str(), "", -1, 1);
    } else {
      mqtt->publish((topic / "tilt").c_str(), "", -1, 1);
      mqtt->publish((topic / "is_calibrating").c_str(), "", -1, 1);
      mqtt->publish((topic / "shut").c_str(), "", -1, 1);
    }
  }

  static void publishHADiscoveryRelayImpulse(Mqtt *mqtt, Channel *ch) {
    clearRelayDiscovery(mqtt, ch, "cover");

    auto chFunction = ch->getDefaultFunction();
    HADeviceClass deviceClass = HADeviceClass_None;
    switch (chFunction) {
      case SUPLA_CHANNELFNC_CONTROLLINGTHEGATE: {
        deviceClass = HADeviceClass_Gate;
        break;
      }
      case SUPLA_CHANNELFNC_CONTROLLINGTHEGARAGEDOOR: {
        deviceClass = HADeviceClass_Garage;
        break;
      }
      case SUPLA_CHANNELFNC_CONTROLLINGTHEDOORLOCK: {
        deviceClass = HADeviceClass_Door;
        break;
      }
      case SUPLA_CHANNELFNC_CONTROLLINGTHEGATEWAYLOCK: {
        deviceClass = HADeviceClass_Door;
        break;
      }
      default: {
        SUPLA_LOG_WARNING("Mqtt: channel function %d not supported",
                          chFunction);
        return;
      }
    }

    DiscoveryJson::publish(
        *mqtt, *ch, "cover", 0, DiscoveryJson::Kind::Entity,
        [&](DiscoveryJson &json) {
          json.numberedName(ch->getChannelNumber(),
                            Supla::getRelayChannelName(chFunction));
          json.commandAndState("set/on", "on");
          json.literal(SUPLA_DISCOVERY_FLASH(
              ",\"payload_open\":\"true\",\"payload_close\":null,"
              "\"payload_stop\":null"));
          json.deviceClass(deviceClass);
        });
  }

  static void publishHADiscoveryRelay(Mqtt *mqtt, Channel *ch) {
    const auto chFunction = ch->getDefaultFunction();
    const char *component = "light";
    switch (chFunction) {
      case SUPLA_CHANNELFNC_HEATORCOLDSOURCESWITCH:
      case SUPLA_CHANNELFNC_PUMPSWITCH:
      case SUPLA_CHANNELFNC_POWERSWITCH:
        component = "switch";
        break;
    }
    clearRelayDiscovery(mqtt, ch, component);
    DiscoveryJson::publish(
        *mqtt, *ch, component, 0, DiscoveryJson::Kind::Entity,
        [&](DiscoveryJson &json) {
          json.numberedName(ch->getChannelNumber(),
                            Supla::getRelayChannelName(chFunction));
          json.commandAndState("set/on", "on");
          json.onOffPayloads(SUPLA_DISCOVERY_FLASH("true"),
                             SUPLA_DISCOVERY_FLASH("false"));
        });
  }

  static void publishHADiscoveryRollerShutter(Mqtt *mqtt, Channel *ch) {
    clearRelayDiscovery(mqtt, ch, "cover");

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

    DiscoveryJson::publish(
        *mqtt, *ch, "cover", 0, DiscoveryJson::Kind::Entity,
        [&](DiscoveryJson &json) {
          json.numberedName(ch->getChannelNumber(),
                            Supla::getRelayChannelName(chFunction));
          json.literal(SUPLA_DISCOVERY_FLASH(
              ",\"cmd_t\":\"~/execute_action\","
              "\"pl_open\":\"REVEAL\",\"pl_cls\":\"SHUT\","
              "\"pl_stop\":\"STOP\","
              "\"set_pos_t\":\"~/set/closing_percentage\","
              "\"pos_t\":\"~/state/shut\",\"pos_open\":0,\"pos_clsd\":100,"
              "\"pos_tpl\":\"{% if value is defined %}"
              "{% if value | int < 0 %}0"
              "{% elif value | int > 100 %}100"
              "{% else %}{{value | int}}{% endif %}{% else %}0{% endif %}\""));
          if (addTiltSupport) {
            json.literal(SUPLA_DISCOVERY_FLASH(
                ",\"tilt_cmd_t\":\"~/set/tilt\","
                "\"tilt_status_t\":\"~/state/tilt\","
                "\"tilt_min\":100,\"tilt_max\":0,"
                "\"tilt_opened_value\":0,\"tilt_closed_value\":100,"
                "\"tilt_status_tpl\":\"{% if int(value, default=0) <= 0 %}0"
                "{% elif value | int > 100 %}100"
                "{% else %}{{value | int}}{% endif %}\""));
          }
          json.deviceClass(deviceClass);
        });
  }
};

void Mqtt::processRelayRequest(const char *part,
                               const char *payload,
                               Element *element,
                               Channel *channel) {
  TSD_SuplaChannelNewValue newValue = {};
  if (channel != nullptr) {
    newValue.ChannelNumber = channel->getChannelNumber();
  }
  element->fillSuplaChannelNewValue(&newValue);

  if (strcmp(part, "set/on") == 0) {
    if (payload != nullptr &&
        (strcmp(payload, "1") == 0 ||
         strncmpInsensitive(payload, "yes", sizeof("yes")) == 0 ||
         strncmpInsensitive(payload, "true", sizeof("true")) == 0)) {
      newValue.value[0] = 1;
    } else {
      newValue.value[0] = 0;
    }
    element->handleNewValueFromServer(&newValue);
  } else if (strcmp(part, "execute_action") == 0) {
    const bool openClose = channel != nullptr &&
        impulseButtonName(channel->getDefaultFunction()) != nullptr &&
        strncmpInsensitive(payload, "open_close", sizeof("open_close")) == 0;
    if (strncmpInsensitive(payload, "turn_on", 8) == 0 || openClose) {
      newValue.value[0] = 1;
      element->handleNewValueFromServer(&newValue);
    } else if (strncmpInsensitive(payload, "turn_off", 9) == 0) {
      newValue.value[0] = 0;
      element->handleNewValueFromServer(&newValue);
    } else if (strncmpInsensitive(payload, "toggle", 7) == 0) {
      newValue.value[0] = channel != nullptr && channel->getValueBool() ? 0 : 1;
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
                                       Element *element,
                                       int channelNumber) {
  TSD_SuplaChannelNewValue newValue = {};
  newValue.ChannelNumber = channelNumber;
  element->fillSuplaChannelNewValue(&newValue);

  newValue.value[0] = -1;  // position setting (-1 ignores it)
  newValue.value[1] = -1;  // tilt setting (-1 ignores it)

  if (strcmp(part, "set/closing_percentage") == 0) {
    int closingPercentage = 0;
    if (!parsePercentage(payload, &closingPercentage)) {
      return;
    }
    newValue.value[0] = closingPercentage + 10;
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
      // CALCFG requires this flag for recalibration, so it is set
      // intentionally for the locally generated MQTT request.
      request.SuperUserAuthorized = 1;
      element->handleCalcfgFromServer(&request);
    } else {
      SUPLA_LOG_DEBUG("Mqtt: unsupported action %s", payload);
    }
  } else {
    SUPLA_LOG_DEBUG("Mqtt: received unsupported topic %s", part);
  }
}

void RegisterRelayMqttHandler() {
  static RelayMqttHandler handler;
  MqttHandlerRegistry::instance().registerHandler(&handler);
}

}  // namespace Protocol
}  // namespace Supla

#endif  // ARDUINO_ARCH_AVR
