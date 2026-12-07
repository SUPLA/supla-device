// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef ARDUINO_ARCH_AVR

#include "impulse_counter_mqtt.h"

#include <supla/channels/channel.h>
#include <supla/element.h>
#include <supla/protocol/mqtt.h>
#include <supla/protocol/mqtt_handler_registry.h>
#include <supla/protocol/mqtt_topic.h>

namespace Supla {
namespace Protocol {
namespace {

MqttTopic stateTopic(int channel) {
  return MqttTopic("channels") / channel / "state" / "value";
}

}  // namespace

class ImpulseCounterMqttHandler : public MqttChannelHandler {
 public:
  int mqttHandledChannelType() const override {
    return SUPLA_CHANNELTYPE_IMPULSE_COUNTER;
  }

  void mqttPublishChannelState(Mqtt *mqtt, Element *element) override {
    auto channel = element->getChannel();
    auto topic = stateTopic(channel->getChannelNumber());
    double value = 0;
    if (channel->getDefaultFunction() != 0 &&
        channel->getImpulseCounterValue(&value, nullptr)) {
      mqtt->publishDouble(topic.c_str(), value, -1,
                          channel->isSleepingEnabled() ? 0 : 1, 3);
    } else {
      mqtt->publish(topic.c_str(), "", -1, 1);
    }
  }

  void mqttSubscribeChannel(Mqtt *, Element *) override {}
  void mqttUnsubscribeChannel(Mqtt *, Element *) override {}
  bool mqttProcessData(Mqtt *, const char *, const char *, Element *) override {
    return false;
  }

  void mqttClearChannelState(Mqtt *mqtt, Channel *channel) override {
    mqtt->publish(stateTopic(channel->getChannelNumber()).c_str(), "", -1, 1);
  }

  void mqttClearHADiscovery(Mqtt *mqtt, Channel *channel) override {
    char objectId[30] = {};
    mqtt->generateObjectId(objectId, channel->getChannelNumber(), 0);
    auto topic = mqtt->getHADiscoveryTopic("sensor", objectId);
    mqtt->publish(topic.c_str(), "", -1, 1, true);
  }

  void mqttPublishHADiscovery(Mqtt *mqtt, Element *element) override {
    auto channel = element->getChannel();
    const char *unit = nullptr;
    const auto function = channel->getDefaultFunction();
    if (function == 0 || !channel->getImpulseCounterValue(nullptr, &unit)) {
      mqttClearHADiscovery(mqtt, channel);
      return;
    }

    HADeviceClass deviceClass = HADeviceClass_None;
    const char *volumeClass = nullptr;
    const bool customUnit = unit != nullptr && *unit != '\0';
    if (!customUnit) {
      switch (function) {
        case SUPLA_CHANNELFNC_IC_ELECTRICITY_METER:
          deviceClass = HADeviceClass_Energy;
          unit = DiscoveryJson::kilowattHour();
          break;
        case SUPLA_CHANNELFNC_IC_GAS_METER:
        case SUPLA_CHANNELFNC_IC_WATER_METER:
          volumeClass = function == SUPLA_CHANNELFNC_IC_GAS_METER
                            ? SUPLA_DISCOVERY_FLASH("gas")
                            : SUPLA_DISCOVERY_FLASH("water");
          unit = SUPLA_DISCOVERY_FLASH("m³");
          break;
        case SUPLA_CHANNELFNC_IC_HEAT_METER:
          deviceClass = HADeviceClass_Energy;
          unit = SUPLA_DISCOVERY_FLASH("GJ");
          break;
        default:
          unit = nullptr;
          break;
      }
    }

    DiscoveryJson::publish(
        *mqtt, *channel, "sensor", 0, DiscoveryJson::Kind::Counter,
        [&](DiscoveryJson &json) {
          json.startNumberedName(channel->getChannelNumber());
          json.literal(SUPLA_DISCOVERY_FLASH("Impulse counter\""));
          json.stateClass(HAStateClass_TotalIncreasing);
          json.stateTopic(SUPLA_DISCOVERY_FLASH("/value"));
          if (volumeClass) {
            json.deviceClass(volumeClass);
          } else {
            json.deviceClass(deviceClass);
          }
          if (unit) {
            json.unit(unit, !customUnit);
          }
        });
  }
};

void RegisterImpulseCounterMqttHandler() {
  static ImpulseCounterMqttHandler handler;
  MqttHandlerRegistry::instance().registerHandler(&handler);
}

}  // namespace Protocol
}  // namespace Supla

#endif  // ARDUINO_ARCH_AVR
