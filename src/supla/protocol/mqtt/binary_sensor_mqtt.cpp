// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef ARDUINO_ARCH_AVR

#include "binary_sensor_mqtt.h"

#include <supla/channels/channel.h>
#include <supla/protocol/mqtt.h>
#include <supla/protocol/mqtt_handler_registry.h>
#include <supla/tools.h>

namespace Supla {
namespace Protocol {

namespace {

bool isOpenClosedBinarySensorFunction(int channelFunction) {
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

}  // namespace

class BinarySensorMqttHandler : public MqttChannelHandler {
 public:
  int mqttHandledChannelType() const override {
    return SUPLA_CHANNELTYPE_BINARYSENSOR;
  }

  bool mqttRefreshOnFunctionChange() const override { return false; }

  void mqttPublishChannelState(Mqtt *mqtt, Element *, Channel *ch) override {
    auto topic = MqttTopic("channels") / ch->getChannelNumber() / "state";
    const int sensorStateRetain = ch->isSleepingEnabled() ? 0 : 1;
    if (ch->getDefaultFunction() == 0) {
      return;
    }
    // publish binary sensor state
    if (isOpenClosedBinarySensorFunction(ch->getDefaultFunction())) {
      mqtt->publishOpenClosed(topic.c_str(), ch->getValueBool(), -1,
                              sensorStateRetain);
    } else {
      mqtt->publishOnOff(topic.c_str(), ch->getValueBool(), -1,
                         sensorStateRetain);
    }
  }

  void mqttPublishHADiscovery(Mqtt *mqtt, Element *, Channel *ch) override {
    if (ch->getDefaultFunction() == 0) {
      return;
    }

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

    const bool openClosed = isOpenClosedBinarySensorFunction(chFunction);
    DiscoveryJson::publish(
        *mqtt, *ch, "binary_sensor", 0, DiscoveryJson::Kind::ExpiringEntity,
        [&](DiscoveryJson &json) {
          json.numberedName(ch->getChannelNumber(),
                            Supla::getBinarySensorChannelName(chFunction));
          json.stateTopic();
          json.deviceClass(deviceClass);
          if (openClosed) {
            json.literal(SUPLA_DISCOVERY_FLASH(
                ",\"payload_on\":\"open\",\"payload_off\":\"closed\""));
          }
        });
  }

  void mqttClearHADiscovery(Mqtt *mqtt, Channel *ch) override {
    DiscoveryJson::clear(*mqtt, *ch, "binary_sensor", 0);
  }
};

void RegisterBinarySensorMqttHandler() {
  static BinarySensorMqttHandler handler;
  MqttHandlerRegistry::instance().registerHandler(&handler);
}

}  // namespace Protocol
}  // namespace Supla

#endif  // ARDUINO_ARCH_AVR
