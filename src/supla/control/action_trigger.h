// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef SRC_SUPLA_CONTROL_ACTION_TRIGGER_H_
#define SRC_SUPLA_CONTROL_ACTION_TRIGGER_H_

#include <stdint.h>

#include <supla/action_handler.h>
#include <supla/actions.h>
#include <supla/at_channel.h>
#include <supla/channels/channel_reference.h>
#include <supla/control/weekly_schedule_component.h>
#include <supla/element_with_channel_actions.h>

namespace Supla {

namespace Protocol {
class SuplaSrpc;
}

enum ActionHandlingType : uint8_t {
  ActionHandlingType_RelayOnSuplaServer = 0,
  ActionHandlingType_PublishAllDisableNone = 1,
  ActionHandlingType_PublishAllDisableAll = 2
};

namespace Control {

class Button;
class ActionTriggerWeeklySchedule;

#pragma pack(push, 1)
struct ActionTriggerStoredConfig {
  // Keep the original layout. Version 1 includes explicit zero settings.
  static constexpr uint8_t WithSettings = 1;
  static constexpr uint8_t ActionsOnly = 2;
  uint8_t version = WithSettings;
  uint32_t function = SUPLA_CHANNELFNC_ACTIONTRIGGER;
  uint32_t duration = 0;
  uint8_t edge = SUPLA_AT_SENSOR_EDGE_NONE;
  StoredChannelReference sensor;
  // Disambiguates mode 6 from the legacy all-actions state sentinel.
  uint32_t escapedActions = 0;
  bool hasConfig() const { return version == WithSettings; }
  bool valid() const {
    if (version == ActionsOnly) {
      if (duration || edge || sensor.kind || sensor.id) return false;
    } else if (version != WithSettings) {
      return false;
    }
    return function == SUPLA_CHANNELFNC_ACTIONTRIGGER &&
        duration <= 64800 && edge <= SUPLA_AT_SENSOR_EDGE_BOTH &&
        (escapedActions == 0 ||
         (escapedActions & 0x3FFFFFFFUL) == 0x3FFFFFFFUL) &&
        sensor.reference().valid();
  }
};
#pragma pack(pop)

class ActionTrigger : public ElementWithChannelActions, public ActionHandler {
 public:
  friend class ActionTriggerWeeklySchedule;
  friend class Button;

  union ActionTriggerFlags {
    struct {
      uint8_t weeklySchedule : 1;
      uint8_t locked : 1;
      uint8_t reserved : 6;
    } flags;
    uint8_t rawValue = 0;
  };

  static_assert(sizeof(ActionTriggerFlags) == sizeof(uint8_t),
                "Flags size must be 1 byte");

  ActionTrigger();
  virtual ~ActionTrigger();
  ActionTrigger *getActionTrigger() override { return this; }

  // Use below methods to attach button instance to ActionTrigger.
  // It will automatically register to all supported button actions
  // during onInit() call on action trigger instance.
  // One AT per Button. An occupied target is rejected, keeping this binding.
  // Passing nullptr releases this AT's binding.
  void attach(Supla::Control::Button *);
  void attach(Supla::Control::Button &);

  // Makes AT channel related to other channel, so Supla Cloud will not
  // list AT as a separate channel, but it will be extending i.e. Relay
  // channel.
  void setRelatedChannel(Element *);
  void setRelatedChannel(Channel *);
  void setRelatedChannel(Element &);
  void setRelatedChannel(Channel &);
  void clearRelatedChannel();

  void handleAction(int event, int action) override;
  void activateAction(int action) override;
  Supla::Channel *getChannel() override;
  const Supla::Channel *getChannel() const override;
  void onInit() override;
  void onRegistered(Supla::Protocol::SuplaSrpc *suplaSrpc = nullptr) override;
  bool iterateConnected() override;
  using ElementWithChannelActions::iterateConnected;
  void onLoadConfig(SuplaDeviceClass *) override;
  void onLoadState() override;
  void onSaveState() override;
  void iterateAlways() override;
  void refreshSupLanRecognition();
  void reconcileChannelDependencies() override;
  void onServerIdentityTransition() override;
#ifndef ARDUINO_ARCH_AVR
  void onServerScopeMigration() override;
#endif
  bool isEffectivelyLocked() const;
  bool isTemporaryUnlockActive() const;
  int32_t handleNewValueFromServer(
      TSD_SuplaChannelNewValue *newValue) override;
  void fillChannelConfig(void *channelConfig,
                         int *size,
                         uint8_t configType) override;
  // Local editing uses local channel numbers. A remote sensor is represented
  // by IsSet=255, meaning preserve the current assignment on local apply.
  void fillLocalChannelConfig(TChannelConfig_ActionTrigger *config);
  void purgeConfig() override;

  void rebuildForAttachedButton();
  void disableATCapability(uint32_t capToDisable);
  void enableStateStorage();

  static int actionTriggerCapToButtonEvent(uint32_t actionCap);
  static int actionTriggerCapToActionId(uint32_t actionCap);
  static int getActionTriggerCap(int action);

  bool isAnyActionEnabledOnServer() const;

  void setAlwaysUseOnClick1();

  // Controls whether a locked AT button may execute local UNLOCK or
  // TOGGLE_LOCK actions. The default keeps the historic full lock behavior.
  ActionTrigger &setLocalUnlockAllowed(bool allowed = true);
  bool isLocalUnlockAllowed() const;

  // Explicit opt-in for a shared configuration button. This does not make
  // every alwaysEnabled action bypass an AT lock; only the two built-in
  // configuration actions are retained by Button when this is enabled.
  ActionTrigger &setKeepConfigButtonTriggerAlwaysAvailable(
      bool keep = true);
  bool keepsConfigButtonTriggerAlwaysAvailable() const;

  void enable();
  void disable();

  // Button modes: lock, temporary unlock and weekly schedule. By default they
  // are unsupported for a standalone AT, and attaching a Button enables them
  // permanently (attach() may be called any time before onInit(); a later
  // detach keeps them). An explicit call overrides the default regardless of
  // attach() order. When unsupported, mode commands and lock actions are
  // rejected and the current/restored mode is dropped (state storage format
  // is unchanged).
  ActionTrigger &setButtonModeSupported(bool supported = true);
  bool isButtonModeSupported() const;
  // Temporary unlock (mode 6) follows button mode support by default and can
  // be disabled separately. It can't be enabled without button modes. When
  // disabled, commands 6/7 and weekly schedules with mode 6 are rejected, and
  // a current/restored manual mode 6 becomes LOCKED.
  ActionTrigger &setTemporaryUnlockSupported(bool supported = true);
  bool isTemporaryUnlockSupported() const;

  bool isWeeklyScheduleSupported() const;
  ActionTrigger &setWeeklyScheduleAvailable(bool available = true);
  bool setWeeklyScheduleController(
      WeeklyScheduleController *controller,
      WeeklyScheduleConfigHandler *configHandler = nullptr,
      WeeklyScheduleProgramSource *programSource = nullptr);
  // Returns nullptr when no weekly schedule controller is assigned.
  WeeklyScheduleController *getWeeklyScheduleController() const {
    return weeklyScheduleComponents.getController();
  }

 protected:
  ApplyConfigResult applyChannelConfig(TSD_ChannelConfig *result,
                                       bool local) override;
  bool shouldProcessChannelFunctionFromConfig() const override;
  virtual void fillDefaultWeeklySchedule(
      TChannelConfig_WeeklySchedule *schedule);
  virtual bool isWeeklyScheduleProgramModeSupported(uint8_t mode) const;
  bool ensureNativeWeeklyScheduleController();
  void updateWeeklyScheduleCapabilities();
  void updateButtonModeCapabilities();
  void scheduleStateSave(uint32_t delayMsMax = 5000,
                         uint32_t delayMsMin = 2000);
  void applyButtonMode(uint8_t mode);
  void applyManualButtonMode(uint8_t mode);
  void addActionToButtonAndDisableIt(int event, int action);
  void parseActiveActionsFromServer();
  bool hasDirectionalPair() const;
  bool requiresClickMode() const;
  static void synchronizeDirectionalButtonModes();

  bool startTemporaryUnlock(uint32_t seconds, int32_t senderId = 0);
  void updateTemporaryUnlock();
  void updateUnlockSensor();
  void syncEffectiveButtonLock();
  uint32_t unlockSensorConsumer() const;

  using TemporaryUnlockConfig = ActionTriggerStoredConfig;
  struct TemporaryUnlockState {
    TemporaryUnlockState() {
      config.version = TemporaryUnlockConfig::ActionsOnly;
    }
    TemporaryUnlockConfig config;
    uint32_t startMs = 0;
    uint32_t durationMs = 0;
    uint16_t weeklyDurationS = 0;
    bool baselineKnown = false;
    bool baseline = false;
    bool manualModeTransition = false;
    // Weekly switch passes through mode 0; keep the timer until it settles.
    bool keepTimerOnModeChange = false;
    bool hasStoredActiveActions = false;
    // Reported to the server with the remaining time (0 for local starts).
    int32_t senderId = 0;
  };
  bool ensureTemporaryUnlockState();
  bool persistTemporaryUnlockConfig(const TemporaryUnlockConfig &config,
                                    bool localChange = false,
                                    const uint32_t *activeActions = nullptr);
  bool prepareTemporaryUnlockState();
  TemporaryUnlockConfig currentTemporaryUnlockConfig() const;
  TemporaryUnlockState *temporaryUnlock = nullptr;
  // Remaining temporary unlock time is reported as a timer extended value.
  // Returns true and the remaining time if the timer is active.
  // Requires timerAccessMutex.
  bool getTemporaryUnlockRemainingMs(uint32_t *remainingMs) const;
  void sendTimerValue(uint32_t remainingMs,
                      uint8_t *targetValue,
                      int32_t senderId);

  Supla::Control::Button *attachedButton = nullptr;
  Supla::ActionHandlerClient *localHandlerForEnabledAt = nullptr;
  Supla::ActionHandlerClient *localHandlerForDisabledAt = nullptr;
  Supla::ActionHandler *localHandlerClient = nullptr;
  uint32_t activeActionsFromServer = 0;
  // Comparison cache only: PublishAllDisableAll overwrites the effective mask
  // above. Keep state storage and its existing format unchanged.
  uint32_t lastReceivedActiveActions = 0;
  uint32_t disablesLocalOperation = 0;
  uint32_t disabledCapabilities = 0;

  Supla::AtChannel channel;

  uint16_t localHandlerAction = 0;
  // Integer storage avoids old-GCC warnings about the enum's full uint8_t
  // range, while retaining the same two-bit encoding and RAM layout.
  uint8_t actionHandlingType : 2;
  uint8_t buttonBindingsInitialized : 1;
#ifndef ARDUINO_ARCH_AVR
  uint8_t suplanRecognitionActive : 1;
  uint8_t destroying : 1;
#else
  static constexpr bool suplanRecognitionActive = false;
#endif
  // Runtime-only flags; state storage uses a separate representation.
  struct RuntimeFlags {
    RuntimeFlags()
        : storageEnabled(false),
          alwaysUseOnClick1(false),
          enabled(true),
          localHandlerSwitchConfigured(false),
          channelConfigReceived(false),
          weeklyScheduleAvailable(false),
          localUnlockAllowed(false),
          keepConfigButtonTriggerAlwaysAvailable(false),
          buttonModeExplicit(false),
          buttonModeEnabled(false),
          temporaryUnlockDisabled(false),
          timerReportForced(false),
          timerReportPending(false),
          timerReportedActive(false),
          lockReported(false),
          canUploadExtendedConfig(false) {}

    uint16_t storageEnabled : 1;
    uint16_t alwaysUseOnClick1 : 1;
    uint16_t enabled : 1;
    uint16_t localHandlerSwitchConfigured : 1;
    uint16_t channelConfigReceived : 1;
    // Native weekly schedule remains opt-in.
    uint16_t weeklyScheduleAvailable : 1;
    uint16_t localUnlockAllowed : 1;
    uint16_t keepConfigButtonTriggerAlwaysAvailable : 1;
    // Button mode support: set by setButtonModeSupported() (explicit), or
    // enabled by attaching a Button.
    uint16_t buttonModeExplicit : 1;
    uint16_t buttonModeEnabled : 1;
    uint16_t temporaryUnlockDisabled : 1;
    // Report timer state after registration, also when it is not running,
    // so a timer stored by the server before a restart is cleared.
    uint16_t timerReportForced : 1;
    // Set on every timer (re)start, so a restart with the same end time
    // (e.g. different sender) is reported too.
    uint16_t timerReportPending : 1;
    // Server was told that the timer is running. Kept outside of
    // temporaryUnlock, because that state may be released while the server
    // still shows a running timer.
    uint16_t timerReportedActive : 1;
    // Effective lock last reported by ON_LOCK/ON_UNLOCK.
    uint16_t lockReported : 1;
    uint16_t canUploadExtendedConfig : 1;
  };

  static_assert(sizeof(RuntimeFlags) == sizeof(uint16_t),
                "ActionTrigger runtime flags must fit in uint16_t");

  RuntimeFlags runtimeFlags;
  WeeklyScheduleComponents weeklyScheduleComponents;
};

}  // namespace Control
}  // namespace Supla

#endif  // SRC_SUPLA_CONTROL_ACTION_TRIGGER_H_
