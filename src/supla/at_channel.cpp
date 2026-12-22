// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "at_channel.h"

#include <supla/channels/channel.h>
#include <supla/events.h>
#include <supla/log_wrapper.h>
#include <supla/protocol/protocol_layer.h>

#include <string.h>

namespace Supla {

void AtChannel::sendUpdate() {
  if (channelNumber < 0 || channelNumber > 255) {
    return;
  }
  if (isValueUpdateReady()) {
    auto actionId = popAction();
    if (actionId) {
      for (auto proto = Supla::Protocol::ProtocolLayer::first();
           proto != nullptr;
           proto = proto->next()) {
        if (!proto->usesSupLanActionFanout())
          proto->sendActionTrigger(static_cast<uint8_t>(channelNumber),
                                   actionId);
      }
      if (actionToSend || valueUpdatePending) {
        setSendValue();
      }
    } else {
      valueUpdatePending = false;
      Channel::sendUpdate();
    }
  } else {
    Channel::sendUpdate();
  }
}

uint32_t AtChannel::popAction() {
  for (int i = 0; i < 32; i++) {
    if (actionToSend & (1 << i)) {
      actionToSend ^= (1 << i);
      if (actionToSend == 0 && !valueUpdatePending) {
        clearSendValue();
      }
      return (1 << i);
    }
  }
  return 0;
}

void AtChannel::pushAction(uint32_t action) {
  emitAction(action, true);
}
void AtChannel::emitAction(uint32_t action, bool publishToServer) {
  for (auto proto = Protocol::ProtocolLayer::first(); proto;
       proto = proto->next()) {
    for (uint8_t bit = 0; bit < 32; ++bit) {
      const uint32_t capability = UINT32_C(1) << bit;
      if (action & getActionTriggerCaps() & capability)
        proto->publishSupLanAction(channelNumber,
                                                         capability);
    }
  }
  if (publishToServer) {
    actionToSend |= action;
    setSendValue();
  }
}

void AtChannel::activateAction(uint32_t action) {
  setActionTriggerCaps(getActionTriggerCaps() | action);
}

void AtChannel::setRelatedChannel(uint8_t relatedChannel) {
  TActionTriggerProperties properties = actionTriggerProperties;
  properties.relatedChannelNumber = relatedChannel + 1;
  setActionTriggerProperties(properties);
}

void AtChannel::clearRelatedChannel() {
  auto properties = actionTriggerProperties;
  properties.relatedChannelNumber = 0;
  setActionTriggerProperties(properties);
}

void AtChannel::setDisablesLocalOperation(uint32_t actions) {
  TActionTriggerProperties properties = actionTriggerProperties;
  properties.disablesLocalOperation = actions;
  setActionTriggerProperties(properties);
}

void AtChannel::setButtonMode(uint8_t mode) {
  TActionTriggerProperties properties = actionTriggerProperties;
  properties.ButtonMode = mode;
  setActionTriggerProperties(properties);
}

void AtChannel::setButtonModeAndTemporaryUnlock(uint8_t mode, bool active) {
  TActionTriggerProperties properties = actionTriggerProperties;
  properties.ButtonMode = mode;
  if (active) {
    properties.Flags |= SUPLA_ACTION_TRIGGER_FLAG_TEMPORARY_UNLOCK_ACTIVE;
  } else {
    properties.Flags &= ~SUPLA_ACTION_TRIGGER_FLAG_TEMPORARY_UNLOCK_ACTIVE;
  }
  setActionTriggerProperties(properties);
}

uint8_t AtChannel::getButtonMode() const {
  return actionTriggerProperties.ButtonMode;
}

void AtChannel::setWeeklyScheduleEnabled(bool enabled) {
  const bool changed = isWeeklyScheduleEnabled() != enabled;
  TActionTriggerProperties properties = actionTriggerProperties;
  if (enabled) {
    properties.Flags |= SUPLA_ACTION_TRIGGER_FLAG_WEEKLY_SCHEDULE_ENABLED;
  } else {
    const auto weeklyScheduleFlag =
        SUPLA_ACTION_TRIGGER_FLAG_WEEKLY_SCHEDULE_ENABLED;
    properties.Flags &= static_cast<uint8_t>(~weeklyScheduleFlag);
  }
  setActionTriggerProperties(properties);
  if (changed) {
    SUPLA_LOG_INFO("AT[%d] weekly schedule %s", getChannelNumber(),
        enabled ? "enabled" : "disabled (manual mode)");
    runAction(enabled ? ON_WEEKLY_SCHEDULE_ENABLED
                      : ON_WEEKLY_SCHEDULE_DISABLED);
  }
}

bool AtChannel::isWeeklyScheduleEnabled() const {
  return (actionTriggerProperties.Flags &
          SUPLA_ACTION_TRIGGER_FLAG_WEEKLY_SCHEDULE_ENABLED) != 0;
}

void AtChannel::enableValueUpdates() {
  valueUpdatesEnabled = true;
  valueUpdatePending = false;
  clearSendValue();
}

void AtChannel::setActionTriggerProperties(
    const TActionTriggerProperties &properties) {
  char rawValue[SUPLA_CHANNELVALUE_SIZE] = {};
  memcpy(rawValue, &properties, sizeof(properties));

  if (setNewValue(rawValue)) {
    if (valueUpdatesEnabled) {
      valueUpdatePending = true;
    } else {
      clearSendValue();
    }
  }
}

};  // namespace Supla

void Supla::AtChannel::setTemporaryUnlockActive(bool active) {
  TActionTriggerProperties properties = actionTriggerProperties;
  if (active) {
    properties.Flags |= SUPLA_ACTION_TRIGGER_FLAG_TEMPORARY_UNLOCK_ACTIVE;
  } else {
    properties.Flags &= ~SUPLA_ACTION_TRIGGER_FLAG_TEMPORARY_UNLOCK_ACTIVE;
  }
  setActionTriggerProperties(properties);
}
