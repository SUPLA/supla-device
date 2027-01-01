// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef SRC_SUPLA_CONTROL_WEEKLY_SCHEDULE_COMPONENT_H_
#define SRC_SUPLA_CONTROL_WEEKLY_SCHEDULE_COMPONENT_H_

#include <stdint.h>
#include <supla-common/proto.h>
#include <supla/apply_config_result.h>

#include "weekly_schedule_common.h"

namespace Supla {
namespace Control {

class WeeklyScheduleConfigHandler;

enum class WeeklyScheduleClockState : uint8_t {
  Ready,
  Waiting,
  TimedOut,
};

struct WeeklyScheduleTimeSnapshot {
  WeeklyScheduleClockState state = WeeklyScheduleClockState::TimedOut;
  enum DayOfWeek dayOfWeek = DayOfWeek_Sunday;
  uint8_t hour = 0;
  uint8_t quarter = 0;
  uint16_t secondOfQuarter = 0;
  // Local civil day number, used to distinguish recurring weekly occurrences.
  int32_t dayNumber = 0;
};

class WeeklyScheduleProgramSource {
 public:
  virtual ~WeeklyScheduleProgramSource() = default;
  virtual bool resolveProgram(const WeeklyScheduleTimeSnapshot &time,
                              bool alt,
                              TWeeklyScheduleProgram *program,
                              int *programId) = 0;
  virtual bool resolveProgramTiming(const WeeklyScheduleTimeSnapshot &time,
                                    bool alt,
                                    int programId,
                                    int32_t *occurrence,
                                    uint32_t *elapsedSeconds) {
    (void)(time);
    (void)(alt);
    (void)(programId);
    (void)(occurrence);
    (void)(elapsedSeconds);
    return false;
  }
};

class WeeklyScheduleController {
 public:
  virtual ~WeeklyScheduleController() = default;
  virtual bool canActivate() const = 0;
  virtual bool isActive() const = 0;
  virtual bool switchToWeeklySchedule() = 0;
  virtual void switchToManualMode() = 0;
  virtual void restoreWeeklyScheduleMode(bool enabled) = 0;
  virtual bool processWeeklySchedule() = 0;
  virtual bool isManualActionAllowed(bool turnOn) const {
    (void)(turnOn);
    return true;
  }
  virtual bool isExternallyManaged() const {
    return false;
  }
  virtual void onManualAction() {}

  /**
   * Follows the schedule of another day of week until the end of the current
   * local day, e.g. Sunday on a public holiday.
   *
   * Only the day used to look up the program changes. The override is neither
   * stored nor sent to the server. It expires at local midnight and is lost on
   * restart.
   *
   * @param dayOfWeek day whose schedule should be used today
   * @return false when the clock is not ready or dayOfWeek is invalid
   */
  bool setDayOfWeekOverride(enum DayOfWeek dayOfWeek);

  /**
   * Returns to the schedule of the real day of week.
   */
  void clearDayOfWeekOverride();

  /**
   * @return true when an override is set for the current local day
   */
  bool isDayOfWeekOverrideActive() const;

 protected:
  WeeklyScheduleClockState getClockState() const;
  WeeklyScheduleClockState getClockState(bool startupDelay) const;
  WeeklyScheduleTimeSnapshot getWeeklyScheduleTimeSnapshot(
      bool startupDelay) const;
  bool processCurrentProgram(bool startupDelay);
  bool updateCurrentProgramId(int programId);
  void resetCurrentProgramId();
  // The source is not owned and has to remain valid while registered.
  void setWeeklyScheduleProgramSource(WeeklyScheduleProgramSource *source);

  virtual void onWeeklyScheduleClockState(WeeklyScheduleClockState state) {
    (void)(state);
  }
  virtual bool shouldUseAltWeeklySchedule() const {
    return false;
  }
  virtual bool requiresReadyClock() const { return false; }
  bool resolveProgramTiming(const WeeklyScheduleTimeSnapshot &time,
                            int programId,
                            int32_t *occurrence,
                            uint32_t *elapsedSeconds);
  virtual bool applyProgramAt(const WeeklyScheduleTimeSnapshot &time,
                              const TWeeklyScheduleProgram &program,
                              int programId,
                              bool programChanged);
  bool resolveWeeklyScheduleProgram(
      const WeeklyScheduleTimeSnapshot &time,
      TWeeklyScheduleProgram *program,
      int *programId);
  virtual bool applyResolvedWeeklyScheduleProgram(
      const TWeeklyScheduleProgram &program,
      int programId,
      bool programChanged);

 private:
  friend class WeeklyScheduleComponents;
  WeeklyScheduleProgramSource *programSource_ = nullptr;
  WeeklyScheduleConfigHandler *configHandler_ = nullptr;
  int currentProgramId_ = -1;
  // Local civil day on which the override is valid.
  int32_t dayOfWeekOverrideDayNumber_ = -1;
  int8_t dayOfWeekOverride_ = -1;
  bool started_ = false;
};

class WeeklyScheduleConfigHandler {
 public:
  virtual ~WeeklyScheduleConfigHandler() = default;
  virtual void onLoadConfig() = 0;
  virtual bool supportsConfigType(uint8_t configType) const = 0;
  virtual Supla::ApplyConfigResult applyChannelConfig(
      TSD_ChannelConfig *config, bool local) = 0;
  virtual void fillChannelConfig(void *config,
                                 int *size,
                                 uint8_t configType) = 0;
  virtual void purgeConfig() = 0;
  // Returns true when changing the owner's function replaced incompatible
  // configuration. The owner must persist and announce the local change.
  virtual bool onFunctionChanged() { return false; }
};

class WeeklyScheduleComponents {
 public:
  WeeklyScheduleComponents() = default;
  ~WeeklyScheduleComponents();
  WeeklyScheduleComponents(const WeeklyScheduleComponents &) = delete;
  WeeklyScheduleComponents &operator=(const WeeklyScheduleComponents &) =
      delete;

  // Ownership of the controller is transferred only when true is returned.
  // The config handler and program source are not owned.
  // Before loadConfig(), passing nullptr alone removes the controller.
  bool set(WeeklyScheduleController *controller,
           WeeklyScheduleConfigHandler *configHandler = nullptr,
           WeeklyScheduleProgramSource *programSource = nullptr);
  void loadConfig();
  bool isAssigned() const;
  bool isStarted() const;
  WeeklyScheduleController *getController() const;
  WeeklyScheduleConfigHandler *getConfigHandler() const;
  WeeklyScheduleProgramSource *getProgramSource() const;

 private:
  WeeklyScheduleController *controller_ = nullptr;
};

class ExternalManagedWeeklySchedule : public WeeklyScheduleController {
 public:
  bool canActivate() const override;
  bool isActive() const override;
  bool switchToWeeklySchedule() override;
  void switchToManualMode() override;
  void restoreWeeklyScheduleMode(bool enabled) override;
  bool processWeeklySchedule() override;
  bool isExternallyManaged() const override {
    return true;
  }

 private:
  bool active_ = false;
};

}  // namespace Control
}  // namespace Supla

#endif  // SRC_SUPLA_CONTROL_WEEKLY_SCHEDULE_COMPONENT_H_
