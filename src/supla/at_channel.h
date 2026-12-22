// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef SRC_SUPLA_AT_CHANNEL_H_
#define SRC_SUPLA_AT_CHANNEL_H_

#include <stdint.h>
#include <supla/channels/channel.h>

namespace Supla {

class AtChannel : public Channel {
 public:
  AtChannel();
  void sendUpdate() override;
  void pushAction(uint32_t action);
  void emitAction(uint32_t action, bool publishToServer);
  void activateAction(uint32_t action);
  uint32_t popAction();
  void setRelatedChannel(uint8_t channelNumber);
  void clearRelatedChannel();
  // Protocol encoding: zero means unrelated, otherwise channel number + 1.
  uint8_t getRelatedChannelNumber() const {
    return actionTriggerProperties.relatedChannelNumber;
  }
  void setDisablesLocalOperation(uint32_t actions);
  void setButtonMode(uint8_t mode);
  void setButtonModeAndTemporaryUnlock(uint8_t mode, bool active);
  uint8_t getButtonMode() const;
  TActionTriggerProperties getActionTriggerProperties() const {
    return actionTriggerProperties;
  }
  void setWeeklyScheduleEnabled(bool enabled);
  bool isWeeklyScheduleEnabled() const;
  void enableValueUpdates();
  void setTemporaryUnlockActive(bool active);

 protected:
  void setActionTriggerProperties(const TActionTriggerProperties &properties);

  uint32_t actionToSend = 0;
  bool valueUpdatePending = false;
  bool valueUpdatesEnabled = false;
};

};  // namespace Supla

#endif  // SRC_SUPLA_AT_CHANNEL_H_
