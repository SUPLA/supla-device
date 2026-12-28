// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef ARDUINO_ARCH_AVR

#include "thermo_hygro_mqtt.h"

#include <math.h>
#include <supla/channels/channel.h>
#include <supla/protocol/mqtt.h>
#include <supla/protocol/mqtt_handler_registry.h>

namespace Supla {
namespace Protocol {

namespace {

void publishEnvironmentalSensor(Mqtt &mqtt, Channel *channel, bool humidity) {
  const int subId = !humidity && channel->getChannelType() ==
                                     SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR;
  DiscoveryJson::publish(
      mqtt, *channel, "sensor", subId, DiscoveryJson::Kind::ExpiringEntity,
      [&](DiscoveryJson &json) {
        json.startNumberedName(channel->getChannelNumber());
        json.literal(humidity ? SUPLA_DISCOVERY_FLASH("Humidity")
                              : SUPLA_DISCOVERY_FLASH("Temperature"));
        json.character('"');
        json.deviceClass(humidity ? HADeviceClass_Humidity
                                  : HADeviceClass_Temperature);
        json.stateClass(HAStateClass_Measurement);
        json.unit(
            humidity ? SUPLA_DISCOVERY_FLASH("%") : SUPLA_DISCOVERY_FLASH("°C"),
            true);
        json.stateTopic(humidity ? SUPLA_DISCOVERY_FLASH("/humidity")
                                 : SUPLA_DISCOVERY_FLASH("/temperature"));
      });
}

}  // namespace

class ThermoHygroMqttHandler : public MqttChannelHandler {
 public:
  int mqttHandledChannelType() const override {
    return SUPLA_CHANNELTYPE_THERMOMETER;
  }

  bool mqttRefreshOnFunctionChange() const override { return false; }

  bool mqttHandlesChannelType(int channelType) const override {
    return channelType == SUPLA_CHANNELTYPE_THERMOMETER ||
           channelType == SUPLA_CHANNELTYPE_HUMIDITYSENSOR ||
           channelType == SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR;
  }

  void mqttPublishChannelState(Mqtt *mqtt, Element *, Channel *ch) override {
    const auto state = ch->state();
    publishReadings(mqtt, ch, state.temperature(), state.humidity());
  }

  void mqttClearChannelState(Mqtt *mqtt, Channel *ch) override {
    publishReadings(mqtt, ch, NAN, NAN);
  }

  void mqttPublishHADiscovery(Mqtt *mqtt, Element *, Channel *ch) override {
    if (ch->getChannelType() != SUPLA_CHANNELTYPE_HUMIDITYSENSOR) {
      publishEnvironmentalSensor(*mqtt, ch, false);
    }
    if (ch->getChannelType() != SUPLA_CHANNELTYPE_THERMOMETER) {
      publishEnvironmentalSensor(*mqtt, ch, true);
    }
  }

  void mqttClearHADiscovery(Mqtt *mqtt, Channel *ch) override {
    DiscoveryJson::clear(*mqtt, *ch, "sensor", 0);
    if (ch->getChannelType() == SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR) {
      DiscoveryJson::clear(*mqtt, *ch, "sensor", 1);
    }
  }

 private:
  static void publishReadings(Mqtt *mqtt, Channel *ch, double temperature,
                              double humidity) {
    auto topic = MqttTopic("channels") / ch->getChannelNumber() / "state";
    const int retain = ch->isSleepingEnabled() ? 0 : 1;
    auto publish = [&](const char *name, double value) {
      if (isfinite(value)) {
        mqtt->publishDouble((topic / name).c_str(), value, -1, retain);
      } else if (retain) {
        mqtt->publish((topic / name).c_str(), "", -1, 1);
      }
    };
    if (ch->getChannelType() != SUPLA_CHANNELTYPE_HUMIDITYSENSOR) {
      publish("temperature", temperature);
    }
    if (ch->getChannelType() != SUPLA_CHANNELTYPE_THERMOMETER) {
      publish("humidity", humidity);
    }
  }
};

void RegisterThermoHygroMqttHandler() {
  static ThermoHygroMqttHandler handler;
  MqttHandlerRegistry::instance().registerHandler(&handler);
}

}  // namespace Protocol
}  // namespace Supla

#endif  // ARDUINO_ARCH_AVR
