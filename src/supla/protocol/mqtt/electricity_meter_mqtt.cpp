// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef ARDUINO_ARCH_AVR

#include "electricity_meter_mqtt.h"

#include <supla/channels/channel.h>
#include <supla/log_wrapper.h>
#include <supla/protocol/mqtt.h>
#include <supla/protocol/mqtt_handler_registry.h>
#include <supla/sensor/electricity_meter.h>

namespace Supla {
namespace Protocol {

using Supla::Sensor::ElectricityMeter;

class ElectricityMeterMqttHandler : public MqttChannelHandler {
 public:
  int mqttHandledChannelType() const override {
    return SUPLA_CHANNELTYPE_ELECTRICITY_METER;
  }

  bool mqttRefreshOnFunctionChange() const override { return false; }

  void mqttPublishExtendedChannelState(Mqtt *mqtt, Channel *ch) override {
    auto topic = MqttTopic("channels") / ch->getChannelNumber() / "state";
    const int extendedStateRetain = ch->isSleepingEnabled() ? 0 : -1;
    TElectricityMeter_ExtendedValue_V3 extEMValue = {};
    if (!ch->getExtValueAsElectricityMeter(&extEMValue)) {
      SUPLA_LOG_DEBUG("Mqtt: failed to obtain ext EM value");
      return;
    }

    if (ElectricityMeter::isFwdActEnergyUsed(extEMValue)) {
      mqtt->publishDouble(
          (topic / "total_forward_active_energy").c_str(),
          ElectricityMeter::getTotalFwdActEnergy(extEMValue) / 100000.0, -1,
          extendedStateRetain, 4);
    }

    if (ElectricityMeter::isRvrActEnergyUsed(extEMValue)) {
      mqtt->publishDouble(
          (topic / "total_reverse_active_energy").c_str(),
          ElectricityMeter::getTotalRvrActEnergy(extEMValue) / 100000.0, -1,
          extendedStateRetain, 4);
    }

    if (ElectricityMeter::isFwdBalancedActEnergyUsed(extEMValue)) {
      mqtt->publishDouble(
          (topic / "total_forward_balanced_active_energy").c_str(),
          ElectricityMeter::getFwdBalancedActEnergy(extEMValue) / 100000.0, -1,
          extendedStateRetain, 4);
    }

    if (ElectricityMeter::isRvrBalancedActEnergyUsed(extEMValue)) {
      mqtt->publishDouble(
          (topic / "total_reverse_balanced_active_energy").c_str(),
          ElectricityMeter::getRvrBalancedActEnergy(extEMValue) / 100000.0, -1,
          extendedStateRetain, 4);
    }

    if (ElectricityMeter::isVoltagePhaseAngle12Used(extEMValue)) {
      mqtt->publishDouble(
          (topic / "voltage_phase_angle_12").c_str(),
          ElectricityMeter::getVoltagePhaseAngle12(extEMValue) / 10.0, -1,
          extendedStateRetain, 1);
    }
    if (ElectricityMeter::isVoltagePhaseAngle13Used(extEMValue)) {
      mqtt->publishDouble(
          (topic / "voltage_phase_angle_13").c_str(),
          ElectricityMeter::getVoltagePhaseAngle13(extEMValue) / 10.0, -1,
          extendedStateRetain, 1);
    }
    if (ElectricityMeter::isVoltagePhaseSequenceSet(extEMValue)) {
      mqtt->publishBool(
          (topic / "voltage_phase_sequence_clockwise").c_str(),
          ElectricityMeter::isVoltagePhaseSequenceClockwise(extEMValue), -1,
          extendedStateRetain);
    }
    if (ElectricityMeter::isCurrentPhaseSequenceSet(extEMValue)) {
      mqtt->publishBool(
          (topic / "current_phase_sequence_clockwise").c_str(),
          ElectricityMeter::isCurrentPhaseSequenceClockwise(extEMValue), -1,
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
        mqtt->publishDouble(
            (phaseTopic / "total_forward_active_energy").c_str(),
            ElectricityMeter::getFwdActEnergy(extEMValue, phase) / 100000.0, -1,
            extendedStateRetain, 4);
      }

      if (ElectricityMeter::isRvrActEnergyUsed(extEMValue)) {
        mqtt->publishDouble(
            (phaseTopic / "total_reverse_active_energy").c_str(),
            ElectricityMeter::getRvrActEnergy(extEMValue, phase) / 100000.0, -1,
            extendedStateRetain, 4);
      }

      if (ElectricityMeter::isFwdReactEnergyUsed(extEMValue)) {
        mqtt->publishDouble(
            (phaseTopic / "total_forward_reactive_energy").c_str(),
            ElectricityMeter::getFwdReactEnergy(extEMValue, phase) / 100000.0,
            -1, extendedStateRetain, 4);
      }

      if (ElectricityMeter::isRvrReactEnergyUsed(extEMValue)) {
        mqtt->publishDouble(
            (phaseTopic / "total_reverse_reactive_energy").c_str(),
            ElectricityMeter::getRvrReactEnergy(extEMValue, phase) / 100000.0,
            -1, extendedStateRetain, 4);
      }

      if (ElectricityMeter::isVoltageUsed(extEMValue)) {
        mqtt->publishDouble(
            (phaseTopic / "voltage").c_str(),
            ElectricityMeter::getVoltage(extEMValue, phase) / 100.0, -1,
            extendedStateRetain);
      }
      if (ElectricityMeter::isCurrentUsed(extEMValue)) {
        mqtt->publishDouble(
            (phaseTopic / "current").c_str(),
            ElectricityMeter::getCurrent(extEMValue, phase) / 1000.0, -1,
            extendedStateRetain, 3);
      }
      if (ElectricityMeter::isPowerActiveUsed(extEMValue)) {
        mqtt->publishDouble(
            (phaseTopic / "power_active").c_str(),
            ElectricityMeter::getPowerActive(extEMValue, phase) / 100000.0, -1,
            extendedStateRetain, 3);
      }
      if (ElectricityMeter::isPowerReactiveUsed(extEMValue)) {
        mqtt->publishDouble(
            (phaseTopic / "power_reactive").c_str(),
            ElectricityMeter::getPowerReactive(extEMValue, phase) / 100000.0,
            -1, extendedStateRetain, 3);
      }
      if (ElectricityMeter::isPowerApparentUsed(extEMValue)) {
        mqtt->publishDouble(
            (phaseTopic / "power_apparent").c_str(),
            ElectricityMeter::getPowerApparent(extEMValue, phase) / 100000.0,
            -1, extendedStateRetain, 3);
      }
      if (ElectricityMeter::isPowerFactorUsed(extEMValue)) {
        mqtt->publishDouble(
            (phaseTopic / "power_factor").c_str(),
            ElectricityMeter::getPowerFactor(extEMValue, phase) / 1000.0, -1,
            extendedStateRetain);
      }
      if (ElectricityMeter::isPhaseAngleUsed(extEMValue)) {
        mqtt->publishDouble(
            (phaseTopic / "phase_angle").c_str(),
            ElectricityMeter::getPhaseAngle(extEMValue, phase) / 10.0, -1,
            extendedStateRetain, 1);
      }
      if (ElectricityMeter::isFreqUsed(extEMValue)) {
        mqtt->publishDouble((phaseTopic / "frequency").c_str(),
                            ElectricityMeter::getFreq(extEMValue) / 100.0, -1,
                            extendedStateRetain);
      }
    }
  }

  void mqttPublishHADiscovery(Mqtt *mqtt, Element *, Channel *ch) override {
    TElectricityMeter_ExtendedValue_V3 extEMValue = {};

    if (!ch->getExtValueAsElectricityMeter(&extEMValue)) {
      SUPLA_LOG_DEBUG("Mqtt: failed to obtain ext EM value");
      return;
    }

    const char *kWh = DiscoveryJson::kilowattHour();
    const char *kvarh = SUPLA_DISCOVERY_FLASH("kvarh");
    int parameterId = 1;
    if (ElectricityMeter::isFwdActEnergyUsed(extEMValue)) {
      publishMeterParameter(mqtt, ch, parameterId,
                            "total_forward_active_energy", kWh,
                            Supla::Protocol::HAStateClass_TotalIncreasing,
                            Supla::Protocol::HADeviceClass_Energy);
    }

    parameterId++;
    if (ElectricityMeter::isRvrActEnergyUsed(extEMValue)) {
      publishMeterParameter(mqtt, ch, parameterId,
                            "total_reverse_active_energy", kWh,
                            Supla::Protocol::HAStateClass_TotalIncreasing,
                            Supla::Protocol::HADeviceClass_Energy);
    }

    parameterId++;
    if (ElectricityMeter::isFwdBalancedActEnergyUsed(extEMValue)) {
      publishMeterParameter(mqtt, ch, parameterId,
                            "total_forward_balanced_active_energy", kWh,
                            Supla::Protocol::HAStateClass_TotalIncreasing,
                            Supla::Protocol::HADeviceClass_Energy);
    }

    parameterId++;
    if (ElectricityMeter::isRvrBalancedActEnergyUsed(extEMValue)) {
      publishMeterParameter(mqtt, ch, parameterId,
                            "total_reverse_balanced_active_energy", kWh,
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
        publishMeterParameter(mqtt, ch, parameterId,
                              "total_forward_active_energy", kWh,
                              Supla::Protocol::HAStateClass_TotalIncreasing,
                              Supla::Protocol::HADeviceClass_Energy);
      }

      parameterId++;
      if (ElectricityMeter::isRvrActEnergyUsed(extEMValue)) {
        publishMeterParameter(mqtt, ch, parameterId,
                              "total_reverse_active_energy", kWh,
                              Supla::Protocol::HAStateClass_TotalIncreasing,
                              Supla::Protocol::HADeviceClass_Energy);
      }

      parameterId++;
      if (ElectricityMeter::isFwdReactEnergyUsed(extEMValue)) {
        publishMeterParameter(mqtt, ch, parameterId,
                              "total_forward_reactive_energy", kvarh,
                              Supla::Protocol::HAStateClass_TotalIncreasing,
                              Supla::Protocol::HADeviceClass_ReactiveEnergy);
      }

      parameterId++;
      if (ElectricityMeter::isRvrReactEnergyUsed(extEMValue)) {
        publishMeterParameter(mqtt, ch, parameterId,
                              "total_reverse_reactive_energy", kvarh,
                              Supla::Protocol::HAStateClass_TotalIncreasing,
                              Supla::Protocol::HADeviceClass_ReactiveEnergy);
      }

      parameterId++;
      if (ElectricityMeter::isFreqUsed(extEMValue)) {
        publishMeterParameter(mqtt, ch, parameterId, "frequency",
                              SUPLA_DISCOVERY_FLASH("Hz"),
                              Supla::Protocol::HAStateClass_Measurement,
                              Supla::Protocol::HADeviceClass_Frequency);
      }

      parameterId++;
      if (ElectricityMeter::isVoltageUsed(extEMValue)) {
        publishMeterParameter(mqtt, ch, parameterId, "voltage",
                              SUPLA_DISCOVERY_FLASH("V"),
                              Supla::Protocol::HAStateClass_Measurement,
                              Supla::Protocol::HADeviceClass_Voltage);
      }

      parameterId++;
      if (ElectricityMeter::isCurrentUsed(extEMValue)) {
        publishMeterParameter(mqtt, ch, parameterId, "current",
                              SUPLA_DISCOVERY_FLASH("A"),
                              Supla::Protocol::HAStateClass_Measurement,
                              Supla::Protocol::HADeviceClass_Current);
      }

      parameterId++;
      if (ElectricityMeter::isPowerActiveUsed(extEMValue)) {
        publishMeterParameter(mqtt, ch, parameterId, "power_active",
                              SUPLA_DISCOVERY_FLASH("W"),
                              Supla::Protocol::HAStateClass_Measurement,
                              Supla::Protocol::HADeviceClass_Power);
      }

      parameterId++;
      if (ElectricityMeter::isPowerReactiveUsed(extEMValue)) {
        publishMeterParameter(mqtt, ch, parameterId, "power_reactive",
                              SUPLA_DISCOVERY_FLASH("var"),
                              Supla::Protocol::HAStateClass_Measurement,
                              Supla::Protocol::HADeviceClass_ReactivePower);
      }

      parameterId++;
      if (ElectricityMeter::isPowerApparentUsed(extEMValue)) {
        publishMeterParameter(mqtt, ch, parameterId, "power_apparent",
                              SUPLA_DISCOVERY_FLASH("VA"),
                              Supla::Protocol::HAStateClass_Measurement,
                              Supla::Protocol::HADeviceClass_ApparentPower);
      }

      parameterId++;
      if (ElectricityMeter::isPowerFactorUsed(extEMValue)) {
        publishMeterParameter(mqtt, ch, parameterId, "power_factor",
                              SUPLA_DISCOVERY_FLASH(""),
                              Supla::Protocol::HAStateClass_Measurement,
                              Supla::Protocol::HADeviceClass_PowerFactor);
      }

      parameterId++;
      if (ElectricityMeter::isPhaseAngleUsed(extEMValue)) {
        publishMeterParameter(mqtt, ch, parameterId, "phase_angle",
                              SUPLA_DISCOVERY_FLASH("°"),
                              Supla::Protocol::HAStateClass_Measurement,
                              Supla::Protocol::HADeviceClass_None);
      }
    }
  }

  void mqttClearHADiscovery(Mqtt *mqtt, Channel *ch) override {
    for (int parameterId = 1; parameterId <= 64; parameterId++) {
      DiscoveryJson::clear(*mqtt, *ch, "sensor", parameterId);
    }
  }

 private:
  // Parameter names use lowercase ASCII with underscores between words.
  static void publishMeterParameter(Mqtt *mqtt, Channel *ch, int parameterId,
                                    const char *parameterName,
                                    const char *units, HAStateClass stateClass,
                                    HADeviceClass deviceClass) {
    const int phase = (parameterId + 12 - 5) / 12;
    const bool hasPhase = phase > 0 && phase < 4;
    DiscoveryJson::publish(
        *mqtt, *ch, "sensor", parameterId, DiscoveryJson::Kind::Meter,
        [&](DiscoveryJson &json) {
          json.startNumberedName(ch->getChannelNumber());
          json.literal(SUPLA_DISCOVERY_FLASH("Electricity Meter ("));
          json.character(parameterName[0] - 'a' + 'A');
          for (auto letter = parameterName + 1; *letter; letter++) {
            json.character(*letter == '_' ? ' ' : *letter);
          }
          if (hasPhase) {
            json.literal(SUPLA_DISCOVERY_FLASH(" - Phase "));
            json.number(phase);
          }
          json.literal(SUPLA_DISCOVERY_FLASH(")\""));

          json.unit(units, true);
          json.startStateTopic();
          if (hasPhase) {
            json.literal(SUPLA_DISCOVERY_FLASH("/phases/"));
            json.number(phase);
          }
          json.character('/');
          json.escape(parameterName);
          json.character('"');
          json.stateClass(stateClass);
          json.deviceClass(deviceClass);
        });
  }
};

void RegisterElectricityMeterMqttHandler() {
  static ElectricityMeterMqttHandler handler;
  MqttHandlerRegistry::instance().registerHandler(&handler);
}

}  // namespace Protocol
}  // namespace Supla

#endif  // ARDUINO_ARCH_AVR
