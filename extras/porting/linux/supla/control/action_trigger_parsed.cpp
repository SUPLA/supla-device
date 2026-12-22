// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "action_trigger_parsed.h"

#include <supla/sensor/sensor_parsed.h>
#include <supla/log_wrapper.h>
#include <cstring>
#include <string>

using Supla::Control::ActionTriggerParsed;

namespace {
int parsedActionId(int action) {
  if (action < 0 || action >= 32) {
    return -1;
  }
  return Supla::Control::ActionTrigger::actionTriggerCapToActionId(
      uint32_t{1} << action);
}
}  // namespace

ActionTriggerParsed::ActionTriggerParsed(const std::string &name) {
  // Parsed AT has no Button, but keeps lock/temporary unlock/weekly schedule
  // support (configured from YAML and Supla Cloud).
  setButtonModeSupported();
  Supla::Sensor::SensorParsedBase::registerAtName(name, this);
}

void ActionTriggerParsed::sendActionTrigger(int action) {
  const int actionId = parsedActionId(action);
  if (actionId >= 0) {
    ActionTrigger::handleAction(0, actionId);
  }
}

void ActionTriggerParsed::activateAction(int action) {
  const int actionId = parsedActionId(action);
  if (actionId >= 0) {
    ActionTrigger::activateAction(actionId);
  } else {
    SUPLA_LOG_WARNING("Invalid parsed ActionTrigger action %d", action);
  }
}

bool ActionTriggerParsed::setTemporaryUnlockDurationSec(uint32_t seconds) {
  if (seconds > MaximumTemporaryUnlockDurationSec) {
    return false;
  }
  temporaryUnlockDurationSec = seconds;
  return true;
}

bool ActionTriggerParsed::setTemporaryUnlockSensor(uint8_t channelNumber,
                                                   uint8_t edge) {
  if (edge > SUPLA_AT_SENSOR_EDGE_BOTH ||
      (edge != SUPLA_AT_SENSOR_EDGE_NONE && channelNumber == 255)) {
    return false;
  }
  temporaryUnlockSensor = UnlockSensor{channelNumber, edge};
  return true;
}

void ActionTriggerParsed::onLoadConfig(SuplaDeviceClass *sdc) {
  ActionTrigger::onLoadConfig(sdc);
  if (!temporaryUnlockDurationSec.has_value() &&
      !temporaryUnlockSensor.has_value()) {
    return;
  }

  if (factoryTemporaryUnlock) {
    // A valid stored configuration, including explicit zeros, takes priority.
    if (temporaryUnlock && temporaryUnlock->config.hasConfig()) {
      return;
    }
    if (!ensureTemporaryUnlockState()) {
      SUPLA_LOG_ERROR("AT[%d]: could not initialize factory temporary unlock",
                      getChannelNumber());
      return;
    }
    auto &config = temporaryUnlock->config;
    config.version = TemporaryUnlockConfig::WithSettings;
    config.duration = temporaryUnlockDurationSec.value_or(0);
    if (temporaryUnlockSensor.has_value()) {
      config.edge = temporaryUnlockSensor->edge;
      if (config.edge != SUPLA_AT_SENSOR_EDGE_NONE) {
        config.sensor.assign(
            ChannelReference::local(temporaryUnlockSensor->channelNumber));
      }
    }
    reconcileChannelDependencies();
    const auto sensor = config.sensor.reference();
    SUPLA_LOG_INFO(
        "AT[%d] factory config loaded: temporary_unlock=%u s, "
        "sensor=%s:%u, edge=%u",
        getChannelNumber(), static_cast<unsigned>(config.duration),
        sensor.kind == ChannelReferenceKind::LOCAL_CHANNEL_NUMBER
            ? "local" : "none",
        static_cast<unsigned>(sensor.id), static_cast<unsigned>(config.edge));
    return;
  }

  TSD_ChannelConfig config = {};
  config.ChannelNumber = getChannelNumber();
  config.Func = SUPLA_CHANNELFNC_ACTIONTRIGGER;
  config.ConfigType = SUPLA_CONFIG_TYPE_DEFAULT;
  TChannelConfig_ActionTrigger value = {};
  int size = 0;
  fillChannelConfig(&value, &size, config.ConfigType);
  if (temporaryUnlockDurationSec.has_value()) {
    value.TemporaryUnlockDurationSec = *temporaryUnlockDurationSec;
  }
  if (temporaryUnlockSensor.has_value()) {
    const bool enabled =
        temporaryUnlockSensor->edge != SUPLA_AT_SENSOR_EDGE_NONE;
    value.TemporaryUnlockSensorIsSet = enabled;
    value.TemporaryUnlockSensorChannelNo =
        enabled ? temporaryUnlockSensor->channelNumber : 0;
    value.TemporaryUnlockSensorEdge = temporaryUnlockSensor->edge;
  }
  config.ConfigSize = size;
  memcpy(config.Config, &value, sizeof(value));
  if (size != sizeof(value) ||
      handleChannelConfig(&config, true) != SUPLA_CONFIG_RESULT_TRUE) {
    SUPLA_LOG_ERROR("AT[%d] failed to apply temporary unlock YAML settings",
                    getChannelNumber());
  } else if (!isLocalChannelConfigChangePending(config.ConfigType)) {
    // YAML overrides apply on every startup, even if stored settings match.
    triggerSetChannelConfig(config.ConfigType, true);
  }
}
