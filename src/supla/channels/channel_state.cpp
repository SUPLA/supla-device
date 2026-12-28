// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "channel_state.h"
#ifndef ARDUINO_ARCH_AVR
#include <supla/channels/remote_channel_manager.h>
#endif

#include <math.h>
#include <string.h>
#include <supla/channels/channel.h>
#include <supla/channels/channel_value.h>
#include <supla/control/hvac_base.h>
#include <supla/element.h>
#include <supla/sensor/general_purpose_channel_base.h>

static_assert(sizeof(TDS_SuplaDeviceChannel_E) == 36,
              "SupLAN Channel snapshot format changed");

namespace Supla {
namespace {

double temperatureValue(ChannelValue reading, uint32_t type) {
  const double t = type == SUPLA_CHANNELTYPE_THERMOMETER
                       ? reading.asDouble()
                       : reading.first();
  return isfinite(t) && t >= -273 ? t : NAN;
}

double humidityValue(ChannelValue reading) {
  const double h = reading.second();
  return h >= 0 && h <= 100 ? h : NAN;
}

// A bare local Channel has no conversion configuration. It can be read
// directly, but a Source must resolve the projection before exporting it.
bool measurementValue(const Channel *channel, double *value, bool exporting) {
  auto element =
      Element::getElementByChannelNumber(channel->getChannelNumber());
  auto measurement = element ? element->getGeneralPurposeChannel() : nullptr;
  if (measurement && measurement->getChannel() == channel) {
    *value = measurement->getCalculatedValue();
  } else {
    if (exporting) return false;
    *value = channel->getValueDouble();
  }
  return true;
}

bool copyEffectiveValue(const Channel *channel, void *output, bool exporting) {
  switch (channel->getChannelType()) {
    case SUPLA_CHANNELTYPE_GENERAL_PURPOSE_MEASUREMENT:
    case SUPLA_CHANNELTYPE_GENERAL_PURPOSE_METER: {
      double value;
      if (!measurementValue(channel, &value, exporting)) return false;
      ChannelValue::putDouble(output, value);
      break;
    }
    case SUPLA_CHANNELTYPE_BINARYSENSOR:
      channel->fillRawValue(output);
      static_cast<uint8_t *>(output)[0] = channel->getValueBool();
      break;
    default:
      channel->fillRawValue(output);
  }
  return true;
}

}  // namespace

bool buildChannelSnapshot(const Channel *channel,
                          TDS_SuplaDeviceChannel_E *output) {
  if (!channel || !output) return false;
  *output = {};
  output->Number = 0xff;
  output->Type = channel->getChannelType();
  output->FuncList = channel->getFuncList();
  output->Default = channel->getDefaultFunction();
  if (output->Type == SUPLA_CHANNELTYPE_HVAC) {
    auto element =
        Element::getElementByChannelNumber(channel->getChannelNumber());
    auto hvac = element ? element->getHvacBase() : nullptr;
    if (hvac) output->Default = hvac->supLanFunction();
  }
  output->Flags = channel->getFlags();
  output->DefaultIcon = channel->getDefaultIcon();
  output->SubDeviceId = channel->getSubDeviceId();
  output->ValueValidityTimeSec = channel->getValidityTimeSec();
  output->Offline = channel->getOfflineFlag();
  return copyEffectiveValue(channel, output->value, true);
}

bool ChannelState::current() const {
#ifndef ARDUINO_ARCH_AVR
  if (managerGuard_) {
    return manager_ && manager_->currentGeneration(expectedGeneration_);
  }
  return !generation_ || (expectedGeneration_ &&
                          *generation_ == expectedGeneration_);
#else
  return true;
#endif
}

bool ChannelState::isFirmwareUpdateOngoing() const {
  if (local_) return local_->isStateFirmwareUpdateOngoing();
  return usable_ && current() && snapshot_ &&
         snapshot_->Offline ==
             SUPLA_CHANNEL_OFFLINE_FLAG_FIRMWARE_UPDATE_ONGOING;
}

bool ChannelState::available() const {
  if (local_) return local_->isValueAvailable();
  return usable_ && current() && snapshot_ && allowsReading(snapshot_->Offline);
}

bool ChannelState::readable() const {
  // Unassigned local channels retain their historical type-based behavior.
  // A remote NONE is explicit authoritative unavailability for every role.
  return available() && (local_ || snapshot_->Default != SUPLA_CHANNELFNC_NONE);
}

bool ChannelState::availableFor(ChannelCapability capability) const {
  if (!readable()) return false;
  const auto t = local_ ? local_->getChannelType() : snapshot_->Type;
  const auto f = local_ ? local_->getDefaultFunction() : snapshot_->Default;
  switch (capability) {
    case ChannelCapability::Temperature:
      return (t == SUPLA_CHANNELTYPE_THERMOMETER ||
              t == SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR) &&
          (f == 0 || f == SUPLA_CHANNELFNC_THERMOMETER ||
           f == SUPLA_CHANNELFNC_HUMIDITYANDTEMPERATURE);
    case ChannelCapability::Humidity:
      return (t == SUPLA_CHANNELTYPE_HUMIDITYSENSOR ||
              t == SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR) &&
          (f == 0 || f == SUPLA_CHANNELFNC_HUMIDITY ||
           f == SUPLA_CHANNELFNC_HUMIDITYANDTEMPERATURE);
    case ChannelCapability::FloodDetection:
    case ChannelCapability::ContainerLevel:
      // Keep dedicated alarm functions out of legacy water/level inputs.
      if (f == SUPLA_CHANNELFNC_SMOKE_SENSOR ||
          f == SUPLA_CHANNELFNC_CARBON_MONOXIDE_SENSOR ||
          f == SUPLA_CHANNELFNC_GAS_SENSOR) return false;
      // fall through
    case ChannelCapability::BinaryState:
      return t == SUPLA_CHANNELTYPE_BINARYSENSOR &&
             (!f || Channel::isBinarySensorFunction(f));
    case ChannelCapability::Relay:
    case ChannelCapability::Shutter: {
      if (t != SUPLA_CHANNELTYPE_RELAY) return false;
      const auto functionBit = Channel::relayFunctionBit(f);
      if (f && !functionBit) return false;
      const bool shutter =
          f ? (functionBit & Channel::rollerShutterFunctionMask()) != 0
            : local_->isRollerShutterMode();
      return (capability == ChannelCapability::Shutter) == shutter;
    }
    case ChannelCapability::Valve:
      return (t == SUPLA_CHANNELTYPE_VALVE_OPENCLOSE &&
              (!f || f == SUPLA_CHANNELFNC_VALVE_OPENCLOSE)) ||
             (t == SUPLA_CHANNELTYPE_VALVE_PERCENTAGE &&
              (!f || f == SUPLA_CHANNELFNC_VALVE_PERCENTAGE));
    case ChannelCapability::Container:
      return t == SUPLA_CHANNELTYPE_CONTAINER;
    case ChannelCapability::Counter:
      return t == SUPLA_CHANNELTYPE_IMPULSE_COUNTER;
    case ChannelCapability::Rgbw:
      return t == SUPLA_CHANNELTYPE_DIMMER ||
             t == SUPLA_CHANNELTYPE_RGBLEDCONTROLLER ||
             t == SUPLA_CHANNELTYPE_DIMMERANDRGBLED;
    case ChannelCapability::HvacMaster:
    case ChannelCapability::HvacDemand:
      return t == SUPLA_CHANNELTYPE_HVAC &&
          (f == 0 || f == SUPLA_CHANNELFNC_HVAC_THERMOSTAT ||
           f == SUPLA_CHANNELFNC_HVAC_DRYER ||
           f == SUPLA_CHANNELFNC_HVAC_FAN || f == SUPLA_CHANNELFNC_HVAC_HRV ||
           f == SUPLA_CHANNELFNC_HVAC_THERMOSTAT_HEAT_COOL ||
           f == SUPLA_CHANNELFNC_HVAC_THERMOSTAT_DIFFERENTIAL ||
           f == SUPLA_CHANNELFNC_HVAC_DOMESTIC_HOT_WATER);
  }
  return false;
}

uint32_t ChannelState::type() const {
  if (local_) return local_->getChannelType();
  return current() && snapshot_ ? snapshot_->Type : 0;
}

uint32_t ChannelState::function() const {
  if (local_) return local_->getDefaultFunction();
  return current() && snapshot_ ? snapshot_->Default : 0;
}

uint32_t ChannelState::validityTimeSec() const {
  if (local_) return local_->getValidityTimeSec();
  return current() && snapshot_ ? snapshot_->ValueValidityTimeSec : 0;
}

const void *ChannelState::data() const {
  if (local_) return local_->getValuePtr();
  return snapshot_->value;
}

bool ChannelState::value(uint8_t output[SUPLA_CHANNELVALUE_SIZE]) const {
  if (!output || !available()) return false;
  if (local_) return copyEffectiveValue(local_, output, false);
  memcpy(output, snapshot_->value, SUPLA_CHANNELVALUE_SIZE);
  return true;
}

double ChannelState::temperature() const {
  if (!availableFor(ChannelCapability::Temperature)) return NAN;
  return temperatureValue(ChannelValue(data()), type());
}

double ChannelState::humidity() const {
  if (!availableFor(ChannelCapability::Humidity)) return NAN;
  return humidityValue(ChannelValue(data()));
}

bool ChannelState::binary(bool *result) const {
  if (!result || !availableFor(ChannelCapability::BinaryState)) return false;
  // A local binary sensor may apply inversion. A snapshot already includes it.
  *result = local_ ? local_->getValueBool() : ChannelValue(data()).asBool();
  return true;
}

bool ChannelState::relay(bool *result) const {
  if (!result || !availableFor(ChannelCapability::Relay)) return false;
  *result = ChannelValue(data()).asBool();
  return true;
}

bool ChannelState::shutter(Shutter *result) const {
  if (!result || !availableFor(ChannelCapability::Shutter)) return false;
  const auto bytes = static_cast<const int8_t *>(data());
  const int8_t position = bytes[offsetof(TDSC_RollerShutterValue, position)];
  const int8_t tilt = Channel::isTiltFunction(function())
                          ? bytes[offsetof(TDSC_FacadeBlindValue, tilt)]
                          : -1;
  if (position < -1 || position > 100 || tilt < -1 || tilt > 100) return false;
  *result = {position, tilt};
  return true;
}

bool ChannelState::valve(Valve *result) const {
  if (!result || !availableFor(ChannelCapability::Valve)) return false;
  const ChannelValue reading(data());
  const auto percent = reading.valveOpenPercent(type());
  if (percent < 0) return false;
  result->openPercent = percent;
  result->flags = reading.valveFlags();
  return true;
}

bool ChannelState::container(Container *result) const {
  if (!result || !availableFor(ChannelCapability::Container)) return false;
  const ChannelValue reading(data());
  result->level = reading.fillLevel();
  result->flags = reading.containerFlags();
  return true;
}

bool ChannelState::counter(uint64_t *result) const {
  if (!result || !availableFor(ChannelCapability::Counter)) return false;
  *result = ChannelValue(data()).asUInt64();
  return true;
}

bool ChannelState::hvac(THVACValue *result) const {
  if (!result || !availableFor(ChannelCapability::HvacMaster)) return false;
  memcpy(result, data(), sizeof(*result));
  return true;
}

bool ChannelState::hvacDemand(bool *result) const {
  THVACValue hvacValue;
  if (!result || !hvac(&hvacValue)) return false;
  *result = Channel::isHvacFlagHeating(&hvacValue) ||
            Channel::isHvacFlagCooling(&hvacValue);
  return true;
}

bool ChannelState::rgbw(TRGBW_Value *result) const {
  if (!result || !availableFor(ChannelCapability::Rgbw)) return false;
  memcpy(result, data(), sizeof(*result));
  return true;
}

double ChannelState::numeric(bool secondary) const {
  double result;
  return readNumeric(&result, secondary) ? result : NAN;
}

bool ChannelState::readNumeric(double *result, bool secondary) const {
  if (!result || !readable()) return false;
  const ChannelValue reading(data());
  const auto t = type();
  switch (t) {
    case SUPLA_CHANNELTYPE_THERMOMETER:
    case SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR:
    case SUPLA_CHANNELTYPE_HUMIDITYSENSOR: {
      if (t == SUPLA_CHANNELTYPE_HUMIDITYSENSOR ||
          (secondary && t == SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR)) {
        if (!availableFor(ChannelCapability::Humidity)) return false;
        *result = humidityValue(reading);
      } else {
        if (!availableFor(ChannelCapability::Temperature)) return false;
        *result = temperatureValue(reading, t);
      }
      return true;
    }
    case SUPLA_CHANNELTYPE_DISTANCESENSOR:
    case SUPLA_CHANNELTYPE_WINDSENSOR:
    case SUPLA_CHANNELTYPE_PRESSURESENSOR:
    case SUPLA_CHANNELTYPE_RAINSENSOR:
    case SUPLA_CHANNELTYPE_WEIGHTSENSOR: {
      const double v = reading.asDouble();
      *result = isfinite(v) && v >= 0 ? v : NAN;
      return true;
    }
    case SUPLA_CHANNELTYPE_GENERAL_PURPOSE_METER:
    case SUPLA_CHANNELTYPE_GENERAL_PURPOSE_MEASUREMENT: {
      double v;
      if (local_) {
        measurementValue(local_, &v, false);
      } else {
        v = reading.asDouble();
      }
      *result = isfinite(v) ? v : NAN;
      return true;
    }
    case SUPLA_CHANNELTYPE_IMPULSE_COUNTER:
      *result = reading.asUInt64();
      return true;
    case SUPLA_CHANNELTYPE_BINARYSENSOR:
    case SUPLA_CHANNELTYPE_RELAY: {
      bool v;
      const bool ok = t == SUPLA_CHANNELTYPE_RELAY ? relay(&v) : binary(&v);
      if (!ok) return false;
      *result = v;
      return true;
    }
    case SUPLA_CHANNELTYPE_DIMMER:
      *result = reading.brightness();
      return true;
    case SUPLA_CHANNELTYPE_RGBLEDCONTROLLER:
      *result = reading.colorBrightness();
      return true;
    case SUPLA_CHANNELTYPE_DIMMERANDRGBLED:
      *result = secondary ? reading.colorBrightness() : reading.brightness();
      return true;
    case SUPLA_CHANNELTYPE_CONTAINER: {
      const int8_t level = reading.fillLevel();
      *result = level >= 0 ? level : NAN;
      return true;
    }
    default:
      return false;
  }
}
}  // namespace Supla
