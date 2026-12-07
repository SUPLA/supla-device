// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "action_trigger.h"

#include <supla/protocol/mqtt/action_trigger_mqtt.h>

#ifndef ARDUINO_ARCH_AVR
namespace Supla {
namespace Protocol {

// Both standalone AtChannel and Control::ActionTrigger support MQTT events.
// Keep this bridge with their constructors so calls to shared helpers or
// ActionTrigger methods do not pull it in from the archive.
void RegisterActionTriggerMqttIfLinked() {
  RegisterActionTriggerMqttHandler();
}

}  // namespace Protocol
}  // namespace Supla
#endif

Supla::AtChannel::AtChannel() = default;

Supla::Control::ActionTrigger::ActionTrigger() {
  actionHandlingType = ActionHandlingType_RelayOnSuplaServer;
  buttonBindingsInitialized = false;
#ifndef ARDUINO_ARCH_AVR
  suplanRecognitionActive = false;
  destroying = false;
#endif
  channel.setType(SUPLA_CHANNELTYPE_ACTIONTRIGGER);
  channel.setDefaultFunction(SUPLA_CHANNELFNC_ACTIONTRIGGER);
  channel.setFlag(SUPLA_CHANNEL_FLAG_RUNTIME_CHANNEL_CONFIG_UPDATE);
  usedConfigTypes.set(SUPLA_CONFIG_TYPE_DEFAULT);
}
