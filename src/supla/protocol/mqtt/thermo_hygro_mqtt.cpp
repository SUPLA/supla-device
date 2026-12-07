// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef ARDUINO_ARCH_AVR

#include "thermo_hygro_mqtt.h"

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
           channelType == SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR;
  }

  void mqttPublishChannelState(Mqtt *mqtt, Element *, Channel *ch) override {
    auto topic = MqttTopic("channels") / ch->getChannelNumber() / "state";
    const int retain = ch->isSleepingEnabled() ? 0 : 1;
    const bool withHumidity =
        ch->getChannelType() == SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR;
    const double temperature =
        withHumidity ? ch->getValueDoubleFirst() : ch->getValueDouble();
    if (temperature > -273) {
      mqtt->publishDouble((topic / "temperature").c_str(), temperature, -1,
                          retain);
    }
    if (withHumidity && ch->getValueDoubleSecond() >= 0) {
      mqtt->publishDouble((topic / "humidity").c_str(),
                          ch->getValueDoubleSecond(), -1, retain);
    }
  }

  void mqttPublishHADiscovery(Mqtt *mqtt, Element *, Channel *ch) override {
    publishEnvironmentalSensor(*mqtt, ch, false);
    if (ch->getChannelType() == SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR) {
      publishEnvironmentalSensor(*mqtt, ch, true);
    }
  }

  void mqttClearHADiscovery(Mqtt *mqtt, Channel *ch) override {
    DiscoveryJson::clear(*mqtt, *ch, "sensor", 0);
    if (ch->getChannelType() == SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR) {
      DiscoveryJson::clear(*mqtt, *ch, "sensor", 1);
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
