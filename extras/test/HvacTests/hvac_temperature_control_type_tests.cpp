// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include <clock_stub.h>
#include <config_mock.h>
#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <output_mock.h>
#include <protocol_layer_mock.h>
#include <simple_time.h>
#include <storage_mock.h>
#include <string.h>
#include <supla/actions.h>
#include <supla/control/hvac_base.h>
#include <supla/sensor/virtual_thermometer.h>

using ::testing::_;
using ::testing::AtLeast;
using ::testing::DoAll;
using ::testing::Return;
using ::testing::SetArgPointee;
using ::testing::StrEq;
// using ::testing::Args;
// using ::testing::ElementsAre;

class HvacTempControlTypeF : public ::testing::Test {
 protected:
  ::testing::NiceMock<ConfigMock> cfg;
  StorageMock storage;
  OutputSimulatorWithCheck primaryOutput;
  OutputSimulatorWithCheck secondaryOutput;
  SimpleTime time;
  ProtocolLayerMock proto;
  ClockStub clock;

  Supla::Control::HvacBase *hvac = {};
  Supla::Sensor::VirtualThermometer *t1 = {};
  Supla::Sensor::VirtualThermometer *t2 = {};

  void SetUp() override {
    Supla::Channel::resetToDefaults();

    hvac = new Supla::Control::HvacBase(&primaryOutput);
    t1 = new Supla::Sensor::VirtualThermometer();
    t2 = new Supla::Sensor::VirtualThermometer();

    ASSERT_EQ(hvac->getChannelNumber(), 0);
    ASSERT_EQ(t1->getChannelNumber(), 1);
    ASSERT_EQ(t2->getChannelNumber(), 2);

    // init min max ranges for tempreatures setting and check again setters
    // for temperatures
    hvac->setDefaultTemperatureRoomMin(
        SUPLA_CHANNELFNC_HVAC_THERMOSTAT_HEAT_COOL,
        500);  // 5 degrees
    hvac->setDefaultTemperatureRoomMin(SUPLA_CHANNELFNC_HVAC_THERMOSTAT,
                                       500);  // 5 degrees
    hvac->setDefaultTemperatureRoomMax(
        SUPLA_CHANNELFNC_HVAC_THERMOSTAT_HEAT_COOL,
        5000);  // 50 degrees
    hvac->setDefaultTemperatureRoomMax(SUPLA_CHANNELFNC_HVAC_THERMOSTAT,
                                       5000);     // 50 degrees
    hvac->setTemperatureHisteresisMin(20);        // 0.2 degree
    hvac->setTemperatureHisteresisMax(1000);      // 10 degree
    hvac->setTemperatureHeatCoolOffsetMin(200);   // 2 degrees
    hvac->setTemperatureHeatCoolOffsetMax(1000);  // 10 degrees
    hvac->setTemperatureAuxMin(500);              // 5 degrees
    hvac->setTemperatureAuxMax(7500);             // 75 degrees
    hvac->addAvailableAlgorithm(SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE);
  }

  void TearDown() override {
    delete hvac;
    delete t1;
    delete t2;
    Supla::Channel::resetToDefaults();
  }

  void moveTime(int times) {
    for (int i = 0; i < times; ++i) {
      hvac->iterateAlways();
      t1->iterateAlways();
      t2->iterateAlways();
      hvac->iterateConnected();
      t1->iterateConnected();
      t2->iterateConnected();
      time.advance(100);
    }
  }
};

TEST_F(HvacTempControlTypeF, auxControlTypeTest) {
  EXPECT_CALL(cfg, init());
  EXPECT_EQ(hvac->getChannelNumber(), 0);
  EXPECT_EQ(hvac->getChannel()->getChannelType(), SUPLA_CHANNELTYPE_HVAC);
  EXPECT_EQ(hvac->getChannel()->getDefaultFunction(), 0);
  EXPECT_TRUE(hvac->getChannel()->isWeeklyScheduleAvailable());

  EXPECT_CALL(cfg, saveWithDelay(_)).Times(AtLeast(1));

  EXPECT_CALL(cfg, getInt32(StrEq("0_fnc"), _))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(cfg, getUInt8(StrEq("0_cfg_chng"), _))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(cfg, getUInt8(StrEq("0_weekly_chng"), _))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(cfg, getBlob(StrEq("0_hvac_cfg"), _, sizeof(TChannelConfig_HVAC)))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(
      cfg,
      getBlob(StrEq("0_hvac_weekly"), _, sizeof(TChannelConfig_WeeklySchedule)))
      .Times(0);
  EXPECT_CALL(cfg, setInt32(StrEq("0_fnc"), SUPLA_CHANNELFNC_HVAC_THERMOSTAT))
      .Times(testing::AtLeast(1))
      .WillRepeatedly(Return(true));

  EXPECT_CALL(cfg, setBlob(StrEq("0_hvac_weekly"), _, _))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(cfg, setBlob(StrEq("0_hvac_aweekly"), _, _))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(cfg, setUInt8(StrEq("0_weekly_chng"), _))
      .WillRepeatedly(Return(true));

  EXPECT_CALL(cfg, setBlob(StrEq("0_hvac_cfg2"), _,
                      sizeof(Supla::Control::HvacStoredConfigV2)))
      .WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, setUInt8(StrEq("0_cfg_chng"), _))
      .WillRepeatedly(Return(false));

  EXPECT_CALL(storage, readStorage(_, _, sizeof(THVACValue), _))
      .WillRepeatedly([](uint32_t, unsigned char *data, int, bool) {
        THVACValue hvacValue = {};
        memcpy(data, &hvacValue, sizeof(THVACValue));
        return sizeof(THVACValue);
      });
  EXPECT_CALL(storage, readStorage(_, _, sizeof(int16_t), _))
      .WillRepeatedly([](uint32_t, unsigned char *data, int, bool) {
        int16_t value = INT16_MIN;
        memcpy(data, &value, sizeof(int16_t));
        return sizeof(int16_t);
      });
  EXPECT_CALL(storage, readStorage(_, _, sizeof(uint8_t), _))
      .WillRepeatedly([](uint32_t, unsigned char *data, int, bool) {
        *data = 0;
        return sizeof(uint8_t);
      });

  // ignore channel value changed from thermometer
  EXPECT_CALL(proto, sendChannelValueChanged(1, _, 0, 0)).Times(AtLeast(1));
  EXPECT_CALL(proto, sendChannelValueChanged(2, _, 0, 0)).Times(AtLeast(1));
  // ignore output changes
  EXPECT_CALL(primaryOutput, setOutputValueCheck(_)).Times(AtLeast(1));

  t1->setValue(33.5);
  t1->setRefreshIntervalMs(100);
  t2->setValue(35.0);
  t2->setRefreshIntervalMs(100);

  hvac->setTemperatureAuxMin(3000);
  hvac->setTemperatureAuxMax(7000);

  hvac->setMainThermometerChannelNo(1);
  hvac->setAuxThermometerChannelNo(2);
  hvac->setAuxThermometerType(SUPLA_HVAC_AUX_THERMOMETER_TYPE_GENERIC_HEATER);
  hvac->setTemperatureHisteresis(40);  // 0.4 C
  hvac->setTemperatureRoomMin(500);    // 5 degrees
  hvac->setTemperatureRoomMax(3000);   // 30 degrees

  hvac->onLoadConfig(nullptr);
  hvac->onLoadState();
  hvac->onInit();
  t1->onInit();
  t2->onInit();
  hvac->setUsedAlgorithm(SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE);
  hvac->setTemperatureAuxMaxSetpoint(5000);
  hvac->setAuxMinMaxSetpointEnabled(true);
  hvac->setTemperatureControlType(
      SUPLA_HVAC_TEMPERATURE_CONTROL_TYPE_AUX_HEATER_COOLER_TEMPERATURE);

  EXPECT_CALL(proto, sendChannelValueChanged(0, _, 0, 0))
      .WillOnce([](uint8_t, int8_t *value, unsigned char, uint32_t) {
        auto hvacValue = reinterpret_cast<THVACValue *>(value);

        EXPECT_EQ(hvacValue->Flags,
                  SUPLA_HVAC_VALUE_FLAG_SETPOINT_TEMP_HEAT_SET);
        EXPECT_EQ(hvacValue->IsOn, 0);
        EXPECT_EQ(hvacValue->Mode, SUPLA_HVAC_MODE_HEAT);
        EXPECT_EQ(hvacValue->SetpointTemperatureHeat, 3000);
        EXPECT_EQ(hvacValue->SetpointTemperatureCool, 0);
      });

  // set value 0
  for (int i = 0; i < 10; ++i) {
    hvac->iterateAlways();
    t1->iterateAlways();
    t2->iterateAlways();
    time.advance(100);
  }

  EXPECT_CALL(proto, sendRemainingTimeValue(0, 0, _, 0, true));
  hvac->onRegistered(nullptr);

  moveTime(50);

  EXPECT_EQ(hvac->getTemperatureAuxMin(), 3000);
  EXPECT_EQ(hvac->getTemperatureAuxMax(), 7000);
  EXPECT_TRUE(hvac->isTemperatureControlTypeAux());

  // t1 change will do nothing, because thremostat works on aux
  hvac->setTargetMode(SUPLA_HVAC_MODE_HEAT);
  t1->setValue(18.0);
  moveTime(50);

  t1->setValue(-18.0);
  moveTime(50);

  EXPECT_CALL(proto, sendChannelValueChanged(0, _, 0, 0))
      .WillOnce([](uint8_t, int8_t *value, unsigned char, uint32_t) {
        auto hvacValue = reinterpret_cast<THVACValue *>(value);

        EXPECT_EQ(hvacValue->Flags,
                  SUPLA_HVAC_VALUE_FLAG_SETPOINT_TEMP_HEAT_SET |
                      SUPLA_HVAC_VALUE_FLAG_HEATING);
        EXPECT_EQ(hvacValue->IsOn, 1);
        EXPECT_EQ(hvacValue->Mode, SUPLA_HVAC_MODE_HEAT);
        EXPECT_EQ(hvacValue->SetpointTemperatureHeat, 3000);
        EXPECT_EQ(hvacValue->SetpointTemperatureCool, 0);
      });

  t2->setValue(15.0);
  moveTime(50);

  EXPECT_CALL(proto, sendChannelValueChanged(0, _, 0, 0))
      .WillOnce([](uint8_t, int8_t *value, unsigned char, uint32_t) {
        auto hvacValue = reinterpret_cast<THVACValue *>(value);

        EXPECT_EQ(hvacValue->Flags,
                  SUPLA_HVAC_VALUE_FLAG_SETPOINT_TEMP_HEAT_SET);
        EXPECT_EQ(hvacValue->IsOn, 0);
        EXPECT_EQ(hvacValue->Mode, SUPLA_HVAC_MODE_HEAT);
        EXPECT_EQ(hvacValue->SetpointTemperatureHeat, 3000);
        EXPECT_EQ(hvacValue->SetpointTemperatureCool, 0);
      });

  t2->setValue(30.5);
  moveTime(50);
}

TEST_F(HvacTempControlTypeF, serverConfigValidatesTemperatureControlType) {
  EXPECT_CALL(primaryOutput, setOutputValueCheck(_)).Times(AtLeast(1));

  TSD_ChannelConfig configFromServer = {};
  configFromServer.ConfigType = SUPLA_CONFIG_TYPE_DEFAULT;
  configFromServer.Func = SUPLA_CHANNELFNC_HVAC_THERMOSTAT;
  configFromServer.ConfigSize = sizeof(TChannelConfig_HVAC);

  // The first server config selects the channel function. The next config is
  // the one whose HVAC payload is validated and applied.
  ASSERT_EQ(hvac->handleChannelConfig(&configFromServer),
            SUPLA_CONFIG_RESULT_TRUE);

  auto *hvacConfig =
      reinterpret_cast<TChannelConfig_HVAC *>(&configFromServer.Config);
  hvacConfig->MainThermometerChannelNo = t1->getChannelNumber();
  hvacConfig->AuxThermometerType =
      SUPLA_HVAC_AUX_THERMOMETER_TYPE_NOT_SET;
  hvacConfig->Subfunction = SUPLA_HVAC_SUBFUNCTION_HEAT;
  hvacConfig->UsedAlgorithm = SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE;

  const uint8_t validTypes[] = {
      0,
      SUPLA_HVAC_TEMPERATURE_CONTROL_TYPE_ROOM_TEMPERATURE,
      SUPLA_HVAC_TEMPERATURE_CONTROL_TYPE_AUX_HEATER_COOLER_TEMPERATURE};
  for (const auto type : validTypes) {
    hvac->setTemperatureControlType(type);
    hvacConfig->TemperatureControlType = type;

    EXPECT_EQ(hvac->handleChannelConfig(&configFromServer),
              SUPLA_CONFIG_RESULT_TRUE);
    TChannelConfig_HVAC liveConfig = {};
    hvac->copyFullChannelConfigTo(&liveConfig);
    EXPECT_EQ(liveConfig.TemperatureControlType, type);
    hvac->clearChannelConfigChangedFlag();
  }

  TChannelConfig_HVAC liveConfig = {};
  hvac->copyFullChannelConfigTo(&liveConfig);
  const auto previouslyValidType = liveConfig.TemperatureControlType;
  const uint8_t invalidTypes[] = {3, 255};
  for (const auto type : invalidTypes) {
    hvacConfig->TemperatureControlType = type;

    EXPECT_EQ(hvac->handleChannelConfig(&configFromServer),
              SUPLA_CONFIG_RESULT_DATA_ERROR);
    hvac->copyFullChannelConfigTo(&liveConfig);
    EXPECT_EQ(liveConfig.TemperatureControlType, previouslyValidType);
  }
}
