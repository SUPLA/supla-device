// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "electricity_meter.h"

#include <math.h>
#include <stddef.h>

// Keep measurement readers independent of the meter driver and MQTT.
// Relays and conditions can read a sample without linking those components.
namespace {
bool hasSample(const TElectricityMeter_ExtendedValue_V3 &value, int phase) {
  return value.m_count >= 1 && value.m_count <= EM_MEASUREMENT_COUNT &&
         phase >= 0 && phase < MAX_PHASES;
}

// Extended values may have a shorter history on the wire. Only expose V3
// buffers with at least one complete sample, checked before accessing m[0].
const TElectricityMeter_ExtendedValue_V3 *publishedSample(
    const TSuplaChannelExtendedValue *ext) {
  if (!ext || ext->type != EV_TYPE_ELECTRICITY_METER_MEASUREMENT_V3 ||
      ext->size < offsetof(TElectricityMeter_ExtendedValue_V3, m) +
                      sizeof(TElectricityMeter_Measurement)) {
    return nullptr;
  }
  const auto *value =
      reinterpret_cast<const TElectricityMeter_ExtendedValue_V3 *>(ext->value);
  if (!hasSample(*value, 0)) return nullptr;
  const auto size = offsetof(TElectricityMeter_ExtendedValue_V3, m) +
                    value->m_count * sizeof(TElectricityMeter_Measurement);
  return size == ext->size ? value : nullptr;
}
}  // namespace

bool Supla::Sensor::ElectricityMeter::exceedsPowerUpdateThreshold(
    const TSuplaChannelExtendedValue &previous) const {
  if (!activePowerPhases || !emValue.m_count) return false;
  const auto *last = publishedSample(&previous);
  if (!last || !isPowerActiveUsed(*last)) return false;
  const auto threshold = static_cast<int64_t>(powerUpdateThresholdW) * 100000;
  for (int phase = 0; phase < MAX_PHASES; phase++) {
    if (activePowerPhases & (uint8_t{1} << phase)) {
      const auto delta =
          getPowerActive(emValue, phase) - getPowerActive(*last, phase);
      if (delta >= threshold || delta <= -threshold) return true;
    }
  }
  return false;
}

// energy 1 == 0.00001 kWh
unsigned _supla_int64_t Supla::Sensor::ElectricityMeter::getFwdActEnergy(
    const TElectricityMeter_ExtendedValue_V3 &emValue, int phase) {
  if (phase >= 0 && phase < MAX_PHASES) {
    return emValue.total_forward_active_energy[phase];
  }
  return 0;
}

// energy 1 == 0.00001 kWh
unsigned _supla_int64_t Supla::Sensor::ElectricityMeter::getTotalFwdActEnergy(
    const TElectricityMeter_ExtendedValue_V3 &emValue) {
  uint64_t sum = 0;
  for (int i = 0; i < MAX_PHASES; i++) {
    sum += getFwdActEnergy(emValue, i);
  }

  return sum;
}

// energy 1 == 0.00001 kWh
uint64_t Supla::Sensor::ElectricityMeter::getFwdBalancedActEnergy(
    const TElectricityMeter_ExtendedValue_V3 &emValue) {
  return emValue.total_forward_active_energy_balanced;
}

// energy 1 == 0.00001 kWh
unsigned _supla_int64_t Supla::Sensor::ElectricityMeter::getRvrActEnergy(
    const TElectricityMeter_ExtendedValue_V3 &emValue, int phase) {
  if (phase >= 0 && phase < MAX_PHASES) {
    return emValue.total_reverse_active_energy[phase];
  }
  return 0;
}

// energy 1 == 0.00001 kWh
unsigned _supla_int64_t Supla::Sensor::ElectricityMeter::getTotalRvrActEnergy(
    const TElectricityMeter_ExtendedValue_V3 &emValue) {
  uint64_t sum = 0;
  for (int i = 0; i < MAX_PHASES; i++) {
    sum += getRvrActEnergy(emValue, i);
  }

  return sum;
}

// energy 1 == 0.00001 kWh
uint64_t Supla::Sensor::ElectricityMeter::getRvrBalancedActEnergy(
    const TElectricityMeter_ExtendedValue_V3 &emValue) {
  return emValue.total_reverse_active_energy_balanced;
}

// energy 1 == 0.00001 kWh
unsigned _supla_int64_t Supla::Sensor::ElectricityMeter::getFwdReactEnergy(
    const TElectricityMeter_ExtendedValue_V3 &emValue, int phase) {
  if (phase >= 0 && phase < MAX_PHASES) {
    return emValue.total_forward_reactive_energy[phase];
  }
  return 0;
}

// energy 1 == 0.00001 kWh
unsigned _supla_int64_t Supla::Sensor::ElectricityMeter::getRvrReactEnergy(
    const TElectricityMeter_ExtendedValue_V3 &emValue, int phase) {
  if (phase >= 0 && phase < MAX_PHASES) {
    return emValue.total_reverse_reactive_energy[phase];
  }
  return 0;
}

const TElectricityMeter_ExtendedValue_V3 *
Supla::Sensor::ElectricityMeter::measurementFor(Element *element) {
  if (!element) return nullptr;
  // Adaptive reporting can hold a newer local sample than the published one.
  if (auto local = element->getLocalMeterValue()) {
    return hasSample(*local, 0) ? local : nullptr;
  }
  auto channel = element->getChannel();
  if (!channel ||
      channel->getChannelType() != SUPLA_CHANNELTYPE_ELECTRICITY_METER) {
    return nullptr;
  }

  return publishedSample(channel->getExtValue());
}

namespace {
// The normalized getters widen the wire fields before addition. Even on
// AVR a sum of three currents fits uint32_t and a sum of powers fits int64_t.
template <typename T>
T phaseOrTotal(const TElectricityMeter_ExtendedValue_V3 &value, int phase,
               bool total,
               T (*read)(const TElectricityMeter_ExtendedValue_V3 &, int)) {
  if (!total) return read(value, phase);
  return read(value, 0) + read(value, 1) + read(value, 2);
}

double powerInUnits(int64_t raw) {
  if (sizeof(double) == 4) {
    // Converting the whole scaled sum to binary32 first can round a 45000 W
    // total below a 45000 W threshold. Split it while still in integer units.
    return static_cast<int32_t>(raw / 100000L) +
           static_cast<int32_t>(raw % 100000L) / 100000.0;
  }
  return raw / 100000.0;
}
}  // namespace

double Supla::Sensor::ElectricityMeter::readVoltageV(
    const TElectricityMeter_ExtendedValue_V3 &value, int phase, bool total) {
  if (!hasSample(value, phase) || !isVoltageUsed(value)) return NAN;
  return total ? NAN : getVoltage(value, phase) / 100.0;
}

double Supla::Sensor::ElectricityMeter::readCurrentA(
    const TElectricityMeter_ExtendedValue_V3 &value, int phase, bool total) {
  if (!hasSample(value, phase) || !isCurrentUsed(value)) return NAN;
  return phaseOrTotal(value, phase, total, getCurrent) / 1000.0;
}

double Supla::Sensor::ElectricityMeter::readPowerActiveW(
    const TElectricityMeter_ExtendedValue_V3 &value, int phase, bool total) {
  if (!hasSample(value, phase) || !isPowerActiveUsed(value)) return NAN;
  return powerInUnits(phaseOrTotal(value, phase, total, getPowerActive));
}

double Supla::Sensor::ElectricityMeter::readPowerApparentVA(
    const TElectricityMeter_ExtendedValue_V3 &value, int phase, bool total) {
  if (!hasSample(value, phase) || !isPowerApparentUsed(value)) return NAN;
  return powerInUnits(phaseOrTotal(value, phase, total, getPowerApparent));
}

double Supla::Sensor::ElectricityMeter::readPowerReactiveVar(
    const TElectricityMeter_ExtendedValue_V3 &value, int phase, bool total) {
  if (!hasSample(value, phase) || !isPowerReactiveUsed(value)) return NAN;
  return powerInUnits(phaseOrTotal(value, phase, total, getPowerReactive));
}

// voltage 1 == 0.01 V
unsigned _supla_int16_t Supla::Sensor::ElectricityMeter::getVoltage(
    const TElectricityMeter_ExtendedValue_V3 &emValue, int phase) {
  if (phase >= 0 && phase < MAX_PHASES) {
    return emValue.m[0].voltage[phase];
  }
  return 0;
}

// current 1 == 0.001 A
unsigned _supla_int_t Supla::Sensor::ElectricityMeter::getCurrent(
    const TElectricityMeter_ExtendedValue_V3 &emValue, int phase) {
  if (phase >= 0 && phase < MAX_PHASES) {
    if (emValue.measured_values & EM_VAR_CURRENT_OVER_65A) {
      return static_cast<int32_t>(emValue.m[0].current[phase]) * 10;
    } else {
      return emValue.m[0].current[phase];
    }
  }
  return 0;
}

// Frequency 1 == 0.01 Hz
unsigned _supla_int16_t Supla::Sensor::ElectricityMeter::getFreq(
    const TElectricityMeter_ExtendedValue_V3 &emValue) {
  return emValue.m[0].freq;
}

// power 1 == 0.00001 W
int64_t Supla::Sensor::ElectricityMeter::getPowerActive(
    const TElectricityMeter_ExtendedValue_V3 &emValue, int phase) {
  if (phase >= 0 && phase < MAX_PHASES) {
    if (emValue.measured_values & EM_VAR_POWER_ACTIVE_KW) {
      return static_cast<int64_t>(emValue.m[0].power_active[phase]) * 1000;
    } else {
      return emValue.m[0].power_active[phase];
    }
  }
  return 0;
}

// power 1 == 0.00001 var
int64_t Supla::Sensor::ElectricityMeter::getPowerReactive(
    const TElectricityMeter_ExtendedValue_V3 &emValue, int phase) {
  if (phase >= 0 && phase < MAX_PHASES) {
    if (emValue.measured_values & EM_VAR_POWER_REACTIVE_KVAR) {
      return static_cast<int64_t>(emValue.m[0].power_reactive[phase]) * 1000;
    }  else {
      return emValue.m[0].power_reactive[phase];
    }
  }
  return 0;
}

// power 1 == 0.00001 VA
int64_t Supla::Sensor::ElectricityMeter::getPowerApparent(
    const TElectricityMeter_ExtendedValue_V3 &emValue, int phase) {
  if (phase >= 0 && phase < MAX_PHASES) {
    if (emValue.measured_values & EM_VAR_POWER_APPARENT_KVA) {
      return static_cast<int64_t>(emValue.m[0].power_apparent[phase]) * 1000;
    } else {
      return emValue.m[0].power_apparent[phase];
    }
  }
  return 0;
}

// power 1 == 0.001
_supla_int_t Supla::Sensor::ElectricityMeter::getPowerFactor(
    const TElectricityMeter_ExtendedValue_V3 &emValue, int phase) {
  if (phase >= 0 && phase < MAX_PHASES) {
    return emValue.m[0].power_factor[phase];
  }
  return 0;
}

// phase angle 1 == 0.1 degree
_supla_int_t Supla::Sensor::ElectricityMeter::getPhaseAngle(
    const TElectricityMeter_ExtendedValue_V3 &emValue, int phase) {
  if (phase >= 0 && phase < MAX_PHASES) {
    return emValue.m[0].phase_angle[phase];
  }
  return 0;
}

// Phase angle between voltage phase 1 and 2 in 0.1 degree, 0..360
uint16_t Supla::Sensor::ElectricityMeter::getVoltagePhaseAngle12(
    const TElectricityMeter_ExtendedValue_V3 &emValue) {
  if (isVoltagePhaseAngle12Used(emValue)) {
    return emValue.voltage_phase_angle_12;
  }
  return 0;
}

// Phase angle between voltage phase 1 and 3 in 0.1 degree, 0..360
uint16_t Supla::Sensor::ElectricityMeter::getVoltagePhaseAngle13(
    const TElectricityMeter_ExtendedValue_V3 &emValue) {
  if (isVoltagePhaseAngle13Used(emValue)) {
    return emValue.voltage_phase_angle_13;
  }
  return 0;
}

// Voltage phase sequence clockwise or counterclockwise
bool Supla::Sensor::ElectricityMeter::isVoltagePhaseSequenceClockwise(
    const TElectricityMeter_ExtendedValue_V3 &emValue) {
  if (isVoltagePhaseSequenceSet(emValue)) {
    return (emValue.phase_sequence & 0x1) == 0;
  }
  return false;
}

bool Supla::Sensor::ElectricityMeter::isCurrentPhaseSequenceClockwise(
    const TElectricityMeter_ExtendedValue_V3 &emValue) {
  if (isCurrentPhaseSequenceSet(emValue)) {
    return (emValue.phase_sequence & 0x2) == 0;
  }
  return false;
}

bool Supla::Sensor::ElectricityMeter::isCurrentPhaseSequenceSet(
    const TElectricityMeter_ExtendedValue_V3 &emValue) {
  return emValue.measured_values & EM_VAR_CURRENT_PHASE_SEQUENCE;
}

bool Supla::Sensor::ElectricityMeter::isVoltagePhaseSequenceSet(
    const TElectricityMeter_ExtendedValue_V3 &emValue) {
  return emValue.measured_values & EM_VAR_VOLTAGE_PHASE_SEQUENCE;
}

bool Supla::Sensor::ElectricityMeter::isVoltagePhaseAngle12Used(
    const TElectricityMeter_ExtendedValue_V3 &emValue) {
  return emValue.measured_values & EM_VAR_VOLTAGE_PHASE_ANGLE_12;
}

bool Supla::Sensor::ElectricityMeter::isVoltagePhaseAngle13Used(
    const TElectricityMeter_ExtendedValue_V3 &emValue) {
  return emValue.measured_values & EM_VAR_VOLTAGE_PHASE_ANGLE_13;
}

bool Supla::Sensor::ElectricityMeter::isFwdActEnergyUsed(
    const TElectricityMeter_ExtendedValue_V3 &emValue) {
  return emValue.measured_values & EM_VAR_FORWARD_ACTIVE_ENERGY;
}

bool Supla::Sensor::ElectricityMeter::isRvrActEnergyUsed(
    const TElectricityMeter_ExtendedValue_V3 &emValue) {
  return emValue.measured_values & EM_VAR_REVERSE_ACTIVE_ENERGY;
}

bool Supla::Sensor::ElectricityMeter::isFwdReactEnergyUsed(
    const TElectricityMeter_ExtendedValue_V3 &emValue) {
  return emValue.measured_values & EM_VAR_FORWARD_REACTIVE_ENERGY;
}

bool Supla::Sensor::ElectricityMeter::isRvrReactEnergyUsed(
    const TElectricityMeter_ExtendedValue_V3 &emValue) {
  return emValue.measured_values & EM_VAR_REVERSE_REACTIVE_ENERGY;
}

bool Supla::Sensor::ElectricityMeter::isFwdBalancedActEnergyUsed(
    const TElectricityMeter_ExtendedValue_V3 &emValue) {
  return emValue.measured_values & EM_VAR_FORWARD_ACTIVE_ENERGY_BALANCED;
}
bool Supla::Sensor::ElectricityMeter::isRvrBalancedActEnergyUsed(
    const TElectricityMeter_ExtendedValue_V3 &emValue) {
  return emValue.measured_values & EM_VAR_REVERSE_ACTIVE_ENERGY_BALANCED;
}

bool Supla::Sensor::ElectricityMeter::isVoltageUsed(
    const TElectricityMeter_ExtendedValue_V3 &emValue) {
  return emValue.measured_values & EM_VAR_VOLTAGE;
}

bool Supla::Sensor::ElectricityMeter::isCurrentUsed(
    const TElectricityMeter_ExtendedValue_V3 &emValue) {
  return emValue.measured_values & (EM_VAR_CURRENT | EM_VAR_CURRENT_OVER_65A);
}

bool Supla::Sensor::ElectricityMeter::isFreqUsed(
    const TElectricityMeter_ExtendedValue_V3 &emValue) {
  return emValue.measured_values & EM_VAR_FREQ;
}

bool Supla::Sensor::ElectricityMeter::isPowerActiveUsed(
    const TElectricityMeter_ExtendedValue_V3 &emValue) {
  return emValue.measured_values &
         (EM_VAR_POWER_ACTIVE | EM_VAR_POWER_ACTIVE_KW);
}

bool Supla::Sensor::ElectricityMeter::isPowerReactiveUsed(
    const TElectricityMeter_ExtendedValue_V3 &emValue) {
  return emValue.measured_values &
         (EM_VAR_POWER_REACTIVE | EM_VAR_POWER_REACTIVE_KVAR);
}

bool Supla::Sensor::ElectricityMeter::isPowerApparentUsed(
    const TElectricityMeter_ExtendedValue_V3 &emValue) {
  return emValue.measured_values &
    (EM_VAR_POWER_APPARENT | EM_VAR_POWER_APPARENT_KVA);
}

bool Supla::Sensor::ElectricityMeter::isPowerFactorUsed(
    const TElectricityMeter_ExtendedValue_V3 &emValue) {
  return emValue.measured_values & EM_VAR_POWER_FACTOR;
}

bool Supla::Sensor::ElectricityMeter::isPhaseAngleUsed(
    const TElectricityMeter_ExtendedValue_V3 &emValue) {
  return emValue.measured_values & EM_VAR_PHASE_ANGLE;
}
