// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef ARDUINO_ARCH_AVR

#include "action_trigger_mqtt.h"

#include <supla/channels/channel.h>
#include <supla/log_wrapper.h>
#include <supla/protocol/mqtt.h>
#include <supla/protocol/mqtt_handler_registry.h>

namespace Supla {
namespace Protocol {

namespace {

const char *getActionTriggerType(uint8_t actionIdx) {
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

bool isActionTriggerEnabled(Supla::Channel *ch, uint8_t actionIdx) {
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

}  // namespace

class ActionTriggerMqttHandler : public MqttChannelHandler {
 public:
  int mqttHandledChannelType() const override {
    return SUPLA_CHANNELTYPE_ACTIONTRIGGER;
  }

  bool mqttRefreshOnFunctionChange() const override { return false; }

  void mqttPublishHADiscovery(Mqtt *mqtt, Element *, Channel *ch) override {
    mqtt->buttonNumber++;

    for (int actionIdx = 0; actionIdx < 8; actionIdx++) {
      if (!isActionTriggerEnabled(ch, actionIdx)) {
        DiscoveryJson::clear(*mqtt, *ch, "device_automation", actionIdx);
        continue;
      }

      const char *action = getActionTriggerType(actionIdx);
      if (!DiscoveryJson::publish(
              *mqtt, *ch, "device_automation", actionIdx,
              DiscoveryJson::Kind::Trigger, [&](DiscoveryJson &json) {
                json.literal(SUPLA_DISCOVERY_FLASH(
                    ",\"automation_type\":\"trigger\",\"topic\":\""));
                json.channelPath(mqtt->getPrefix(), ch->getChannelNumber());
                json.character('/');
                json.escape(action);
                json.literal(SUPLA_DISCOVERY_FLASH("\",\"type\":\""));
                json.escape(action);
                json.literal(SUPLA_DISCOVERY_FLASH("\",\"subtype\":\"button_"));
                json.unsignedNumber(mqtt->buttonNumber);
                json.literal(SUPLA_DISCOVERY_FLASH("\",\"payload\":\""));
                json.escape(action);
                json.character('"');
              })) {
        return;
      }
    }
  }

  void mqttClearHADiscovery(Mqtt *mqtt, Channel *ch) override {
    for (int actionIdx = 0; actionIdx < 8; actionIdx++) {
      DiscoveryJson::clear(*mqtt, *ch, "device_automation", actionIdx);
    }
  }

  void mqttSendActionTrigger(Mqtt *mqtt, uint8_t channelNumber,
                             uint32_t actionId) override {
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
    mqtt->publish(topic.c_str(), actionString, -1, 0);
  }
};

void RegisterActionTriggerMqttHandler() {
  static ActionTriggerMqttHandler handler;
  MqttHandlerRegistry::instance().registerHandler(&handler);
}

}  // namespace Protocol
}  // namespace Supla

#endif  // ARDUINO_ARCH_AVR
