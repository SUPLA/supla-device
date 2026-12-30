// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef EXTRAS_PORTING_LINUX_SUPLA_SENSOR_SENSOR_PARSED_H_
#define EXTRAS_PORTING_LINUX_SUPLA_SENSOR_SENSOR_PARSED_H_

#include <supla-common/proto.h>
#include <supla/control/action_trigger.h>
#include <supla/parser/parser.h>

#include <map>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace Supla {

namespace Control {
class ActionTriggerParsed;
}  // namespace Control

namespace Sensor {
const char BatteryLevel[] = "battery_level";
const char BatteryPowered[] = "battery_powered";
const char BatteryState[] = "battery_state";
const char BatteryStateAppliesToWholeDevice[] =
"battery_state_applies_to_whole_device";
const char BatteryLevelAppliesToWholeDevice[] =
"battery_level_applies_to_whole_device";
const char ForceBatteryPowered[] = "force_battery_powered";
const char MultiplierBatteryLevel[] = "multiplier_battery_level";
const char WifiRSSI[] = "wifi_rssi";
const char WifiSignalStrength[] = "wifi_signal_strength";
const char BridgeNodeSignalStrength[] = "bridge_signal_strength";
const char SwitchCycleCount[] = "switch_cycle_count";

class SensorParsedBase {
 public:
  explicit SensorParsedBase(Supla::Parser::Parser *);

  void setMapping(const std::string &parameter, const std::string &key);

  void setMapping(const std::string &parameter, const int index);

  void setForceBatteryPowered(bool forceBatteryPowered);

  void setBatteryStateAppliesToWholeDevice(bool applyToWholeDevice);
  void setBatteryLevelAppliesToWholeDevice(bool applyToWholeDevice);

  void setMultiplier(const std::string &parameter, double multiplier);

  bool refreshParserSource(bool updateChannelState = true);
  bool setOfflineIfSourceDisconnected();
  void setChannelStateOnline(bool online);
  // Returns the last automatic state deferred during the override.
  std::optional<bool> setAvailabilityOverrideActive(bool active);
  bool isSourceStateOffline(bool useOfflineOnInvalidState);
  bool isOffline();
  void setUseOfflineOnInvalidState(bool useOfflineOnInvalidState);

  bool isParameterConfigured(const std::string &parameter);

  // Returns -1 on invalid source/parser/value,
  // Otherwise returns >= 0 read from parser.
  int getStateValue(bool updateChannelState = true);
  void setOnValues(
      const std::vector<std::variant<int, bool, std::string>> &onValues);
  bool addAtOnState(const std::vector<int> &onState);
  bool addAtOnValue(const std::vector<int> &onValue);
  bool addAtOnStateChange(const std::vector<int> &onState);
  bool addAtOnValueChange(const std::vector<int> &onValue);
  void setLastState(int newState);
  void setLastValue(int newValue);
  void setAtName(std::string);
  void registerActions();

  static void registerAtName(std::string,
                             Supla::Control::ActionTriggerParsed *);

  virtual void setInitialCaption(const std::string &caption) = 0;
  virtual Supla::Channel *getChannel() = 0;
  virtual Supla::Channel *getSecondaryChannel() = 0;
  virtual void updateBatteryInfoFlags();
  void updateParsedChannelInfo();
  void updateChannelStateInfo(TDSC_ChannelState *channelState);

 protected:
  double getParameterValue(const std::string &parameter);
  static bool isChannelStateField(const std::string &parameter);
  std::optional<double> readChannelStateField(const std::string &parameter);
  void updateBridgeSignalStrength();

  // parser configuration
  int id;
  Supla::Parser::Parser *parser = nullptr;
  std::map<std::string, std::string> parameterToKey;
  std::map<std::string, double> parameterMultiplier;
  bool forceBatteryPowered = false;
  bool batteryStateAppliesToWholeDevice = false;
  bool batteryLevelAppliesToWholeDevice = false;
  std::vector<std::variant<int, bool, std::string>> stateOnValues;
  bool useOfflineOnInvalidState = false;


  // action trigger configuration
  std::string atName;
  int lastState = -1;
  int lastValue = -1;
  std::map<int, int> atOnState;  // map<state, event>
  std::map<int, int> atOnValue;
  std::map<std::pair<int, int>, int>
      atOnStateChangeFromTo;  // map<<from, to>, event>
  std::map<std::pair<int, int>, int> atOnValueChangeFromTo;

  static std::map<std::string, Supla::Control::ActionTriggerParsed *> atMap;

  std::variant<int, bool, std::string> getStateParameterValue(
      const std::string &parameter);

  // TODO(klew): add local action

 private:
  bool availabilityOverrideActive = false;
  std::optional<bool> deferredAvailability;
};

template <typename T>
class SensorParsed : public T, public SensorParsedBase {
 public:
  explicit SensorParsed(Supla::Parser::Parser *);

  void handleGetChannelState(TDSC_ChannelState *channelState) override;
  void setInitialCaption(const std::string &caption) override;
  Supla::Channel *getChannel() override;
  const Supla::Channel *getChannel() const override;
  Supla::Channel *getSecondaryChannel() override;
  const Supla::Channel *getSecondaryChannel() const override;
};

template <typename T>
SensorParsed<T>::SensorParsed(Supla::Parser::Parser *parser)
    : SensorParsedBase(parser) {  // NOLINT
}


template <typename T>
void SensorParsed<T>::handleGetChannelState(TDSC_ChannelState *channelState) {
  updateParsedChannelInfo();

  T::handleGetChannelState(channelState);
  updateChannelStateInfo(channelState);
}

template <typename T>
void SensorParsed<T>::setInitialCaption(const std::string &caption) {
  T::setInitialCaption(caption.c_str());
}

template <typename T>
Supla::Channel *SensorParsed<T>::getChannel() {
  return T::getChannel();
}

template <typename T>
const Supla::Channel *SensorParsed<T>::getChannel() const {
  return T::getChannel();
}

template <typename T>
Supla::Channel *SensorParsed<T>::getSecondaryChannel() {
  return T::getSecondaryChannel();
}

template <typename T>
const Supla::Channel *SensorParsed<T>::getSecondaryChannel() const {
  return T::getSecondaryChannel();
}


};  // namespace Sensor
};  // namespace Supla

#endif  // EXTRAS_PORTING_LINUX_SUPLA_SENSOR_SENSOR_PARSED_H_
