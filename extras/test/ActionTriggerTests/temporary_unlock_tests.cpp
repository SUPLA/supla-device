// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later
#include <SuplaDevice.h>
#include <arduino_mock.h>
#include <clock_stub.h>
#include <gtest/gtest.h>
#include <simple_time.h>
#include <storage_mock.h>
#include <protocol_layer_mock.h>
#include <supla/control/action_trigger.h>
#include <supla/control/button.h>
#include <supla/control/weekly_schedule_buffer.h>
#include <supla/device/register_device.h>
#include <supla/protocol/supla_srpc.h>
#include <supla/sensor/virtual_binary.h>
#include <supla/storage/key_value.h>
#include <array>
#include <cstring>
#include <vector>

namespace {
using Supla::Control::ActionTrigger;
class MemoryConfig : public Supla::KeyValue {
 public:
  bool init() override { return true; }
  bool commit() override { ++commits; return !fail; }
  int commits = 0;
  bool fail = false;
};
class DurableMemoryConfig : public MemoryConfig {
 public:
  bool commit() override {
    if (!MemoryConfig::commit()) return false;
    std::array<uint8_t, 4096> bytes = {};
    const size_t size = serializeToMemory(bytes.data(), bytes.size());
    if (size == SIZE_MAX) return false;
    disk.assign(bytes.begin(), bytes.begin() + size);
    return true;
  }
  bool setUInt32(const char *key, uint32_t value) override {
    return !(failMarkerWrite && strstr(key, "cfg_chng_t")) &&
        !(failActionsWrite && strstr(key, "at_actions")) &&
        MemoryConfig::setUInt32(key, value);
  }
  void reboot() {
    removeAllMemory();
    ASSERT_TRUE(initFromMemory(disk.data(), disk.size()));
  }
  bool failMarkerWrite = false;
  bool failActionsWrite = false;
  std::vector<uint8_t> disk;
};
class InspectableTrigger : public ActionTrigger {
 public:
  Supla::Control::Button *getAttachedButton() const { return attachedButton; }
  bool hasTemporaryState() const { return temporaryUnlock != nullptr; }
  bool hasPendingLocalConfig() const {
    return isLocalChannelConfigChangePending(SUPLA_CONFIG_TYPE_DEFAULT);
  }
  void acknowledgeLocalConfig() {
    setChannelConfigState(Supla::ChannelConfigState::LocalChangeSent);
    TSDS_SetChannelConfigResult result = {};
    result.Result = SUPLA_CONFIG_RESULT_TRUE;
    result.ConfigType = SUPLA_CONFIG_TYPE_DEFAULT;
    handleSetChannelConfigResult(&result);
  }
  void publishAll() {
    actionHandlingType = Supla::ActionHandlingType_PublishAllDisableAll;
  }
};
class PhysicalButton : public Supla::Control::Button {
 public:
  PhysicalButton() : Button(10) {}
  bool locked() const { return runtimeFlags.actionTriggerModeLocked; }
  void dispatch() { runActionWithActionTriggerPolicy(Supla::ON_PRESS); }
  void setClickCounter(uint8_t clicks) { clickCounter = clicks; }
  uint8_t getClickCounter() const { return clickCounter; }
  bool suppressedUntilRelease() const {
    return runtimeFlags.actionTriggerSuppressActionsUntilRelease;
  }
};
class Counter : public Supla::ActionHandler {
 public:
  void handleAction(int, int) override { ++calls; }
  int calls = 0;
};
class EventLog : public Supla::ActionHandler {
 public:
  void handleAction(int event, int) override { events.push_back(event); }
  std::vector<int> events;
};
class TemporaryUnlock : public testing::Test {
 protected:
  SuplaDeviceClass sd;
  SimpleTime time;
  void SetUp() override { Supla::Channel::resetToDefaults(); time.advance(1); }
  void TearDown() override { Supla::Channel::resetToDefaults(); }
  uint8_t configure(ActionTrigger &at, uint32_t duration = 5,
                    uint8_t edge = 0, int sensor = -1,
                    uint32_t active = SUPLA_ACTION_CAP_ROTATE_LEFT) {
    TChannelConfig_ActionTrigger wire = {};
    wire.ActiveActions = active;
    wire.TemporaryUnlockDurationSec = duration;
    wire.TemporaryUnlockSensorEdge = edge;
    wire.TemporaryUnlockSensorIsSet = sensor >= 0;
    wire.TemporaryUnlockSensorChannelNo = sensor >= 0 ? sensor : 0;
    TSD_ChannelConfig request = {};
    request.ConfigSize = sizeof(wire);
    memcpy(request.Config, &wire, sizeof(wire));
    return at.handleChannelConfig(&request);
  }
  int command(ActionTrigger &at, uint8_t mode, uint32_t duration = 0) {
    TSD_SuplaChannelNewValue request = {};
    reinterpret_cast<TActionTriggerProperties *>(request.value)->ButtonMode =
        mode;
    request.DurationSec = duration;
    return at.handleNewValueFromServer(&request);
  }
  const TActionTriggerProperties &properties(ActionTrigger &at) {
    return *reinterpret_cast<const TActionTriggerProperties *>(
        Supla::RegisterDevice::getChannelValuePtr(at.getChannelNumber()));
  }
};

TEST_F(TemporaryUnlock, OccupiedButtonRejectsAnotherTriggerWithoutChanges) {
  testing::NiceMock<DigitalInterfaceMock> io;
  PhysicalButton firstButton;
  PhysicalButton secondButton;
  InspectableTrigger first;
  first.setButtonModeSupported();
  InspectableTrigger second;
  second.setButtonModeSupported();
  first.attach(firstButton);
  second.attach(secondButton);
  ASSERT_EQ(configure(first), SUPLA_CONFIG_RESULT_TRUE);
  ASSERT_EQ(command(first, 6), 1);
  ASSERT_EQ(command(second, 1), 1);
  second.attach(firstButton);
  EXPECT_EQ(first.getAttachedButton(), &firstButton);
  EXPECT_EQ(second.getAttachedButton(), &secondButton);
  EXPECT_TRUE(firstButton.locked());
  EXPECT_TRUE(secondButton.locked());

  ASSERT_EQ(command(first, 7), 1);
  time.advance(1000);
  // Repeating the owner's attachment is allowed; a second AT cannot change
  // its unlock deadline or lock the shared target with its own policy.
  first.attach(firstButton);
  second.attach(firstButton);
  EXPECT_FALSE(firstButton.locked());
  EXPECT_TRUE(secondButton.locked());
  time.advance(4000);
  firstButton.onTimer();
  EXPECT_TRUE(firstButton.locked());
}

TEST_F(TemporaryUnlock, DetachedButtonCanBeAttachedToAnotherTrigger) {
  testing::NiceMock<DigitalInterfaceMock> io;
  PhysicalButton button;
  InspectableTrigger first;
  first.setButtonModeSupported();
  InspectableTrigger second;
  second.setButtonModeSupported();
  first.attach(button);
  ASSERT_EQ(command(first, 6), 1);
  ASSERT_EQ(command(first, 7, 5), 1);
  first.attach(nullptr);
  second.attach(button);
  EXPECT_EQ(first.getAttachedButton(), nullptr);
  EXPECT_EQ(second.getAttachedButton(), &button);
  time.advance(5000);
  button.onTimer();
  EXPECT_FALSE(button.locked());
}

TEST_F(TemporaryUnlock, DetachedButtonStopsDispatchingToOldTrigger) {
  testing::NiceMock<DigitalInterfaceMock> io;
  PhysicalButton button;
  button.setButtonType(Supla::Control::Button::ButtonType::MOTION_SENSOR);
  InspectableTrigger first;
  InspectableTrigger second;
  first.attach(button);
  first.onInit();
  ASSERT_EQ(configure(first, 5, 0, -1, SUPLA_ACTION_CAP_TURN_ON),
            SUPLA_CONFIG_RESULT_TRUE);
  button.dispatch();
  auto *firstChannel = static_cast<Supla::AtChannel *>(first.getChannel());
  auto *secondChannel = static_cast<Supla::AtChannel *>(second.getChannel());
  EXPECT_EQ(firstChannel->popAction(), SUPLA_ACTION_CAP_TURN_ON);
  first.attach(nullptr);
  second.attach(button);
  second.onInit();
  ASSERT_EQ(configure(second, 5, 0, -1, SUPLA_ACTION_CAP_TURN_ON),
            SUPLA_CONFIG_RESULT_TRUE);
  button.dispatch();
  EXPECT_EQ(firstChannel->popAction(), 0);
  EXPECT_EQ(secondChannel->popAction(), SUPLA_ACTION_CAP_TURN_ON);
}

TEST_F(TemporaryUnlock, DetachRestoresOriginalLocalAction) {
  testing::NiceMock<DigitalInterfaceMock> io;
  PhysicalButton button;
  Counter local;
  InspectableTrigger trigger;
  button.addAction(Supla::TURN_ON, local, Supla::ON_PRESS);
  trigger.attach(button);
  trigger.onInit();
  ASSERT_EQ(configure(trigger, 5, 0, -1, SUPLA_ACTION_CAP_SHORT_PRESS_x1),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_FALSE(
      button.getHandlerForClient(&local, Supla::ON_PRESS)->isEnabled());
  trigger.attach(nullptr);
  EXPECT_TRUE(button.getHandlerForClient(&local, Supla::ON_PRESS)->isEnabled());
  EXPECT_EQ(button.getHandlerForClient(&local, Supla::ON_CLICK_1), nullptr);
  button.dispatch();
  EXPECT_EQ(local.calls, 1);
}

TEST_F(TemporaryUnlock, MovingInitializedTriggerRebuildsButtonActions) {
  testing::NiceMock<DigitalInterfaceMock> io;
  PhysicalButton firstButton;
  PhysicalButton secondButton;
  firstButton.setButtonType(Supla::Control::Button::ButtonType::MOTION_SENSOR);
  secondButton.setButtonType(Supla::Control::Button::ButtonType::MOTION_SENSOR);
  InspectableTrigger trigger;
  trigger.attach(firstButton);
  trigger.onInit();
  ASSERT_EQ(configure(trigger, 5, 0, -1, SUPLA_ACTION_CAP_TURN_ON),
            SUPLA_CONFIG_RESULT_TRUE);
  trigger.attach(secondButton);
  auto *channel = static_cast<Supla::AtChannel *>(trigger.getChannel());
  firstButton.dispatch();
  EXPECT_EQ(channel->popAction(), 0);
  secondButton.dispatch();
  EXPECT_EQ(channel->popAction(), SUPLA_ACTION_CAP_TURN_ON);
}

TEST_F(TemporaryUnlock,
       ManualTimerReportsModeSixAndRestartsWithoutFlashWrites) {
  MemoryConfig cfg;
  ActionTrigger at;
  at.setButtonModeSupported();
  ASSERT_EQ(configure(at), SUPLA_CONFIG_RESULT_TRUE);
  const int commits = cfg.commits;
  ASSERT_EQ(command(at, 6), 1);
  EXPECT_TRUE(at.isEffectivelyLocked());
  ASSERT_EQ(command(at, 7), 1);
  EXPECT_EQ(properties(at).ButtonMode, 6);
  EXPECT_TRUE(properties(at).Flags &
              SUPLA_ACTION_TRIGGER_FLAG_TEMPORARY_UNLOCK_ACTIVE);
  time.advance(4000);
  ASSERT_EQ(command(at, 7), 1);
  time.advance(4000);
  at.iterateAlways();
  EXPECT_FALSE(at.isEffectivelyLocked());
  time.advance(1000);
  at.iterateAlways();
  EXPECT_TRUE(at.isEffectivelyLocked());
  EXPECT_EQ(properties(at).ButtonMode, 6);
  EXPECT_FALSE(properties(at).Flags &
               SUPLA_ACTION_TRIGGER_FLAG_TEMPORARY_UNLOCK_ACTIVE);
  EXPECT_EQ(cfg.commits, commits);
}

TEST_F(TemporaryUnlock, LimitsModeExitAndMonotonicWrap) {
  ActionTrigger at;
  at.setButtonModeSupported();
  EXPECT_EQ(configure(at, 64801), SUPLA_CONFIG_RESULT_DATA_ERROR);
  ASSERT_EQ(configure(at, 64800), SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(command(at, 7), 0);
  ASSERT_EQ(command(at, 6), 1);
  EXPECT_EQ(command(at, 7, 64801), 0);
  time.value = UINT32_MAX - 1000;
  ASSERT_EQ(command(at, 7), 1);
  time.advance(64799999);
  EXPECT_TRUE(at.isTemporaryUnlockActive());
  time.advance(1);
  at.iterateAlways();
  EXPECT_TRUE(at.isEffectivelyLocked());
  ASSERT_EQ(command(at, 7, 1), 1);
  ASSERT_EQ(command(at, 1), 1);
  EXPECT_FALSE(at.isTemporaryUnlockActive());
  ASSERT_EQ(command(at, 6), 1);
  EXPECT_TRUE(at.isEffectivelyLocked());
}

TEST_F(TemporaryUnlock, SourceZeroBaselineOfflineAndActiveEdges) {
  Supla::Sensor::VirtualBinary sensor;
  ActionTrigger at;
  at.setButtonModeSupported();
  ASSERT_EQ(sensor.getChannelNumber(), 0);
  ASSERT_EQ(configure(at, 5, SUPLA_AT_SENSOR_EDGE_BOTH, 0),
            SUPLA_CONFIG_RESULT_TRUE);
  ASSERT_EQ(command(at, 6), 1);
  sensor.getChannel()->setNewValue(true);
  at.iterateAlways();  // First true is a baseline, not a rising edge.
  EXPECT_FALSE(at.isTemporaryUnlockActive());
  sensor.getChannel()->setNewValue(false);
  at.iterateAlways();
  EXPECT_TRUE(at.isTemporaryUnlockActive());
  time.advance(4000);
  sensor.getChannel()->setNewValue(true);
  at.iterateAlways();  // Must not extend the timer.
  time.advance(1000);
  at.iterateAlways();
  EXPECT_TRUE(at.isEffectivelyLocked());
  sensor.getChannel()->setStateOffline();
  at.iterateAlways();
  sensor.getChannel()->setNewValue(false);
  sensor.getChannel()->setStateOnline();
  at.iterateAlways();  // Recovery is also a baseline.
  EXPECT_FALSE(at.isTemporaryUnlockActive());
  sensor.getChannel()->setNewValue(true);
  at.iterateAlways();
  EXPECT_TRUE(at.isTemporaryUnlockActive());
}

TEST_F(TemporaryUnlock, ConfigChangesWithoutActionChangesAndLegacyPrefix) {
  MemoryConfig cfg;
  ActionTrigger at;
  at.setButtonModeSupported();
  ASSERT_EQ(configure(at, 5), SUPLA_CONFIG_RESULT_TRUE);
  const int commits = cfg.commits;
  ASSERT_EQ(configure(at, 5), SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(cfg.commits, commits);
  ASSERT_EQ(configure(at, 12), SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(cfg.commits, commits);
  TSD_ChannelConfig legacy = {};
  legacy.ConfigSize = 4;
  uint32_t actions = SUPLA_ACTION_CAP_ROTATE_RIGHT;
  memcpy(legacy.Config, &actions, 4);
  ASSERT_EQ(at.handleChannelConfig(&legacy), SUPLA_CONFIG_RESULT_TRUE);
  TChannelConfig_ActionTrigger result = {};
  int size = 0;
  at.fillChannelConfig(&result, &size, 0);
  EXPECT_EQ(size, 16);
  EXPECT_EQ(result.TemporaryUnlockDurationSec, 12);
  EXPECT_EQ(result.ActiveActions, actions);
  for (int invalid : {1, 3, 5, 15, 17}) {
    legacy.ConfigSize = invalid;
    EXPECT_EQ(at.handleChannelConfig(&legacy), SUPLA_CONFIG_RESULT_DATA_ERROR);
  }
}

TEST_F(TemporaryUnlock, ActionsOnlyUploadsStoredSettingsAfterConfigFinished) {
  using testing::_;
  MemoryConfig cfg;
  testing::NiceMock<ProtocolLayerMock> proto;
  Supla::Protocol::SuplaSrpc srpc(&sd, 29);
  InspectableTrigger at;
  at.setButtonModeSupported();
  ASSERT_EQ(configure(at, 30, SUPLA_AT_SENSOR_EDGE_BOTH, 4),
            SUPLA_CONFIG_RESULT_TRUE);
  at.onLoadConfig(&sd);
  at.onRegistered(&srpc);
  TSD_ChannelConfig request = {};
  const uint32_t actions = SUPLA_ACTION_CAP_HOLD;
  request.ConfigSize = sizeof(actions);
  memcpy(request.Config, &actions, sizeof(actions));
  EXPECT_CALL(proto, setChannelConfig(_, _, _, _, _)).Times(0);
  ASSERT_EQ(at.handleChannelConfig(&request), SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_FALSE(at.hasPendingLocalConfig());
  at.iterateConnected();
  // A repeated action bitmap must not cancel the pending upload.
  ASSERT_EQ(at.handleChannelConfig(&request), SUPLA_CONFIG_RESULT_TRUE);
  at.handleChannelConfigFinished();
  EXPECT_CALL(proto, setChannelConfig(at.getChannelNumber(),
                                      SUPLA_CHANNELFNC_ACTIONTRIGGER, _,
                                      sizeof(TChannelConfig_ActionTrigger),
                                      SUPLA_CONFIG_TYPE_DEFAULT))
      .WillOnce([](uint8_t, int, void *data, int, uint8_t) {
        TChannelConfig_ActionTrigger wire = {};
        memcpy(&wire, data, sizeof(wire));
        EXPECT_EQ(wire.ActiveActions, SUPLA_ACTION_CAP_HOLD);
        EXPECT_EQ(wire.TemporaryUnlockDurationSec, 30u);
        EXPECT_EQ(wire.TemporaryUnlockSensorEdge, SUPLA_AT_SENSOR_EDGE_BOTH);
        EXPECT_EQ(wire.TemporaryUnlockSensorIsSet, 1);
        EXPECT_EQ(wire.TemporaryUnlockSensorChannelNo, 4);
        return true;
      });
  at.iterateConnected();
  TSDS_SetChannelConfigResult rejected = {};
  rejected.Result = SUPLA_CONFIG_RESULT_FALSE;
  at.handleSetChannelConfigResult(&rejected);
  ASSERT_EQ(at.handleChannelConfig(&request), SUPLA_CONFIG_RESULT_TRUE);
  at.iterateConnected();
}

TEST_F(TemporaryUnlock, ActionsOnlyStateSurvivesRebootWithoutUnlockSettings) {
  using testing::_;
  DurableMemoryConfig cfg;
  testing::NiceMock<ProtocolLayerMock> proto;
  Supla::Protocol::SuplaSrpc srpc(&sd, 29);
  EXPECT_CALL(proto, setChannelConfig(_, _, _, _, _)).Times(0);
  TSD_ChannelConfig request = {};
  const uint32_t actions = SUPLA_ACTION_CAP_HOLD;
  request.ConfigSize = sizeof(actions);
  memcpy(request.Config, &actions, sizeof(actions));
  {
    ActionTrigger at;
    at.setButtonModeSupported();
    ASSERT_EQ(command(at, 6), 1);
    at.onRegistered(&srpc);
    ASSERT_EQ(at.handleChannelConfig(&request), SUPLA_CONFIG_RESULT_TRUE);
    at.handleChannelConfigFinished();
    at.iterateConnected();
  }
  ASSERT_TRUE(cfg.commit());
  cfg.reboot();
  Supla::Channel::resetToDefaults();
  ActionTrigger restored;
  restored.setButtonModeSupported();
  restored.onLoadConfig(&sd);
  TChannelConfig_ActionTrigger wire = {};
  int size = 0;
  restored.fillChannelConfig(&wire, &size, SUPLA_CONFIG_TYPE_DEFAULT);
  EXPECT_EQ(wire.ActiveActions, actions);
  restored.onRegistered(&srpc);
  ASSERT_EQ(restored.handleChannelConfig(&request), SUPLA_CONFIG_RESULT_TRUE);
  restored.handleChannelConfigFinished();
  restored.iterateConnected();

  // The same actions with explicit zero settings must survive another boot.
  request.ConfigSize = sizeof(wire);
  ASSERT_EQ(restored.handleChannelConfig(&request), SUPLA_CONFIG_RESULT_TRUE);
  ASSERT_TRUE(cfg.commit());
  cfg.reboot();
  restored.onLoadConfig(&sd);
  restored.onRegistered(&srpc);
  request.ConfigSize = sizeof(actions);
  ASSERT_EQ(restored.handleChannelConfig(&request), SUPLA_CONFIG_RESULT_TRUE);
  restored.handleChannelConfigFinished();
  EXPECT_CALL(proto, setChannelConfig(_, _, _, 16, SUPLA_CONFIG_TYPE_DEFAULT))
      .WillOnce(testing::Return(true));
  restored.iterateConnected();
}

TEST_F(TemporaryUnlock, FirstExplicitZeroSettingsSurviveReboot) {
  using testing::_;
  DurableMemoryConfig cfg;
  testing::NiceMock<ProtocolLayerMock> proto;
  Supla::Protocol::SuplaSrpc srpc(&sd, 29);
  TSD_ChannelConfig request = {};
  request.ConfigSize = sizeof(TChannelConfig_ActionTrigger);
  {
    ActionTrigger at;
    at.setButtonModeSupported();
    at.onRegistered(&srpc);
    ASSERT_EQ(at.handleChannelConfig(&request), SUPLA_CONFIG_RESULT_TRUE);
  }
  ASSERT_TRUE(cfg.commit());
  cfg.reboot();
  Supla::Channel::resetToDefaults();
  ActionTrigger restored;
  restored.setButtonModeSupported();
  restored.onLoadConfig(&sd);
  restored.onRegistered(&srpc);
  request.ConfigSize = sizeof(uint32_t);
  ASSERT_EQ(restored.handleChannelConfig(&request), SUPLA_CONFIG_RESULT_TRUE);
  restored.handleChannelConfigFinished();
  EXPECT_CALL(proto, setChannelConfig(_, _, _,
                                      sizeof(TChannelConfig_ActionTrigger),
                                      SUPLA_CONFIG_TYPE_DEFAULT))
      .WillOnce([](uint8_t, int, void *data, int, uint8_t) {
        TChannelConfig_ActionTrigger wire = {};
        memcpy(&wire, data, sizeof(wire));
        EXPECT_EQ(wire.TemporaryUnlockDurationSec, 0u);
        EXPECT_EQ(wire.TemporaryUnlockSensorIsSet, 0u);
        return true;
      });
  restored.iterateConnected();
}

TEST_F(TemporaryUnlock, ActionsOnlyRequiresV29SupportAndUnlockSettings) {
  using testing::_;
  testing::NiceMock<ProtocolLayerMock> proto;
  Supla::Protocol::SuplaSrpc srpc(&sd, 29);
  EXPECT_CALL(proto, setChannelConfig(_, _, _, _, _)).Times(0);
  ActionTrigger at;
  at.setButtonModeSupported();
  TSD_ChannelConfig request = {};
  request.ConfigSize = 4;
  auto exchange = [&]() {
    at.onRegistered(&srpc);
    ASSERT_EQ(at.handleChannelConfig(&request), SUPLA_CONFIG_RESULT_TRUE);
    at.handleChannelConfigFinished();
    at.iterateConnected();
  };
  exchange();
  ASSERT_EQ(command(at, 6), 1);  // Timer state alone is not a configuration.
  exchange();
  ASSERT_EQ(configure(at, 30), SUPLA_CONFIG_RESULT_TRUE);
  srpc.setVersion(28);
  exchange();
  srpc.setVersion(29);
  at.setTemporaryUnlockSupported(false);
  exchange();
  at.setTemporaryUnlockSupported(true);
  request.ConfigSize = sizeof(TChannelConfig_ActionTrigger);
  exchange();  // Explicit zeros from the server take precedence.
  TChannelConfig_ActionTrigger wire = {};
  int size = 0;
  at.fillChannelConfig(&wire, &size, SUPLA_CONFIG_TYPE_DEFAULT);
  EXPECT_EQ(wire.TemporaryUnlockDurationSec, 0u);
}

TEST_F(TemporaryUnlock, StoredModeSixScheduleIsRejectedWithoutTempUnlock) {
  ClockStub clock;
  time.advance(31000);
  MemoryConfig cfg;
  TSD_ChannelConfig request = {};
  request.ConfigType = SUPLA_CONFIG_TYPE_WEEKLY_SCHEDULE;
  request.ConfigSize = sizeof(TChannelConfig_WeeklySchedule);
  auto *schedule = reinterpret_cast<TChannelConfig_WeeklySchedule *>(
      request.Config);
  schedule->Program[0].Mode = 6;
  Supla::Control::WeeklyScheduleBuffer buffer;
  for (int i = 0; i < SUPLA_WEEKLY_SCHEDULE_VALUES_SIZE; ++i)
    buffer.setWeeklySchedule(schedule, i, 1);
  {
    ActionTrigger at;
    at.setButtonModeSupported();
    at.setWeeklyScheduleAvailable();
    ASSERT_EQ(at.handleWeeklySchedule(&request, false, false),
              SUPLA_CONFIG_RESULT_TRUE);
  }
  Supla::Channel::resetToDefaults();
  // New firmware disables temporary unlock: the stored schedule is invalid,
  // so as for any invalid schedule it is dropped and mode 0 stays.
  ActionTrigger restored;
  restored.setButtonModeSupported();
  restored.setTemporaryUnlockSupported(false);
  restored.setWeeklyScheduleAvailable();
  restored.onLoadConfig(&sd);
  restored.onInit();
  EXPECT_EQ(command(restored, 4), 0);
  restored.iterateAlways();
  EXPECT_FALSE(properties(restored).Flags &
               SUPLA_ACTION_TRIGGER_FLAG_WEEKLY_SCHEDULE_ENABLED);
  EXPECT_EQ(properties(restored).ButtonMode, SUPLA_BUTTON_MODE_NOT_SET);
  EXPECT_FALSE(restored.isEffectivelyLocked());
}

TEST_F(TemporaryUnlock, RestartLoadsConfigButNeverTimer) {
  MemoryConfig cfg;
  {
    ActionTrigger at;
    at.setButtonModeSupported();
    ASSERT_EQ(configure(at, 19, SUPLA_AT_SENSOR_EDGE_RISING, 0),
              SUPLA_CONFIG_RESULT_TRUE);
    ASSERT_EQ(command(at, 6), 1);
    ASSERT_EQ(command(at, 7), 1);
  }
  Supla::Channel::resetToDefaults();
  ActionTrigger restored;
  restored.setButtonModeSupported();
  restored.onLoadConfig(&sd);
  EXPECT_FALSE(restored.isTemporaryUnlockActive());
  TChannelConfig_ActionTrigger wire = {};
  int size = 0;
  restored.fillChannelConfig(&wire, &size, 0);
  EXPECT_EQ(wire.TemporaryUnlockDurationSec, 19);
  EXPECT_EQ(wire.TemporaryUnlockSensorIsSet, 1);
  EXPECT_EQ(wire.TemporaryUnlockSensorChannelNo, 0);
}

TEST_F(TemporaryUnlock, ButtonAndBaseDispatchUseEffectiveLock) {
  testing::NiceMock<DigitalInterfaceMock> io;
  ActionTrigger at;
  at.setButtonModeSupported();
  PhysicalButton button;
  Counter counter;
  button.addAction(Supla::TURN_ON, counter, Supla::ON_PRESS, true);
  at.attach(button);
  ASSERT_EQ(configure(at), SUPLA_CONFIG_RESULT_TRUE);
  ASSERT_EQ(command(at, 6), 1);
  EXPECT_TRUE(button.locked());
  button.dispatch();
  EXPECT_EQ(counter.calls, 0);
  at.handleAction(0, Supla::SEND_AT_ROTATE_LEFT);
  EXPECT_EQ(static_cast<Supla::AtChannel *>(at.getChannel())->popAction(), 0);
  ASSERT_EQ(command(at, 7), 1);
  EXPECT_FALSE(button.locked());
  button.dispatch();
  EXPECT_EQ(counter.calls, 1);
  at.handleAction(0, Supla::SEND_AT_ROTATE_LEFT);
  EXPECT_EQ(static_cast<Supla::AtChannel *>(at.getChannel())->popAction(),
            SUPLA_ACTION_CAP_ROTATE_LEFT);
  time.advance(5000);
  // The button timer can run before ActionTrigger::iterateAlways().
  button.onTimer();
  EXPECT_TRUE(button.locked());
  at.iterateAlways();
  EXPECT_TRUE(button.locked());
}

TEST_F(TemporaryUnlock, DestroyingTriggerClearsButtonTimer) {
  testing::NiceMock<DigitalInterfaceMock> io;
  PhysicalButton button;
  auto *at = new ActionTrigger;
  at->attach(button);
  ASSERT_EQ(configure(*at), SUPLA_CONFIG_RESULT_TRUE);
  ASSERT_EQ(command(*at, 6), 1);
  ASSERT_EQ(command(*at, 7), 1);
  delete at;
  time.advance(5000);
  button.onTimer();
  EXPECT_FALSE(button.locked());
}

TEST_F(TemporaryUnlock, DestroyingButtonDetachesTrigger) {
  testing::NiceMock<DigitalInterfaceMock> io;
  ActionTrigger at;
  auto *button = new PhysicalButton;
  at.attach(button);
  ASSERT_EQ(configure(at), SUPLA_CONFIG_RESULT_TRUE);
  ASSERT_EQ(command(at, 6), 1);
  ASSERT_EQ(command(at, 7), 1);
  delete button;
  time.advance(5000);
  at.iterateAlways();
  EXPECT_TRUE(at.isEffectivelyLocked());
}

TEST_F(TemporaryUnlock, ChannelReportsLockAndWeeklyTransitionsOnce) {
  ActionTrigger at;
  at.setButtonModeSupported();
  auto *channel = static_cast<Supla::AtChannel *>(at.getChannel());
  EventLog log;
  for (auto event : {Supla::ON_LOCK, Supla::ON_UNLOCK,
                     Supla::ON_WEEKLY_SCHEDULE_ENABLED,
                     Supla::ON_WEEKLY_SCHEDULE_DISABLED}) {
    channel->addAction(Supla::TURN_ON, log, event, true);
  }
  ASSERT_EQ(configure(at), SUPLA_CONFIG_RESULT_TRUE);
  // Lock events are reported from iterateAlways() once the state settles.
  auto apply = [&](uint8_t mode) {
    ASSERT_EQ(command(at, mode), 1);
    at.iterateAlways();
  };

  apply(SUPLA_BUTTON_MODE_LOCKED);
  apply(SUPLA_BUTTON_MODE_LOCKED);  // same state
  apply(SUPLA_BUTTON_MODE_NOT_SET);
  // Temporary unlock: mode 6 locks, command 7 unlocks, expiry locks again.
  apply(SUPLA_BUTTON_MODE_LOCKED_TEMPORARY_UNLOCK_ALLOWED);
  apply(SUPLA_BUTTON_MODE_CMD_TEMPORARY_UNLOCK);
  time.advance(5000);
  at.iterateAlways();
  at.iterateAlways();  // expired timer does not report the lock again
  EXPECT_EQ(log.events,
            (std::vector<int>{Supla::ON_LOCK, Supla::ON_UNLOCK, Supla::ON_LOCK,
                              Supla::ON_UNLOCK, Supla::ON_LOCK}));

  log.events.clear();
  channel->setWeeklyScheduleEnabled(true);
  channel->setWeeklyScheduleEnabled(true);  // no change, no event
  channel->setWeeklyScheduleEnabled(false);
  channel->setWeeklyScheduleEnabled(false);  // no change, no event
  EXPECT_EQ(log.events,
            (std::vector<int>{Supla::ON_WEEKLY_SCHEDULE_ENABLED,
                              Supla::ON_WEEKLY_SCHEDULE_DISABLED}));
}

TEST_F(TemporaryUnlock, WeeklySwitchWithSameLockReportsNoTransientUnlock) {
  ClockStub clock;
  time.advance(31000);
  ActionTrigger at;
  at.setButtonModeSupported();
  EventLog log;
  for (auto event : {Supla::ON_LOCK, Supla::ON_UNLOCK,
                     Supla::ON_WEEKLY_SCHEDULE_ENABLED,
                     Supla::ON_WEEKLY_SCHEDULE_DISABLED}) {
    at.getChannel()->addAction(Supla::TURN_ON, log, event, true);
  }
  ASSERT_EQ(configure(at), SUPLA_CONFIG_RESULT_TRUE);
  at.setWeeklyScheduleAvailable();
  TSD_ChannelConfig request = {};
  request.ConfigType = SUPLA_CONFIG_TYPE_WEEKLY_SCHEDULE;
  request.ConfigSize = sizeof(TChannelConfig_WeeklySchedule);
  auto *schedule = reinterpret_cast<TChannelConfig_WeeklySchedule *>(
      request.Config);
  schedule->Program[0].Mode = SUPLA_BUTTON_MODE_LOCKED;
  Supla::Control::WeeklyScheduleBuffer buffer;
  for (int i = 0; i < SUPLA_WEEKLY_SCHEDULE_VALUES_SIZE; ++i)
    buffer.setWeeklySchedule(schedule, i, 1);
  ASSERT_EQ(at.handleWeeklySchedule(&request, false, false),
            SUPLA_CONFIG_RESULT_TRUE);

  // Manual LOCKED -> weekly program LOCKED -> manual LOCKED. The switch
  // passes through mode 0, which must not be reported as an unlock.
  for (auto mode : {SUPLA_BUTTON_MODE_LOCKED,
                    SUPLA_BUTTON_MODE_CMD_WEEKLY_SCHEDULE,
                    SUPLA_BUTTON_MODE_LOCKED}) {
    ASSERT_EQ(command(at, mode), 1);
    at.iterateAlways();
    EXPECT_TRUE(at.isEffectivelyLocked());
  }
  EXPECT_EQ(log.events,
            (std::vector<int>{Supla::ON_LOCK, Supla::ON_WEEKLY_SCHEDULE_ENABLED,
                              Supla::ON_WEEKLY_SCHEDULE_DISABLED}));
}

TEST_F(TemporaryUnlock, WeeklyProgramOverridesDurationAndValidatesTimes) {
  ClockStub clock;
  time.advance(31000);
  ActionTrigger at;
  at.setButtonModeSupported();
  ASSERT_EQ(configure(at, 20), SUPLA_CONFIG_RESULT_TRUE);
  at.setWeeklyScheduleAvailable();
  TSD_ChannelConfig request = {};
  request.ConfigType = SUPLA_CONFIG_TYPE_WEEKLY_SCHEDULE;
  request.ConfigSize = sizeof(TChannelConfig_WeeklySchedule);
  auto *schedule = reinterpret_cast<TChannelConfig_WeeklySchedule *>(
      request.Config);
  schedule->Program[0].Mode = 6;
  schedule->Program[0].ButtonTemporaryUnlockDurationS = 2;
  Supla::Control::WeeklyScheduleBuffer buffer;
  for (int i = 0; i < SUPLA_WEEKLY_SCHEDULE_VALUES_SIZE; ++i)
    buffer.setWeeklySchedule(schedule, i, 1);
  ASSERT_EQ(at.handleWeeklySchedule(&request, false, false),
            SUPLA_CONFIG_RESULT_TRUE);
  ASSERT_EQ(command(at, 4), 1);
  EXPECT_EQ(properties(at).ButtonMode, 6);
  ASSERT_EQ(command(at, 7), 1);
  time.advance(2000);
  at.iterateAlways();
  EXPECT_TRUE(at.isEffectivelyLocked());
  EXPECT_TRUE(properties(at).Flags &
              SUPLA_ACTION_TRIGGER_FLAG_WEEKLY_SCHEDULE_ENABLED);
  schedule->Program[0].ButtonTemporaryUnlockDurationS = 64801;
  EXPECT_EQ(at.handleWeeklySchedule(&request, false, false),
            SUPLA_CONFIG_RESULT_DATA_ERROR);
}

TEST_F(TemporaryUnlock, EdgeSelectionAndChangedSensorWithSameActions) {
  Supla::Sensor::VirtualBinary sensor;
  ActionTrigger at;
  at.setButtonModeSupported();
  for (uint8_t edge : {SUPLA_AT_SENSOR_EDGE_RISING,
                       SUPLA_AT_SENSOR_EDGE_FALLING,
                       SUPLA_AT_SENSOR_EDGE_BOTH}) {
    ASSERT_EQ(command(at, 1), 1);
    ASSERT_EQ(configure(at, 1, edge, 0), SUPLA_CONFIG_RESULT_TRUE);
    ASSERT_EQ(command(at, 6), 1);
    sensor.getChannel()->setNewValue(false);
    at.iterateAlways();
    sensor.getChannel()->setNewValue(true);
    at.iterateAlways();
    EXPECT_EQ(at.isTemporaryUnlockActive(),
              edge != SUPLA_AT_SENSOR_EDGE_FALLING);
    time.advance(1000);
    at.iterateAlways();
    at.iterateAlways();  // Establish a fresh baseline after timer expiry.
    sensor.getChannel()->setNewValue(false);
    at.iterateAlways();
    EXPECT_EQ(at.isTemporaryUnlockActive(),
              edge != SUPLA_AT_SENSOR_EDGE_RISING);
  }
}

TEST_F(TemporaryUnlock, FailedPersistenceDoesNotRejectRuntimeCandidate) {
  MemoryConfig cfg;
  ActionTrigger at;
  at.setButtonModeSupported();
  ASSERT_EQ(configure(at, 5), SUPLA_CONFIG_RESULT_TRUE);
  cfg.fail = true;
  EXPECT_EQ(configure(at, 11), SUPLA_CONFIG_RESULT_TRUE);
  TChannelConfig_ActionTrigger wire = {};
  int size = 0;
  at.fillChannelConfig(&wire, &size, 0);
  EXPECT_EQ(wire.TemporaryUnlockDurationSec, 11);
  cfg.fail = false;
  EXPECT_EQ(configure(at, 11), SUPLA_CONFIG_RESULT_TRUE);
}

TEST_F(TemporaryUnlock, ModeSixStateRestoresLockedWithoutTimerOrExtraBytes) {
  StorageMock storage;
  storage.defaultInitialization(4);
  ActionTrigger at;
  at.setButtonModeSupported();
  at.enableStateStorage();
  EXPECT_CALL(storage, scheduleSave(testing::_, testing::_))
      .Times(testing::AnyNumber());
  ASSERT_EQ(command(at, 6), 1);
  ASSERT_EQ(command(at, 7, 60), 1);
  uint32_t saved = 0;
  EXPECT_CALL(storage, readStorage(testing::_, testing::_, 4, testing::_))
      .WillRepeatedly([&](uint32_t, unsigned char *data, uint32_t, bool) {
        memcpy(data, &saved, 4);
        return 4;
      });
  EXPECT_CALL(storage, writeStorage(testing::_, testing::_, 4))
      .WillOnce([&](uint32_t, const unsigned char *data, uint32_t) {
        memcpy(&saved, data, 4);
        return 4;
      });
  at.onSaveState();
  EXPECT_EQ(saved, 0xC0000000u);
  EXPECT_CALL(storage, readStorage(testing::_, testing::_, 4, testing::_))
      .WillOnce([&](uint32_t, unsigned char *data, uint32_t, bool) {
        memcpy(data, &saved, 4);
        return 4;
      });
  at.onLoadState();
  EXPECT_EQ(properties(at).ButtonMode, 6);
  EXPECT_TRUE(at.isEffectivelyLocked());
  EXPECT_FALSE(at.isTemporaryUnlockActive());
}

TEST_F(TemporaryUnlock, TimerDoesNotScheduleStateWritesEvenWhenStorageEnabled) {
  StorageMock storage;
  storage.defaultInitialization(4);
  ActionTrigger at;
  at.setButtonModeSupported();
  EXPECT_CALL(storage, scheduleSave(testing::_, testing::_))
      .Times(testing::AnyNumber());
  ASSERT_EQ(configure(at), SUPLA_CONFIG_RESULT_TRUE);
  at.enableStateStorage();
  ASSERT_EQ(command(at, 6), 1);
  testing::Mock::VerifyAndClearExpectations(&storage);
  EXPECT_CALL(storage, scheduleSave(testing::_, testing::_)).Times(0);
  ASSERT_EQ(command(at, 7), 1);
  time.advance(2000);
  ASSERT_EQ(command(at, 7), 1);
  time.advance(5000);
  at.iterateAlways();
  EXPECT_TRUE(at.isEffectivelyLocked());
}

TEST_F(TemporaryUnlock, LegacyAllActionsSurviveModeSixStateRestart) {
  MemoryConfig cfg;
  StorageMock storage;
  storage.defaultInitialization(4);
  uint32_t saved = 0;
  EXPECT_CALL(storage, readStorage(testing::_, testing::_, 4, testing::_))
      .WillRepeatedly([&](uint32_t, unsigned char *data, uint32_t, bool) {
        memcpy(data, &saved, 4);
        return 4;
      });
  EXPECT_CALL(storage, scheduleSave(testing::_, testing::_))
      .Times(testing::AnyNumber());
  {
    ActionTrigger at;
    at.setButtonModeSupported();
    at.enableStateStorage();
    TSD_ChannelConfig legacy = {};
    legacy.ConfigSize = 4;
    const uint32_t allActions = 0xFFFFFFFFUL;
    memcpy(legacy.Config, &allActions, 4);
    ASSERT_EQ(at.handleChannelConfig(&legacy), SUPLA_CONFIG_RESULT_TRUE);
    ASSERT_EQ(command(at, 6), 1);
    EXPECT_CALL(storage, writeStorage(testing::_, testing::_, 4))
        .WillOnce([&](uint32_t, const unsigned char *data, uint32_t) {
          memcpy(&saved, data, 4);
          return 4;
        });
    at.onSaveState();
  }
  Supla::Channel::resetToDefaults();
  ActionTrigger restored;
  restored.setButtonModeSupported();
  restored.enableStateStorage();
  restored.onLoadConfig(&sd);
  restored.onLoadState();
  TChannelConfig_ActionTrigger wire = {};
  int size = 0;
  restored.fillChannelConfig(&wire, &size, 0);
  EXPECT_EQ(wire.ActiveActions, 0xFFFFFFFFUL);
  EXPECT_EQ(properties(restored).ButtonMode, 6);
  EXPECT_TRUE(restored.isEffectivelyLocked());
}

TEST_F(TemporaryUnlock, RuntimeAllocationIsDeferredUntilNeeded) {
  InspectableTrigger at;
  at.setButtonModeSupported();
  EXPECT_FALSE(at.hasTemporaryState());
  TSD_ChannelConfig request = {};
  request.ConfigSize = sizeof(uint32_t);
  ASSERT_EQ(at.handleChannelConfig(&request), SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_FALSE(at.hasTemporaryState());
  ASSERT_EQ(command(at, 6), 1);
  EXPECT_TRUE(at.hasTemporaryState());
}

TEST_F(TemporaryUnlock, PublishAllDoesNotOverwriteCloudActiveActionsOnFill) {
  InspectableTrigger at;
  at.setButtonModeSupported();
  at.publishAll();
  ASSERT_EQ(configure(at, 5, 0, -1, SUPLA_ACTION_CAP_ROTATE_LEFT),
            SUPLA_CONFIG_RESULT_TRUE);
  TChannelConfig_ActionTrigger wire = {};
  int size = 0;
  at.fillChannelConfig(&wire, &size, 0);
  EXPECT_EQ(size, 16);
  EXPECT_EQ(wire.ActiveActions, SUPLA_ACTION_CAP_ROTATE_LEFT);
}

TEST_F(TemporaryUnlock, PendingSettingsStillAcceptServerActions) {
  MemoryConfig cfg;
  InspectableTrigger at;
  at.setButtonModeSupported();
  TChannelConfig_ActionTrigger wire = {};
  wire.TemporaryUnlockDurationSec = 17;
  wire.ActiveActions = SUPLA_ACTION_CAP_ROTATE_LEFT;
  TSD_ChannelConfig request = {};
  request.ConfigSize = sizeof(wire);
  memcpy(request.Config, &wire, sizeof(wire));
  ASSERT_EQ(at.handleChannelConfig(&request, true), SUPLA_CONFIG_RESULT_TRUE);
  wire.TemporaryUnlockDurationSec = 31;
  wire.ActiveActions = SUPLA_ACTION_CAP_ROTATE_RIGHT;
  memcpy(request.Config, &wire, sizeof(wire));
  ASSERT_EQ(at.handleChannelConfig(&request, false), SUPLA_CONFIG_RESULT_TRUE);
  int size = 0;
  at.fillChannelConfig(&wire, &size, 0);
  EXPECT_EQ(wire.TemporaryUnlockDurationSec, 17u);
  EXPECT_EQ(wire.ActiveActions, SUPLA_ACTION_CAP_ROTATE_RIGHT);
  EXPECT_TRUE(at.hasPendingLocalConfig());

  request.ConfigSize = sizeof(wire.ActiveActions);
  memset(request.Config, 0, request.ConfigSize);
  ASSERT_EQ(at.handleChannelConfig(&request), SUPLA_CONFIG_RESULT_TRUE);
  at.fillChannelConfig(&wire, &size, 0);
  EXPECT_EQ(wire.ActiveActions, 0u);
  EXPECT_EQ(wire.TemporaryUnlockDurationSec, 17u);
  EXPECT_TRUE(at.hasPendingLocalConfig());
}

TEST_F(TemporaryUnlock, EdgeBeforeExpiryCannotReviveExpiredTimer) {
  Supla::Sensor::VirtualBinary sensor;
  ActionTrigger at;
  at.setButtonModeSupported();
  ASSERT_EQ(configure(at, 5, SUPLA_AT_SENSOR_EDGE_BOTH, 0),
            SUPLA_CONFIG_RESULT_TRUE);
  ASSERT_EQ(command(at, 6), 1);
  sensor.getChannel()->setNewValue(false);
  at.iterateAlways();
  sensor.getChannel()->setNewValue(true);
  at.iterateAlways();
  ASSERT_TRUE(at.isTemporaryUnlockActive());
  time.advance(4999);
  sensor.getChannel()->setNewValue(false);  // Before the deadline.
  time.advance(2);  // No AT iteration occurred between the edge and expiry.
  // Another event may notice expiry before the sensor is sampled.
  at.handleAction(0, Supla::SEND_AT_ROTATE_LEFT);
  at.iterateAlways();
  EXPECT_FALSE(at.isTemporaryUnlockActive());
  EXPECT_TRUE(at.isEffectivelyLocked());
}

TEST_F(TemporaryUnlock, UnsampledEdgeCannotReviveManualRelock) {
  Supla::Sensor::VirtualBinary sensor;
  ActionTrigger at;
  at.setButtonModeSupported();
  ASSERT_EQ(configure(at, 5, SUPLA_AT_SENSOR_EDGE_BOTH, 0),
            SUPLA_CONFIG_RESULT_TRUE);
  ASSERT_EQ(command(at, 6), 1);
  sensor.getChannel()->setNewValue(false);
  at.iterateAlways();
  sensor.getChannel()->setNewValue(true);
  at.iterateAlways();
  ASSERT_TRUE(at.isTemporaryUnlockActive());
  time.advance(1000);
  sensor.getChannel()->setNewValue(false);  // Not sampled yet.
  ASSERT_EQ(command(at, 6), 1);              // "Lock now".
  at.iterateAlways();
  EXPECT_FALSE(at.isTemporaryUnlockActive());
  EXPECT_TRUE(at.isEffectivelyLocked());
  // A new edge after the relock still unlocks.
  sensor.getChannel()->setNewValue(true);
  at.iterateAlways();
  EXPECT_TRUE(at.isTemporaryUnlockActive());
}

TEST_F(TemporaryUnlock, UnavailableOrUpdatingSensorCannotUnlock) {
  Supla::Sensor::VirtualBinary sensor;
  ActionTrigger at;
  at.setButtonModeSupported();
  ASSERT_EQ(configure(at, 5, SUPLA_AT_SENSOR_EDGE_RISING, 0),
            SUPLA_CONFIG_RESULT_TRUE);
  ASSERT_EQ(command(at, 6), 1);
  for (bool updating : {false, true}) {
    sensor.getChannel()->setStateOnline();
    sensor.getChannel()->setNewValue(false);
    at.iterateAlways();
    if (updating) {
      sensor.getChannel()->setStateFirmwareUpdateOngoing();
    } else {
      sensor.getChannel()->setStateOnlineAndNotAvailable();
    }
    sensor.getChannel()->setNewValue(true);
    at.iterateAlways();
    EXPECT_FALSE(at.isTemporaryUnlockActive());
    ASSERT_EQ(command(at, 1), 1);
    ASSERT_EQ(command(at, 6), 1);
  }
}

TEST_F(TemporaryUnlock, RecoveryFromUnavailableOrUpdatingSensorIsBaseline) {
  Supla::Sensor::VirtualBinary sensor;
  ActionTrigger at;
  at.setButtonModeSupported();
  ASSERT_EQ(configure(at, 5, SUPLA_AT_SENSOR_EDGE_RISING, 0),
            SUPLA_CONFIG_RESULT_TRUE);
  ASSERT_EQ(command(at, 6), 1);
  for (bool updating : {false, true}) {
    sensor.getChannel()->setStateOnline();
    sensor.getChannel()->setNewValue(false);
    at.iterateAlways();
    if (updating) {
      sensor.getChannel()->setStateFirmwareUpdateOngoing();
    } else {
      sensor.getChannel()->setStateOnlineAndNotAvailable();
    }
    at.iterateAlways();
    sensor.getChannel()->setNewValue(true);
    sensor.getChannel()->setStateOnline();
    at.iterateAlways();
    EXPECT_FALSE(at.isTemporaryUnlockActive());
    sensor.getChannel()->setNewValue(false);
    at.iterateAlways();
    sensor.getChannel()->setNewValue(true);
    at.iterateAlways();
    EXPECT_TRUE(at.isTemporaryUnlockActive());
    ASSERT_EQ(command(at, 1), 1);
    ASSERT_EQ(command(at, 6), 1);
  }
}

TEST_F(TemporaryUnlock, RepeatedManualModeSixCancelsTimerAndKeepsMode) {
  for (bool weeklyAvailable : {false, true}) {
    ActionTrigger at;
    at.setButtonModeSupported();
    at.setWeeklyScheduleAvailable(weeklyAvailable);
    ASSERT_EQ(configure(at), SUPLA_CONFIG_RESULT_TRUE);
    ASSERT_EQ(command(at, 6), 1);
    ASSERT_EQ(command(at, 7), 1);
    time.advance(1000);
    ASSERT_EQ(command(at, 6), 1);
    EXPECT_FALSE(at.isTemporaryUnlockActive());
    EXPECT_TRUE(at.isEffectivelyLocked());
    EXPECT_EQ(properties(at).ButtonMode, 6);
    EXPECT_FALSE(properties(at).Flags &
                 SUPLA_ACTION_TRIGGER_FLAG_TEMPORARY_UNLOCK_ACTIVE);
    // Temporary unlock is still allowed afterwards.
    ASSERT_EQ(command(at, 7), 1);
    EXPECT_TRUE(at.isTemporaryUnlockActive());
    time.advance(4999);
    at.iterateAlways();
    EXPECT_TRUE(at.isTemporaryUnlockActive());
    time.advance(1);
    at.iterateAlways();
    EXPECT_TRUE(at.isEffectivelyLocked());
  }
}

TEST_F(TemporaryUnlock, SwitchingManualSixToWeeklySixKeepsTimer) {
  ClockStub clock;
  testing::NiceMock<DigitalInterfaceMock> io;
  time.advance(31000);
  ActionTrigger at;
  PhysicalButton button;
  at.attach(button);
  ASSERT_EQ(configure(at, 20), SUPLA_CONFIG_RESULT_TRUE);
  at.setWeeklyScheduleAvailable();
  TSD_ChannelConfig request = {};
  request.ConfigType = SUPLA_CONFIG_TYPE_WEEKLY_SCHEDULE;
  request.ConfigSize = sizeof(TChannelConfig_WeeklySchedule);
  auto *schedule = reinterpret_cast<TChannelConfig_WeeklySchedule *>(
      request.Config);
  schedule->Program[0].Mode = 6;
  Supla::Control::WeeklyScheduleBuffer buffer;
  for (int i = 0; i < SUPLA_WEEKLY_SCHEDULE_VALUES_SIZE; ++i)
    buffer.setWeeklySchedule(schedule, i, 1);
  ASSERT_EQ(at.handleWeeklySchedule(&request, false, false),
            SUPLA_CONFIG_RESULT_TRUE);
  ASSERT_EQ(command(at, 6), 1);
  ASSERT_EQ(command(at, 7), 1);
  ASSERT_FALSE(button.locked());
  time.advance(1000);
  // A click sequence in progress must survive the switch: no transient lock.
  button.setClickCounter(2);
  ASSERT_EQ(command(at, 4), 1);
  EXPECT_FALSE(button.locked());
  EXPECT_EQ(button.getClickCounter(), 2);
  EXPECT_FALSE(button.suppressedUntilRelease());
  at.iterateAlways();
  EXPECT_TRUE(properties(at).Flags &
              SUPLA_ACTION_TRIGGER_FLAG_WEEKLY_SCHEDULE_ENABLED);
  EXPECT_EQ(properties(at).ButtonMode, 6);
  EXPECT_TRUE(at.isTemporaryUnlockActive());
  time.advance(18999);
  at.iterateAlways();
  EXPECT_TRUE(at.isTemporaryUnlockActive());
  time.advance(1);
  at.iterateAlways();
  EXPECT_TRUE(at.isEffectivelyLocked());
  EXPECT_TRUE(button.locked());
}

TEST_F(TemporaryUnlock, LeavingWeeklyModeSixForManualKeepsCurrentTimer) {
  ClockStub clock;
  time.advance(31000);
  ActionTrigger at;
  at.setButtonModeSupported();
  ASSERT_EQ(configure(at, 20), SUPLA_CONFIG_RESULT_TRUE);
  at.setWeeklyScheduleAvailable();
  TSD_ChannelConfig request = {};
  request.ConfigType = SUPLA_CONFIG_TYPE_WEEKLY_SCHEDULE;
  request.ConfigSize = sizeof(TChannelConfig_WeeklySchedule);
  auto *schedule = reinterpret_cast<TChannelConfig_WeeklySchedule *>(
      request.Config);
  schedule->Program[0].Mode = 6;
  schedule->Program[0].ButtonTemporaryUnlockDurationS = 2;
  Supla::Control::WeeklyScheduleBuffer buffer;
  for (int i = 0; i < SUPLA_WEEKLY_SCHEDULE_VALUES_SIZE; ++i)
    buffer.setWeeklySchedule(schedule, i, 1);
  ASSERT_EQ(at.handleWeeklySchedule(&request, false, false),
            SUPLA_CONFIG_RESULT_TRUE);
  ASSERT_EQ(command(at, 4), 1);
  ASSERT_EQ(command(at, 7), 1);
  time.advance(500);
  ASSERT_EQ(command(at, 6), 1);
  EXPECT_FALSE(properties(at).Flags &
               SUPLA_ACTION_TRIGGER_FLAG_WEEKLY_SCHEDULE_ENABLED);
  EXPECT_TRUE(at.isTemporaryUnlockActive());
  time.advance(1499);
  at.iterateAlways();
  EXPECT_TRUE(at.isTemporaryUnlockActive());
  time.advance(1);
  at.iterateAlways();
  EXPECT_TRUE(at.isEffectivelyLocked());
  // New manual unlocks use the default duration, not the former program.
  ASSERT_EQ(command(at, 7), 1);
  time.advance(2000);
  at.iterateAlways();
  EXPECT_TRUE(at.isTemporaryUnlockActive());
  time.advance(18000);
  at.iterateAlways();
  EXPECT_TRUE(at.isEffectivelyLocked());
}

TEST_F(TemporaryUnlock, LeavingModeSixStillCancelsTimerWithWeeklySupport) {
  ActionTrigger at;
  at.setButtonModeSupported();
  at.setWeeklyScheduleAvailable();
  ASSERT_EQ(configure(at), SUPLA_CONFIG_RESULT_TRUE);
  for (uint8_t mode : {0, 1}) {
    ASSERT_EQ(command(at, 6), 1);
    ASSERT_EQ(command(at, 7), 1);
    ASSERT_EQ(command(at, mode), 1);
    EXPECT_FALSE(at.isTemporaryUnlockActive());
    EXPECT_FALSE(properties(at).Flags &
                 SUPLA_ACTION_TRIGGER_FLAG_TEMPORARY_UNLOCK_ACTIVE);
  }
}

TEST_F(TemporaryUnlock, SwitchToManualInManualModeSixKeepsModeAndTimer) {
  ActionTrigger at;
  at.setButtonModeSupported();
  at.setWeeklyScheduleAvailable();
  ASSERT_EQ(configure(at), SUPLA_CONFIG_RESULT_TRUE);
  ASSERT_EQ(command(at, 6), 1);
  ASSERT_EQ(command(at, 7), 1);
  ASSERT_EQ(command(at, 5), 1);
  EXPECT_EQ(properties(at).ButtonMode, 6);
  EXPECT_TRUE(at.isTemporaryUnlockActive());
  EXPECT_TRUE(properties(at).Flags &
              SUPLA_ACTION_TRIGGER_FLAG_TEMPORARY_UNLOCK_ACTIVE);
}

TEST_F(TemporaryUnlock, SwitchToManualFromWeeklyKeepsProgramModeAndTimer) {
  for (uint8_t programMode : {1, 6}) {
    ClockStub clock;
    time.advance(31000);
    ActionTrigger at;
    at.setButtonModeSupported();
    ASSERT_EQ(configure(at, 20), SUPLA_CONFIG_RESULT_TRUE);
    at.setWeeklyScheduleAvailable();
    TSD_ChannelConfig request = {};
    request.ConfigType = SUPLA_CONFIG_TYPE_WEEKLY_SCHEDULE;
    request.ConfigSize = sizeof(TChannelConfig_WeeklySchedule);
    auto *schedule = reinterpret_cast<TChannelConfig_WeeklySchedule *>(
        request.Config);
    schedule->Program[0].Mode = programMode;
    Supla::Control::WeeklyScheduleBuffer buffer;
    for (int i = 0; i < SUPLA_WEEKLY_SCHEDULE_VALUES_SIZE; ++i)
      buffer.setWeeklySchedule(schedule, i, 1);
    ASSERT_EQ(at.handleWeeklySchedule(&request, false, false),
              SUPLA_CONFIG_RESULT_TRUE);
    ASSERT_EQ(command(at, 6), 1);
    ASSERT_EQ(command(at, 4), 1);
    at.iterateAlways();
    ASSERT_EQ(properties(at).ButtonMode, programMode);
    if (programMode == 6) {
      ASSERT_EQ(command(at, 7, 60), 1);
    }
    time.advance(1000);
    ASSERT_EQ(command(at, 5), 1);
    at.iterateAlways();
    EXPECT_FALSE(properties(at).Flags &
                 SUPLA_ACTION_TRIGGER_FLAG_WEEKLY_SCHEDULE_ENABLED);
    EXPECT_EQ(properties(at).ButtonMode, programMode);
    EXPECT_TRUE(at.isEffectivelyLocked() == (programMode == 1));
    if (programMode == 6) {
      EXPECT_TRUE(properties(at).Flags &
                  SUPLA_ACTION_TRIGGER_FLAG_TEMPORARY_UNLOCK_ACTIVE);
      time.advance(58999);
      at.iterateAlways();
      EXPECT_TRUE(at.isTemporaryUnlockActive());
      time.advance(1);
      at.iterateAlways();
      EXPECT_TRUE(at.isEffectivelyLocked());
      EXPECT_EQ(properties(at).ButtonMode, 6);
    }
  }
}

TEST_F(TemporaryUnlock, LocalConfigAndPendingMarkerSurviveStorageReboot) {
  DurableMemoryConfig cfg;
  TChannelConfig_ActionTrigger wire = {};
  wire.TemporaryUnlockDurationSec = 17;
  TSD_ChannelConfig request = {};
  request.ConfigSize = sizeof(wire);
  memcpy(request.Config, &wire, sizeof(wire));
  {
    InspectableTrigger at;
    at.setButtonModeSupported();
    ASSERT_EQ(at.handleChannelConfig(&request, true), SUPLA_CONFIG_RESULT_TRUE);
    EXPECT_TRUE(at.hasPendingLocalConfig());
  }
  ASSERT_TRUE(cfg.commit());
  cfg.reboot();  // No delayed save or cloud acknowledgement took place.
  Supla::Channel::resetToDefaults();
  InspectableTrigger restored;
  restored.setButtonModeSupported();
  restored.onLoadConfig(&sd);
  EXPECT_TRUE(restored.hasPendingLocalConfig());
  wire.TemporaryUnlockDurationSec = 31;
  memcpy(request.Config, &wire, sizeof(wire));
  ASSERT_EQ(restored.handleChannelConfig(&request, false),
            SUPLA_CONFIG_RESULT_TRUE);
  int size = 0;
  restored.fillChannelConfig(&wire, &size, SUPLA_CONFIG_TYPE_DEFAULT);
  EXPECT_EQ(wire.TemporaryUnlockDurationSec, 17u);

  restored.acknowledgeLocalConfig();
  EXPECT_FALSE(restored.hasPendingLocalConfig());
  ASSERT_TRUE(cfg.commit());
  ASSERT_TRUE(cfg.commit());
  cfg.reboot();
  restored.onLoadConfig(&sd);
  EXPECT_FALSE(restored.hasPendingLocalConfig());
  ASSERT_EQ(restored.handleChannelConfig(&request, false),
            SUPLA_CONFIG_RESULT_TRUE);
  restored.fillChannelConfig(&wire, &size, SUPLA_CONFIG_TYPE_DEFAULT);
  EXPECT_EQ(wire.TemporaryUnlockDurationSec, 31u);
}

TEST_F(TemporaryUnlock,
       FailedLocalStagingKeepsAcceptedRuntimeAndPendingUpload) {
  for (int failure = 0; failure < 3; ++failure) {
    DurableMemoryConfig cfg;
    InspectableTrigger at;
    at.setButtonModeSupported();
    ASSERT_EQ(configure(at, 5), SUPLA_CONFIG_RESULT_TRUE);
    cfg.fail = failure == 0;
    cfg.failMarkerWrite = failure == 1;
    cfg.failActionsWrite = failure == 2;
    TSD_ChannelConfig request = {};
    request.ConfigSize = sizeof(TChannelConfig_ActionTrigger);
    TChannelConfig_ActionTrigger wire = {};
    wire.TemporaryUnlockDurationSec = 17;
    wire.ActiveActions = 1 << 7;
    memcpy(request.Config, &wire, sizeof(wire));
    ASSERT_EQ(at.handleChannelConfig(&request, true), SUPLA_CONFIG_RESULT_TRUE);
    EXPECT_TRUE(at.hasPendingLocalConfig());
    int size = 0;
    at.fillChannelConfig(&wire, &size, 0);
    EXPECT_EQ(wire.TemporaryUnlockDurationSec, 17U);
    EXPECT_EQ(wire.ActiveActions, SUPLA_ACTION_CAP_ROTATE_LEFT);
  }
}

TEST_F(TemporaryUnlock, LocalActionsOnlyChangeIsIgnored) {
  DurableMemoryConfig cfg;
  {
    InspectableTrigger at;
    at.setButtonModeSupported();
    ASSERT_EQ(configure(at), SUPLA_CONFIG_RESULT_TRUE);
    TChannelConfig_ActionTrigger wire = {};
    wire.TemporaryUnlockDurationSec = 5;
    wire.ActiveActions = SUPLA_ACTION_CAP_ROTATE_RIGHT;
    TSD_ChannelConfig request = {};
    request.ConfigSize = sizeof(wire);
    memcpy(request.Config, &wire, sizeof(wire));
    const int commits = cfg.commits;
    ASSERT_EQ(at.handleChannelConfig(&request, true), SUPLA_CONFIG_RESULT_TRUE);
    EXPECT_EQ(cfg.commits, commits);
    EXPECT_FALSE(at.hasPendingLocalConfig());
    ASSERT_EQ(at.handleChannelConfig(&request, true), SUPLA_CONFIG_RESULT_TRUE);
    EXPECT_EQ(cfg.commits, commits);
  }
  ASSERT_TRUE(cfg.commit());
  cfg.reboot();
  Supla::Channel::resetToDefaults();
  InspectableTrigger restored;
  restored.setButtonModeSupported();
  restored.onLoadConfig(&sd);
  EXPECT_FALSE(restored.hasPendingLocalConfig());
  TChannelConfig_ActionTrigger wire = {};
  int size = 0;
  restored.fillChannelConfig(&wire, &size, SUPLA_CONFIG_TYPE_DEFAULT);
  EXPECT_EQ(wire.ActiveActions, SUPLA_ACTION_CAP_ROTATE_LEFT);
}

TEST_F(TemporaryUnlock, PublishAllRestartsWithOriginalActionsAndPendingConfig) {
  for (bool publishAll : {false, true}) {
    SCOPED_TRACE(publishAll);
    DurableMemoryConfig cfg;
    StorageMock storage;
    storage.defaultInitialization(4);
    ASSERT_TRUE(cfg.setInt32("0_mqtt_at", publishAll ? 2 : 0));
    uint32_t saved = 0;
    EXPECT_CALL(storage, scheduleSave(testing::_, testing::_))
        .Times(testing::AnyNumber());
    EXPECT_CALL(storage, readStorage(testing::_, testing::_, 4, testing::_))
        .WillRepeatedly([&](uint32_t, unsigned char *data, uint32_t, bool) {
          memcpy(data, &saved, 4);
          return 4;
        });
    {
      InspectableTrigger at;
      at.setButtonModeSupported();
      at.enableStateStorage();
      at.onLoadConfig(&sd);
      ASSERT_EQ(configure(at, 5, 0, -1, SUPLA_ACTION_CAP_ROTATE_RIGHT),
                SUPLA_CONFIG_RESULT_TRUE);
      TChannelConfig_ActionTrigger wire = {};
      wire.TemporaryUnlockDurationSec = 17;
      TSD_ChannelConfig request = {};
      request.ConfigSize = sizeof(wire);
      memcpy(request.Config, &wire, sizeof(wire));
      ASSERT_EQ(at.handleChannelConfig(&request, true),
                SUPLA_CONFIG_RESULT_TRUE);
      EXPECT_CALL(storage, writeStorage(testing::_, testing::_, 4))
          .WillOnce([&](uint32_t, const unsigned char *data, uint32_t) {
            memcpy(&saved, data, 4);
            return 4;
          });
      at.onSaveState();
    }
    ASSERT_TRUE(cfg.commit());
  cfg.reboot();
    Supla::Channel::resetToDefaults();
    {
      InspectableTrigger restored;
      restored.setButtonModeSupported();
      restored.enableStateStorage();
      restored.onLoadConfig(&sd);
      restored.onLoadState();
      restored.onInit();
      ASSERT_TRUE(restored.hasPendingLocalConfig());
      TChannelConfig_ActionTrigger wire = {};
      int size = 0;
      restored.fillChannelConfig(&wire, &size, SUPLA_CONFIG_TYPE_DEFAULT);
      EXPECT_EQ(wire.ActiveActions, SUPLA_ACTION_CAP_ROTATE_RIGHT);
      EXPECT_EQ(wire.TemporaryUnlockDurationSec, 17u);
      restored.handleAction(0, Supla::SEND_AT_ROTATE_LEFT);
      auto *channel = static_cast<Supla::AtChannel *>(restored.getChannel());
      EXPECT_EQ(channel->popAction(),
                publishAll ? SUPLA_ACTION_CAP_ROTATE_LEFT : 0);
    }
    Supla::Channel::resetToDefaults();
  }
}

TEST_F(TemporaryUnlock, ServerActionsUpdateStoredSelectionAfterLocalAck) {
  DurableMemoryConfig cfg;
  {
    InspectableTrigger at;
    at.setButtonModeSupported();
    TChannelConfig_ActionTrigger wire = {};
    ASSERT_EQ(configure(at, 3, 0, -1, SUPLA_ACTION_CAP_ROTATE_RIGHT),
              SUPLA_CONFIG_RESULT_TRUE);
    wire.TemporaryUnlockDurationSec = 5;
    TSD_ChannelConfig request = {};
    request.ConfigSize = sizeof(wire);
    memcpy(request.Config, &wire, sizeof(wire));
    ASSERT_EQ(at.handleChannelConfig(&request, true),
              SUPLA_CONFIG_RESULT_TRUE);
    at.acknowledgeLocalConfig();
    wire.ActiveActions = SUPLA_ACTION_CAP_ROTATE_LEFT;
    memcpy(request.Config, &wire, sizeof(wire));
    ASSERT_EQ(at.handleChannelConfig(&request, false),
              SUPLA_CONFIG_RESULT_TRUE);
  }
  ASSERT_TRUE(cfg.commit());
  cfg.reboot();
  Supla::Channel::resetToDefaults();
  InspectableTrigger restored;
  restored.setButtonModeSupported();
  restored.onLoadConfig(&sd);
  EXPECT_FALSE(restored.hasPendingLocalConfig());
  TChannelConfig_ActionTrigger wire = {};
  int size = 0;
  restored.fillChannelConfig(&wire, &size, SUPLA_CONFIG_TYPE_DEFAULT);
  EXPECT_EQ(wire.ActiveActions, SUPLA_ACTION_CAP_ROTATE_LEFT);
}
}  // namespace

namespace {
using ::testing::_;
using ::testing::Invoke;
using ::testing::NiceMock;

struct TimerReport {
  uint32_t remainingMs;
  int32_t senderId;
  TActionTriggerProperties target;
};

class TemporaryUnlockTimerReport : public TemporaryUnlock {
 protected:
  void SetUp() override {
    TemporaryUnlock::SetUp();
    ON_CALL(proto, sendRemainingTimeValue(_, _, _, _, _))
        .WillByDefault(Invoke([this](uint8_t channel, uint32_t remaining,
                                     uint8_t *state, int32_t senderId,
                                     bool seconds) {
          EXPECT_FALSE(seconds);
          TimerReport report = {remaining, senderId, {}};
          memcpy(&report.target, state, sizeof(report.target));
          reportedChannel = channel;
          reports.push_back(report);
        }));
  }
  void pump(ActionTrigger &at) {
    for (int i = 0; i < 5; i++) {
      at.iterateAlways();
      at.iterateConnected();
    }
  }
  int commandFrom(ActionTrigger &at, uint8_t mode, int32_t senderId) {
    TSD_SuplaChannelNewValue request = {};
    reinterpret_cast<TActionTriggerProperties *>(request.value)->ButtonMode =
        mode;
    request.SenderID = senderId;
    return at.handleNewValueFromServer(&request);
  }

  NiceMock<ProtocolLayerMock> proto;
  std::vector<TimerReport> reports;
  int reportedChannel = -1;
};
}  // namespace

TEST_F(TemporaryUnlockTimerReport, ReportsStartRestartAndExpiry) {
  ActionTrigger at;
  at.setButtonModeSupported();
  ASSERT_EQ(configure(at), SUPLA_CONFIG_RESULT_TRUE);
  ASSERT_EQ(command(at, 6), 1);
  at.onRegistered(nullptr);
  pump(at);
  // Clears a timer which server may keep from before device restart.
  ASSERT_EQ(reports.size(), 1u);
  EXPECT_EQ(reports[0].remainingMs, 0u);
  EXPECT_EQ(reportedChannel, at.getChannelNumber());

  ASSERT_EQ(commandFrom(at, 7, 123), 1);
  pump(at);
  ASSERT_EQ(reports.size(), 2u);
  EXPECT_EQ(reports[1].remainingMs, 5000u);
  EXPECT_EQ(reports[1].senderId, 123);
  EXPECT_EQ(reports[1].target.ButtonMode, 6);
  EXPECT_FALSE(reports[1].target.Flags &
               SUPLA_ACTION_TRIGGER_FLAG_TEMPORARY_UNLOCK_ACTIVE);

  time.advance(2000);
  pump(at);
  EXPECT_EQ(reports.size(), 2u);  // one report per timer change

  ASSERT_EQ(command(at, 7), 1);  // restart
  pump(at);
  ASSERT_EQ(reports.size(), 3u);
  EXPECT_EQ(reports[2].remainingMs, 5000u);
  EXPECT_EQ(reports[2].senderId, 0);

  time.advance(5000);
  pump(at);
  ASSERT_EQ(reports.size(), 4u);
  EXPECT_EQ(reports[3].remainingMs, 0u);
  EXPECT_TRUE(at.isEffectivelyLocked());
}

TEST_F(TemporaryUnlockTimerReport, ReportsRemainingTimeAfterRegistration) {
  ActionTrigger at;
  at.setButtonModeSupported();
  ASSERT_EQ(configure(at), SUPLA_CONFIG_RESULT_TRUE);
  ASSERT_EQ(command(at, 6), 1);
  ASSERT_EQ(command(at, 7), 1);
  pump(at);
  ASSERT_EQ(reports.size(), 1u);

  time.advance(1500);
  at.onRegistered(nullptr);
  pump(at);
  ASSERT_EQ(reports.size(), 2u);
  EXPECT_EQ(reports[1].remainingMs, 3500u);
}

TEST_F(TemporaryUnlockTimerReport, ModeChangeAndRelockReportZero) {
  for (uint8_t mode : {0, 1, 6}) {
    SCOPED_TRACE(static_cast<int>(mode));
    reports.clear();
    ActionTrigger at;
    at.setButtonModeSupported();
    ASSERT_EQ(configure(at), SUPLA_CONFIG_RESULT_TRUE);
    ASSERT_EQ(command(at, 6), 1);
    ASSERT_EQ(command(at, 7), 1);
    pump(at);
    ASSERT_EQ(reports.size(), 1u);
    ASSERT_EQ(command(at, mode), 1);
    pump(at);
    ASSERT_EQ(reports.size(), 2u);
    EXPECT_EQ(reports[1].remainingMs, 0u);
    EXPECT_EQ(reports[1].target.ButtonMode, mode);
  }
}

TEST_F(TemporaryUnlockTimerReport, NoReportsWithoutTemporaryUnlockSupport) {
  ActionTrigger plain;
  ActionTrigger noTempUnlock;
  noTempUnlock.setButtonModeSupported().setTemporaryUnlockSupported(false);
  for (auto *at : {&plain, &noTempUnlock}) {
    at->onRegistered(nullptr);
    pump(*at);
  }
  EXPECT_TRUE(reports.empty());
}

TEST_F(TemporaryUnlockTimerReport, RestartWithSameEndTimeReportsNewSender) {
  ActionTrigger at;
  at.setButtonModeSupported();
  ASSERT_EQ(configure(at), SUPLA_CONFIG_RESULT_TRUE);
  ASSERT_EQ(command(at, 6), 1);
  TSD_SuplaChannelNewValue request = {};
  reinterpret_cast<TActionTriggerProperties *>(request.value)->ButtonMode = 7;
  request.DurationSec = 10;
  request.SenderID = 1;
  ASSERT_EQ(at.handleNewValueFromServer(&request), 1);
  pump(at);
  ASSERT_EQ(reports.size(), 1u);
  EXPECT_EQ(reports[0].remainingMs, 10000u);
  EXPECT_EQ(reports[0].senderId, 1);

  // Restart ends exactly at the same time, but by another sender.
  time.advance(5000);
  request.DurationSec = 5;
  request.SenderID = 2;
  ASSERT_EQ(at.handleNewValueFromServer(&request), 1);
  pump(at);
  ASSERT_EQ(reports.size(), 2u);
  EXPECT_EQ(reports[1].remainingMs, 5000u);
  EXPECT_EQ(reports[1].senderId, 2);

  pump(at);
  EXPECT_EQ(reports.size(), 2u);
}

namespace {
// Clock which can move forward on every read, like a real one during
// iteration.
class SteppingTime : public SimpleTime {
 public:
  uint32_t millis() override {
    const uint32_t now = value;
    value += step;
    return now;
  }
  uint32_t step = 0;
};
}  // namespace

TEST_F(TemporaryUnlockTimerReport, ExpiryDuringReportDoesNotUnderflow) {
  // SteppingTime destructor clears the global instance; restore the fixture
  // clock afterwards (destroyed in reverse order, also on ASSERT failure).
  struct RestoreTime {
    TimeInterface *previous;
    ~RestoreTime() { TimeInterface::instance = previous; }
  } restoreTime{&time};
  SteppingTime clock;
  for (uint32_t offset = 0; offset < 30; offset++) {
    SCOPED_TRACE(offset);
    reports.clear();
    clock.step = 0;
    clock.value = 1000;
    ActionTrigger at;
    at.setButtonModeSupported();
    ASSERT_EQ(configure(at, 1), SUPLA_CONFIG_RESULT_TRUE);
    ASSERT_EQ(command(at, 6), 1);
    ASSERT_EQ(command(at, 7), 1);  // started at 1000 ms for 1 s
    clock.value = 2000 - offset;
    clock.step = 3;
    at.onRegistered(nullptr);
    at.iterateConnected();
    clock.step = 0;
    for (const auto &report : reports) {
      EXPECT_LE(report.remainingMs, 1000u);
    }
  }
}
