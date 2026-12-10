// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "weekly_schedule_common.h"

#include <supla/log_wrapper.h>

namespace Supla {
namespace Control {

int calculateWeeklyScheduleIndex(enum DayOfWeek dayOfWeek, int hour,
                                 int quarter) {
  if (dayOfWeek < DayOfWeek_Sunday || dayOfWeek > DayOfWeek_Saturday) {
    return -1;
  }
  if (hour < 0 || hour > 23) {
    return -1;
  }
  if (quarter < 0 || quarter > 3) {
    return -1;
  }

  return (dayOfWeek * 24 + hour) * 4 + quarter;
}

int getWeeklyScheduleProgramId(const TChannelConfig_WeeklySchedule *schedule,
                               int index) {
  if (schedule == nullptr) {
    return 0;
  }
  if (index < 0 || index >= SUPLA_WEEKLY_SCHEDULE_VALUES_SIZE) {
    return 0;
  }

  return (schedule->Quarters[index / 2] >> (index % 2 * 4)) & 0xF;
}

bool validateWeeklyScheduleProgramIds(
    const TChannelConfig_WeeklySchedule &schedule, uint16_t allowedProgramIds,
    int channelNumber) {
  (void)(channelNumber);
  for (int i = 0; i < SUPLA_WEEKLY_SCHEDULE_VALUES_SIZE / 2; ++i) {
    const auto programs = schedule.Quarters[i];
    const int first = programs & 0xF;
    const int second = programs >> 4;
    const bool firstAllowed = allowedProgramIds & (1U << first);
    if (!firstAllowed || !(allowedProgramIds & (1U << second))) {
      SUPLA_LOG_WARNING("Channel[%d] invalid weekly program %d at quarter %d",
                        channelNumber, firstAllowed ? second : first,
                        2 * i + firstAllowed);
      return false;
    }
  }
  return true;
}

bool setWeeklyScheduleProgramId(TChannelConfig_WeeklySchedule *schedule,
                                int index,
                                int programId) {
  if (schedule == nullptr || index < 0 ||
      index >= SUPLA_WEEKLY_SCHEDULE_VALUES_SIZE || programId < 0 ||
      programId > SUPLA_WEEKLY_SCHEDULE_PROGRAMS_MAX_SIZE) {
    return false;
  }

  if (index % 2) {
    schedule->Quarters[index / 2] =
        (schedule->Quarters[index / 2] & 0x0F) | (programId << 4);
  } else {
    schedule->Quarters[index / 2] =
        (schedule->Quarters[index / 2] & 0xF0) | programId;
  }
  return true;
}

}  // namespace Control
}  // namespace Supla
