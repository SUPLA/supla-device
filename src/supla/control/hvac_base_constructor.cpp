// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "hvac_base.h"

#include <supla/protocol/mqtt/hvac_mqtt.h>

#include "hvac_weekly_schedule.h"

using Supla::Control::HvacBase;

#ifndef ARDUINO_ARCH_AVR
namespace Supla {
namespace Protocol {

// ChannelState uses HvacBase::supLanFunction() even without an HVAC element.
// Keep this bridge in the constructor's file so that call cannot pull it in.
void RegisterHvacMqttIfLinked() {
  RegisterHvacMqttHandler();
}

}  // namespace Protocol
}  // namespace Supla
#endif

HvacBase::HvacBase(Supla::Control::OutputInterface *primaryOutput,
                   Supla::Control::OutputInterface *secondaryOutput,
                   int channelNumber)
    : ChannelElement(channelNumber) {
  auto *nativeWeeklySchedule = new HvacWeeklySchedule(this);
  setWeeklyScheduleController(nativeWeeklySchedule, nativeWeeklySchedule,
                              nativeWeeklySchedule);
  weeklyScheduleHelper = nativeWeeklySchedule;
  channel.setType(SUPLA_CHANNELTYPE_HVAC);
  channel.setFlag(SUPLA_CHANNEL_FLAG_WEEKLY_SCHEDULE);
  channel.setFlag(SUPLA_CHANNEL_FLAG_RUNTIME_CHANNEL_CONFIG_UPDATE);
  channel.setFlag(SUPLA_CHANNEL_FLAG_COUNTDOWN_TIMER_SUPPORTED);
  usedConfigTypes.set(SUPLA_CONFIG_TYPE_DEFAULT);
  addPrimaryOutput(primaryOutput);
  addSecondaryOutput(secondaryOutput);

  setTemperatureHisteresisMin(20);        // 0.2 degree
  setTemperatureHisteresisMax(1000);      // 10 degree
  setTemperatureHeatCoolOffsetMin(200);   // 2 degrees
  setTemperatureHeatCoolOffsetMax(1000);  // 10 degrees
  setTemperatureAuxMin(500);              // 5 degrees
  setTemperatureAuxMax(7500);             // 75 degrees
  addAvailableAlgorithm(SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE);
  addAvailableAlgorithm(SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_AT_MOST);

  // default function is set in onInit based on supported modes or loaded from
  // config
}
