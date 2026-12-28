// SPDX-FileCopyrightText: malarz
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef SRC_SUPLA_PROTOCOL_WEATHERSENDER_H_
#define SRC_SUPLA_PROTOCOL_WEATHERSENDER_H_

#include <math.h>
#include <supla/log_wrapper.h>
#include <supla/network/network.h>
#include <supla/sensor/general_purpose_channel_base.h>

#define MAXSENSORS 12
namespace Supla {

enum SenorType : uint8_t {
  PM1,
  PM2_5,
  PM4,
  PM10,
  TEMP,
  HUMI,
  PRESS,
  LIGHT,
  WIND,
  RAIN,
  CO2,
};

namespace Protocol {

class WeatherSender : public Supla::Element {
 public:
  explicit WeatherSender(Supla::Network* _network) {
    network = _network;
    lastSendTime = millis() - 100 * 1000UL;
  }

  void addSensor(Supla::SenorType type, Supla::Channel* channel,
                 int option = 0) {
    if (type >= MAXSENSORS) return;
    SUPLA_LOG_DEBUG("weathersender: added sensor [%d]", type);
    sensors[type] = channel;
    options[type] = option;
  }

  void addSensor(Supla::SenorType type,
                 Supla::Sensor::GeneralPurposeChannelBase* sensor,
                 int option = 0) {
    addSensor(type, sensor ? sensor->getChannel() : nullptr, option);
  }

  double getSensorValue(int type) {
    if (type < 0 || type >= MAXSENSORS || !sensors[type]) return NAN;
    const auto state = sensors[type]->state();
    if (type == Supla::SenorType::TEMP) return state.temperature();
    if (type == Supla::SenorType::HUMI) return state.humidity();
    return state.numeric();
  }

  virtual bool sendData() = 0;

  void iterateAlways() override {
    if (millis() - lastSendTime > refreshTime * 1000UL) {
      if (!Supla::Network::IsReady()) {
        lastSendTime += 10000;
      } else {
        if (sendData())
          lastSendTime = millis();
        else
          lastSendTime += 10000;
      }
    }
  }

 protected:
  int refreshTime = 180;
  uint32_t lastSendTime = 0;
  Supla::Channel* sensors[MAXSENSORS] = {};
  int options[MAXSENSORS] = {};
  Supla::Network* network = nullptr;
};

}  // namespace Protocol
}  // namespace Supla

#endif  // SRC_SUPLA_PROTOCOL_WEATHERSENDER_H_
