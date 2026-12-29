// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <arduino_mock.h>
#include <board_mock.h>
#include <config_mock.h>
#include <protocol_layer_mock.h>
#include <simple_time.h>
#include <storage_mock.h>
#include <supla/channel.h>
#include <supla/control/action_trigger.h>
#include <supla/control/button.h>
#include <supla/control/relay_roller_shutter_pair.h>
#include <supla/device/register_device.h>
#include <supla/io.h>

#include <vector>

using ::testing::_;
using ::testing::AnyNumber;
using ::testing::DoAll;
using ::testing::InSequence;
using ::testing::Invoke;
using ::testing::Return;
using ::testing::SetArgPointee;
using ::testing::StrEq;

class RelayRollerShutterPairFixture : public testing::Test {
 public:
  DigitalInterfaceMock ioMock;
  StorageMock storage;
  SimpleTime time;
  int gpio0 = 1;
  int gpio1 = 2;
  int button0Gpio = 10;
  int button1Gpio = 11;

  void SetUp() override {
    Supla::Channel::resetToDefaults();
    setLastResetSoft(false);
    EXPECT_CALL(storage, scheduleSave(_, 2000)).WillRepeatedly(Return());
  }

  void TearDown() override {
    setLastResetSoft(false);
    Supla::Channel::resetToDefaults();
  }

  void expectRelayInitOff() {
    InSequence sequence;
    EXPECT_CALL(ioMock, digitalWrite(gpio0, 0));
    EXPECT_CALL(ioMock, pinMode(gpio0, OUTPUT));
    EXPECT_CALL(ioMock, digitalWrite(gpio0, 0));
    EXPECT_CALL(ioMock, digitalWrite(gpio1, 0));
    EXPECT_CALL(ioMock, pinMode(gpio1, OUTPUT));
    EXPECT_CALL(ioMock, digitalWrite(gpio1, 0));
  }

  void expectButtonInit() {
    EXPECT_CALL(ioMock, pinMode(button0Gpio, INPUT)).Times(testing::AtLeast(1));
    EXPECT_CALL(ioMock, pinMode(button1Gpio, INPUT)).Times(testing::AtLeast(1));
    EXPECT_CALL(ioMock, digitalRead(button0Gpio)).WillRepeatedly(Return(0));
    EXPECT_CALL(ioMock, digitalRead(button1Gpio)).WillRepeatedly(Return(0));
    EXPECT_CALL(ioMock, digitalRead(gpio0)).WillRepeatedly(Return(0));
    EXPECT_CALL(ioMock, digitalRead(gpio1)).WillRepeatedly(Return(0));
  }

  void expectMissingSecondaryLegacyWeeklyFlag(ConfigMock &config) {
    EXPECT_CALL(config, getUInt8(StrEq("1_weekly_chng"), _))
        .WillOnce(Return(false));
  }

  void expectMissingTypedConfigAndWeeklyStorage(ConfigMock &config) {
    EXPECT_CALL(config, getUInt32(StrEq("0_cfg_chng_t"), _))
        .WillOnce(Return(false));
    EXPECT_CALL(config, getBlobSize(StrEq("0_r_weekly")))
        .WillOnce(Return(0));
    EXPECT_CALL(config, getBlobSize(StrEq("1_r_weekly")))
        .WillOnce(Return(0));
    EXPECT_CALL(config, getUInt32(StrEq("1_cfg_chng_t"), _))
        .WillOnce(Return(false));
  }

  void expectMissingPrimaryLegacyWeeklyFlag(ConfigMock &config) {
    EXPECT_CALL(config, getUInt8(StrEq("0_weekly_chng"), _))
        .WillOnce(Return(false));
  }

  const int8_t *channelValue(int channelNumber) {
    return Supla::RegisterDevice::getChannelValuePtr(channelNumber);
  }

  const TActionTriggerProperties *actionTriggerProperties(
      Supla::Control::ActionTrigger *actionTrigger) {
    return reinterpret_cast<const TActionTriggerProperties *>(
        Supla::RegisterDevice::getChannelValuePtr(
            actionTrigger->getChannelNumber()));
  }
};

class TestableRelayRollerShutterPair
    : public Supla::Control::RelayRollerShutterPair {
 public:
  using Supla::Control::RelayRollerShutterPair::RelayRollerShutterPair;

  void markPrimaryDefaultConfigReceived() {
    receivedConfigTypes.set(SUPLA_CONFIG_TYPE_DEFAULT);
  }

  void markPrimaryWeeklyConfigReceived() {
    receivedConfigTypes.set(SUPLA_CONFIG_TYPE_WEEKLY_SCHEDULE);
  }
};

class ConfigChangeCapturingProtocol : public ProtocolLayerMock {
 public:
  void notifyConfigChange(int channelNumber) override {
    changedChannels.push_back(channelNumber);
  }

  std::vector<int> changedChannels;
};

TEST_F(RelayRollerShutterPairFixture,
       RegistersOneElementAndFindsItByBothChannels) {
  Supla::Channel::setStartingChannelNumber(100);
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1);

  EXPECT_EQ(pair.getChannelNumber(), 100);
  EXPECT_EQ(pair.getSecondaryChannelNumber(), 101);
  EXPECT_EQ(Supla::Element::last(), &pair);
  EXPECT_EQ(Supla::Element::getElementByChannelNumber(100), &pair);
  EXPECT_EQ(Supla::Element::getElementByChannelNumber(101), &pair);
  EXPECT_EQ(pair.getChannelByChannelNumber(100), pair.getChannel());
  EXPECT_EQ(pair.getChannelByChannelNumber(101), pair.getSecondaryChannel());
}

TEST_F(RelayRollerShutterPairFixture,
       WeeklyScheduleRoutingUsesRelayForBothChannels) {
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1);
  pair.setWeeklyScheduleAvailable();
  EXPECT_TRUE(pair.getPrimaryRelay()->isWeeklyScheduleAvailable());
  EXPECT_TRUE(pair.getSecondaryRelay()->isWeeklyScheduleAvailable());
  EXPECT_TRUE(pair.getChannel()->getFlags() &
              SUPLA_CHANNEL_FLAG_WEEKLY_SCHEDULE);
  EXPECT_TRUE(pair.getSecondaryChannel()->getFlags() &
              SUPLA_CHANNEL_FLAG_WEEKLY_SCHEDULE);
  TSD_ChannelConfig config = {};
  config.Func = SUPLA_CHANNELFNC_LIGHTSWITCH;
  config.ConfigType = SUPLA_CONFIG_TYPE_WEEKLY_SCHEDULE;

  config.ChannelNumber = pair.getChannelNumber();
  EXPECT_EQ(pair.handleWeeklySchedule(&config, false, false),
            SUPLA_CONFIG_RESULT_TRUE);

  config.ChannelNumber = pair.getSecondaryChannelNumber();
  EXPECT_EQ(pair.handleWeeklySchedule(&config, false, false),
            SUPLA_CONFIG_RESULT_TRUE);
}

TEST_F(RelayRollerShutterPairFixture,
       WeeklyScheduleIsDisabledByDefault) {
  ProtocolLayerMock protoMock;
  TestableRelayRollerShutterPair pair(gpio0, gpio1);
  pair.markPrimaryDefaultConfigReceived();

  EXPECT_FALSE(pair.getPrimaryRelay()->isWeeklyScheduleAvailable());
  EXPECT_FALSE(pair.getSecondaryRelay()->isWeeklyScheduleAvailable());
  EXPECT_FALSE(pair.getChannel()->getFlags() &
               SUPLA_CHANNEL_FLAG_WEEKLY_SCHEDULE);
  EXPECT_FALSE(pair.getSecondaryChannel()->getFlags() &
               SUPLA_CHANNEL_FLAG_WEEKLY_SCHEDULE);

  pair.handleChannelConfigFinished(pair.getChannelNumber());
  EXPECT_CALL(protoMock, setChannelConfig(_, _, _, _, _)).Times(0);
  EXPECT_TRUE(pair.iterateConnected());
}

TEST_F(RelayRollerShutterPairFixture,
       EmptyPrimaryWeeklyScheduleIsSentByPairConfigLifecycle) {
  ProtocolLayerMock protoMock;
  TestableRelayRollerShutterPair pair(gpio0, gpio1);
  pair.setWeeklyScheduleAvailable();
  pair.markPrimaryDefaultConfigReceived();
  TSD_ChannelConfig config = {};
  config.ChannelNumber = pair.getChannelNumber();
  config.Func = SUPLA_CHANNELFNC_LIGHTSWITCH;
  config.ConfigType = SUPLA_CONFIG_TYPE_WEEKLY_SCHEDULE;

  EXPECT_EQ(pair.handleWeeklySchedule(&config, false, false),
            SUPLA_CONFIG_RESULT_TRUE);
  pair.handleChannelConfigFinished(pair.getChannelNumber());

  EXPECT_CALL(protoMock,
              setChannelConfig(pair.getChannelNumber(),
                               SUPLA_CHANNELFNC_LIGHTSWITCH,
                               _,
                               sizeof(TChannelConfig_WeeklySchedule),
                               SUPLA_CONFIG_TYPE_WEEKLY_SCHEDULE))
      .WillOnce(Return(true));

  EXPECT_FALSE(pair.iterateConnected());

  TSDS_SetChannelConfigResult result = {};
  result.ChannelNumber = pair.getChannelNumber();
  result.ConfigType = SUPLA_CONFIG_TYPE_WEEKLY_SCHEDULE;
  result.Result = SUPLA_CONFIG_RESULT_TRUE;
  pair.handleSetChannelConfigResult(&result);

  EXPECT_CALL(protoMock, setChannelConfig(_, _, _, _, _)).Times(0);
  EXPECT_TRUE(pair.iterateConnected());
}

TEST_F(RelayRollerShutterPairFixture,
       PrimaryChannelConfigFinishedDoesNotFinishSecondaryRelay) {
  ProtocolLayerMock protoMock;
  TestableRelayRollerShutterPair pair(gpio0, gpio1);
  pair.setWeeklyScheduleAvailable();
  pair.markPrimaryDefaultConfigReceived();
  pair.markPrimaryWeeklyConfigReceived();

  EXPECT_CALL(protoMock,
              setChannelConfig(pair.getSecondaryChannelNumber(), _, _, _, _))
      .Times(0);

  pair.handleChannelConfigFinished(pair.getChannelNumber());

  EXPECT_TRUE(pair.iterateConnected());
}

TEST_F(RelayRollerShutterPairFixture,
       SecondaryChannelConfigFinishedIsRoutedToSecondaryRelay) {
  ProtocolLayerMock protoMock;
  TestableRelayRollerShutterPair pair(gpio0, gpio1);
  pair.markPrimaryDefaultConfigReceived();

  EXPECT_CALL(protoMock,
              setChannelConfig(pair.getSecondaryChannelNumber(),
                               SUPLA_CHANNELFNC_LIGHTSWITCH,
                               _,
                               sizeof(TChannelConfig_PowerSwitch),
                               SUPLA_CONFIG_TYPE_DEFAULT))
      .WillOnce(Return(true));

  pair.handleChannelConfigFinished(pair.getSecondaryChannelNumber());

  EXPECT_FALSE(pair.iterateConnected());
}

TEST_F(RelayRollerShutterPairFixture,
       SecondaryChannelConfigFinishedDoesNotFinishPrimaryRollerShutter) {
  ProtocolLayerMock protoMock;
  TestableRelayRollerShutterPair pair(gpio0, gpio1);
  ASSERT_TRUE(
      pair.setDefaultFunctions(SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER,
                               SUPLA_CHANNELFNC_LIGHTSWITCH));

  EXPECT_CALL(protoMock, sendChannelValueChanged(_, _, _, _))
      .Times(AnyNumber());
  EXPECT_CALL(protoMock, setChannelConfig(_, _, _, _, _)).Times(0);

  pair.handleChannelConfigFinished(pair.getSecondaryChannelNumber());

  pair.iterateConnected();
}

TEST_F(RelayRollerShutterPairFixture,
       DefaultFunctionListIncludesTiltRollerFunctions) {
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1);

  EXPECT_TRUE(pair.getChannel()->getFuncList() &
              SUPLA_BIT_FUNC_CONTROLLINGTHEFACADEBLIND);
  EXPECT_TRUE(pair.getChannel()->getFuncList() & SUPLA_BIT_FUNC_VERTICAL_BLIND);
}

TEST_F(RelayRollerShutterPairFixture,
       DisabledTiltFunctionListExcludesTiltRollerFunctions) {
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1, true, false);

  EXPECT_FALSE(pair.getChannel()->getFuncList() &
               SUPLA_BIT_FUNC_CONTROLLINGTHEFACADEBLIND);
  EXPECT_FALSE(pair.getChannel()->getFuncList() &
               SUPLA_BIT_FUNC_VERTICAL_BLIND);
}

TEST_F(RelayRollerShutterPairFixture,
       SoftResetPreloadStateOptionIsAppliedToBothRelays) {
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1);
  pair.setDefaultStateOn();
  pair.setPreloadStateOnSoftReset();
  setLastResetSoft(true);

  InSequence sequence;
  EXPECT_CALL(ioMock, digitalWrite(gpio0, 1));
  EXPECT_CALL(ioMock, pinMode(gpio0, OUTPUT));
  EXPECT_CALL(ioMock, digitalWrite(gpio0, 1));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 1));
  EXPECT_CALL(ioMock, pinMode(gpio1, OUTPUT));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 1));

  pair.onInit();
}

TEST_F(RelayRollerShutterPairFixture,
       CustomRelayFunctionListIsAppliedToPrimaryAndSecondaryChannels) {
  const _supla_int_t relayFunctions =
      SUPLA_BIT_FUNC_LIGHTSWITCH | SUPLA_BIT_FUNC_POWERSWITCH |
      SUPLA_BIT_FUNC_CONTROLLINGTHEROLLERSHUTTER;

  Supla::Control::RelayRollerShutterPair pair(gpio0,
                                              gpio1,
                                              true,
                                              true,
                                              relayFunctions);

  const _supla_int_t relayOnlyFunctions =
      SUPLA_BIT_FUNC_LIGHTSWITCH | SUPLA_BIT_FUNC_POWERSWITCH;

  EXPECT_EQ(pair.getSecondaryChannel()->getFuncList(), relayOnlyFunctions);
  EXPECT_TRUE(pair.getChannel()->getFuncList() & SUPLA_BIT_FUNC_LIGHTSWITCH);
  EXPECT_TRUE(pair.getChannel()->getFuncList() & SUPLA_BIT_FUNC_POWERSWITCH);
  EXPECT_TRUE(pair.getChannel()->getFuncList() &
              SUPLA_BIT_FUNC_CONTROLLINGTHEROLLERSHUTTER);
  EXPECT_TRUE(pair.getChannel()->getFuncList() &
              SUPLA_BIT_FUNC_CONTROLLINGTHEFACADEBLIND);
}

TEST_F(RelayRollerShutterPairFixture, DefaultsToTwoLightSwitches) {
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1);

  EXPECT_EQ(pair.getChannel()->getDefaultFunction(),
            SUPLA_CHANNELFNC_LIGHTSWITCH);
  EXPECT_EQ(pair.getSecondaryChannel()->getDefaultFunction(),
            SUPLA_CHANNELFNC_LIGHTSWITCH);
  EXPECT_TRUE(pair.isInRelayMode());
}

TEST_F(RelayRollerShutterPairFixture,
       RelayToRollerNotifiesConfigChangeForBothChannels) {
  ConfigChangeCapturingProtocol proto;
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1);
  TSD_ChannelConfig config = {};
  config.ChannelNumber = pair.getChannelNumber();
  config.Func = SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER;
  config.ConfigType = SUPLA_CONFIG_TYPE_DEFAULT;

  EXPECT_CALL(ioMock, digitalWrite(gpio0, 0)).Times(testing::AtLeast(1));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 0)).Times(testing::AtLeast(1));
  pair.handleChannelConfig(&config, false);

  EXPECT_THAT(proto.changedChannels,
              testing::UnorderedElementsAre(pair.getChannelNumber(),
                                             pair.getSecondaryChannelNumber()));
}

TEST_F(RelayRollerShutterPairFixture, OnlyOwnerReceivesTimerCallbacks) {
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1);
  EXPECT_TRUE(pair.isTimerActive());
  EXPECT_FALSE(pair.getRollerShutter()->isTimerActive());
}

TEST_F(RelayRollerShutterPairFixture,
       ExposesManagedRollerShutterForConfigurationUi) {
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1);
  const Supla::Control::RelayRollerShutterPair *constPair = &pair;

  ASSERT_NE(pair.getRollerShutter(), nullptr);
  EXPECT_EQ(pair.getRollerShutter()->getChannel(), pair.getChannel());
  EXPECT_EQ(constPair->getRollerShutter()->getChannel(), pair.getChannel());
}

TEST_F(RelayRollerShutterPairFixture,
       BoardCodeCanOverrideDefaultFunctionsToRollerShutterAndLight) {
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1);

  EXPECT_TRUE(pair.setDefaultFunctions(
      SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER,
      SUPLA_CHANNELFNC_LIGHTSWITCH));

  EXPECT_EQ(pair.getChannel()->getDefaultFunction(),
            SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER);
  EXPECT_EQ(pair.getSecondaryChannel()->getDefaultFunction(),
            SUPLA_CHANNELFNC_LIGHTSWITCH);
  EXPECT_TRUE(pair.isInRollerShutterMode());
}

TEST_F(RelayRollerShutterPairFixture,
       BoardDefaultFunctionOverrideRejectsUnsupportedFunction) {
  const _supla_int_t relayFunctions = SUPLA_BIT_FUNC_LIGHTSWITCH;
  Supla::Control::RelayRollerShutterPair pair(gpio0,
                                              gpio1,
                                              true,
                                              true,
                                              relayFunctions);

  EXPECT_FALSE(pair.setDefaultFunctions(SUPLA_CHANNELFNC_POWERSWITCH,
                                        SUPLA_CHANNELFNC_LIGHTSWITCH));

  EXPECT_EQ(pair.getChannel()->getDefaultFunction(),
            SUPLA_CHANNELFNC_LIGHTSWITCH);
  EXPECT_EQ(pair.getSecondaryChannel()->getDefaultFunction(),
            SUPLA_CHANNELFNC_LIGHTSWITCH);
}

TEST_F(RelayRollerShutterPairFixture, ReportsCurrentMode) {
  EXPECT_CALL(ioMock, digitalWrite(gpio0, 0)).Times(AnyNumber());
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 0)).Times(AnyNumber());
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1);

  EXPECT_TRUE(pair.isInRelayMode());
  EXPECT_FALSE(pair.isInRollerShutterMode());

  pair.setDefaultFunction(SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER);

  EXPECT_FALSE(pair.isInRelayMode());
  EXPECT_TRUE(pair.isInRollerShutterMode());

  pair.setDefaultFunction(SUPLA_CHANNELFNC_POWERSWITCH);

  EXPECT_TRUE(pair.isInRelayMode());
  EXPECT_FALSE(pair.isInRollerShutterMode());
}

TEST_F(RelayRollerShutterPairFixture,
       PreInitFunctionRestoreDoesNotSwitchPhysicalOutputs) {
  ConfigMock config;
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1);
  pair.setWeeklyScheduleAvailable();
  pair.setDefaultFunctions(SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER,
                           SUPLA_CHANNELFNC_LIGHTSWITCH);
  int32_t primaryFunction = SUPLA_CHANNELFNC_LIGHTSWITCH;

  EXPECT_TRUE(pair.isInRollerShutterMode());
  EXPECT_CALL(config, init()).WillRepeatedly(Return(true));
  expectMissingPrimaryLegacyWeeklyFlag(config);
  expectMissingSecondaryLegacyWeeklyFlag(config);
  expectMissingTypedConfigAndWeeklyStorage(config);
  EXPECT_CALL(config, getInt32(StrEq("0_fnc"), _))
      .Times(1)
      .WillOnce(DoAll(SetArgPointee<1>(primaryFunction), Return(true)));
  EXPECT_CALL(config, getUInt8(StrEq("0_cfg_chng"), _))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(config, getInt32(StrEq("1_fnc"), _))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(config, getUInt8(StrEq("1_cfg_chng"), _))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(config,
              getBlob(StrEq("0_rs_cfg"),
                      _,
                      sizeof(Supla::Control::RollerShutterConfig)))
      .Times(1)
      .WillOnce(Return(false));

  EXPECT_CALL(ioMock, digitalWrite(gpio0, _)).Times(0);
  EXPECT_CALL(ioMock, digitalWrite(gpio1, _)).Times(0);
  EXPECT_CALL(ioMock, pinMode(gpio0, OUTPUT)).Times(0);
  EXPECT_CALL(ioMock, pinMode(gpio1, OUTPUT)).Times(0);

  pair.onLoadConfig(nullptr);

  EXPECT_TRUE(pair.isInRelayMode());
}

TEST_F(RelayRollerShutterPairFixture, RestoresManagedRelayStatesOnInit) {
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1, true, false);
  pair.setDefaultStateRestore();

  storage.defaultInitialization(4 + 1 + 4 + 1 + 9);
  EXPECT_CALL(storage, readStorage(_, _, 4, _))
      .Times(2)
      .WillRepeatedly(Return(0));
  EXPECT_CALL(storage, readStorage(_, _, 1, _))
      .Times(2)
      .WillOnce(DoAll(SetArgPointee<1>(RELAY_FLAGS_ON), Return(1)))
      .WillOnce(DoAll(SetArgPointee<1>(0), Return(1)));
  EXPECT_CALL(storage, readStorage(_, _, 9, _)).WillOnce(Return(0));

  pair.onLoadState();

  EXPECT_CALL(ioMock, digitalWrite(gpio0, 1)).Times(2);
  EXPECT_CALL(ioMock, pinMode(gpio0, OUTPUT));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 0)).Times(2);
  EXPECT_CALL(ioMock, pinMode(gpio1, OUTPUT));
  pair.onInit();

  EXPECT_TRUE(pair.getChannel()->getValueBool());
  EXPECT_FALSE(pair.getSecondaryChannel()->getValueBool());
}

TEST_F(RelayRollerShutterPairFixture,
       ServerValuesInRelayModeControlSeparateOutputs) {
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1);
  expectRelayInitOff();
  pair.onInit();

  TSD_SuplaChannelNewValue value = {};
  value.ChannelNumber = 0;
  value.value[0] = 1;
  EXPECT_CALL(ioMock, digitalWrite(gpio0, 1));
  EXPECT_EQ(pair.handleNewValueFromServer(&value), 1);
  EXPECT_TRUE(pair.getChannel()->getValueBool());

  value.ChannelNumber = 1;
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 1));
  EXPECT_EQ(pair.handleNewValueFromServer(&value), 1);
  EXPECT_TRUE(pair.getSecondaryChannel()->getValueBool());
}

TEST_F(RelayRollerShutterPairFixture,
       AttachedButtonsControlRelaysInRelayMode) {
  Supla::Control::Button primaryButton(button0Gpio);
  Supla::Control::Button secondaryButton(button1Gpio);
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1, true, false);
  pair.attach(&primaryButton, &secondaryButton);

  expectButtonInit();
  expectRelayInitOff();
  pair.onInit();

  EXPECT_CALL(ioMock, digitalWrite(gpio0, 1));
  primaryButton.runAction(Supla::CONDITIONAL_ON_PRESS);
  EXPECT_TRUE(pair.getChannel()->getValueBool());
  EXPECT_FALSE(pair.getSecondaryChannel()->getValueBool());

  EXPECT_CALL(ioMock, digitalWrite(gpio1, 1));
  secondaryButton.runAction(Supla::CONDITIONAL_ON_PRESS);
  EXPECT_TRUE(pair.getSecondaryChannel()->getValueBool());
}

TEST_F(RelayRollerShutterPairFixture,
       AttachedButtonsControlRollerShutterInRollerMode) {
  Supla::Control::Button primaryButton(button0Gpio);
  Supla::Control::Button secondaryButton(button1Gpio);
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1, true, false);
  pair.attach(&primaryButton, &secondaryButton);

  EXPECT_CALL(ioMock, digitalWrite(gpio0, 0)).Times(testing::AtLeast(1));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 0)).Times(testing::AtLeast(1));
  pair.setDefaultFunction(SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER);

  expectButtonInit();
  EXPECT_CALL(ioMock, pinMode(gpio0, OUTPUT));
  EXPECT_CALL(ioMock, pinMode(gpio1, OUTPUT));
  pair.onInit();

  primaryButton.runAction(Supla::CONDITIONAL_ON_PRESS);

  EXPECT_CALL(ioMock, digitalWrite(gpio1, 0)).Times(testing::AtLeast(1));
  EXPECT_CALL(ioMock, digitalWrite(gpio0, 1)).Times(testing::AtLeast(1));
  pair.onTimer();
  EXPECT_FALSE(pair.getSecondaryChannel()->getValueBool());
}

TEST_F(RelayRollerShutterPairFixture,
       AttachedButtonsFollowRuntimeFunctionSwitch) {
  Supla::Control::Button primaryButton(button0Gpio);
  Supla::Control::Button secondaryButton(button1Gpio);
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1, true, false);
  pair.attach(&primaryButton, &secondaryButton);

  expectButtonInit();
  expectRelayInitOff();
  pair.onInit();

  EXPECT_CALL(ioMock, digitalWrite(gpio0, 1));
  primaryButton.runAction(Supla::CONDITIONAL_ON_PRESS);
  EXPECT_TRUE(pair.getChannel()->getValueBool());

  EXPECT_CALL(ioMock, digitalWrite(gpio0, 0)).Times(testing::AtLeast(1));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 0)).Times(testing::AtLeast(1));
  pair.setDefaultFunction(SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER);

  primaryButton.runAction(Supla::CONDITIONAL_ON_PRESS);
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 0)).Times(testing::AtLeast(1));
  EXPECT_CALL(ioMock, digitalWrite(gpio0, 1)).Times(testing::AtLeast(1));
  pair.onTimer();

  EXPECT_CALL(ioMock, digitalWrite(gpio0, 0)).Times(testing::AtLeast(1));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 0)).Times(testing::AtLeast(1));
  pair.setDefaultFunction(SUPLA_CHANNELFNC_POWERSWITCH);

  EXPECT_CALL(ioMock, digitalWrite(gpio1, 1));
  secondaryButton.runAction(Supla::CONDITIONAL_ON_PRESS);
  EXPECT_TRUE(pair.getSecondaryChannel()->getValueBool());
}

TEST_F(RelayRollerShutterPairFixture,
       AttachedActionTriggersFollowRelayModeButtonProfile) {
  Supla::Control::Button primaryButton(button0Gpio);
  Supla::Control::Button secondaryButton(button1Gpio);
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1, true, true);
  Supla::Control::ActionTrigger primaryAt;
  Supla::Control::ActionTrigger secondaryAt;
  primaryAt.setAlwaysUseOnClick1();
  secondaryAt.setAlwaysUseOnClick1();
  pair.attach(&primaryButton, &secondaryButton, &primaryAt, &secondaryAt);

  expectButtonInit();
  expectRelayInitOff();
  pair.onInit();
  primaryAt.onInit();
  secondaryAt.onInit();

  EXPECT_EQ(primaryAt.getChannel()->getActionTriggerCaps(),
            SUPLA_ACTION_CAP_TURN_ON | SUPLA_ACTION_CAP_TURN_OFF |
                SUPLA_ACTION_CAP_HOLD | SUPLA_ACTION_CAP_SHORT_PRESS_x1 |
                SUPLA_ACTION_CAP_SHORT_PRESS_x2 |
                SUPLA_ACTION_CAP_SHORT_PRESS_x3 |
                SUPLA_ACTION_CAP_SHORT_PRESS_x4 |
                SUPLA_ACTION_CAP_SHORT_PRESS_x5);
  EXPECT_EQ(actionTriggerProperties(&primaryAt)->disablesLocalOperation,
            SUPLA_ACTION_CAP_SHORT_PRESS_x1);
  EXPECT_EQ(actionTriggerProperties(&secondaryAt)->disablesLocalOperation,
            SUPLA_ACTION_CAP_SHORT_PRESS_x1);
  EXPECT_EQ(actionTriggerProperties(&primaryAt)->relatedChannelNumber,
            pair.getChannelNumber() + 1);
  EXPECT_EQ(actionTriggerProperties(&secondaryAt)->relatedChannelNumber,
            pair.getSecondaryChannelNumber() + 1);
}

TEST_F(RelayRollerShutterPairFixture,
       AttachedActionTriggersFollowRollerModeButtonProfile) {
  Supla::Control::Button primaryButton(button0Gpio);
  Supla::Control::Button secondaryButton(button1Gpio);
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1, true, true);
  Supla::Control::ActionTrigger primaryAt;
  Supla::Control::ActionTrigger secondaryAt;
  primaryAt.setAlwaysUseOnClick1();
  secondaryAt.setAlwaysUseOnClick1();
  pair.attach(&primaryButton, &secondaryButton, &primaryAt, &secondaryAt);

  EXPECT_CALL(ioMock, digitalWrite(gpio0, 0)).Times(testing::AtLeast(1));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 0)).Times(testing::AtLeast(1));
  pair.setDefaultFunction(SUPLA_CHANNELFNC_CONTROLLINGTHEFACADEBLIND);

  expectButtonInit();
  EXPECT_CALL(ioMock, pinMode(gpio0, OUTPUT));
  EXPECT_CALL(ioMock, pinMode(gpio1, OUTPUT));
  pair.onInit();
  primaryAt.onInit();
  secondaryAt.onInit();

  EXPECT_EQ(actionTriggerProperties(&primaryAt)->disablesLocalOperation,
            SUPLA_ACTION_CAP_HOLD | SUPLA_ACTION_CAP_SHORT_PRESS_x1);
  EXPECT_EQ(actionTriggerProperties(&secondaryAt)->disablesLocalOperation,
            SUPLA_ACTION_CAP_HOLD | SUPLA_ACTION_CAP_SHORT_PRESS_x1);
  EXPECT_EQ(actionTriggerProperties(&primaryAt)->relatedChannelNumber,
            pair.getChannelNumber() + 1);
  EXPECT_EQ(actionTriggerProperties(&secondaryAt)->relatedChannelNumber,
            pair.getChannelNumber() + 1);
}

TEST_F(RelayRollerShutterPairFixture,
       AttachedActionTriggersRebuildOnRuntimeFunctionSwitch) {
  Supla::Control::Button primaryButton(button0Gpio);
  Supla::Control::Button secondaryButton(button1Gpio);
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1, true, true);
  Supla::Control::ActionTrigger primaryAt;
  Supla::Control::ActionTrigger secondaryAt;
  primaryAt.setAlwaysUseOnClick1();
  secondaryAt.setAlwaysUseOnClick1();
  pair.attach(&primaryButton, &secondaryButton, &primaryAt, &secondaryAt);

  expectButtonInit();
  expectRelayInitOff();
  pair.onInit();
  primaryAt.onInit();
  secondaryAt.onInit();
  ASSERT_EQ(actionTriggerProperties(&secondaryAt)->disablesLocalOperation,
            SUPLA_ACTION_CAP_SHORT_PRESS_x1);
  ASSERT_EQ(actionTriggerProperties(&secondaryAt)->relatedChannelNumber,
            pair.getSecondaryChannelNumber() + 1);

  EXPECT_CALL(ioMock, digitalWrite(gpio0, 0)).Times(testing::AtLeast(1));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 0)).Times(testing::AtLeast(1));
  pair.setDefaultFunction(SUPLA_CHANNELFNC_CONTROLLINGTHEFACADEBLIND);
  EXPECT_EQ(actionTriggerProperties(&secondaryAt)->disablesLocalOperation,
            SUPLA_ACTION_CAP_HOLD | SUPLA_ACTION_CAP_SHORT_PRESS_x1);
  EXPECT_EQ(actionTriggerProperties(&secondaryAt)->relatedChannelNumber,
            pair.getChannelNumber() + 1);

  EXPECT_CALL(ioMock, digitalWrite(gpio0, 0)).Times(testing::AtLeast(1));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 0)).Times(testing::AtLeast(1));
  pair.setDefaultFunction(SUPLA_CHANNELFNC_POWERSWITCH);
  EXPECT_EQ(actionTriggerProperties(&secondaryAt)->disablesLocalOperation,
            SUPLA_ACTION_CAP_SHORT_PRESS_x1);
  EXPECT_EQ(actionTriggerProperties(&secondaryAt)->relatedChannelNumber,
            pair.getSecondaryChannelNumber() + 1);
}

TEST_F(RelayRollerShutterPairFixture,
       AttachedActionTriggersSendChannelValueOnRuntimeFunctionSwitch) {
  ProtocolLayerMock protoMock;
  EXPECT_CALL(protoMock, sendChannelValueChanged(_, _, _, _))
      .Times(AnyNumber());
  EXPECT_CALL(protoMock, getChannelConfig(_, _)).Times(0);

  Supla::Control::Button primaryButton(button0Gpio);
  Supla::Control::Button secondaryButton(button1Gpio);
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1, true, true);
  Supla::Control::ActionTrigger primaryAt;
  Supla::Control::ActionTrigger secondaryAt;
  primaryAt.setAlwaysUseOnClick1();
  secondaryAt.setAlwaysUseOnClick1();
  pair.attach(&primaryButton, &secondaryButton, &primaryAt, &secondaryAt);

  expectButtonInit();
  expectRelayInitOff();
  pair.onInit();
  primaryAt.onInit();
  secondaryAt.onInit();
  // Registration clears any temporary-unlock timer retained by the server.
  EXPECT_CALL(protoMock,
              sendRemainingTimeValue(
                  primaryAt.getChannelNumber(), 0, _, 0, false));
  EXPECT_CALL(protoMock,
              sendRemainingTimeValue(
                  secondaryAt.getChannelNumber(), 0, _, 0, false));
  primaryAt.onRegistered(nullptr);
  secondaryAt.onRegistered(nullptr);
  primaryAt.iterateConnected();
  secondaryAt.iterateConnected();
  testing::Mock::VerifyAndClearExpectations(&protoMock);

  TActionTriggerProperties expected = {};
  expected.relatedChannelNumber = pair.getChannelNumber() + 1;
  expected.disablesLocalOperation =
      SUPLA_ACTION_CAP_HOLD | SUPLA_ACTION_CAP_SHORT_PRESS_x1;
  EXPECT_CALL(protoMock,
              sendChannelValueChanged(secondaryAt.getChannelNumber(),
                                      _,
                                      0,
                                      0))
      .WillOnce([&expected](uint8_t,
                            int8_t *value,
                            unsigned char,
                            uint32_t) {
        EXPECT_EQ(0, memcmp(value, &expected, sizeof(expected)));
      });

  EXPECT_CALL(ioMock, digitalWrite(gpio0, 0)).Times(testing::AtLeast(1));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 0)).Times(testing::AtLeast(1));
  pair.setDefaultFunction(SUPLA_CHANNELFNC_CONTROLLINGTHEFACADEBLIND);
  secondaryAt.iterateConnected();

  testing::Mock::VerifyAndClearExpectations(&protoMock);
  EXPECT_CALL(protoMock, sendChannelValueChanged(_, _, _, _))
      .Times(AnyNumber());
  primaryAt.iterateConnected();
  secondaryAt.iterateConnected();
  testing::Mock::VerifyAndClearExpectations(&protoMock);

  expected.relatedChannelNumber = pair.getSecondaryChannelNumber() + 1;
  expected.disablesLocalOperation = SUPLA_ACTION_CAP_SHORT_PRESS_x1;
  EXPECT_CALL(protoMock,
              sendChannelValueChanged(secondaryAt.getChannelNumber(),
                                      _,
                                      0,
                                      0))
      .WillOnce([&expected](uint8_t,
                            int8_t *value,
                            unsigned char,
                            uint32_t) {
        EXPECT_EQ(0, memcmp(value, &expected, sizeof(expected)));
      });

  EXPECT_CALL(ioMock, digitalWrite(gpio0, 0)).Times(testing::AtLeast(1));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 0)).Times(testing::AtLeast(1));
  pair.setDefaultFunction(SUPLA_CHANNELFNC_POWERSWITCH);
  secondaryAt.iterateConnected();
}

TEST_F(RelayRollerShutterPairFixture,
       SeparatelyAttachedActionTriggerFollowsRuntimeModeSwitch) {
  Supla::Control::Button primaryButton(button0Gpio);
  Supla::Control::Button secondaryButton(button1Gpio);
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1, true, true);
  Supla::Control::ActionTrigger primaryAt;
  primaryAt.setAlwaysUseOnClick1();
  pair.attach(&primaryButton, &secondaryButton);
  primaryAt.attach(primaryButton);
  primaryAt.setRelatedChannel(pair);

  expectButtonInit();
  expectRelayInitOff();
  pair.onInit();
  primaryAt.onInit();
  ASSERT_EQ(actionTriggerProperties(&primaryAt)->disablesLocalOperation,
            SUPLA_ACTION_CAP_SHORT_PRESS_x1);

  EXPECT_CALL(ioMock, digitalWrite(gpio0, 0)).Times(testing::AtLeast(1));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 0)).Times(testing::AtLeast(1));
  pair.setDefaultFunction(SUPLA_CHANNELFNC_CONTROLLINGTHEFACADEBLIND);

  EXPECT_EQ(actionTriggerProperties(&primaryAt)->disablesLocalOperation,
            SUPLA_ACTION_CAP_HOLD | SUPLA_ACTION_CAP_SHORT_PRESS_x1);

  TSD_ChannelConfig config = {};
  config.ConfigType = SUPLA_CONFIG_TYPE_DEFAULT;
  config.ConfigSize = sizeof(TChannelConfig_ActionTrigger);
  TChannelConfig_ActionTrigger actionTriggerConfig = {};
  actionTriggerConfig.ActiveActions = 0;
  memcpy(config.Config,
         &actionTriggerConfig,
         sizeof(TChannelConfig_ActionTrigger));
  primaryAt.handleChannelConfig(&config);

  EXPECT_EQ(actionTriggerProperties(&primaryAt)->disablesLocalOperation,
            SUPLA_ACTION_CAP_HOLD | SUPLA_ACTION_CAP_SHORT_PRESS_x1);
}

TEST_F(RelayRollerShutterPairFixture,
       IterateAlwaysDoesNotResetRelayModeChannelValues) {
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1);
  expectRelayInitOff();
  pair.onInit();

  TSD_SuplaChannelNewValue value = {};
  value.ChannelNumber = 0;
  value.value[0] = 1;
  EXPECT_CALL(ioMock, digitalWrite(gpio0, 1));
  ASSERT_EQ(pair.handleNewValueFromServer(&value), 1);

  value.ChannelNumber = 1;
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 1));
  ASSERT_EQ(pair.handleNewValueFromServer(&value), 1);

  pair.iterateAlways();

  EXPECT_TRUE(pair.getChannel()->getValueBool());
  EXPECT_TRUE(pair.getSecondaryChannel()->getValueBool());
}

TEST_F(RelayRollerShutterPairFixture,
       ReportsPrimaryRelayRemainingCountdownTimer) {
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1);
  expectRelayInitOff();
  pair.onInit();
  time.advance(1);

  TSD_SuplaChannelNewValue value = {};
  value.ChannelNumber = 0;
  value.value[0] = 1;
  value.DurationMS = 5000;
  EXPECT_CALL(ioMock, digitalWrite(gpio0, 1));
  ASSERT_EQ(pair.handleNewValueFromServer(&value), 1);

  uint32_t remainingSec = 0;
  ASSERT_TRUE(pair.getRemainingCountdownTimerSec(&remainingSec));
  EXPECT_EQ(5u, remainingSec);

  time.advance(1100);
  ASSERT_TRUE(pair.getRemainingCountdownTimerSec(&remainingSec));
  EXPECT_EQ(4u, remainingSec);

  EXPECT_CALL(ioMock, digitalWrite(gpio0, 0)).Times(testing::AtLeast(1));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 0)).Times(testing::AtLeast(1));
  pair.setDefaultFunction(SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER);

  EXPECT_FALSE(pair.getRemainingCountdownTimerSec(&remainingSec));
  EXPECT_EQ(0u, remainingSec);
}

TEST_F(RelayRollerShutterPairFixture,
       PurgeConfigClearsPrimaryRelaySpecificConfig) {
  ConfigMock config;
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1);
  pair.setWeeklyScheduleAvailable();

  EXPECT_CALL(config, init()).WillRepeatedly(Return(true));
  EXPECT_CALL(config, eraseKey(StrEq("0_fnc"))).WillOnce(Return(true));
  EXPECT_CALL(config, eraseKey(StrEq("0_cfg_chng")))
      .WillOnce(Return(true));
  EXPECT_CALL(config, eraseKey(StrEq("0_cfg_chng_t")))
      .WillOnce(Return(true));
  EXPECT_CALL(config, eraseKey(StrEq("0_oc_thr"))).WillOnce(Return(true));
  EXPECT_CALL(config, eraseKey(StrEq("0_r_weekly"))).WillOnce(Return(true));
  EXPECT_CALL(config, eraseKey(StrEq("0_weekly_chng")))
      .WillOnce(Return(true));
  EXPECT_CALL(config, eraseKey(StrEq("1_fnc"))).WillOnce(Return(true));
  EXPECT_CALL(config, eraseKey(StrEq("1_cfg_chng"))).WillOnce(Return(true));
  EXPECT_CALL(config, eraseKey(StrEq("1_cfg_chng_t")))
      .WillOnce(Return(true));
  EXPECT_CALL(config, eraseKey(StrEq("1_oc_thr"))).WillOnce(Return(true));
  EXPECT_CALL(config, eraseKey(StrEq("1_r_weekly"))).WillOnce(Return(true));
  EXPECT_CALL(config, eraseKey(StrEq("1_weekly_chng")))
      .WillOnce(Return(true));
  EXPECT_CALL(config, eraseKey(StrEq("0_rs_cfg"))).WillOnce(Return(true));
  EXPECT_CALL(config, eraseKey(StrEq("0_tilt_cfg"))).WillOnce(Return(true));

  pair.purgeConfig();
}

TEST_F(RelayRollerShutterPairFixture,
       LoadConfigKeepsPrimaryChannelCommonFieldsOwnedByWrapper) {
  ConfigMock config;
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1);
  pair.setWeeklyScheduleAvailable();

  EXPECT_CALL(config, init()).WillRepeatedly(Return(true));
  expectMissingPrimaryLegacyWeeklyFlag(config);
  expectMissingSecondaryLegacyWeeklyFlag(config);
  expectMissingTypedConfigAndWeeklyStorage(config);

  EXPECT_CALL(config, getInt32(StrEq("0_fnc"), _))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(config, getUInt8(StrEq("0_cfg_chng"), _))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(config, getInt32(StrEq("1_fnc"), _))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(config, getUInt8(StrEq("1_cfg_chng"), _))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(config,
              getBlob(StrEq("0_rs_cfg"),
                      _,
                      sizeof(Supla::Control::RollerShutterConfig)))
      .Times(1)
      .WillOnce(Return(false));

  pair.onLoadConfig(nullptr);
}

TEST_F(RelayRollerShutterPairFixture,
       LoadConfigFacadeBlindFunctionMakesRollerEngineReadTiltConfig) {
  ConfigMock config;
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1, true);
  pair.setWeeklyScheduleAvailable();
  int32_t primaryFunction = SUPLA_CHANNELFNC_CONTROLLINGTHEFACADEBLIND;

  EXPECT_CALL(config, init()).WillRepeatedly(Return(true));
  expectMissingSecondaryLegacyWeeklyFlag(config);
  expectMissingTypedConfigAndWeeklyStorage(config);
  EXPECT_CALL(config, getInt32(StrEq("0_fnc"), _))
      .Times(1)
      .WillOnce(DoAll(SetArgPointee<1>(primaryFunction), Return(true)));
  EXPECT_CALL(config, getUInt8(StrEq("0_cfg_chng"), _))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(config, getInt32(StrEq("1_fnc"), _))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(config, getUInt8(StrEq("1_cfg_chng"), _))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(config,
              getBlob(StrEq("0_rs_cfg"),
                      _,
                      sizeof(Supla::Control::RollerShutterConfig)))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(config,
              getBlob(StrEq("0_tilt_cfg"),
                      _,
                      sizeof(Supla::Control::TiltConfig)))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(ioMock, digitalWrite(gpio0, _)).Times(0);
  EXPECT_CALL(ioMock, digitalWrite(gpio1, _)).Times(0);

  pair.onLoadConfig(nullptr);
}

TEST_F(RelayRollerShutterPairFixture,
       LoadConfigRollerFunctionDoesNotMakeRollerEngineReadTiltConfig) {
  ConfigMock config;
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1, true);
  pair.setWeeklyScheduleAvailable();
  int32_t primaryFunction = SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER;

  EXPECT_CALL(config, init()).WillRepeatedly(Return(true));
  expectMissingSecondaryLegacyWeeklyFlag(config);
  expectMissingTypedConfigAndWeeklyStorage(config);
  EXPECT_CALL(config, getInt32(StrEq("0_fnc"), _))
      .Times(1)
      .WillOnce(DoAll(SetArgPointee<1>(primaryFunction), Return(true)));
  EXPECT_CALL(config, getUInt8(StrEq("0_cfg_chng"), _))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(config, getInt32(StrEq("1_fnc"), _))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(config, getUInt8(StrEq("1_cfg_chng"), _))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(config,
              getBlob(StrEq("0_rs_cfg"),
                      _,
                      sizeof(Supla::Control::RollerShutterConfig)))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(config,
              getBlob(StrEq("0_tilt_cfg"),
                      _,
                      sizeof(Supla::Control::TiltConfig)))
      .Times(0);
  EXPECT_CALL(ioMock, digitalWrite(gpio0, _)).Times(0);
  EXPECT_CALL(ioMock, digitalWrite(gpio1, _)).Times(0);

  pair.onLoadConfig(nullptr);
}

TEST_F(RelayRollerShutterPairFixture,
       LoadConfigStaircaseFunctionMakesRelayEngineFillStaircaseConfig) {
  ConfigMock config;
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1);
  pair.setWeeklyScheduleAvailable();
  int32_t primaryFunction = SUPLA_CHANNELFNC_STAIRCASETIMER;

  EXPECT_CALL(config, init()).WillRepeatedly(Return(true));
  expectMissingPrimaryLegacyWeeklyFlag(config);
  expectMissingSecondaryLegacyWeeklyFlag(config);
  expectMissingTypedConfigAndWeeklyStorage(config);
  EXPECT_CALL(config, getInt32(StrEq("0_fnc"), _))
      .Times(1)
      .WillOnce(DoAll(SetArgPointee<1>(primaryFunction), Return(true)));
  EXPECT_CALL(config, getUInt8(StrEq("0_cfg_chng"), _))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(config, getInt32(StrEq("1_fnc"), _))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(config, getUInt8(StrEq("1_cfg_chng"), _))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(config,
              getBlob(StrEq("0_rs_cfg"),
                      _,
                      sizeof(Supla::Control::RollerShutterConfig)))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(ioMock, digitalWrite(gpio0, _)).Times(0);
  EXPECT_CALL(ioMock, digitalWrite(gpio1, _)).Times(0);

  pair.onLoadConfig(nullptr);

  TChannelConfig_StaircaseTimer channelConfig = {};
  int size = 0;
  pair.fillChannelConfig(&channelConfig, &size, SUPLA_CONFIG_TYPE_DEFAULT);

  EXPECT_EQ(sizeof(TChannelConfig_StaircaseTimer), size);
  EXPECT_EQ(10000u, channelConfig.TimeMS);
}

TEST_F(RelayRollerShutterPairFixture,
       RemotePrimaryFunctionChangeToImpulseSetsDefaultTurnOnDuration) {
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1);
  expectRelayInitOff();
  pair.onInit();

  TSD_ChannelConfig config = {};
  config.ChannelNumber = 0;
  config.Func = SUPLA_CHANNELFNC_CONTROLLINGTHEGATE;
  config.ConfigType = SUPLA_CONFIG_TYPE_DEFAULT;

  EXPECT_CALL(ioMock, digitalWrite(gpio0, 0)).Times(testing::AtLeast(1));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 0)).Times(testing::AtLeast(1));
  pair.handleChannelConfig(&config, false);

  TSD_SuplaChannelNewValue value = {};
  value.ChannelNumber = 0;
  pair.fillSuplaChannelNewValue(&value);

  EXPECT_EQ(500u, value.DurationMS);
}

TEST_F(RelayRollerShutterPairFixture,
       RemotePrimaryFunctionChangeToImpulseDoesNotLatchOutputOn) {
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1);
  expectRelayInitOff();
  pair.onInit();

  TSD_ChannelConfig config = {};
  config.ChannelNumber = 0;
  config.Func = SUPLA_CHANNELFNC_CONTROLLINGTHEGATE;
  config.ConfigType = SUPLA_CONFIG_TYPE_DEFAULT;

  EXPECT_CALL(ioMock, digitalWrite(gpio0, 0)).Times(testing::AtLeast(1));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 0)).Times(testing::AtLeast(1));
  pair.handleChannelConfig(&config, false);

  TSD_SuplaChannelNewValue value = {};
  value.ChannelNumber = 0;
  value.value[0] = 1;
  EXPECT_CALL(ioMock, digitalWrite(gpio0, 1));
  ASSERT_EQ(pair.handleNewValueFromServer(&value), 1);

  time.advance(501);
  EXPECT_CALL(ioMock, digitalRead(gpio0)).WillRepeatedly(Return(1));
  EXPECT_CALL(ioMock, digitalWrite(gpio0, 0)).Times(testing::AtLeast(1));
  pair.iterateAlways();
  EXPECT_FALSE(pair.getChannel()->getValueBool());
}

TEST_F(RelayRollerShutterPairFixture,
       RemoteRollerFunctionChangeToImpulseSetsDefaultTurnOnDuration) {
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1);

  EXPECT_CALL(ioMock, digitalWrite(gpio0, 0)).Times(testing::AtLeast(1));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 0)).Times(testing::AtLeast(1));
  pair.setDefaultFunction(SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER);
  EXPECT_CALL(ioMock, pinMode(gpio0, OUTPUT));
  EXPECT_CALL(ioMock, pinMode(gpio1, OUTPUT));
  pair.onInit();

  TSD_ChannelConfig config = {};
  config.ChannelNumber = 0;
  config.Func = SUPLA_CHANNELFNC_CONTROLLINGTHEGATE;
  config.ConfigType = SUPLA_CONFIG_TYPE_DEFAULT;

  EXPECT_CALL(ioMock, digitalWrite(gpio0, 0)).Times(testing::AtLeast(1));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 0)).Times(testing::AtLeast(1));
  pair.handleChannelConfig(&config, false);

  TSD_SuplaChannelNewValue value = {};
  value.ChannelNumber = 0;
  pair.fillSuplaChannelNewValue(&value);

  EXPECT_EQ(500u, value.DurationMS);
  EXPECT_FALSE(pair.getChannel()->getValueBool());
  EXPECT_FALSE(pair.getSecondaryChannel()->getValueBool());
}

TEST_F(RelayRollerShutterPairFixture,
       SwitchingRelayToRollerForcesBothOutputsOffAndDisablesSecondary) {
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1);
  expectRelayInitOff();
  pair.onInit();

  TSD_SuplaChannelNewValue value = {};
  value.value[0] = 1;
  value.ChannelNumber = 0;
  EXPECT_CALL(ioMock, digitalWrite(gpio0, 1));
  pair.handleNewValueFromServer(&value);
  value.ChannelNumber = 1;
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 1));
  pair.handleNewValueFromServer(&value);

  EXPECT_CALL(ioMock, digitalWrite(gpio0, 0)).Times(testing::AtLeast(1));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 0)).Times(testing::AtLeast(1));
  pair.setDefaultFunction(SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER);

  EXPECT_TRUE(pair.getSecondaryChannel()->isStateOnlineAndNotAvailable());

  value.ChannelNumber = 1;
  value.value[0] = 1;
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 1)).Times(0);
  EXPECT_EQ(pair.handleNewValueFromServer(&value), 0);
}

TEST_F(RelayRollerShutterPairFixture,
       SwitchingRollerToRelayForcesBothOutputsOffAndEnablesSecondary) {
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1);

  EXPECT_CALL(ioMock, digitalWrite(gpio0, 0)).Times(testing::AtLeast(1));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 0)).Times(testing::AtLeast(1));
  pair.setDefaultFunction(SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER);
  pair.setDefaultFunction(SUPLA_CHANNELFNC_POWERSWITCH);

  EXPECT_FALSE(pair.getSecondaryChannel()->isStateOnlineAndNotAvailable());
  EXPECT_FALSE(pair.getChannel()->getValueBool());
  EXPECT_FALSE(pair.getSecondaryChannel()->getValueBool());
}

TEST_F(RelayRollerShutterPairFixture,
       SwitchingRollerToRelayClearsFullChannelPayloads) {
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1);
  int8_t stalePrimary[SUPLA_CHANNELVALUE_SIZE] = {-1, 2, 3, 4, 5, 6, 7, 8};
  int8_t staleSecondary[SUPLA_CHANNELVALUE_SIZE] = {1, 2, 3, 4, 5, 6, 7, 8};
  int8_t expected[SUPLA_CHANNELVALUE_SIZE] = {};

  EXPECT_CALL(ioMock, digitalWrite(gpio0, 0)).Times(testing::AtLeast(1));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 0)).Times(testing::AtLeast(1));
  pair.setDefaultFunction(SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER);
  pair.getChannel()->setNewValue(reinterpret_cast<const char *>(stalePrimary));
  pair.getSecondaryChannel()->setNewValue(
      reinterpret_cast<const char *>(staleSecondary));

  pair.setDefaultFunction(SUPLA_CHANNELFNC_POWERSWITCH);

  EXPECT_EQ(0, memcmp(channelValue(0), expected, SUPLA_CHANNELVALUE_SIZE));
  EXPECT_EQ(0, memcmp(channelValue(1), expected, SUPLA_CHANNELVALUE_SIZE));
  EXPECT_TRUE(pair.getChannel()->isUpdateReady());
  EXPECT_TRUE(pair.getSecondaryChannel()->isUpdateReady());
}

TEST_F(RelayRollerShutterPairFixture,
       SwitchingRelayToRollerClearsOldPayloadBeforePublishingRsValue) {
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1);
  int8_t stalePrimary[SUPLA_CHANNELVALUE_SIZE] = {0, 2, 3, 4, 5, 6, 7, 8};
  int8_t expected[SUPLA_CHANNELVALUE_SIZE] = {};
  TDSC_RollerShutterValue expectedRs = {};
  expectedRs.position = UNKNOWN_POSITION;
  memcpy(expected, &expectedRs, sizeof(expectedRs));

  pair.getChannel()->setNewValue(reinterpret_cast<const char *>(stalePrimary));

  EXPECT_CALL(ioMock, digitalWrite(gpio0, 0)).Times(testing::AtLeast(1));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 0)).Times(testing::AtLeast(1));
  pair.setDefaultFunction(SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER);

  EXPECT_EQ(0, memcmp(channelValue(0), expected, SUPLA_CHANNELVALUE_SIZE));
  EXPECT_TRUE(pair.getChannel()->isUpdateReady());
}

TEST_F(RelayRollerShutterPairFixture,
       SwitchingRelayToRollerDoesNotRestoreStoredRollerPosition) {
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1, true, false);
  uint8_t restoredRollerState[] = {
      0x88, 0x13, 0x00, 0x00,  // closing time 5000 ms
      0x88, 0x13, 0x00, 0x00,  // opening time 5000 ms
      40                       // current position
  };

  storage.defaultInitialization(4 + 1 + 4 + 1 + sizeof(restoredRollerState));
  EXPECT_CALL(storage, readStorage(_, _, 4, _))
      .Times(2)
      .WillRepeatedly(Return(0));
  EXPECT_CALL(storage, readStorage(_, _, 1, _))
      .Times(2)
      .WillRepeatedly(Return(0));
  EXPECT_CALL(storage, readStorage(_, _, sizeof(restoredRollerState), _))
      .WillOnce(DoAll(Invoke([&restoredRollerState](
                                 unsigned int,
                                 unsigned char *data,
                                 unsigned int,
                                 bool) {
                        memcpy(data,
                               restoredRollerState,
                               sizeof(restoredRollerState));
                        return sizeof(restoredRollerState);
                      })));
  EXPECT_CALL(storage, scheduleSave(5000, 1000));
  pair.onLoadState();

  EXPECT_CALL(ioMock, digitalWrite(gpio0, 0)).Times(testing::AtLeast(1));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 0)).Times(testing::AtLeast(1));
  pair.setDefaultFunction(SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER);

  auto value = reinterpret_cast<const TDSC_RollerShutterValue *>(
      channelValue(0));
  EXPECT_EQ(UNKNOWN_POSITION, value->position);

  TChannelConfig_RollerShutter channelConfig = {};
  int size = 0;
  pair.fillChannelConfig(&channelConfig, &size, SUPLA_CONFIG_TYPE_DEFAULT);
  EXPECT_EQ(sizeof(TChannelConfig_RollerShutter), size);
  EXPECT_EQ(5000, channelConfig.OpeningTimeMS);
  EXPECT_EQ(5000, channelConfig.ClosingTimeMS);
}

TEST_F(RelayRollerShutterPairFixture, RemapButtonKeepsAtAndOtherButton) {
  Supla::Control::Button first(button0Gpio);
  Supla::Control::Button second(button1Gpio);
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1);
  Supla::Control::ActionTrigger at;
  at.setAlwaysUseOnClick1();
  pair.attach(&first, &at, true);
  pair.attach(&second, false);
  expectButtonInit();
  expectRelayInitOff();
  pair.onInit();
  at.onInit();

  ASSERT_TRUE(pair.detach(&first));
  EXPECT_FALSE(pair.detach(&first));
  EXPECT_EQ(actionTriggerProperties(&at)->relatedChannelNumber, 0);
  EXPECT_EQ(actionTriggerProperties(&at)->disablesLocalOperation, 0);
  EXPECT_NE(first.getHandlerForClient(&at, Supla::ON_CLICK_1), nullptr);
  first.runAction(Supla::ON_CLICK_1);
  EXPECT_FALSE(pair.getChannel()->getValueBool());
  EXPECT_CALL(ioMock, digitalWrite(gpio1, HIGH)).Times(2);
  second.runAction(Supla::CONDITIONAL_ON_PRESS);

  pair.attach(&first, &at, false);
  EXPECT_EQ(actionTriggerProperties(&at)->relatedChannelNumber,
            pair.getSecondaryChannelNumber() + 1);
  first.runAction(Supla::ON_CLICK_1);
  pair.detachAll();
  EXPECT_EQ(actionTriggerProperties(&at)->relatedChannelNumber, 0);
  second.runAction(Supla::CONDITIONAL_ON_PRESS);
  first.runAction(Supla::ON_CLICK_1);
}

TEST_F(RelayRollerShutterPairFixture, DetachedButtonsStayOffAfterModeSwitch) {
  Supla::Control::Button first(button0Gpio);
  Supla::Control::Button second(button1Gpio);
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1, true, false);
  pair.attach(&first, &second);
  pair.attach(&first, false);
  EXPECT_TRUE(pair.detach(&first));
  EXPECT_CALL(ioMock, pinMode(button1Gpio, INPUT));
  EXPECT_CALL(ioMock, digitalRead(button1Gpio)).WillOnce(Return(LOW));
  expectRelayInitOff();
  pair.onInit();
  EXPECT_TRUE(pair.detach(&second));

  EXPECT_CALL(ioMock, digitalWrite(gpio0, LOW)).Times(testing::AtLeast(1));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, LOW)).Times(testing::AtLeast(1));
  pair.setDefaultFunction(SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER);
  first.runAction(Supla::CONDITIONAL_ON_PRESS);
  second.runAction(Supla::CONDITIONAL_ON_PRESS);
  pair.onTimer();
  EXPECT_FALSE(pair.getRollerShutter()->inMove());
}
