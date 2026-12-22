// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include <SuplaDevice.h>
#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <network_client_mock.h>
#include <srpc_mock.h>
#include <supla/actions.h>
#include <supla/channels/channel.h>
#include <supla/correction.h>
#include <supla/events.h>
#include <supla-common/log.h>
#include <supla/protocol/supla_srpc.h>

#include "supla/device/register_device.h"

extern "C" const char *supla_test_get_last_log();
extern "C" void supla_test_clear_last_log();

class ChannelTestsFixture : public ::testing::Test {
 protected:
  virtual void SetUp() {
    Supla::Channel::resetToDefaults();
  }

  virtual void TearDown() {
    Supla::Channel::resetToDefaults();
  }
};

class ActionHandlerMock : public Supla::ActionHandler {
 public:
  MOCK_METHOD(void, handleAction, (int, int), (override));
};

using ::testing::ElementsAreArray;

TEST_F(ChannelTestsFixture, ShadingValuesDoNotProduceRelayDiagnostics) {
  Supla::Channel channel;
  channel.setType(SUPLA_CHANNELTYPE_RELAY);
  for (auto function : {SUPLA_BIT_FUNC_CONTROLLINGTHEROLLERSHUTTER,
                        SUPLA_BIT_FUNC_CONTROLLINGTHEFACADEBLIND,
                        SUPLA_BIT_FUNC_CONTROLLINGTHEROOFWINDOW,
                        SUPLA_BIT_FUNC_TERRACE_AWNING,
                        SUPLA_BIT_FUNC_ROLLER_GARAGE_DOOR,
                        SUPLA_BIT_FUNC_CURTAIN,
                        SUPLA_BIT_FUNC_PROJECTOR_SCREEN,
                        SUPLA_BIT_FUNC_VERTICAL_BLIND}) {
    SCOPED_TRACE(function);
    channel.setFuncList(function);
    channel.clearValue();
    TDSC_FacadeBlindValue shading = {};
    shading.position = -1;
    shading.tilt = -1;
    shading.flags = RS_VALUE_FLAG_TILT_IS_SET;
    supla_test_clear_last_log();
    ASSERT_TRUE(channel.setNewValue(reinterpret_cast<const char *>(&shading)));
    EXPECT_STREQ(supla_test_get_last_log(), "");
    channel.sendUpdate();
    EXPECT_STREQ(supla_test_get_last_log(), "");
    EXPECT_EQ(memcmp(channel.getValuePtr(), &shading, sizeof(shading)), 0);
  }
}

TEST_F(ChannelTestsFixture, PlainRelayLogsValueOnceOnUpdate) {
  Supla::Channel channel;
  channel.setType(SUPLA_CHANNELTYPE_RELAY);
  channel.setFuncList(SUPLA_BIT_FUNC_POWERSWITCH);
  char rawValue[SUPLA_CHANNELVALUE_SIZE] = {};
  auto *relay = reinterpret_cast<TRelayChannel_Value *>(rawValue);
  relay->hi = 1;
  relay->RelayMode = SUPLA_RELAY_MODE_FORCED_ON;
  relay->flags = SUPLA_RELAY_FLAG_WEEKLY_SCHEDULE_ENABLED;
  supla_test_clear_last_log();
  ASSERT_TRUE(channel.setNewValue(rawValue));
  EXPECT_STREQ(supla_test_get_last_log(), "");
  channel.sendUpdate();
  EXPECT_THAT(supla_test_get_last_log(), testing::HasSubstr(
      "relay update: value=1 mode=3"));
}

TEST_F(ChannelTestsFixture, MixedRelayLogsOnlyInRelayMode) {
  Supla::Channel channel;
  channel.setType(SUPLA_CHANNELTYPE_RELAY);
  channel.setFuncList(SUPLA_BIT_FUNC_LIGHTSWITCH |
                      SUPLA_BIT_FUNC_CONTROLLINGTHEROLLERSHUTTER);
  channel.setDefaultFunction(SUPLA_CHANNELFNC_LIGHTSWITCH);
  channel.setNewValue(true);
  supla_test_clear_last_log();
  channel.sendUpdate();
  EXPECT_THAT(supla_test_get_last_log(), testing::HasSubstr("relay update:"));

  channel.setDefaultFunction(SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER);
  TDSC_RollerShutterValue shutter = {};
  shutter.position = 50;
  channel.setNewValue(shutter);
  ASSERT_TRUE(channel.isUpdateReady());
  supla_test_clear_last_log();
  channel.sendUpdate();
  EXPECT_STREQ(supla_test_get_last_log(), "");
}

TEST_F(ChannelTestsFixture, ClearValueClearsPayloadAndValidity) {
  Supla::Channel channel;
  int8_t rawValue[SUPLA_CHANNELVALUE_SIZE] = {1, 2, 3, 4, 5, 6, 7, 8};
  int8_t emptyValue[SUPLA_CHANNELVALUE_SIZE] = {};

  channel.clearValue();
  EXPECT_FALSE(channel.isUpdateReady());

  ASSERT_TRUE(channel.setNewValue(reinterpret_cast<const char *>(rawValue)));
  channel.clearSendValue();
  channel.setValidityTimeSec(123);

  channel.clearValue();

  EXPECT_TRUE(channel.isUpdateReady());
  EXPECT_EQ(0,
            memcmp(channel.getValuePtr(), emptyValue, SUPLA_CHANNELVALUE_SIZE));

  TDS_SuplaDeviceChannel_E deviceChannel = {};
  channel.fillDeviceChannelStruct(&deviceChannel);
  EXPECT_EQ(deviceChannel.ValueValidityTimeSec, 0);
  EXPECT_EQ(0,
            memcmp(deviceChannel.value, emptyValue, SUPLA_CHANNELVALUE_SIZE));
}

TEST_F(ChannelTestsFixture, ValidityTimeControlsSleepingState) {
  Supla::Channel channel;

  channel.setValidityTimeSec(0);
  EXPECT_FALSE(channel.isSleepingEnabled());
  EXPECT_EQ(channel.getValidityTimeSec(), 0U);

  channel.setValidityTimeSec(123);
  EXPECT_TRUE(channel.isSleepingEnabled());
  EXPECT_EQ(channel.getValidityTimeSec(), 123U);
}

TEST_F(ChannelTestsFixture, ChannelMethods) {
  Supla::Channel first;
  Supla::Channel second;

  EXPECT_EQ(first.getChannelNumber(), 0);
  EXPECT_EQ(second.getChannelNumber(), 1);

  EXPECT_EQ(first.isExtended(), false);
  EXPECT_EQ(first.isUpdateReady(), false);
  EXPECT_EQ(first.getChannelType(), 0);
  EXPECT_EQ(first.getExtValue(), nullptr);

  int number = first.getChannelNumber();
  char emptyArray[SUPLA_CHANNELVALUE_SIZE] = {};
  EXPECT_EQ(number, Supla::RegisterDevice::getChannelNumber(number));
  EXPECT_EQ(Supla::RegisterDevice::getChannelType(number), 0);
  EXPECT_EQ(Supla::RegisterDevice::getChannelFunctionList(number), 0);
  EXPECT_EQ(Supla::RegisterDevice::getChannelDefaultFunction(number), 0);
  EXPECT_EQ(Supla::RegisterDevice::getChannelFlags(number),
            SUPLA_CHANNEL_FLAG_CHANNELSTATE);
  EXPECT_EQ(0,
            memcmp(Supla::RegisterDevice::getChannelValuePtr(number),
                   emptyArray,
                   SUPLA_CHANNELVALUE_SIZE));

  first.setType(SUPLA_CHANNELTYPE_HVAC);
  EXPECT_EQ(first.getChannelType(), SUPLA_CHANNELTYPE_HVAC);
  EXPECT_EQ(Supla::RegisterDevice::getChannelType(number),
            SUPLA_CHANNELTYPE_HVAC);

  first.setDefault(14);
  EXPECT_EQ(Supla::RegisterDevice::getChannelDefaultFunction(number), 14);

  first.setFlag(2);
  EXPECT_EQ(Supla::RegisterDevice::getChannelFlags(number),
            SUPLA_CHANNEL_FLAG_CHANNELSTATE | 2);

  first.setFlag(4);
  EXPECT_EQ(Supla::RegisterDevice::getChannelFlags(number),
            SUPLA_CHANNEL_FLAG_CHANNELSTATE | 2 | 4);

  first.unsetFlag(2);
  EXPECT_EQ(Supla::RegisterDevice::getChannelFlags(number),
            SUPLA_CHANNEL_FLAG_CHANNELSTATE | 4);

  first.unsetFlag(SUPLA_CHANNEL_FLAG_CHANNELSTATE);
  EXPECT_EQ(Supla::RegisterDevice::getChannelFlags(number), 4);

  first.setFuncList(11);
  EXPECT_EQ(Supla::RegisterDevice::getChannelFunctionList(number), 11);
}

TEST_F(ChannelTestsFixture, RelayFunctionValidationUsesFunctionListBits) {
  struct FunctionMapping {
    uint32_t function;
    uint32_t functionBit;
  };

  const FunctionMapping mappings[] = {
      {SUPLA_CHANNELFNC_CONTROLLINGTHEGATEWAYLOCK,
       SUPLA_BIT_FUNC_CONTROLLINGTHEGATEWAYLOCK},
      {SUPLA_CHANNELFNC_CONTROLLINGTHEGATE, SUPLA_BIT_FUNC_CONTROLLINGTHEGATE},
      {SUPLA_CHANNELFNC_CONTROLLINGTHEGARAGEDOOR,
       SUPLA_BIT_FUNC_CONTROLLINGTHEGARAGEDOOR},
      {SUPLA_CHANNELFNC_CONTROLLINGTHEDOORLOCK,
       SUPLA_BIT_FUNC_CONTROLLINGTHEDOORLOCK},
      {SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER,
       SUPLA_BIT_FUNC_CONTROLLINGTHEROLLERSHUTTER},
      {SUPLA_CHANNELFNC_CONTROLLINGTHEROOFWINDOW,
       SUPLA_BIT_FUNC_CONTROLLINGTHEROOFWINDOW},
      {SUPLA_CHANNELFNC_POWERSWITCH, SUPLA_BIT_FUNC_POWERSWITCH},
      {SUPLA_CHANNELFNC_LIGHTSWITCH, SUPLA_BIT_FUNC_LIGHTSWITCH},
      {SUPLA_CHANNELFNC_STAIRCASETIMER, SUPLA_BIT_FUNC_STAIRCASETIMER},
      {SUPLA_CHANNELFNC_CONTROLLINGTHEFACADEBLIND,
       SUPLA_BIT_FUNC_CONTROLLINGTHEFACADEBLIND},
      {SUPLA_CHANNELFNC_TERRACE_AWNING, SUPLA_BIT_FUNC_TERRACE_AWNING},
      {SUPLA_CHANNELFNC_PROJECTOR_SCREEN, SUPLA_BIT_FUNC_PROJECTOR_SCREEN},
      {SUPLA_CHANNELFNC_CURTAIN, SUPLA_BIT_FUNC_CURTAIN},
      {SUPLA_CHANNELFNC_VERTICAL_BLIND, SUPLA_BIT_FUNC_VERTICAL_BLIND},
      {SUPLA_CHANNELFNC_ROLLER_GARAGE_DOOR, SUPLA_BIT_FUNC_ROLLER_GARAGE_DOOR},
      {SUPLA_CHANNELFNC_PUMPSWITCH, SUPLA_BIT_FUNC_PUMPSWITCH},
      {SUPLA_CHANNELFNC_HEATORCOLDSOURCESWITCH,
       SUPLA_BIT_FUNC_HEATORCOLDSOURCESWITCH},
  };

  Supla::Channel channel;
  channel.setType(SUPLA_CHANNELTYPE_RELAY);

  channel.setFuncList(0);
  for (const auto &mapping : mappings) {
    EXPECT_FALSE(channel.isFunctionValid(mapping.function));
  }

  for (const auto &selected : mappings) {
    channel.setFuncList(selected.functionBit);
    for (const auto &mapping : mappings) {
      EXPECT_EQ(channel.isFunctionValid(mapping.function),
                mapping.function == selected.function);
    }
  }
}

TEST_F(ChannelTestsFixture, ChannelNumberOffset) {
  Supla::Channel::setStartingChannelNumber(10);

  EXPECT_EQ(Supla::RegisterDevice::getNextFreeChannelNumber(), 10);
  EXPECT_EQ(Supla::RegisterDevice::getFreeChannelCount(),
            SUPLA_CHANNELMAXCOUNT - 10);
  EXPECT_TRUE(Supla::RegisterDevice::hasFreeChannelCount(2));

  Supla::Channel first;
  Supla::Channel second;

  EXPECT_EQ(first.getChannelNumber(), 10);
  EXPECT_EQ(second.getChannelNumber(), 11);
  EXPECT_EQ(Supla::RegisterDevice::getFreeChannelCount(),
            SUPLA_CHANNELMAXCOUNT - 12);
}

TEST_F(ChannelTestsFixture, FreeChannelCountUsesGaps) {
  Supla::Channel first(0);
  Supla::Channel second(2);

  EXPECT_EQ(Supla::RegisterDevice::getFreeChannelCount(),
            SUPLA_CHANNELMAXCOUNT - 2);
  EXPECT_TRUE(
      Supla::RegisterDevice::hasFreeChannelCount(SUPLA_CHANNELMAXCOUNT - 2));
  EXPECT_FALSE(
      Supla::RegisterDevice::hasFreeChannelCount(SUPLA_CHANNELMAXCOUNT - 1));
}

TEST_F(ChannelTestsFixture, SetNewValue) {
  Supla::Channel channel;
  int number = channel.getChannelNumber();
  char emptyArray[SUPLA_CHANNELVALUE_SIZE] = {};

  EXPECT_EQ(0,
            memcmp(Supla::RegisterDevice::getChannelValuePtr(number),
                   emptyArray,
                   SUPLA_CHANNELVALUE_SIZE));
  EXPECT_FALSE(channel.isUpdateReady());

  char array[SUPLA_CHANNELVALUE_SIZE] = {0, 1, 2, 3, 4, 5, 6, 7};
  channel.setNewValue(array);
  EXPECT_EQ(0,
            memcmp(Supla::RegisterDevice::getChannelValuePtr(number),
                   array,
                   SUPLA_CHANNELVALUE_SIZE));
  EXPECT_TRUE(channel.isUpdateReady());

  channel.clearSendValue();
  EXPECT_FALSE(channel.isUpdateReady());

  channel.setNewValue(array);
  EXPECT_EQ(0,
            memcmp(Supla::RegisterDevice::getChannelValuePtr(number),
                   array,
                   SUPLA_CHANNELVALUE_SIZE));
  EXPECT_FALSE(channel.isUpdateReady());

  array[4] = 15;
  channel.setNewValue(array);
  EXPECT_EQ(0,
            memcmp(Supla::RegisterDevice::getChannelValuePtr(number),
                   array,
                   SUPLA_CHANNELVALUE_SIZE));
  EXPECT_TRUE(channel.isUpdateReady());

  ASSERT_EQ(sizeof(double), 8);
  double temp = 3.1415;
  channel.setNewValue(temp);
  EXPECT_EQ(0,
            memcmp(Supla::RegisterDevice::getChannelValuePtr(number),
                   &temp,
                   SUPLA_CHANNELVALUE_SIZE));
  EXPECT_TRUE(channel.isUpdateReady());
  channel.clearSendValue();

  char arrayBool[SUPLA_CHANNELVALUE_SIZE] = {};
  channel.setNewValue(arrayBool);
  channel.clearSendValue();

  arrayBool[0] = true;
  channel.setNewValue(true);
  EXPECT_EQ(0,
            memcmp(Supla::RegisterDevice::getChannelValuePtr(number),
                   arrayBool,
                   SUPLA_CHANNELVALUE_SIZE));
  EXPECT_TRUE(channel.isUpdateReady());
  channel.clearSendValue();

  channel.setNewValue(false);
  arrayBool[0] = false;
  EXPECT_EQ(0,
            memcmp(Supla::RegisterDevice::getChannelValuePtr(number),
                   arrayBool,
                   SUPLA_CHANNELVALUE_SIZE));
  EXPECT_TRUE(channel.isUpdateReady());
  channel.clearSendValue();

  int value = 1234;
  ASSERT_EQ(sizeof(int), 4);
  channel.setNewValue(value);
  EXPECT_EQ(0,
            memcmp(Supla::RegisterDevice::getChannelValuePtr(number),
                   &value,
                   sizeof(int)));
  EXPECT_TRUE(channel.isUpdateReady());
  channel.clearSendValue();

  uint64_t value64 = 124346;
  ASSERT_EQ(sizeof(value64), 8);
  channel.setNewValue(value64);
  EXPECT_EQ(0,
            memcmp(Supla::RegisterDevice::getChannelValuePtr(number),
                   &value64,
                   sizeof(value64)));
  EXPECT_TRUE(channel.isUpdateReady());
  channel.clearSendValue();

  double humi = 95.2234123;
  temp = 23.443322;

  int expectedTemp = temp * 1000;
  int expectedHumi = humi * 1000;

  channel.setNewValue(temp, humi);
  EXPECT_EQ(0,
            memcmp(Supla::RegisterDevice::getChannelValuePtr(number),
                   &expectedTemp,
                   sizeof(expectedTemp)));
  EXPECT_EQ(0,
            memcmp(&(Supla::RegisterDevice::getChannelValuePtr(number)[4]),
                   &expectedHumi,
                   sizeof(expectedHumi)));
  EXPECT_TRUE(channel.isUpdateReady());
  channel.clearSendValue();

  // RGBW (cct) channel setting
  channel.setNewValue(1, 2, 3, 4, 5, 6);
  char rgbwArray[SUPLA_CHANNELVALUE_SIZE] = {5, 4, 3, 2, 1, 0, 0, 6};
  EXPECT_EQ(0,
            memcmp(Supla::RegisterDevice::getChannelValuePtr(number),
                   rgbwArray,
                   SUPLA_CHANNELVALUE_SIZE));
  EXPECT_TRUE(channel.isUpdateReady());
  channel.clearSendValue();

  TElectricityMeter_ExtendedValue_V3 emVal = {};
  TElectricityMeter_Value expectedValue = {};

  emVal.m_count = 1;
  emVal.measured_values |= EM_VAR_FORWARD_ACTIVE_ENERGY;
  emVal.total_forward_active_energy[0] = 1000;
  emVal.total_forward_active_energy[1] = 2000;
  emVal.total_forward_active_energy[2] = 4000;

  expectedValue.total_forward_active_energy = (1000 + 2000 + 4000) / 1000;

  channel.setNewValue(emVal);
  EXPECT_EQ(0,
            memcmp(Supla::RegisterDevice::getChannelValuePtr(number),
                   &expectedValue,
                   sizeof(expectedValue)));
  EXPECT_TRUE(channel.isUpdateReady());
  channel.clearSendValue();

  emVal.measured_values |= EM_VAR_VOLTAGE;
  emVal.m[0].voltage[0] = 10;
  emVal.m[0].voltage[1] = 0;
  emVal.m[0].voltage[2] = 0;

  expectedValue.flags = 0;
  expectedValue.flags |= EM_VALUE_FLAG_PHASE1_ON;

  channel.setNewValue(emVal);
  EXPECT_EQ(0,
            memcmp(Supla::RegisterDevice::getChannelValuePtr(number),
                   &expectedValue,
                   sizeof(expectedValue)));
  EXPECT_TRUE(channel.isUpdateReady());
  channel.clearSendValue();

  emVal.m[0].voltage[0] = 0;
  emVal.m[0].voltage[1] = 20;
  emVal.m[0].voltage[2] = 0;

  expectedValue.flags = 0;
  expectedValue.flags |= EM_VALUE_FLAG_PHASE2_ON;

  channel.setNewValue(emVal);
  EXPECT_EQ(0,
            memcmp(Supla::RegisterDevice::getChannelValuePtr(number),
                   &expectedValue,
                   sizeof(expectedValue)));
  EXPECT_TRUE(channel.isUpdateReady());
  channel.clearSendValue();

  emVal.m[0].voltage[0] = 0;
  emVal.m[0].voltage[1] = 0;
  emVal.m[0].voltage[2] = 300;

  expectedValue.flags = 0;
  expectedValue.flags |= EM_VALUE_FLAG_PHASE3_ON;

  channel.setNewValue(emVal);
  EXPECT_EQ(0,
            memcmp(Supla::RegisterDevice::getChannelValuePtr(number),
                   &expectedValue,
                   sizeof(expectedValue)));
  EXPECT_TRUE(channel.isUpdateReady());
  channel.clearSendValue();

  emVal.m[0].voltage[0] = 10;
  emVal.m[0].voltage[1] = 0;
  emVal.m[0].voltage[2] = 540;

  expectedValue.flags = 0;
  expectedValue.flags |= EM_VALUE_FLAG_PHASE1_ON | EM_VALUE_FLAG_PHASE3_ON;

  channel.setNewValue(emVal);
  EXPECT_EQ(0,
            memcmp(Supla::RegisterDevice::getChannelValuePtr(number),
                   &expectedValue,
                   sizeof(expectedValue)));
  EXPECT_TRUE(channel.isUpdateReady());
  channel.clearSendValue();

  emVal.m[0].voltage[0] = 10;
  emVal.m[0].voltage[1] = 230;
  emVal.m[0].voltage[2] = 540;

  expectedValue.flags = 0;
  expectedValue.flags |= EM_VALUE_FLAG_PHASE1_ON | EM_VALUE_FLAG_PHASE3_ON |
                         EM_VALUE_FLAG_PHASE2_ON;

  channel.setNewValue(emVal);
  EXPECT_EQ(0,
            memcmp(Supla::RegisterDevice::getChannelValuePtr(number),
                   &expectedValue,
                   sizeof(expectedValue)));
  EXPECT_TRUE(channel.isUpdateReady());
  channel.clearSendValue();
}

TEST_F(ChannelTestsFixture, ChannelValueGetters) {
  Supla::Channel channel;

  EXPECT_DOUBLE_EQ(channel.getValueDouble(), 0);

  double pi = 3.1415;
  channel.setNewValue(pi);
  EXPECT_DOUBLE_EQ(channel.getValueDouble(), pi);

  double e = 2.71828;
  channel.setNewValue(pi, e);
  EXPECT_NEAR(channel.getValueDoubleFirst(), pi, 0.001);
  EXPECT_NEAR(channel.getValueDoubleSecond(), e, 0.001);

  int valueInt = 2021;
  channel.setNewValue(valueInt);
  EXPECT_EQ(channel.getValueInt32(), valueInt);

  uint64_t valueInt64 = 202013012021000;
  channel.setNewValue(valueInt64);
  EXPECT_EQ(channel.getValueInt64(), valueInt64);

  channel.setNewValue(true);
  EXPECT_TRUE(channel.getValueBool());

  channel.setNewValue(false);
  EXPECT_FALSE(channel.getValueBool());

  uint8_t red = 10, green = 20, blue = 30, colorBright = 50, bright = 90;
  uint8_t whiteTemperature = 50;
  channel.setNewValue(red, green, blue, colorBright, bright, whiteTemperature);
  EXPECT_EQ(channel.getValueRed(), red);
  EXPECT_EQ(channel.getValueGreen(), green);
  EXPECT_EQ(channel.getValueBlue(), blue);
  EXPECT_EQ(channel.getValueColorBrightness(), colorBright);
  EXPECT_EQ(channel.getValueBrightness(), bright);
  EXPECT_EQ(channel.getValueWhiteTemperature(), whiteTemperature);
}

class SuplaSrpcStub : public Supla::Protocol::SuplaSrpc {
 public:
  explicit SuplaSrpcStub(SuplaDeviceClass *sdc)
      : Supla::Protocol::SuplaSrpc(sdc) {
  }

  void setRegisteredAndReady() {
    registered = 1;
  }
};

TEST_F(ChannelTestsFixture, SendUpdateTest) {
  SuplaDeviceClass sd;
  SuplaSrpcStub *suplaSrpc = nullptr;
  suplaSrpc = new SuplaSrpcStub(&sd);
  suplaSrpc->setRegisteredAndReady();
  Supla::Channel channel;
  ::testing::InSequence seq;
  SrpcMock srpc;

  char array[SUPLA_CHANNELVALUE_SIZE] = {};
  array[0] = 1;

  EXPECT_CALL(srpc, valueChanged(nullptr, 0, ElementsAreArray(array), 0, 0));

  EXPECT_FALSE(channel.isUpdateReady());
  channel.sendUpdate();
  channel.setNewValue(true);
  EXPECT_TRUE(channel.isUpdateReady());
  channel.sendUpdate();
  EXPECT_FALSE(channel.isUpdateReady());
  delete suplaSrpc;
}

TEST_F(ChannelTestsFixture, BoolChannelWithLocalActions) {
  Supla::Channel ch1;

  ::testing::InSequence seq;
  ActionHandlerMock mock1;
  ActionHandlerMock mock2;
  SrpcMock srpc;

  int action1 = 11;
  int action2 = 12;
  int action3 = 13;

  EXPECT_CALL(mock1, handleAction(Supla::ON_TURN_ON, action1));
  EXPECT_CALL(mock1, handleAction(Supla::ON_TURN_OFF, action2));
  EXPECT_CALL(mock1, handleAction(Supla::ON_TURN_ON, action1));
  EXPECT_CALL(mock1, handleAction(Supla::ON_CHANGE, action3));
  EXPECT_CALL(mock2, handleAction).Times(0);

  ch1.addAction(action1, mock1, Supla::ON_TURN_ON);
  ch1.addAction(action2, mock1, Supla::ON_TURN_OFF);

  ch1.setNewValue(true);
  ch1.setNewValue(false);
  ch1.setNewValue(false);  // nothing should be called on mocks
  ch1.setNewValue(false);  // nothing should be called on mocks

  ch1.addAction(action3, mock1, Supla::ON_CHANGE);
  ch1.setNewValue(true);
  ch1.setNewValue(true);  // nothing should be called on mocks
  ch1.setNewValue(true);  // nothing should be called on mocks
}

TEST_F(ChannelTestsFixture, RelayWeeklyScheduleFlagRunsLocalActionsOnChange) {
  Supla::Channel channel;
  channel.setType(SUPLA_CHANNELTYPE_RELAY);
  ActionHandlerMock mock;
  ::testing::InSequence seq;
  EXPECT_CALL(mock, handleAction(Supla::ON_WEEKLY_SCHEDULE_ENABLED, 1));
  EXPECT_CALL(mock, handleAction(Supla::ON_WEEKLY_SCHEDULE_DISABLED, 2));
  channel.addAction(1, mock, Supla::ON_WEEKLY_SCHEDULE_ENABLED);
  channel.addAction(2, mock, Supla::ON_WEEKLY_SCHEDULE_DISABLED);

  channel.setRelayWeeklyScheduleEnabled(true);
  channel.setRelayWeeklyScheduleEnabled(true);  // no change, no event
  channel.setRelayWeeklyScheduleEnabled(false);
  channel.setRelayWeeklyScheduleEnabled(false);  // no change, no event
}

TEST_F(ChannelTestsFixture, Int32ChannelWithLocalActions) {
  Supla::Channel ch1;

  ::testing::InSequence seq;
  ActionHandlerMock mock1;
  ActionHandlerMock mock2;
  SrpcMock srpc;

  int action1 = 11;

  EXPECT_CALL(mock1, handleAction(Supla::ON_CHANGE, action1));
  EXPECT_CALL(mock1, handleAction(Supla::ON_CHANGE, action1));
  EXPECT_CALL(mock1, handleAction(Supla::ON_CHANGE, action1));
  EXPECT_CALL(mock2, handleAction).Times(0);

  ch1.addAction(action1, mock1, Supla::ON_CHANGE);

  _supla_int_t value = 15;

  ch1.setNewValue(value);
  ch1.setNewValue(value);

  value++;
  ch1.setNewValue(value);

  value++;
  ch1.setNewValue(value);
  ch1.setNewValue(value);
  ch1.setNewValue(value);
}

TEST_F(ChannelTestsFixture, Int64ChannelWithLocalActions) {
  Supla::Channel ch1;

  ::testing::InSequence seq;
  ActionHandlerMock mock1;
  ActionHandlerMock mock2;
  SrpcMock srpc;

  int action1 = 11;

  EXPECT_CALL(mock1, handleAction(Supla::ON_CHANGE, action1));
  EXPECT_CALL(mock1, handleAction(Supla::ON_CHANGE, action1));
  EXPECT_CALL(mock1, handleAction(Supla::ON_CHANGE, action1));
  EXPECT_CALL(mock2, handleAction).Times(0);

  ch1.addAction(action1, mock1, Supla::ON_CHANGE);

  uint64_t value = 15;

  ch1.setNewValue(value);
  ch1.setNewValue(value);

  value++;
  ch1.setNewValue(value);

  value++;
  ch1.setNewValue(value);
  ch1.setNewValue(value);
  ch1.setNewValue(value);
}

TEST_F(ChannelTestsFixture, DoubleChannelWithLocalActions) {
  Supla::Channel ch1;

  ::testing::InSequence seq;
  ActionHandlerMock mock1;
  ActionHandlerMock mock2;
  SrpcMock srpc;

  int action1 = 11;

  EXPECT_CALL(mock1, handleAction(Supla::ON_CHANGE, action1));
  EXPECT_CALL(mock1, handleAction(Supla::ON_CHANGE, action1));
  EXPECT_CALL(mock1, handleAction(Supla::ON_CHANGE, action1));
  EXPECT_CALL(mock2, handleAction).Times(0);

  ch1.addAction(action1, mock1, Supla::ON_CHANGE);

  double value = 3.1415;

  ch1.setNewValue(value);
  ch1.setNewValue(value);

  value += 1.2;
  ch1.setNewValue(value);

  value += 1.2;
  ch1.setNewValue(value);
  ch1.setNewValue(value);
  ch1.setNewValue(value);
}

TEST_F(ChannelTestsFixture, DoubleValueLogPreservesNegativeFractionSign) {
  Supla::Channel channel;
  const int oldLogLevel = supla_log_get_level();
  supla_log_set_level(LOG_DEBUG);

  supla_test_clear_last_log();
  channel.setNewValue(-0.23);
  EXPECT_STREQ(supla_test_get_last_log(),
               "Channel[0] value changed to -0.23");

  supla_test_clear_last_log();
  channel.setNewValue(0.23);
  EXPECT_STREQ(supla_test_get_last_log(),
               "Channel[0] value changed to 0.23");

  supla_test_clear_last_log();
  channel.setNewValue(-12.34);
  EXPECT_STREQ(supla_test_get_last_log(),
               "Channel[0] value changed to -12.34");

  supla_log_set_level(oldLogLevel);
}

TEST_F(ChannelTestsFixture, DoubleFloatChannelWithLocalActions) {
  Supla::Channel ch1;

  ::testing::InSequence seq;
  ActionHandlerMock mock1;
  ActionHandlerMock mock2;
  SrpcMock srpc;

  int action1 = 11;

  EXPECT_CALL(mock1, handleAction(Supla::ON_CHANGE, action1));
  EXPECT_CALL(mock1, handleAction(Supla::ON_CHANGE, action1));
  EXPECT_CALL(mock1, handleAction(Supla::ON_CHANGE, action1));
  EXPECT_CALL(mock2, handleAction).Times(0);

  ch1.addAction(action1, mock1, Supla::ON_CHANGE);

  float value1 = 3.1415;
  float value2 = 2.5;

  ch1.setNewValue(value1, value2);
  ch1.setNewValue(value1, value2);

  value1 += 1.2;
  ch1.setNewValue(value1, value2);

  value2 += 1.2;
  ch1.setNewValue(value1, value2);
  ch1.setNewValue(value1, value2);
  ch1.setNewValue(value1, value2);
}

TEST_F(ChannelTestsFixture, RgbwChannelWithLocalActions) {
  Supla::Channel ch1;

  ActionHandlerMock mock1;
  ActionHandlerMock mock2;
  SrpcMock srpc;

  EXPECT_CALL(mock1, handleAction(Supla::ON_CHANGE, Supla::ON_CHANGE)).Times(6);
  EXPECT_CALL(mock1,
              handleAction(Supla::ON_DIMMER_BRIGHTNESS_CHANGE,
                           Supla::ON_DIMMER_BRIGHTNESS_CHANGE))
      .Times(3);
  EXPECT_CALL(mock1,
              handleAction(Supla::ON_COLOR_BRIGHTNESS_CHANGE,
                           Supla::ON_COLOR_BRIGHTNESS_CHANGE))
      .Times(2);
  EXPECT_CALL(mock1,
              handleAction(Supla::ON_DIMMER_TURN_ON, Supla::ON_DIMMER_TURN_ON));
  EXPECT_CALL(mock1,
              handleAction(Supla::ON_COLOR_TURN_ON, Supla::ON_COLOR_TURN_ON));
  EXPECT_CALL(mock1,
              handleAction(Supla::ON_RED_TURN_ON, Supla::ON_RED_TURN_ON));
  EXPECT_CALL(mock1,
              handleAction(Supla::ON_GREEN_TURN_ON, Supla::ON_GREEN_TURN_ON));
  EXPECT_CALL(mock1,
              handleAction(Supla::ON_GREEN_TURN_OFF, Supla::ON_GREEN_TURN_OFF));
  EXPECT_CALL(mock1,
              handleAction(Supla::ON_BLUE_TURN_ON, Supla::ON_BLUE_TURN_ON));
  EXPECT_CALL(mock1, handleAction(Supla::ON_RED_CHANGE, Supla::ON_RED_CHANGE));
  EXPECT_CALL(mock1,
              handleAction(Supla::ON_RED_TURN_OFF, Supla::ON_RED_TURN_OFF));
  EXPECT_CALL(mock1,
              handleAction(Supla::ON_GREEN_CHANGE, Supla::ON_GREEN_CHANGE))
      .Times(3);
  EXPECT_CALL(mock1, handleAction(Supla::ON_BLUE_CHANGE, Supla::ON_BLUE_CHANGE))
      .Times(2);
  EXPECT_CALL(mock1,
              handleAction(Supla::ON_BLUE_TURN_OFF, Supla::ON_BLUE_TURN_OFF));
  EXPECT_CALL(mock1, handleAction(Supla::ON_TURN_ON, Supla::ON_TURN_ON));
  EXPECT_CALL(mock1, handleAction(Supla::ON_TURN_OFF, Supla::ON_TURN_OFF))
      .Times(2);
  EXPECT_CALL(
      mock1,
      handleAction(Supla::ON_DIMMER_TURN_OFF, Supla::ON_DIMMER_TURN_OFF));
  EXPECT_CALL(mock1,
              handleAction(Supla::ON_COLOR_TURN_OFF, Supla::ON_COLOR_TURN_OFF));

  EXPECT_CALL(mock2, handleAction).Times(0);

  // We add action the same as event, just to keep it simpler to read. In
  // real application events are not used as actions, but since those are
  // just integers we can use them here.
  ch1.addAction(Supla::ON_CHANGE, mock1, Supla::ON_CHANGE);
  ch1.addAction(Supla::ON_DIMMER_TURN_ON, mock1, Supla::ON_DIMMER_TURN_ON);
  ch1.addAction(Supla::ON_DIMMER_TURN_OFF, mock1, Supla::ON_DIMMER_TURN_OFF);
  ch1.addAction(Supla::ON_DIMMER_BRIGHTNESS_CHANGE,
                mock1,
                Supla::ON_DIMMER_BRIGHTNESS_CHANGE);
  ch1.addAction(Supla::ON_COLOR_TURN_ON, mock1, Supla::ON_COLOR_TURN_ON);
  ch1.addAction(Supla::ON_COLOR_TURN_OFF, mock1, Supla::ON_COLOR_TURN_OFF);
  ch1.addAction(Supla::ON_COLOR_BRIGHTNESS_CHANGE,
                mock1,
                Supla::ON_COLOR_BRIGHTNESS_CHANGE);
  ch1.addAction(Supla::ON_RED_TURN_ON, mock1, Supla::ON_RED_TURN_ON);
  ch1.addAction(Supla::ON_RED_TURN_OFF, mock1, Supla::ON_RED_TURN_OFF);
  ch1.addAction(Supla::ON_RED_CHANGE, mock1, Supla::ON_RED_CHANGE);
  ch1.addAction(Supla::ON_GREEN_TURN_ON, mock1, Supla::ON_GREEN_TURN_ON);
  ch1.addAction(Supla::ON_GREEN_TURN_OFF, mock1, Supla::ON_GREEN_TURN_OFF);
  ch1.addAction(Supla::ON_GREEN_CHANGE, mock1, Supla::ON_GREEN_CHANGE);
  ch1.addAction(Supla::ON_BLUE_TURN_ON, mock1, Supla::ON_BLUE_TURN_ON);
  ch1.addAction(Supla::ON_BLUE_TURN_OFF, mock1, Supla::ON_BLUE_TURN_OFF);
  ch1.addAction(Supla::ON_BLUE_CHANGE, mock1, Supla::ON_BLUE_CHANGE);
  ch1.addAction(Supla::ON_TURN_ON, mock1, Supla::ON_TURN_ON);
  ch1.addAction(Supla::ON_TURN_OFF, mock1, Supla::ON_TURN_OFF);

  ch1.setNewValue(10, 20, 30, 90, 80, 0);
  ch1.setNewValue(10, 20, 30, 90, 80, 0);

  ch1.setNewValue(10, 21, 30, 90, 80, 0);
  ch1.setNewValue(10, 20, 30, 90, 81, 0);
  ch1.setNewValue(10, 20, 30, 90, 81, 0);

  ch1.setNewValue(10, 20, 0, 90, 81, 0);

  ch1.setNewValue(10, 20, 0, 90, 0, 0);

  ch1.setNewValue(10, 20, 0, 0, 0, 0);
}

TEST_F(ChannelTestsFixture, SetNewValueWithCorrection) {
  Supla::Channel channel1;
  Supla::Channel channel2;

  EXPECT_DOUBLE_EQ(channel1.getValueDouble(), 0);

  double pi = 3.1415;
  channel1.setNewValue(pi);
  EXPECT_DOUBLE_EQ(channel1.getValueDouble(), pi);

  channel1.setCorrection(3);
  EXPECT_DOUBLE_EQ(channel1.getValueDouble(), pi);

  // Now correction should be applied
  channel1.setNewValue(pi);
  EXPECT_DOUBLE_EQ(channel1.getValueDouble(), pi + 3);

  double e = 2.71828;

  channel2.setCorrection(2, true);

  channel2.setType(SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR);
  channel2.setNewValue(pi, e);
  EXPECT_NEAR(channel2.getValueDoubleFirst(), pi, 0.001);
  EXPECT_NEAR(
      channel2.getValueDoubleSecond(), e + 2, 0.001);  // value with correction

  Supla::Correction::clear();  // cleanup
}

TEST_F(ChannelTestsFixture, SetNewTemperatureHumidityWithCorrection) {
  Supla::Channel channel1;
  Supla::Channel channel2;
  Supla::Channel channel3;

  channel1.setType(SUPLA_CHANNELTYPE_THERMOMETER);
  channel2.setType(SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR);
  channel2.setType(SUPLA_CHANNELTYPE_HUMIDITYSENSOR);

  EXPECT_DOUBLE_EQ(channel1.getValueDouble(), 0);

  channel1.setNewValue(20.0);
  EXPECT_DOUBLE_EQ(channel1.getValueDouble(), 20);

  channel1.setCorrection(30.0);
  EXPECT_DOUBLE_EQ(channel1.getValueDouble(), 20);

  // Now correction should be applied
  channel1.setNewValue(20.0);
  EXPECT_DOUBLE_EQ(channel1.getValueDouble(), 20 + 30);

  // correction shouldn't be applied invalid temperature magic value
  channel1.setNewValue(-275.0);
  EXPECT_DOUBLE_EQ(channel1.getValueDouble(), -275);

  // channel 2 - temp+humi
  channel2.setCorrection(10);
  channel2.setCorrection(40, true);

  channel2.setNewValue(20.0, 30.0);
  EXPECT_NEAR(channel2.getValueDoubleFirst(), 30, 0.001);
  EXPECT_NEAR(
      channel2.getValueDoubleSecond(), 70, 0.001);  // value with correction

  channel2.setNewValue(25.0, 80.0);
  EXPECT_NEAR(channel2.getValueDoubleFirst(), 35, 0.001);
  EXPECT_NEAR(
      channel2.getValueDoubleSecond(), 100, 0.001);  // value with correction
                                                     // limitted to 100 %

  channel2.setNewValue(-50.0, -1.0);
  EXPECT_NEAR(channel2.getValueDoubleFirst(), -40, 0.001);
  EXPECT_NEAR(channel2.getValueDoubleSecond(), -1, 0.001);  // no correctio

  channel2.setNewValue(-275.0, -1.0);
  EXPECT_NEAR(channel2.getValueDoubleFirst(), -275, 0.001);
  EXPECT_NEAR(channel2.getValueDoubleSecond(), -1, 0.001);  // no correctio

  // channel 3 - humidity
  channel3.setCorrection(-40, true);

  channel3.setType(SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR);
  channel3.setNewValue(-275.0, 80.0);
  EXPECT_NEAR(channel3.getValueDoubleFirst(), -275, 0.001);
  EXPECT_NEAR(
      channel3.getValueDoubleSecond(), 40, 0.001);  // value with correction

  channel3.setNewValue(-275.0, 30.0);
  EXPECT_NEAR(channel3.getValueDoubleFirst(), -275, 0.001);
  EXPECT_NEAR(
      channel3.getValueDoubleSecond(), 0, 0.001);  // value with correction
                                                   // limitted to 100 %
  channel3.setNewValue(-275.0, 230.0);
  EXPECT_NEAR(channel3.getValueDoubleFirst(), -275, 0.001);
  EXPECT_NEAR(
      channel3.getValueDoubleSecond(), 100, 0.001);  // value with correction
                                                     // limitted to 100 %

  Supla::Correction::clear();  // cleanup
}

TEST_F(ChannelTestsFixture, HvacMethodsTest) {
  Supla::Channel ch;

  // when channel type is not set to HVAC, valueHvac should be nullptr
  EXPECT_EQ(ch.getValueHvac(), nullptr);

  EXPECT_FALSE(ch.isUpdateReady());

  ch.setType(SUPLA_CHANNELTYPE_HVAC);

  // when channel type is set to HVAC, valueHvac should be not nullptr
  EXPECT_NE(ch.getValueHvac(), nullptr);
  EXPECT_EQ(ch.getHvacIsOnRaw(), 0);
  EXPECT_EQ(ch.getHvacMode(), 0);
  EXPECT_FALSE(ch.isHvacFlagSetpointTemperatureHeatSet());
  EXPECT_FALSE(ch.isHvacFlagSetpointTemperatureCoolSet());
  EXPECT_EQ(ch.getHvacSetpointTemperatureHeat(), 0);
  EXPECT_EQ(ch.getHvacSetpointTemperatureCool(), 0);
  EXPECT_EQ(ch.getHvacFlags(), 0);

  EXPECT_FALSE(ch.isUpdateReady());

  // check all hvac setters
  ch.setHvacIsOn(true);
  EXPECT_TRUE(ch.isUpdateReady());
  ch.clearSendValue();
  EXPECT_EQ(ch.getHvacIsOnRaw(), 1);
  EXPECT_TRUE(ch.getHvacIsOnBool());

  ch.setHvacIsOn(false);
  EXPECT_TRUE(ch.isUpdateReady());
  ch.clearSendValue();
  EXPECT_EQ(ch.getHvacIsOnRaw(), 0);
  EXPECT_FALSE(ch.getHvacIsOnBool());

  ch.setHvacIsOnPercent(0);
  EXPECT_TRUE(ch.isUpdateReady());
  ch.clearSendValue();
  EXPECT_EQ(ch.getHvacIsOnRaw(), 2);
  EXPECT_FALSE(ch.getHvacIsOnBool());
  EXPECT_EQ(ch.getHvacIsOnPercent(), 0);

  ch.setHvacIsOnPercent(1);
  EXPECT_TRUE(ch.isUpdateReady());
  ch.clearSendValue();
  EXPECT_EQ(ch.getHvacIsOnRaw(), 3);
  EXPECT_TRUE(ch.getHvacIsOnBool());
  EXPECT_EQ(ch.getHvacIsOnPercent(), 1);

  ch.setHvacIsOnPercent(100);
  EXPECT_TRUE(ch.isUpdateReady());
  ch.clearSendValue();
  EXPECT_EQ(ch.getHvacIsOnRaw(), 102);
  EXPECT_TRUE(ch.getHvacIsOnBool());
  EXPECT_EQ(ch.getHvacIsOnPercent(), 100);

  // 200 is converted to 100%, so no update ready and no change
  ch.setHvacIsOnPercent(200);
  EXPECT_FALSE(ch.isUpdateReady());
  EXPECT_EQ(ch.getHvacIsOnRaw(), 102);
  EXPECT_TRUE(ch.getHvacIsOnBool());
  EXPECT_EQ(ch.getHvacIsOnPercent(), 100);

  ch.setHvacIsOnPercent(99);
  EXPECT_TRUE(ch.isUpdateReady());
  ch.clearSendValue();
  EXPECT_EQ(ch.getHvacIsOnRaw(), 101);
  EXPECT_TRUE(ch.getHvacIsOnBool());
  EXPECT_EQ(ch.getHvacIsOnPercent(), 99);

  ch.setHvacIsOnPercent(200);
  EXPECT_TRUE(ch.isUpdateReady());
  ch.clearSendValue();
  EXPECT_EQ(ch.getHvacIsOnRaw(), 102);
  EXPECT_TRUE(ch.getHvacIsOnBool());
  EXPECT_EQ(ch.getHvacIsOnPercent(), 100);

  ch.setHvacIsOnPercent(0);
  EXPECT_TRUE(ch.isUpdateReady());
  ch.clearSendValue();
  EXPECT_EQ(ch.getHvacIsOnRaw(), 2);
  EXPECT_FALSE(ch.getHvacIsOnBool());
  EXPECT_EQ(ch.getHvacIsOnPercent(), 0);

  ch.setHvacMode(2);
  EXPECT_TRUE(ch.isUpdateReady());
  ch.clearSendValue();
  EXPECT_EQ(ch.getHvacMode(), 2);
  ch.setHvacSetpointTemperatureHeat(1);
  EXPECT_TRUE(ch.isUpdateReady());
  ch.clearSendValue();
  EXPECT_TRUE(ch.isHvacFlagSetpointTemperatureHeatSet());
  EXPECT_EQ(ch.getHvacSetpointTemperatureHeat(), 1);
  EXPECT_EQ(ch.getHvacSetpointTemperatureCool(), 0);

  ch.setHvacSetpointTemperatureCool(2);
  EXPECT_TRUE(ch.isUpdateReady());
  ch.clearSendValue();
  EXPECT_TRUE(ch.isHvacFlagSetpointTemperatureCoolSet());
  EXPECT_EQ(ch.getHvacSetpointTemperatureHeat(), 1);
  EXPECT_EQ(ch.getHvacSetpointTemperatureCool(), 2);

  ch.setHvacSetpointTemperatureHeat(10);
  EXPECT_TRUE(ch.isUpdateReady());
  ch.clearSendValue();
  EXPECT_EQ(ch.getHvacSetpointTemperatureHeat(), 10);
  ch.setHvacSetpointTemperatureCool(20);
  EXPECT_TRUE(ch.isUpdateReady());
  ch.clearSendValue();
  EXPECT_EQ(ch.getHvacSetpointTemperatureCool(), 20);

  ch.setHvacFlags(0x0F);
  EXPECT_TRUE(ch.isUpdateReady());
  ch.clearSendValue();
  EXPECT_EQ(ch.getHvacFlags(), 0x0F);

  ch.setHvacFlags(0);
  EXPECT_TRUE(ch.isUpdateReady());
  ch.clearSendValue();
  EXPECT_EQ(ch.getHvacFlags(), 0);
  EXPECT_FALSE(ch.isHvacFlagSetpointTemperatureHeatSet());
  EXPECT_FALSE(ch.isHvacFlagSetpointTemperatureCoolSet());

  ch.setHvacSetpointTemperatureHeat(5);
  ch.setHvacSetpointTemperatureCool(10);
  EXPECT_TRUE(ch.isUpdateReady());
  ch.clearSendValue();
  EXPECT_EQ(ch.getHvacSetpointTemperatureHeat(), 5);
  EXPECT_EQ(ch.getHvacSetpointTemperatureCool(), 10);
  EXPECT_TRUE(ch.isHvacFlagSetpointTemperatureHeatSet());
  EXPECT_TRUE(ch.isHvacFlagSetpointTemperatureCoolSet());

  ch.setHvacSetpointTemperatureHeat(0);
  ch.setHvacSetpointTemperatureCool(0);
  EXPECT_TRUE(ch.isUpdateReady());
  ch.clearSendValue();
  EXPECT_EQ(ch.getHvacSetpointTemperatureHeat(), 0);
  EXPECT_EQ(ch.getHvacSetpointTemperatureCool(), 0);
  EXPECT_TRUE(ch.isHvacFlagSetpointTemperatureHeatSet());
  EXPECT_TRUE(ch.isHvacFlagSetpointTemperatureCoolSet());

  ch.clearHvacSetpointTemperatureHeat();
  EXPECT_TRUE(ch.isUpdateReady());
  ch.clearSendValue();
  EXPECT_EQ(ch.getHvacSetpointTemperatureHeat(), 0);
  EXPECT_EQ(ch.getHvacSetpointTemperatureCool(), 0);
  EXPECT_FALSE(ch.isHvacFlagSetpointTemperatureHeatSet());
  EXPECT_TRUE(ch.isHvacFlagSetpointTemperatureCoolSet());

  ch.clearHvacSetpointTemperatureCool();
  EXPECT_TRUE(ch.isUpdateReady());
  ch.clearSendValue();
  EXPECT_EQ(ch.getHvacSetpointTemperatureHeat(), 0);
  EXPECT_EQ(ch.getHvacSetpointTemperatureCool(), 0);
  EXPECT_FALSE(ch.isHvacFlagSetpointTemperatureHeatSet());
  EXPECT_FALSE(ch.isHvacFlagSetpointTemperatureCoolSet());

  ch.setHvacSetpointTemperatureHeat(0);
  ch.setHvacSetpointTemperatureCool(0);
  EXPECT_TRUE(ch.isUpdateReady());
  ch.clearSendValue();
  EXPECT_EQ(ch.getHvacSetpointTemperatureHeat(), 0);
  EXPECT_EQ(ch.getHvacSetpointTemperatureCool(), 0);
  EXPECT_TRUE(ch.isHvacFlagSetpointTemperatureHeatSet());
  EXPECT_TRUE(ch.isHvacFlagSetpointTemperatureCoolSet());
}

TEST_F(ChannelTestsFixture, ChannelArbitaryNumbersLegacyWay) {
  Supla::Channel first;
  Supla::Channel second;
  Supla::Channel third;

  EXPECT_EQ(first.getChannelNumber(), 0);
  EXPECT_EQ(second.getChannelNumber(), 1);
  EXPECT_EQ(third.getChannelNumber(), 2);

  // register message should have the same order as creation order
  EXPECT_EQ(Supla::RegisterDevice::getChannelNumber(0), 0);
  EXPECT_EQ(Supla::RegisterDevice::getChannelNumber(1), 1);
  EXPECT_EQ(Supla::RegisterDevice::getChannelNumber(2), 2);

  EXPECT_EQ(first.getFlags(), SUPLA_CHANNEL_FLAG_CHANNELSTATE);
  EXPECT_EQ(second.getFlags(), SUPLA_CHANNEL_FLAG_CHANNELSTATE);
  EXPECT_EQ(third.getFlags(), SUPLA_CHANNEL_FLAG_CHANNELSTATE);

  first.setNewValue(1);
  second.setNewValue(2);
  third.setNewValue(3);

  EXPECT_EQ(first.getValueInt32(), 1);
  EXPECT_EQ(second.getValueInt32(), 2);
  EXPECT_EQ(third.getValueInt32(), 3);
}

TEST_F(ChannelTestsFixture, ChannelArbitaryNumbers) {
  Supla::Channel first(5);
  Supla::Channel second;
  Supla::Channel third(2);

  EXPECT_EQ(first.getChannelNumber(), 5);
  EXPECT_EQ(second.getChannelNumber(), 0);
  EXPECT_EQ(third.getChannelNumber(), 2);

  // register message should have the same order as creation order
  EXPECT_EQ(Supla::RegisterDevice::getChannelNumber(0), 5);
  EXPECT_EQ(Supla::RegisterDevice::getChannelNumber(1), 0);
  EXPECT_EQ(Supla::RegisterDevice::getChannelNumber(2), 2);

  first.setNewValue(1);
  second.setNewValue(2);
  third.setNewValue(3);

  EXPECT_EQ(first.getValueInt32(), 1);
  EXPECT_EQ(second.getValueInt32(), 2);
  EXPECT_EQ(third.getValueInt32(), 3);

  // channel number 0 is for "second"
  EXPECT_EQ(Supla::RegisterDevice::getChannelValuePtr(0)[0], 2);

  // channel number 5 is for "first"
  EXPECT_EQ(Supla::RegisterDevice::getChannelValuePtr(5)[0], 1);

  // channel number 2 is for "third"
  EXPECT_EQ(Supla::RegisterDevice::getChannelValuePtr(2)[0], 3);
}

TEST_F(ChannelTestsFixture, SetChannelNumberValidatesRangeAndSwapsChannels) {
  Supla::Channel first;
  Supla::Channel second;

  EXPECT_TRUE(first.setChannelNumber(5));
  EXPECT_EQ(first.getChannelNumber(), 5);
  EXPECT_EQ(second.getChannelNumber(), 1);

  EXPECT_TRUE(first.setChannelNumber(second.getChannelNumber()));
  EXPECT_EQ(first.getChannelNumber(), 1);
  EXPECT_EQ(second.getChannelNumber(), 5);

  EXPECT_FALSE(first.setChannelNumber(-1));
  EXPECT_EQ(first.getChannelNumber(), 1);

  EXPECT_FALSE(second.setChannelNumber(SUPLA_CHANNELMAXCOUNT));
  EXPECT_EQ(second.getChannelNumber(), 5);

  EXPECT_FALSE(first.setChannelNumber(SUPLA_CHANNELMAXCOUNT + 1));
  EXPECT_EQ(first.getChannelNumber(), 1);
  EXPECT_EQ(second.getChannelNumber(), 5);
}
