// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "weekly_schedule_component.h"

#include <supla/clock/clock.h>
#include <supla/time.h>

namespace Supla {
namespace Control {

static_assert(DayOfWeek_Sunday == 0 && DayOfWeek_Monday == 1 &&
                  DayOfWeek_Tuesday == 2 && DayOfWeek_Wednesday == 3 &&
                  DayOfWeek_Thursday == 4 && DayOfWeek_Friday == 5 &&
                  DayOfWeek_Saturday == 6,
              "DayOfWeek must match struct tm::tm_wday");

WeeklyScheduleClockState WeeklyScheduleController::getClockState() const {
  return getClockState(millis() <= 30000);
}

WeeklyScheduleClockState WeeklyScheduleController::getClockState(
    bool startupDelay) const {
  if (Supla::Clock::IsReady()) {
    return WeeklyScheduleClockState::Ready;
  }
  return startupDelay ? WeeklyScheduleClockState::Waiting
                      : WeeklyScheduleClockState::TimedOut;
}

WeeklyScheduleTimeSnapshot
WeeklyScheduleController::getWeeklyScheduleTimeSnapshot(
    bool startupDelay) const {
  WeeklyScheduleTimeSnapshot time;
  time.state = getClockState(startupDelay);
  if (time.state == WeeklyScheduleClockState::Ready) {
    auto *clock = Supla::Clock::GetInstance();
    struct tm timeInfo = {};
    if (clock == nullptr || !clock->getLocalTime(&timeInfo)) {
      time.state = startupDelay ? WeeklyScheduleClockState::Waiting
                                : WeeklyScheduleClockState::TimedOut;
      return time;
    }
    time.dayOfWeek = static_cast<enum DayOfWeek>(timeInfo.tm_wday);
    time.hour = timeInfo.tm_hour;
    time.quarter = timeInfo.tm_min / 15;
    time.secondOfQuarter = (timeInfo.tm_min % 15) * 60 + timeInfo.tm_sec;
    // Count Gregorian days before this year, then add the local day of year.
    const int32_t year = timeInfo.tm_year + 1899;
    time.dayNumber = 365 * year + year / 4 - year / 100 + year / 400 +
                     timeInfo.tm_yday;
    if (dayOfWeekOverride_ >= 0 &&
        time.dayNumber == dayOfWeekOverrideDayNumber_) {
      time.dayOfWeek = static_cast<enum DayOfWeek>(dayOfWeekOverride_);
    }
  }
  return time;
}

bool WeeklyScheduleController::setDayOfWeekOverride(enum DayOfWeek dayOfWeek) {
  if (dayOfWeek < DayOfWeek_Sunday || dayOfWeek > DayOfWeek_Saturday) {
    return false;
  }
  const auto time = getWeeklyScheduleTimeSnapshot(false);
  if (time.state != WeeklyScheduleClockState::Ready) {
    return false;
  }
  dayOfWeekOverride_ = static_cast<int8_t>(dayOfWeek);
  dayOfWeekOverrideDayNumber_ = time.dayNumber;
  return true;
}

void WeeklyScheduleController::clearDayOfWeekOverride() {
  dayOfWeekOverride_ = -1;
}

bool WeeklyScheduleController::isDayOfWeekOverrideActive() const {
  if (dayOfWeekOverride_ < 0) {
    return false;
  }
  const auto time = getWeeklyScheduleTimeSnapshot(false);
  return time.state == WeeklyScheduleClockState::Ready &&
         time.dayNumber == dayOfWeekOverrideDayNumber_;
}

bool WeeklyScheduleController::processCurrentProgram(bool startupDelay) {
  auto time = getWeeklyScheduleTimeSnapshot(startupDelay);
  onWeeklyScheduleClockState(time.state);
  if (time.state == WeeklyScheduleClockState::Waiting ||
      (requiresReadyClock() && time.state != WeeklyScheduleClockState::Ready)) {
    return false;
  }

  TWeeklyScheduleProgram program = {};
  int programId = -1;
  if (!resolveWeeklyScheduleProgram(time, &program, &programId)) {
    return false;
  }

  bool programChanged = updateCurrentProgramId(programId);
  return applyProgramAt(time,
      program, programId, programChanged);
}

bool WeeklyScheduleController::applyProgramAt(
    const WeeklyScheduleTimeSnapshot &time,
    const TWeeklyScheduleProgram &program, int programId, bool programChanged) {
  (void)(time);
  return applyResolvedWeeklyScheduleProgram(program, programId, programChanged);
}

bool WeeklyScheduleController::resolveProgramTiming(
    const WeeklyScheduleTimeSnapshot &time, int programId, int32_t *occurrence,
    uint32_t *elapsedSeconds) {
  return programSource_ != nullptr &&
         programSource_->resolveProgramTiming(
             time, shouldUseAltWeeklySchedule(), programId, occurrence,
             elapsedSeconds);
}

bool WeeklyScheduleController::resolveWeeklyScheduleProgram(
    const WeeklyScheduleTimeSnapshot &time, TWeeklyScheduleProgram *program,
    int *programId) {
  if (programSource_ == nullptr) {
    return false;
  }
  return programSource_->resolveProgram(time, shouldUseAltWeeklySchedule(),
                                        program, programId);
}

bool WeeklyScheduleController::applyResolvedWeeklyScheduleProgram(
    const TWeeklyScheduleProgram &program,
    int programId,
    bool programChanged) {
  (void)(program);
  (void)(programId);
  (void)(programChanged);
  return false;
}

bool WeeklyScheduleController::updateCurrentProgramId(int programId) {
  bool changed = currentProgramId_ != programId;
  currentProgramId_ = programId;
  return changed;
}

void WeeklyScheduleController::resetCurrentProgramId() {
  currentProgramId_ = -1;
}

void WeeklyScheduleController::setWeeklyScheduleProgramSource(
    WeeklyScheduleProgramSource *source) {
  programSource_ = source;
}

WeeklyScheduleComponents::~WeeklyScheduleComponents() {
  delete controller_;
}

bool WeeklyScheduleComponents::set(
    WeeklyScheduleController *controller,
    WeeklyScheduleConfigHandler *configHandler,
    WeeklyScheduleProgramSource *programSource) {
  if (controller == nullptr) {
    if (configHandler != nullptr || programSource != nullptr || isStarted()) {
      return false;
    }
    delete controller_;
    controller_ = nullptr;
    return true;
  }
  bool sameComponents = controller == controller_ &&
                        configHandler == controller->configHandler_ &&
                        programSource == controller->programSource_;
  if (controller_ != nullptr && controller_->started_) {
    return sameComponents;
  }
  if (sameComponents) {
    return true;
  }
  if (controller != controller_) {
    delete controller_;
    controller_ = controller;
  }
  controller_->configHandler_ = configHandler;
  controller_->setWeeklyScheduleProgramSource(programSource);
  return true;
}

void WeeklyScheduleComponents::loadConfig() {
  if (controller_ == nullptr) {
    return;
  }
  controller_->started_ = true;
  if (controller_->configHandler_ != nullptr) {
    controller_->configHandler_->onLoadConfig();
  }
}

bool WeeklyScheduleComponents::isAssigned() const {
  return controller_ != nullptr;
}

bool WeeklyScheduleComponents::isStarted() const {
  return controller_ != nullptr && controller_->started_;
}

WeeklyScheduleController *WeeklyScheduleComponents::getController() const {
  return controller_;
}

WeeklyScheduleConfigHandler *
WeeklyScheduleComponents::getConfigHandler() const {
  return controller_ == nullptr ? nullptr : controller_->configHandler_;
}

WeeklyScheduleProgramSource *
WeeklyScheduleComponents::getProgramSource() const {
  return controller_ == nullptr ? nullptr : controller_->programSource_;
}

bool ExternalManagedWeeklySchedule::canActivate() const {
  return true;
}

bool ExternalManagedWeeklySchedule::isActive() const {
  return active_;
}

bool ExternalManagedWeeklySchedule::switchToWeeklySchedule() {
  active_ = true;
  return true;
}

void ExternalManagedWeeklySchedule::switchToManualMode() {
  active_ = false;
}

void ExternalManagedWeeklySchedule::restoreWeeklyScheduleMode(
    bool enabled) {
  active_ = enabled;
}

bool ExternalManagedWeeklySchedule::processWeeklySchedule() {
  return active_;
}

}  // namespace Control
}  // namespace Supla
