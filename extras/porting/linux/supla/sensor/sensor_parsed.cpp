// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "sensor_parsed.h"

#include <supla/control/action_trigger_parsed.h>
#include <supla/log_wrapper.h>
#include <supla/sensor/binary_parsed.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <utility>
#include <string>
#include <vector>
#include <map>

using Supla::Sensor::SensorParsedBase;

namespace {

bool isIntegerInRange(double value, double minimum, double maximum) {
  return std::isfinite(value) && value >= minimum && value <= maximum &&
         std::trunc(value) == value;
}

Supla::BatteryState parseBatteryState(
    const std::variant<int, bool, std::string> &value) {
  if (std::holds_alternative<int>(value)) {
    const int state = std::get<int>(value);
    if (state == SUPLA_BATTERY_STATE_OK) {
      return Supla::BatteryState::Normal;
    }
    if (state == SUPLA_BATTERY_STATE_LOW) {
      return Supla::BatteryState::Low;
    }
  } else if (std::holds_alternative<std::string>(value)) {
    const auto &state = std::get<std::string>(value);
    if (state == "normal") {
      return Supla::BatteryState::Normal;
    }
    if (state == "low") {
      return Supla::BatteryState::Low;
    }
  }
  return Supla::BatteryState::NotSet;
}

}  // namespace

std::map<std::string, Supla::Control::ActionTriggerParsed *>
    SensorParsedBase::atMap;

SensorParsedBase::SensorParsedBase(Supla::Parser::Parser *parser)
    : parser(parser) {
  static int instanceCounter = 0;
  id = instanceCounter++;
}

void SensorParsedBase::setMapping(const std::string &parameter,
                                  const std::string &key) {
  parameterToKey[parameter] = key;
  if (isChannelStateField(parameter)) {
    parser->addOptionalKey(key, -1);
  } else {
    parser->addKey(key, -1);  // ignore index
  }
}

void SensorParsedBase::setMapping(const std::string &parameter,
                                  const int index) {
  std::string key = parameter;
  key += "_";
  key += std::to_string(id);
  parameterToKey[parameter] = key;
  parser->addKey(key, index);
}

void SensorParsedBase::setForceBatteryPowered(bool forceBatteryPowered) {
  this->forceBatteryPowered = forceBatteryPowered;
}

void SensorParsedBase::setBatteryStateAppliesToWholeDevice(
    bool applyToWholeDevice) {
  batteryStateAppliesToWholeDevice = applyToWholeDevice;
}

void SensorParsedBase::setBatteryLevelAppliesToWholeDevice(
    bool applyToWholeDevice) {
  batteryLevelAppliesToWholeDevice = applyToWholeDevice;
}

void SensorParsedBase::setMultiplier(const std::string &parameter,
                                     double multiplier) {
  parameterMultiplier[parameter] = multiplier;
}

double SensorParsedBase::getParameterValue(const std::string &parameter) {
  double multiplier = 1;
  if (parameterMultiplier.count(parameter)) {
    multiplier = parameterMultiplier[parameter];
  }
  return parser->getValue(parameterToKey[parameter]) * multiplier;
}

bool SensorParsedBase::isChannelStateField(const std::string &parameter) {
  return parameter == WifiRSSI || parameter == WifiSignalStrength ||
         parameter == BridgeNodeSignalStrength || parameter == SwitchCycleCount;
}

std::optional<double> SensorParsedBase::readChannelStateField(
    const std::string &parameter) {
  const auto field = parameterToKey.find(parameter);
  if (field == parameterToKey.end() || !parser ||
      !parser->hasCurrentSnapshot(field->second)) {
    return std::nullopt;
  }
  return parser->readMeasurement(field->second);
}

std::variant<int, bool, std::string> SensorParsedBase::getStateParameterValue(
    const std::string &parameter) {
  std::variant<int, bool, std::string> stateValue =
      parser->getStateValue(parameterToKey[parameter]);
  return stateValue;
}

bool SensorParsedBase::refreshParserSource(bool updateChannelState) {
  if (!parser || setOfflineIfSourceDisconnected()) {
    return false;
  }
  if (!parser->refreshParserSource() || !parser->isSourceValid()) {
    updateBridgeSignalStrength();
    return false;
  }
  if (updateChannelState) {
    setChannelStateOnline(true);
  }
  updateParsedChannelInfo();
  return true;
}

bool SensorParsedBase::setOfflineIfSourceDisconnected() {
  if (!parser || parser->isSourceConnected()) {
    return false;
  }

  updateBridgeSignalStrength();
  setChannelStateOnline(false);
  return true;
}

std::optional<bool> SensorParsedBase::setAvailabilityOverrideActive(
    bool active) {
  availabilityOverrideActive = active;
  return std::exchange(deferredAvailability, std::nullopt);
}

void SensorParsedBase::setChannelStateOnline(bool online) {
  if (availabilityOverrideActive) {
    deferredAvailability = online;
    return;
  }
  if (auto channel = getChannel()) {
    if (online) {
      channel->setStateOnline();
    } else {
      channel->setStateOffline();
    }
  }
  if (auto secondaryChannel = getSecondaryChannel()) {
    if (online) {
      secondaryChannel->setStateOnline();
    } else {
      secondaryChannel->setStateOffline();
    }
  }
}

bool SensorParsedBase::isSourceStateOffline(bool useOfflineOnInvalidState) {
  return useOfflineOnInvalidState && parser && getStateValue(false) == -1;
}

bool SensorParsedBase::isOffline() {
  return isSourceStateOffline(useOfflineOnInvalidState);
}

void SensorParsedBase::setUseOfflineOnInvalidState(
    bool useOfflineOnInvalidState) {
  this->useOfflineOnInvalidState = useOfflineOnInvalidState;
  SUPLA_LOG_INFO("useOfflineOnInvalidState = %d", useOfflineOnInvalidState);
}

bool SensorParsedBase::isParameterConfigured(const std::string &parameter) {
  return parameterToKey.count(parameter) > 0;
}

int SensorParsedBase::getStateValue(bool updateChannelState) {
  std::variant<int, bool, std::string> value = -1;
  std::variant<int, bool, std::string> value1 = 1;
  std::variant<int, bool, std::string> valueTrue = true;
  std::variant<int, bool, std::string> valueON = std::string("ON");
  std::variant<int, bool, std::string> valueOn = std::string("On");
  std::variant<int, bool, std::string> value_on = std::string("on");
  std::variant<int, bool, std::string> value_yes = std::string("yes");
  std::variant<int, bool, std::string> valueYes = std::string("Yes");
  std::variant<int, bool, std::string> valueYES = std::string("YES");
  std::variant<int, bool, std::string> valueY = std::string("Y");

  std::variant<int, bool, std::string> value0 = 0;
  std::variant<int, bool, std::string> valueFalse = false;
  std::variant<int, bool, std::string> value_no = std::string("no");
  std::variant<int, bool, std::string> valueNo = std::string("No");
  std::variant<int, bool, std::string> valueNO = std::string("NO");
  std::variant<int, bool, std::string> valueN = std::string("N");


  int state = -1;

  if (isParameterConfigured(Supla::Parser::State)) {
    if (refreshParserSource(updateChannelState)) {
      std::variant<int, bool, std::string> result =
          getStateParameterValue(Supla::Parser::State);

      std::visit(
          [&value](auto &&arg) {
            value = arg;
          },
          result);

      if (!parser->isValid()) {
        setLastValue(state);
      } else {
        if (!stateOnValues.empty()) {
          // if value is in stateOnValues vector
          if (std::find(stateOnValues.begin(), stateOnValues.end(), value) !=
              stateOnValues.end()) {
            state = 1;
          } else if (value != std::variant<int, bool, std::string>(-1)) {
            state = 0;
          }
        }
        if (state == -1) {
          if (value == value1 || value == valueTrue || value == valueOn ||
              value == valueON || value == value_on || value == value_yes ||
              value == valueY || value == valueYes || value == valueYES) {
            state = 1;
          } else if (value == value0 || value == valueFalse ||
                     value == value_no || value == valueNo || value == valueN ||
                     value == valueNO) {
            state = 0;
          }
        }
        if (std::holds_alternative<int>(value)) {
          setLastValue(std::get<int>(value));
        }
      }
    }
  }
  return state;
}

void SensorParsedBase::setOnValues(
    const std::vector<std::variant<int, bool, std::string>> &onValues) {
  stateOnValues = onValues;
}

bool SensorParsedBase::addAtOnState(const std::vector<int> &onState) {
  if (onState.size() != 2) {
    SUPLA_LOG_ERROR("Invalid on_state vector size: %d, expected 2",
                    onState.size());
    return false;
  }
  atOnState[onState[0]] = onState[1];
  return true;
}

bool SensorParsedBase::addAtOnValue(const std::vector<int> &onValue) {
  if (onValue.size() != 2) {
    SUPLA_LOG_ERROR("Invalid on_value vector size: %d, expected 2",
                    onValue.size());
    return false;
  }
  atOnValue[onValue[0]] = onValue[1];
  return true;
}

bool SensorParsedBase::addAtOnStateChange(
    const std::vector<int> &onStateChange) {
  if (onStateChange.size() != 3) {
    SUPLA_LOG_ERROR("Invalid on_state_change vector size: %d, expected 3",
                    onStateChange.size());
    return false;
  }
  atOnStateChangeFromTo[std::make_pair(onStateChange[0], onStateChange[1])] =
      onStateChange[2];
  return true;
}

bool SensorParsedBase::addAtOnValueChange(
    const std::vector<int> &onValueChange) {
  if (onValueChange.size() != 3) {
    SUPLA_LOG_ERROR("Invalid on_value_change vector size: %d, expected 3",
                    onValueChange.size());
    return false;
  }
  atOnValueChangeFromTo[std::make_pair(onValueChange[0], onValueChange[1])] =
      onValueChange[2];
  return true;
}

void SensorParsedBase::setLastState(int newState) {
  if (lastState != newState) {
    auto atIt = atMap.find(atName);
    if (atIt != atMap.end()) {
      auto at = atIt->second;
      if (auto it =
              atOnStateChangeFromTo.find(std::make_pair(lastState, newState));
          it != atOnStateChangeFromTo.end()) {
        at->sendActionTrigger(it->second);
      }
      if (auto it = atOnState.find(newState); it != atOnState.end()) {
        at->sendActionTrigger(it->second);
      }
    }
  }

  lastState = newState;
}

void SensorParsedBase::setAtName(std::string name) {
  atName = name;
}

void SensorParsedBase::setLastValue(int newValue) {
  if (lastValue != newValue) {
    auto atIt = atMap.find(atName);
    if (atIt != atMap.end()) {
      auto at = atIt->second;
      if (auto it =
              atOnValueChangeFromTo.find(std::make_pair(lastValue, newValue));
          it != atOnValueChangeFromTo.end()) {
        at->sendActionTrigger(it->second);
      }
      if (auto it = atOnValue.find(newValue); it != atOnValue.end()) {
        at->sendActionTrigger(it->second);
      }
    }
  }
  lastValue = newValue;
}

void SensorParsedBase::registerActions() {
  if (atName.length() == 0) {
    return;
  }
  auto atIt = atMap.find(atName);
  SUPLA_LOG_INFO("Registering action %s", atName.c_str());
  if (atIt != atMap.end()) {
    auto at = atIt->second;
    for (auto onState : atOnState) {
      at->activateAction(onState.second);
    }
    for (auto onValue : atOnValue) {
      at->activateAction(onValue.second);
    }
    for (auto onStateChange : atOnStateChangeFromTo) {
      at->activateAction(onStateChange.second);
    }
    for (auto onValueChange : atOnValueChangeFromTo) {
      at->activateAction(onValueChange.second);
    }
  } else {
    SUPLA_LOG_ERROR("Cannot find action_trigger with name: %s", atName.c_str());
  }
}

void SensorParsedBase::registerAtName(std::string name,
                                      Supla::Control::ActionTriggerParsed *at) {
  atMap[name] = at;
}

void SensorParsedBase::updateParsedChannelInfo() {
  updateBatteryInfoFlags();
  updateBridgeSignalStrength();
}

void SensorParsedBase::updateBatteryInfoFlags() {
  if (auto channel = getChannel()) {
    unsigned char batteryLevel = 255;
    bool batteryPowered = true;
    bool batteryPoweredConfigured = false;
    if (forceBatteryPowered) {
      batteryPowered = true;
      batteryPoweredConfigured = true;
    } else {
      if (isParameterConfigured(BatteryPowered)) {
        batteryPoweredConfigured = true;
        batteryPowered = (getParameterValue(BatteryPowered) == 1);
        if (!parser->isValid()) {
          batteryPowered = true;
        }
      }
    }
    if (isParameterConfigured(BatteryLevel)) {
      batteryLevel = getParameterValue(BatteryLevel);
      if (!parser->isValid()) {
        batteryLevel = 255;
      }
      if (batteryLevel <= 100) {
        channel->setBatteryLevel(batteryLevel);
      }
      if (auto secondaryChannel = getSecondaryChannel()) {
        if (batteryLevel <= 100) {
          secondaryChannel->setBatteryLevel(batteryLevel);
        }
      }
    }
    if (batteryPoweredConfigured) {
      channel->setBatteryPowered(batteryPowered);
      if (auto secondaryChannel = getSecondaryChannel()) {
        secondaryChannel->setBatteryPowered(batteryPowered);
      }
    }
    if (isParameterConfigured(BatteryState)) {
      Supla::BatteryState batteryState = Supla::BatteryState::NotSet;
      const auto stateValue = getStateParameterValue(BatteryState);
      if (parser->isValid()) {
        batteryState = parseBatteryState(stateValue);
      }
      channel->setBatteryState(
          batteryState, batteryStateAppliesToWholeDevice);
      if (auto secondaryChannel = getSecondaryChannel()) {
        secondaryChannel->setBatteryState(
            batteryState, batteryStateAppliesToWholeDevice);
      }
    }
  }
}

void SensorParsedBase::updateBridgeSignalStrength() {
  if (!isParameterConfigured(BridgeNodeSignalStrength)) {
    return;
  }
  const auto value = readChannelStateField(BridgeNodeSignalStrength);
  const uint8_t strength = value && isIntegerInRange(*value, 0, 100)
                               ? static_cast<uint8_t>(*value)
                               : 255;
  if (auto channel = getChannel()) {
    channel->setBridgeSignalStrength(strength);
  }
  if (auto secondary = getSecondaryChannel()) {
    secondary->setBridgeSignalStrength(strength);
  }
}

void SensorParsedBase::updateChannelStateInfo(
    TDSC_ChannelState *channelState) {
  if (!channelState || !parser) {
    return;
  }

  if (isParameterConfigured(WifiRSSI)) {
    channelState->Fields &= ~SUPLA_CHANNELSTATE_FIELD_WIFIRSSI;
    const auto value = readChannelStateField(WifiRSSI);
    if (value && isIntegerInRange(*value, INT8_MIN, INT8_MAX)) {
      const auto rssi = static_cast<int8_t>(*value);
      std::memcpy(&channelState->WiFiRSSI, &rssi, sizeof(rssi));
      channelState->Fields |= SUPLA_CHANNELSTATE_FIELD_WIFIRSSI;
    }
  }

  if (isParameterConfigured(WifiSignalStrength)) {
    channelState->Fields &= ~SUPLA_CHANNELSTATE_FIELD_WIFISIGNALSTRENGTH;
    const auto value = readChannelStateField(WifiSignalStrength);
    if (value && isIntegerInRange(*value, 0, 100)) {
      channelState->WiFiSignalStrength = static_cast<uint8_t>(*value);
      channelState->Fields |= SUPLA_CHANNELSTATE_FIELD_WIFISIGNALSTRENGTH;
    }
  }

  if (isParameterConfigured(SwitchCycleCount)) {
    channelState->Fields &= ~SUPLA_CHANNELSTATE_FIELD_SWITCHCYCLECOUNT;
    const auto value = readChannelStateField(SwitchCycleCount);
    if (value && isIntegerInRange(*value, 0, UINT32_MAX)) {
      channelState->SwitchCycleCount =
          static_cast<unsigned _supla_int_t>(*value);
      channelState->Fields |= SUPLA_CHANNELSTATE_FIELD_SWITCHCYCLECOUNT;
    }
  }

  if (batteryLevelAppliesToWholeDevice &&
      (channelState->Fields & SUPLA_CHANNELSTATE_FIELD_BATTERYLEVEL)) {
    channelState->Fields |= SUPLA_CHANNELSTATE_FIELD_DEVICE_BATTERYLEVEL;
  }
}
