// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include <config_mock.h>
#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <protocol_layer_mock.h>
#include <simple_time.h>
#include <clock_stub.h>
#include <math.h>
#include <string.h>
#include <supla/actions.h>
#include <supla/condition.h>
#include <supla/condition_getter.h>
#include <supla/control/hvac_base.h>
#include <supla/control/relay.h>
#include <supla/events.h>
#include <supla/sensor/therm_hygro_meter.h>
#include <supla/sensor/thermometer.h>
#include <supla/sensor/virtual_binary.h>
#include <supla/sensor/virtual_thermometer.h>
#include <output_mock.h>

using ::testing::_;
using ::testing::AtLeast;
using ::testing::StrEq;
using ::testing::Return;
// using ::testing::Args;
// using ::testing::ElementsAre;

namespace {

class CountingActionHandler : public Supla::ActionHandler {
 public:
  void handleAction(int event, int action) override {
    lastEvent = event;
    lastAction = action;
    count++;
  }

  int count = 0;
  int lastEvent = -1;
  int lastAction = -1;
};

}  // namespace

class HvacTestsF : public ::testing::Test {
 protected:
  SimpleTime time;
  void SetUp() override {
    Supla::Channel::resetToDefaults();
  }
  void TearDown() override {
    Supla::Channel::resetToDefaults();
  }
};

class HvacTestWithChannelSetupF : public HvacTestsF {
 protected:
  ConfigMock cfg;
  OutputSimulatorWithCheck output;

  Supla::Control::HvacBase *hvac = {};
  Supla::Sensor::Thermometer *t1 = {};
  Supla::Sensor::ThermHygroMeter *t2 = {};

  void SetUp() override {
    cfg.expectLegacyHvacBlobSizes(0);
    HvacTestsF::SetUp();

    hvac = new Supla::Control::HvacBase(&output);
    t1 = new Supla::Sensor::Thermometer();
    t2 = new Supla::Sensor::ThermHygroMeter();

    ASSERT_EQ(hvac->getChannelNumber(), 0);
    ASSERT_EQ(t1->getChannelNumber(), 1);
    ASSERT_EQ(t2->getChannelNumber(), 2);

    // init min max ranges for tempreatures setting and check again setters
    // for temperatures
    hvac->setTemperatureRoomMin(500);           // 5 degrees
    hvac->setTemperatureRoomMax(5000);          // 50 degrees
    hvac->setTemperatureHisteresisMin(20);      // 0.2 degree
    hvac->setTemperatureHisteresisMax(1000);    // 10 degree
    hvac->setTemperatureHeatCoolOffsetMin(200);     // 2 degrees
    hvac->setTemperatureHeatCoolOffsetMax(1000);    // 10 degrees
    hvac->setTemperatureAuxMin(500);   // 5 degrees
    hvac->setTemperatureAuxMax(7500);  // 75 degrees
    hvac->addAvailableAlgorithm(SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE);
  }

  void TearDown() override {
    HvacTestsF::TearDown();
    delete hvac;
    delete t1;
    delete t2;
  }
};

TEST_F(HvacTestsF, FirmwareUpdatePreservesMainAndAuxiliaryReadings) {
  Supla::Sensor::VirtualThermometer main;
  Supla::Sensor::ThermHygroMeter aux;
  OutputSimulator output;
  Supla::Control::HvacBase hvac(&output);
  ASSERT_TRUE(hvac.setMainThermometerChannelNo(main.getChannelNumber()));
  ASSERT_TRUE(hvac.setAuxThermometerChannelNo(aux.getChannelNumber()));
  hvac.setAuxThermometerType(SUPLA_HVAC_AUX_THERMOMETER_TYPE_WATER);
  main.getChannel()->setNewValue(21.25);
  aux.getChannel()->setNewValue(32.5, 50.0);
  main.getChannel()->setStateFirmwareUpdateOngoing();
  aux.getChannel()->setStateFirmwareUpdateOngoing();
  EXPECT_EQ(hvac.getPrimaryTemp(), 2125);
  EXPECT_EQ(hvac.getSecondaryTemp(), 3250);
  main.getChannel()->setNewValue(22.0);
  EXPECT_EQ(hvac.getPrimaryTemp(), 2200);
  aux.getChannel()->setNewValue(TEMPERATURE_NOT_AVAILABLE, 50.0);
  EXPECT_EQ(hvac.getSecondaryTemp(), INT16_MIN);
  main.getChannel()->setStateOffline();
  EXPECT_EQ(hvac.getPrimaryTemp(), INT16_MIN);
}

TEST_F(HvacTestsF, RoundSensorReadingsToHundredths) {
  class Driver : public Supla::Sensor::ThermometerDriver {
   public:
    void initialize() override {}
    double getValue() override { return reading; }
    double reading = TEMPERATURE_NOT_AVAILABLE;
  } driver;
  EXPECT_EQ(driver.getTempInt16(), INT16_MIN);
  Supla::Sensor::VirtualThermometer main;
  Supla::Sensor::ThermHygroMeter aux;
  OutputSimulator output;
  Supla::Control::HvacBase hvac(&output);
  ASSERT_TRUE(hvac.setMainThermometerChannelNo(main.getChannelNumber()));
  ASSERT_TRUE(hvac.setAuxThermometerChannelNo(aux.getChannelNumber()));
  hvac.setAuxThermometerType(SUPLA_HVAC_AUX_THERMOMETER_TYPE_WATER);
  for (int tenths = -400; tenths <= 700; ++tenths) {
    const double value = tenths / 10.0;
    driver.reading = value;
    EXPECT_EQ(driver.getTempInt16(), tenths * 10);
    main.getChannel()->setNewValue(value);
    aux.getChannel()->setNewValue(value, 18.9);
    EXPECT_EQ(main.getTempInt16(), tenths * 10);
    EXPECT_EQ(aux.getTempInt16(), tenths * 10);
    EXPECT_EQ(hvac.getPrimaryTemp(), tenths * 10);
    EXPECT_EQ(hvac.getSecondaryTemp(), tenths * 10);
  }
  EXPECT_EQ(aux.getHumiInt16(), 1890);
  aux.getChannel()->setNewValue(16.002, 16.002);
  EXPECT_DOUBLE_EQ(aux.getChannel()->state().temperature(), 16.002);
  EXPECT_DOUBLE_EQ(aux.getChannel()->state().humidity(), 16.002);
  aux.getChannel()->setNewValue(NAN, NAN);
  EXPECT_EQ(aux.getHumiInt16(), INT16_MIN);
  EXPECT_EQ(hvac.getSecondaryTemp(), INT16_MIN);
  main.getChannel()->setNewValue(-23.125);
  EXPECT_EQ(main.getTempInt16(), -2313);
  main.getChannel()->setNewValue(400.0);
  EXPECT_EQ(main.getTempInt16(), INT16_MAX);
}

// Run these lifecycle cases under Memcheck as well: a leaked initial template
// can leave all functional assertions passing while consuming heap on unlink.
TEST_F(HvacTestsF, InitialConfigDeleteBeforeInit) {
  OutputSimulator output;
  for (int i = 0; i < 3; ++i) {
    auto hvac = new Supla::Control::HvacBase(&output);
    const int number = hvac->getChannelNumber();
    hvac->enableInitialConfig();
    Supla::Element *element = hvac;
    delete element;
    EXPECT_EQ(Supla::Channel::GetByChannelNumber(number), nullptr);
    EXPECT_EQ(Supla::Element::getElementByChannelNumber(number), nullptr);
  }
}

TEST_F(HvacTestsF, InitialConfigDeleteAfterInitAndFunctionChange) {
  OutputSimulator output;
  for (int i = 0; i < 3; ++i) {
    auto hvac = new Supla::Control::HvacBase(&output);
    hvac->enableInitialConfig();
    hvac->addAvailableAlgorithm(SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE);
    hvac->enableDomesticHotWaterFunctionSupport();
    hvac->setTemperatureHisteresis(70);
    hvac->onInit();
    EXPECT_EQ(hvac->getTemperatureHisteresis(), 70);
    hvac->setTemperatureHisteresis(90);
    // The template must stay alive after onInit for subsequent defaults resets.
    hvac->changeFunction(SUPLA_CHANNELFNC_HVAC_DOMESTIC_HOT_WATER, false);
    EXPECT_EQ(hvac->getTemperatureHisteresis(), 70);
    const int number = hvac->getChannelNumber();
    Supla::Element *element = hvac;
    delete element;
    EXPECT_EQ(Supla::Channel::GetByChannelNumber(number), nullptr);
    EXPECT_EQ(Supla::Element::getElementByChannelNumber(number), nullptr);
  }
}

TEST_F(HvacTestsF, InitialConfigRepeatedEnableAndDelete) {
  OutputSimulator output;
  for (int i = 0; i < 3; ++i) {
    auto hvac = new Supla::Control::HvacBase(&output);
    hvac->enableInitialConfig();
    hvac->enableInitialConfig();
    const int number = hvac->getChannelNumber();
    Supla::Element *element = hvac;
    delete element;
    EXPECT_EQ(Supla::Channel::GetByChannelNumber(number), nullptr);
    EXPECT_EQ(Supla::Element::getElementByChannelNumber(number), nullptr);
  }
}

TEST_F(HvacTestsF, BasicChannelSetup) {
  OutputSimulatorWithCheck output;
  Supla::Control::HvacBase hvac(&output);

  auto ch = hvac.getChannel();
  ASSERT_NE(ch, nullptr);

  EXPECT_EQ(ch->getChannelNumber(), 0);
  EXPECT_EQ(ch->getChannelType(), SUPLA_CHANNELTYPE_HVAC);
  // default function is set in onInit based on supported modes
  // or loaded from config
  EXPECT_EQ(ch->getDefaultFunction(), 0);
  EXPECT_TRUE(ch->isWeeklyScheduleAvailable());
  EXPECT_NE(
      ch->getFlags() & SUPLA_CHANNEL_FLAG_RUNTIME_CHANNEL_CONFIG_UPDATE, 0);

  EXPECT_TRUE(hvac.isHeatingAndCoolingSupported());
  EXPECT_FALSE(hvac.isHeatCoolSupported());
  EXPECT_FALSE(hvac.isFanSupported());
  EXPECT_FALSE(hvac.isDrySupported());

  EXPECT_EQ(ch->getFuncList(), SUPLA_BIT_FUNC_HVAC_THERMOSTAT);

  // check fan
  hvac.setFanSupported(true);
  EXPECT_FALSE(hvac.isFanSupported());  // fan is not implemented
  EXPECT_EQ(ch->getFuncList(), SUPLA_BIT_FUNC_HVAC_THERMOSTAT);

  // check dry
  hvac.setDrySupported(true);
  EXPECT_FALSE(hvac.isDrySupported());  // dry is not implemented
  EXPECT_EQ(ch->getFuncList(), SUPLA_BIT_FUNC_HVAC_THERMOSTAT);

  // check HeatCool
  hvac.setHeatCoolSupported(true);
  EXPECT_TRUE(hvac.isHeatCoolSupported());
  EXPECT_EQ(ch->getFuncList(),
            SUPLA_BIT_FUNC_HVAC_THERMOSTAT |
                SUPLA_BIT_FUNC_HVAC_THERMOSTAT_HEAT_COOL);

  // check heating&cooling
  // HeatCool is also removed, because it requires both heat and cool support
  hvac.setHeatingAndCoolingSupported(false);
  EXPECT_FALSE(hvac.isHeatingAndCoolingSupported());
  EXPECT_EQ(ch->getFuncList(), 0);

  // check fan
  hvac.setFanSupported(false);
  EXPECT_FALSE(hvac.isFanSupported());
  EXPECT_EQ(ch->getFuncList(), 0);

  // check dry
  hvac.setDrySupported(false);
  EXPECT_FALSE(hvac.isDrySupported());
  EXPECT_EQ(ch->getFuncList(), 0);

  // check HeatCool
  hvac.setHeatCoolSupported(false);
  EXPECT_FALSE(hvac.isHeatCoolSupported());
  EXPECT_EQ(ch->getFuncList(), 0);

  // check heating&cooling
  hvac.setHeatingAndCoolingSupported(true);
  EXPECT_TRUE(hvac.isHeatingAndCoolingSupported());
  EXPECT_EQ(ch->getFuncList(), SUPLA_BIT_FUNC_HVAC_THERMOSTAT);

  // check if set HeatCool will also set cool and heat
  hvac.setHeatingAndCoolingSupported(false);
  EXPECT_FALSE(hvac.isHeatingAndCoolingSupported());
  EXPECT_FALSE(hvac.isHeatCoolSupported());

  hvac.setHeatCoolSupported(true);
  EXPECT_TRUE(hvac.isHeatCoolSupported());
  EXPECT_TRUE(hvac.isHeatingAndCoolingSupported());
  EXPECT_EQ(ch->getFuncList(),
            SUPLA_BIT_FUNC_HVAC_THERMOSTAT |
                SUPLA_BIT_FUNC_HVAC_THERMOSTAT_HEAT_COOL);

  hvac.enableDifferentialFunctionSupport();
  EXPECT_EQ(ch->getFuncList(),
            SUPLA_BIT_FUNC_HVAC_THERMOSTAT |
                SUPLA_BIT_FUNC_HVAC_THERMOSTAT_HEAT_COOL |
                SUPLA_BIT_FUNC_HVAC_THERMOSTAT_DIFFERENTIAL);
}

TEST_F(HvacTestsF, invalidBinarySensorAssignmentIsClearedOnInit) {
  OutputSimulator output;
  Supla::Control::HvacBase hvac(&output);

  hvac.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
  hvac.initDefaultConfig();

  ASSERT_TRUE(hvac.setBinarySensorChannelNo(99));
  ASSERT_EQ(hvac.getBinarySensorChannelNo(), 99);

  hvac.onInit();

  EXPECT_EQ(hvac.getBinarySensorChannelNo(), -1);
}

TEST_F(HvacTestsF, masterThermostatAssignmentIsValidatedAfterInit) {
  OutputSimulatorWithCheck output;
  Supla::Control::HvacBase hvac(&output);
  Supla::Control::HvacBase master;
  Supla::Control::Relay relay(0);

  hvac.getChannel()->setChannelNumber(5);
  master.getChannel()->setChannelNumber(6);
  relay.getChannel()->setChannelNumber(7);

  EXPECT_CALL(output, setOutputValueCheck(0)).Times(::testing::AtLeast(1));
  hvac.onInit();

  EXPECT_TRUE(hvac.setMasterThermostatChannelNo(6));
  EXPECT_TRUE(hvac.isMasterThermostatSet());
  EXPECT_EQ(hvac.getMasterThermostatChannelNo(), 6);

  EXPECT_FALSE(hvac.setMasterThermostatChannelNo(7));
  EXPECT_FALSE(hvac.setMasterThermostatChannelNo(99));
  EXPECT_FALSE(hvac.setMasterThermostatChannelNo(-2));
  EXPECT_TRUE(hvac.isMasterThermostatSet());
  EXPECT_EQ(hvac.getMasterThermostatChannelNo(), 6);

  EXPECT_TRUE(hvac.setMasterThermostatChannelNo(-1));
  EXPECT_FALSE(hvac.isMasterThermostatSet());
  EXPECT_EQ(hvac.getMasterThermostatChannelNo(), -1);

  EXPECT_TRUE(hvac.setMasterThermostatChannelNo(6));
  EXPECT_TRUE(hvac.isMasterThermostatSet());

  EXPECT_TRUE(hvac.setMasterThermostatChannelNo(hvac.getChannelNumber()));
  EXPECT_FALSE(hvac.isMasterThermostatSet());
  EXPECT_EQ(hvac.getMasterThermostatChannelNo(), -1);

  EXPECT_TRUE(hvac.setMasterThermostatChannelNo(-1));
  EXPECT_FALSE(hvac.isMasterThermostatSet());
  EXPECT_EQ(hvac.getMasterThermostatChannelNo(), -1);
}

TEST_F(HvacTestsF, invalidMasterThermostatAssignmentIsClearedOnInit) {
  OutputSimulatorWithCheck output;
  Supla::Control::HvacBase hvac(&output);

  hvac.getChannel()->setChannelNumber(5);
  EXPECT_TRUE(hvac.setMasterThermostatChannelNo(99));
  ASSERT_TRUE(hvac.isMasterThermostatSet());
  ASSERT_EQ(hvac.getMasterThermostatChannelNo(), 99);

  EXPECT_CALL(output, setOutputValueCheck(0)).Times(::testing::AtLeast(1));
  hvac.onInit();

  EXPECT_FALSE(hvac.isMasterThermostatSet());
  EXPECT_EQ(hvac.getMasterThermostatChannelNo(), -1);
}

TEST_F(HvacTestsF, CountdownTimerRemainingConditionFiresOnThreshold) {
  OutputSimulatorWithCheck output;
  EXPECT_CALL(output, setOutputValueCheck(_)).Times(::testing::AnyNumber());
  ClockStub clock;
  CountingActionHandler actionCounter;
  Supla::Control::HvacBase hvac(&output);
  hvac.setTemperatureRoomMin(500);
  hvac.setTemperatureRoomMax(5000);
  hvac.addAvailableAlgorithm(SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE);
  hvac.onInit();

  time.advance(1);

  hvac.addAction(Supla::TURN_OFF,
                 actionCounter,
                 Supla::ON_COUNTDOWN_TIMER,
                 OnLessEq(300, CountdownTimerRemainingSec()));

  ASSERT_TRUE(hvac.applyNewRuntimeSettings(
      SUPLA_HVAC_MODE_HEAT, 2100, INT16_MIN, 301));

  hvac.iterateAlways();
  EXPECT_EQ(actionCounter.count, 0);

  time.advance(1000);
  hvac.iterateAlways();
  EXPECT_EQ(actionCounter.count, 1);
  EXPECT_EQ(actionCounter.lastEvent, Supla::ON_COUNTDOWN_TIMER);
  EXPECT_EQ(actionCounter.lastAction, Supla::TURN_OFF);

  time.advance(1000);
  hvac.iterateAlways();
  EXPECT_EQ(actionCounter.count, 1);
}

TEST_F(HvacTestsF, CountdownTimerRemainingEmitsDuringConfigChangeWait) {
  OutputSimulatorWithCheck output;
  EXPECT_CALL(output, setOutputValueCheck(_)).Times(::testing::AnyNumber());
  ClockStub clock;
  CountingActionHandler actionCounter;
  Supla::Control::HvacBase hvac(&output);
  hvac.setTemperatureRoomMin(500);
  hvac.setTemperatureRoomMax(5000);
  hvac.addAvailableAlgorithm(SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE);
  hvac.onInit();

  time.advance(1);

  hvac.addAction(Supla::TURN_OFF,
                 actionCounter,
                 Supla::ON_COUNTDOWN_TIMER,
                 OnLessEq(5, CountdownTimerRemainingSec()));

  ASSERT_TRUE(hvac.applyNewRuntimeSettings(
      SUPLA_HVAC_MODE_HEAT, 2100, INT16_MIN, 6));
  hvac.saveConfig();

  hvac.iterateAlways();
  EXPECT_EQ(actionCounter.count, 0);

  time.advance(1000);
  hvac.iterateAlways();
  EXPECT_EQ(actionCounter.count, 1);
  EXPECT_EQ(actionCounter.lastEvent, Supla::ON_COUNTDOWN_TIMER);
  EXPECT_EQ(actionCounter.lastAction, Supla::TURN_OFF);
}

TEST_F(HvacTestsF, checkDefaultFunctionInitizedByOnInit) {
  OutputSimulatorWithCheck output;
  Supla::Control::HvacBase hvac(&output);

  EXPECT_CALL(output, setOutputValueCheck(0)).Times(1);

  auto *ch = hvac.getChannel();
  EXPECT_EQ(ch->getDefaultFunction(), 0);

  hvac.onInit();
  // check default function
  EXPECT_EQ(ch->getDefaultFunction(), SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
  EXPECT_TRUE(hvac.isHeatingSubfunction());
  EXPECT_FALSE(hvac.isCoolingSubfunction());
  EXPECT_EQ(hvac.getUsedAlgorithm(),
            SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE);

  // check HeatCool
  hvac.setHeatCoolSupported(true);
  // init doesn't change default function when it was previously set
  hvac.onInit();
  EXPECT_EQ(ch->getDefaultFunction(), SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
  EXPECT_TRUE(hvac.isHeatingSubfunction());
  EXPECT_FALSE(hvac.isCoolingSubfunction());
  EXPECT_EQ(hvac.getUsedAlgorithm(),
            SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE);


  // clear default function and check HeatCool again
  ch->setDefault(0);
  hvac.onInit();
  EXPECT_EQ(ch->getDefaultFunction(),
            SUPLA_CHANNELFNC_HVAC_THERMOSTAT_HEAT_COOL);
  EXPECT_EQ(hvac.getUsedAlgorithm(),
            SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE);

  // check heating & cooling
  hvac.setHeatingAndCoolingSupported(true);
  hvac.setHeatCoolSupported(false);
  ch->setDefault(0);
  hvac.onInit();
  EXPECT_EQ(ch->getDefaultFunction(), SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
  EXPECT_TRUE(hvac.isHeatingSubfunction());
  EXPECT_FALSE(hvac.isCoolingSubfunction());
  EXPECT_EQ(hvac.getUsedAlgorithm(),
            SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE);

  // check dry - not implemented yet
  hvac.setHeatingAndCoolingSupported(false);
  hvac.setHeatCoolSupported(false);
  hvac.setDrySupported(true);
  ch->setDefault(0);
  hvac.onInit();
  EXPECT_EQ(ch->getDefaultFunction(), 0);

  // check fan - not implemented yet
  hvac.setHeatingAndCoolingSupported(false);
  hvac.setHeatCoolSupported(false);
  hvac.setDrySupported(false);
  hvac.setFanSupported(true);
  ch->setDefault(0);
  hvac.onInit();
  EXPECT_EQ(ch->getDefaultFunction(), 0);

  // check with all options enabled
  hvac.setHeatingAndCoolingSupported(true);
  hvac.setHeatCoolSupported(true);
  hvac.setDrySupported(true);
  hvac.setFanSupported(true);
  ch->setDefault(0);
  hvac.onInit();
  EXPECT_EQ(ch->getDefaultFunction(),
            SUPLA_CHANNELFNC_HVAC_THERMOSTAT_HEAT_COOL);
  EXPECT_EQ(hvac.getUsedAlgorithm(),
            SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE);

  // check will all options disabled
  hvac.setHeatingAndCoolingSupported(false);
  hvac.setHeatCoolSupported(false);
  hvac.setDrySupported(false);
  hvac.setFanSupported(false);
  ch->setDefault(0);
  hvac.onInit();
  EXPECT_EQ(ch->getDefaultFunction(), 0);
}

TEST_F(HvacTestsF, checkDefaultFunctionInitizedByOnInitWithTwoOutputs) {
  OutputSimulatorWithCheck output1;
  OutputSimulatorWithCheck output2;
  Supla::Control::HvacBase hvac(&output1, &output2);

  EXPECT_CALL(output1, setOutputValueCheck(0)).Times(1);
  EXPECT_CALL(output2, setOutputValueCheck(0)).Times(1);

  auto *ch = hvac.getChannel();
  EXPECT_EQ(ch->getDefaultFunction(), 0);

  hvac.onInit();
  // check default function
  EXPECT_EQ(ch->getDefaultFunction(),
            SUPLA_CHANNELFNC_HVAC_THERMOSTAT_HEAT_COOL);

  EXPECT_EQ(ch->getFuncList(),
            SUPLA_BIT_FUNC_HVAC_THERMOSTAT |
                SUPLA_BIT_FUNC_HVAC_THERMOSTAT_HEAT_COOL);

  hvac.enableDifferentialFunctionSupport();
  EXPECT_EQ(ch->getFuncList(), SUPLA_BIT_FUNC_HVAC_THERMOSTAT_HEAT_COOL |
                            SUPLA_BIT_FUNC_HVAC_THERMOSTAT_DIFFERENTIAL |
                            SUPLA_BIT_FUNC_HVAC_THERMOSTAT);
}

TEST_F(HvacTestsF, handleChannelConfigTestsOnEmptyElement) {
  OutputSimulatorWithCheck output;
  Supla::Control::HvacBase hvac(&output);

  Supla::Sensor::Thermometer t1;
  Supla::Sensor::ThermHygroMeter t2;
  Supla::Control::HvacBase master;
  EXPECT_CALL(output, setOutputValueCheck(0)).Times(1);

  ASSERT_EQ(hvac.getChannelNumber(), 0);
  ASSERT_EQ(t1.getChannelNumber(), 1);
  ASSERT_EQ(t2.getChannelNumber(), 2);
  ASSERT_EQ(master.getChannelNumber(), 3);

  // init min max ranges for tempreatures setting and check again setters
  // for temperatures
  hvac.setTemperatureRoomMin(500);           // 5 degrees
  hvac.setTemperatureRoomMax(5000);          // 50 degrees
  hvac.setTemperatureHisteresisMin(20);      // 0.2 degree
  hvac.setTemperatureHisteresisMax(1000);    // 10 degree
  hvac.setTemperatureHeatCoolOffsetMin(200);     // 2 degrees
  hvac.setTemperatureHeatCoolOffsetMax(1000);    // 10 degrees
  hvac.setTemperatureAuxMin(500);   // 5 degrees
  hvac.setTemperatureAuxMax(7500);  // 75 degrees

  EXPECT_EQ(hvac.handleChannelConfig(nullptr, false),
      SUPLA_CONFIG_RESULT_DATA_ERROR);

  TSD_ChannelConfig configFromServer = {};
  configFromServer.ConfigType = SUPLA_CONFIG_TYPE_WEEKLY_SCHEDULE;

  // NONE is only a valid DEFAULT configuration.
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_DATA_ERROR);

  configFromServer.ConfigType = SUPLA_CONFIG_TYPE_DEFAULT;
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);

  configFromServer.Func = SUPLA_CHANNELFNC_HVAC_THERMOSTAT;
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);

  // invalid config size
  configFromServer.ConfigSize = sizeof(TChannelConfig_HVAC) - 1;
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_DATA_ERROR);

  // main thermometer is not set, however we accept such config
  configFromServer.ConfigSize = sizeof(TChannelConfig_HVAC);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);

  TChannelConfig_HVAC *hvacConfig =
      reinterpret_cast<TChannelConfig_HVAC *>(&configFromServer.Config);

  hvacConfig->MainThermometerChannelNo = 1;
  hvacConfig->AuxThermometerType =
      SUPLA_HVAC_AUX_THERMOMETER_TYPE_NOT_SET;

  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  hvac.clearChannelConfigChangedFlag();

  hvacConfig->MasterThermostatIsSet = 1;
  hvacConfig->MasterThermostatChannelNo = master.getChannelNumber();
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_TRUE(hvac.isMasterThermostatSet());
  EXPECT_EQ(hvac.getMasterThermostatChannelNo(), master.getChannelNumber());
  hvac.clearChannelConfigChangedFlag();

  for (auto invalidChannel : {1, 0, 4}) {
    hvacConfig->MasterThermostatChannelNo = invalidChannel;
    EXPECT_EQ(hvac.handleChannelConfig(&configFromServer),
              SUPLA_CONFIG_RESULT_DATA_ERROR);
    EXPECT_TRUE(hvac.isMasterThermostatSet());
    EXPECT_EQ(hvac.getMasterThermostatChannelNo(),
              master.getChannelNumber());
  }

  hvacConfig->MasterThermostatIsSet = 2;
  hvacConfig->MasterThermostatChannelNo = master.getChannelNumber();
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer),
            SUPLA_CONFIG_RESULT_DATA_ERROR);
  EXPECT_TRUE(hvac.isMasterThermostatSet());
  EXPECT_EQ(hvac.getMasterThermostatChannelNo(), master.getChannelNumber());

  hvacConfig->MasterThermostatIsSet = 0;
  hvacConfig->MasterThermostatChannelNo = master.getChannelNumber();
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_FALSE(hvac.isMasterThermostatSet());
  EXPECT_TRUE(hvac.setMasterThermostatChannelNo(master.getChannelNumber()));
  EXPECT_TRUE(hvac.isMasterThermostatSet());
  EXPECT_EQ(hvac.getMasterThermostatChannelNo(), master.getChannelNumber());
  hvac.clearChannelConfigChangedFlag();

  hvacConfig->MainThermometerChannelNo = 0;
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  hvac.clearChannelConfigChangedFlag();

  hvacConfig->MainThermometerChannelNo = 2;
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  hvac.clearChannelConfigChangedFlag();

  // invalid thermometer channel number
  hvacConfig->MainThermometerChannelNo = 3;
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  hvac.clearChannelConfigChangedFlag();

  hvacConfig->MainThermometerChannelNo = 1;
  hvacConfig->AuxThermometerType =
      SUPLA_HVAC_AUX_THERMOMETER_TYPE_FLOOR;
  hvacConfig->AuxThermometerChannelNo = 1;
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_DATA_ERROR);
  hvac.clearChannelConfigChangedFlag();

  hvacConfig->MainThermometerChannelNo = 1;
  hvacConfig->AuxThermometerType =
      SUPLA_HVAC_AUX_THERMOMETER_TYPE_FLOOR;
  hvacConfig->AuxThermometerChannelNo = 1;
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_DATA_ERROR);
  hvac.clearChannelConfigChangedFlag();

  hvacConfig->MainThermometerChannelNo = 1;
  hvacConfig->AuxThermometerType =
      SUPLA_HVAC_AUX_THERMOMETER_TYPE_FLOOR;
  hvacConfig->AuxThermometerChannelNo = 3;
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_DATA_ERROR);
  hvac.clearChannelConfigChangedFlag();

  hvacConfig->MainThermometerChannelNo = 1;
  hvacConfig->AuxThermometerType =
      SUPLA_HVAC_AUX_THERMOMETER_TYPE_FLOOR;
  hvacConfig->AuxThermometerChannelNo = 2;
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  hvac.clearChannelConfigChangedFlag();

  hvacConfig->MainThermometerChannelNo = 2;
  hvacConfig->AuxThermometerType =
      SUPLA_HVAC_AUX_THERMOMETER_TYPE_FLOOR;
  hvacConfig->AuxThermometerChannelNo = 1;
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  hvac.clearChannelConfigChangedFlag();

  hvacConfig->UsedAlgorithm = SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE;
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  hvac.clearChannelConfigChangedFlag();

  hvacConfig->UsedAlgorithm = 15;
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_DATA_ERROR);
  hvac.clearChannelConfigChangedFlag();

  hvacConfig->UsedAlgorithm = SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE;
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  hvac.clearChannelConfigChangedFlag();

  // Check hvacConfig with temperatures configured
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_ECO, 0);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_DATA_ERROR);
  hvac.clearChannelConfigChangedFlag();

  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_ECO, 1600);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  hvac.clearChannelConfigChangedFlag();

  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_COMFORT, 0);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_DATA_ERROR);
  hvac.clearChannelConfigChangedFlag();

  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_COMFORT, 2200);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  hvac.clearChannelConfigChangedFlag();

// TEMPERATURE_BOOST
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_BOOST, 10000);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_DATA_ERROR);
  hvac.clearChannelConfigChangedFlag();

  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_BOOST, 4000);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  hvac.clearChannelConfigChangedFlag();

  // TEMPERATURE_FREEZE_PROTECTION
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_FREEZE_PROTECTION, 0);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_DATA_ERROR);
  hvac.clearChannelConfigChangedFlag();

  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_FREEZE_PROTECTION, 1000);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  hvac.clearChannelConfigChangedFlag();

  // TEMPERATURE_HEAT_PROTECTION
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_HEAT_PROTECTION, 0);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_DATA_ERROR);
  hvac.clearChannelConfigChangedFlag();

  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_HEAT_PROTECTION, 3400);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  hvac.clearChannelConfigChangedFlag();

  // TEMPERATURE_HISTERESIS
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_HISTERESIS, 0);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_DATA_ERROR);
  hvac.clearChannelConfigChangedFlag();

  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_HISTERESIS, 100);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  hvac.clearChannelConfigChangedFlag();

  // TEMPERATURE_AUX_HISTERESIS
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_AUX_HISTERESIS, 0);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_DATA_ERROR);
  hvac.clearChannelConfigChangedFlag();

  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_AUX_HISTERESIS, 150);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  hvac.clearChannelConfigChangedFlag();

  // TEMPERATURE_BELOW_ALARM
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_BELOW_ALARM, 0);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_DATA_ERROR);
  hvac.clearChannelConfigChangedFlag();

  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_BELOW_ALARM, 1800);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  hvac.clearChannelConfigChangedFlag();

  // TEMPERATURE_ABOVE_ALARM
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_ABOVE_ALARM, 0);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_DATA_ERROR);
  hvac.clearChannelConfigChangedFlag();

  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_ABOVE_ALARM, 3500);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  hvac.clearChannelConfigChangedFlag();

  // TEMPERATURE_AUX_MAX_SETPOINT
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_AUX_MAX_SETPOINT, 0);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_DATA_ERROR);
  hvac.clearChannelConfigChangedFlag();

  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_AUX_MAX_SETPOINT, 2000);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  hvac.clearChannelConfigChangedFlag();

  // TEMPERATURE_AUX_MIN_SETPOINT
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_AUX_MIN_SETPOINT, 0);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_DATA_ERROR);
  hvac.clearChannelConfigChangedFlag();

  // aux min setpoint can be lower than aux max in message from server,
  // it will be corrected by device afterwards
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_AUX_MIN_SETPOINT, 2000);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  hvac.clearChannelConfigChangedFlag();

  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_AUX_MIN_SETPOINT, 1000);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);

  // check if themperatures and other paramters were set on the hvac config
  EXPECT_EQ(hvac.getTemperatureEco(),
            Supla::Control::HvacBase::getTemperatureFromStruct(
                &hvacConfig->Temperatures, TEMPERATURE_ECO));

  EXPECT_EQ(hvac.getTemperatureComfort(),
            Supla::Control::HvacBase::getTemperatureFromStruct(
                &hvacConfig->Temperatures, TEMPERATURE_COMFORT));

  EXPECT_EQ(hvac.getTemperatureBoost(),
            Supla::Control::HvacBase::getTemperatureFromStruct(
                &hvacConfig->Temperatures, TEMPERATURE_BOOST));

  EXPECT_EQ(hvac.getTemperatureFreezeProtection(),
            Supla::Control::HvacBase::getTemperatureFromStruct(
                &hvacConfig->Temperatures, TEMPERATURE_FREEZE_PROTECTION));

  EXPECT_EQ(hvac.getTemperatureHeatProtection(),
            Supla::Control::HvacBase::getTemperatureFromStruct(
                &hvacConfig->Temperatures, TEMPERATURE_HEAT_PROTECTION));

  EXPECT_EQ(hvac.getTemperatureHisteresis(),
            Supla::Control::HvacBase::getTemperatureFromStruct(
                &hvacConfig->Temperatures, TEMPERATURE_HISTERESIS));

  EXPECT_EQ(hvac.getTemperatureAuxHisteresis(),
            Supla::Control::HvacBase::getTemperatureFromStruct(
                &hvacConfig->Temperatures, TEMPERATURE_AUX_HISTERESIS));

  EXPECT_EQ(hvac.getTemperatureBelowAlarm(),
            Supla::Control::HvacBase::getTemperatureFromStruct(
                &hvacConfig->Temperatures, TEMPERATURE_BELOW_ALARM));

  EXPECT_EQ(hvac.getTemperatureAboveAlarm(),
            Supla::Control::HvacBase::getTemperatureFromStruct(
                &hvacConfig->Temperatures, TEMPERATURE_ABOVE_ALARM));

  EXPECT_EQ(
      hvac.getTemperatureAuxMaxSetpoint(),
      Supla::Control::HvacBase::getTemperatureFromStruct(
          &hvacConfig->Temperatures, TEMPERATURE_AUX_MAX_SETPOINT));

  EXPECT_EQ(
      hvac.getTemperatureAuxMinSetpoint(),
      Supla::Control::HvacBase::getTemperatureFromStruct(
          &hvacConfig->Temperatures, TEMPERATURE_AUX_MIN_SETPOINT));

  EXPECT_EQ(hvac.getChannel()->getDefaultFunction(),
            SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
}

TEST_F(HvacTestsF, temperatureSettersAndGetters) {
  Supla::Control::HvacBase hvac;
  Supla::Sensor::Thermometer t1;
  Supla::Sensor::ThermHygroMeter t2;

  ASSERT_EQ(hvac.getChannelNumber(), 0);
  ASSERT_EQ(t1.getChannelNumber(), 1);
  ASSERT_EQ(t2.getChannelNumber(), 2);
  // check temperatures - all setters for r/w parameters should fail, because
  // corresponding min/max values are not configured yet
  EXPECT_FALSE(hvac.setTemperatureEco(0));
  EXPECT_FALSE(hvac.setTemperatureEco(-1000));
  EXPECT_FALSE(hvac.setTemperatureEco(1000));

  EXPECT_FALSE(hvac.setTemperatureAboveAlarm(100));
  EXPECT_FALSE(hvac.setTemperatureAboveAlarm(-100));
  EXPECT_FALSE(hvac.setTemperatureAboveAlarm(0));

  EXPECT_FALSE(hvac.setTemperatureBelowAlarm(100));
  EXPECT_FALSE(hvac.setTemperatureBelowAlarm(-100));
  EXPECT_FALSE(hvac.setTemperatureBelowAlarm(0));

  EXPECT_FALSE(hvac.setTemperatureFreezeProtection(100));
  EXPECT_FALSE(hvac.setTemperatureFreezeProtection(-100));
  EXPECT_FALSE(hvac.setTemperatureFreezeProtection(0));

  EXPECT_FALSE(hvac.setTemperatureHeatProtection(100));
  EXPECT_FALSE(hvac.setTemperatureHeatProtection(-100));
  EXPECT_FALSE(hvac.setTemperatureHeatProtection(0));

  EXPECT_FALSE(hvac.setTemperatureComfort(100));
  EXPECT_FALSE(hvac.setTemperatureComfort(-100));
  EXPECT_FALSE(hvac.setTemperatureComfort(0));

  EXPECT_FALSE(hvac.setTemperatureBoost(100));
  EXPECT_FALSE(hvac.setTemperatureBoost(-100));
  EXPECT_FALSE(hvac.setTemperatureBoost(0));

  // there is default histeresis min/max configured
  EXPECT_TRUE(hvac.setTemperatureHisteresis(100));
  EXPECT_FALSE(hvac.setTemperatureHisteresis(-100));
  EXPECT_FALSE(hvac.setTemperatureHisteresis(0));

  EXPECT_TRUE(hvac.setTemperatureAuxHisteresis(140));
  EXPECT_FALSE(hvac.setTemperatureAuxHisteresis(-100));
  EXPECT_FALSE(hvac.setTemperatureAuxHisteresis(0));

  EXPECT_FALSE(hvac.setTemperatureAuxMinSetpoint(100));
  EXPECT_FALSE(hvac.setTemperatureAuxMinSetpoint(-100));
  EXPECT_FALSE(hvac.setTemperatureAuxMinSetpoint(0));

  EXPECT_FALSE(hvac.setTemperatureAuxMaxSetpoint(100));
  EXPECT_FALSE(hvac.setTemperatureAuxMaxSetpoint(-100));
  EXPECT_FALSE(hvac.setTemperatureAuxMaxSetpoint(0));

  // init min max ranges for tempreatures setting and check again setters
  // for temperatures
  hvac.setTemperatureRoomMin(500);           // 5 degrees
  hvac.setTemperatureRoomMax(5000);          // 50 degrees
  hvac.setTemperatureHisteresisMin(20);      // 0.2 degree
  hvac.setTemperatureHisteresisMax(1000);    // 10 degree
  hvac.setTemperatureHeatCoolOffsetMin(200);     // 2 degrees
  hvac.setTemperatureHeatCoolOffsetMax(1000);    // 10 degrees
  hvac.setTemperatureAuxMin(500);   // 5 degrees
  hvac.setTemperatureAuxMax(7500);  // 75 degrees

  EXPECT_EQ(hvac.getTemperatureRoomMin(), 500);
  EXPECT_EQ(hvac.getTemperatureRoomMax(), 5000);
  EXPECT_EQ(hvac.getTemperatureHisteresisMin(), 20);
  EXPECT_EQ(hvac.getTemperatureHisteresisMax(), 1000);
  EXPECT_EQ(hvac.getTemperatureHeatCoolOffsetMin(), 200);
  EXPECT_EQ(hvac.getTemperatureHeatCoolOffsetMax(), 1000);
  EXPECT_EQ(hvac.getTemperatureAuxMin(), 500);
  EXPECT_EQ(hvac.getTemperatureAuxMax(), 7500);

  hvac.setTemperatureRoomMin(600);
  EXPECT_EQ(hvac.getTemperatureRoomMin(), 600);
  EXPECT_EQ(hvac.getTemperatureRoomMax(), 5000);
  EXPECT_EQ(hvac.getTemperatureHisteresisMin(), 20);
  EXPECT_EQ(hvac.getTemperatureHisteresisMax(), 1000);
  EXPECT_EQ(hvac.getTemperatureHeatCoolOffsetMin(), 200);
  EXPECT_EQ(hvac.getTemperatureHeatCoolOffsetMax(), 1000);
  EXPECT_EQ(hvac.getTemperatureAuxMin(), 500);
  EXPECT_EQ(hvac.getTemperatureAuxMax(), 7500);

  EXPECT_FALSE(hvac.setTemperatureEco(0));
  EXPECT_FALSE(hvac.setTemperatureEco(-1000));
  EXPECT_TRUE(hvac.setTemperatureEco(1000));
  EXPECT_TRUE(hvac.setTemperatureEco(600));
  EXPECT_TRUE(hvac.setTemperatureEco(5000));
  EXPECT_FALSE(hvac.setTemperatureEco(599));
  EXPECT_FALSE(hvac.setTemperatureEco(5001));
  EXPECT_EQ(hvac.getTemperatureEco(), 5000);

  EXPECT_TRUE(hvac.setTemperatureComfort(2000));
  EXPECT_FALSE(hvac.setTemperatureComfort(-1000));
  EXPECT_TRUE(hvac.setTemperatureComfort(1000));
  EXPECT_TRUE(hvac.setTemperatureComfort(2000));
  EXPECT_TRUE(hvac.setTemperatureComfort(2400));
  EXPECT_FALSE(hvac.setTemperatureComfort(599));
  EXPECT_FALSE(hvac.setTemperatureComfort(5001));
  EXPECT_EQ(hvac.getTemperatureComfort(), 2400);

  EXPECT_TRUE(hvac.setTemperatureBoost(2000));
  EXPECT_FALSE(hvac.setTemperatureBoost(-1000));
  EXPECT_TRUE(hvac.setTemperatureBoost(1000));
  EXPECT_TRUE(hvac.setTemperatureBoost(2000));
  EXPECT_TRUE(hvac.setTemperatureBoost(3000));
  EXPECT_FALSE(hvac.setTemperatureBoost(599));
  EXPECT_FALSE(hvac.setTemperatureBoost(5001));
  EXPECT_EQ(hvac.getTemperatureBoost(), 3000);

  EXPECT_FALSE(hvac.setTemperatureHisteresis(2000));
  EXPECT_FALSE(hvac.setTemperatureHisteresis(-1000));
  EXPECT_FALSE(hvac.setTemperatureHisteresis(0));
  EXPECT_FALSE(hvac.setTemperatureHisteresis(10));
  EXPECT_TRUE(hvac.setTemperatureHisteresis(20));
  EXPECT_TRUE(hvac.setTemperatureHisteresis(1000));
  EXPECT_TRUE(hvac.setTemperatureHisteresis(100));
  EXPECT_FALSE(hvac.setTemperatureHisteresis(10));
  EXPECT_EQ(hvac.getTemperatureHisteresis(), 100);

  EXPECT_FALSE(hvac.setTemperatureAuxHisteresis(10));
  EXPECT_EQ(hvac.getTemperatureAuxHisteresis(), 140);
  EXPECT_TRUE(hvac.setTemperatureAuxHisteresis(200));
  EXPECT_EQ(hvac.getTemperatureAuxHisteresis(), 200);

  EXPECT_TRUE(hvac.setTemperatureAuxMinSetpoint(2000));
  EXPECT_FALSE(hvac.setTemperatureAuxMinSetpoint(-1000));
  EXPECT_FALSE(hvac.setTemperatureAuxMinSetpoint(0));
  EXPECT_FALSE(hvac.setTemperatureAuxMinSetpoint(10));
  EXPECT_TRUE(hvac.setTemperatureAuxMinSetpoint(500));
  EXPECT_TRUE(hvac.setTemperatureAuxMinSetpoint(1000));
  EXPECT_TRUE(hvac.setTemperatureAuxMinSetpoint(5000));
  EXPECT_FALSE(hvac.setTemperatureAuxMinSetpoint(10));
  EXPECT_EQ(hvac.getTemperatureAuxMinSetpoint(), 5000);

  EXPECT_FALSE(hvac.setTemperatureAuxMaxSetpoint(2000));
  EXPECT_TRUE(hvac.setTemperatureAuxMaxSetpoint(6000));
  EXPECT_FALSE(hvac.setTemperatureAuxMaxSetpoint(-1000));
  EXPECT_FALSE(hvac.setTemperatureAuxMaxSetpoint(0));
  EXPECT_FALSE(hvac.setTemperatureAuxMaxSetpoint(10));
  EXPECT_FALSE(hvac.setTemperatureAuxMaxSetpoint(501));

  // change min setpoint
  EXPECT_TRUE(hvac.setTemperatureAuxMinSetpoint(500));
  // ang check max setpoint (min setpoint offset is not kept)
  EXPECT_FALSE(hvac.setTemperatureAuxMaxSetpoint(501));
  EXPECT_TRUE(hvac.setTemperatureAuxMaxSetpoint(1000));
  EXPECT_FALSE(hvac.setTemperatureAuxMaxSetpoint(10));
  EXPECT_EQ(hvac.getTemperatureAuxMaxSetpoint(), 1000);

  // change min setpoint (higher than max setpoint)
  EXPECT_FALSE(hvac.setTemperatureAuxMinSetpoint(1500));

  // check below and above alarm setters
  EXPECT_FALSE(hvac.setTemperatureBelowAlarm(-10));
  EXPECT_TRUE(hvac.setTemperatureAboveAlarm(1000));
  EXPECT_FALSE(hvac.setTemperatureBelowAlarm(500));
  EXPECT_FALSE(hvac.setTemperatureAboveAlarm(500));
  EXPECT_TRUE(hvac.setTemperatureBelowAlarm(5000));
  EXPECT_TRUE(hvac.setTemperatureAboveAlarm(4500));
  EXPECT_TRUE(hvac.setTemperatureBelowAlarm(1000));
  EXPECT_TRUE(hvac.setTemperatureAboveAlarm(1000));
}

TEST_F(HvacTestsF, otherConfigurationSettersAndGetters) {
  Supla::Control::HvacBase hvac;
  Supla::Sensor::Thermometer t1;
  Supla::Sensor::ThermHygroMeter t2;

  EXPECT_EQ(hvac.getUsedAlgorithm(), SUPLA_HVAC_ALGORITHM_NOT_SET);

  hvac.onInit();

  EXPECT_EQ(hvac.getMinOnTimeS(), 0);
  EXPECT_EQ(hvac.getMinOffTimeS(), 0);
  EXPECT_EQ(hvac.getMainThermometerChannelNo(), -1);
  EXPECT_EQ(hvac.getAuxThermometerChannelNo(), -1);
  EXPECT_EQ(hvac.getAuxThermometerType(),
            SUPLA_HVAC_AUX_THERMOMETER_TYPE_NOT_SET);
  EXPECT_EQ(hvac.getUsedAlgorithm(),
            SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE);

  EXPECT_FALSE(hvac.isAntiFreezeAndHeatProtectionEnabled());

  EXPECT_EQ(hvac.getMinOnTimeS(), 0);
  EXPECT_EQ(hvac.getMinOffTimeS(), 0);

  EXPECT_TRUE(
      hvac.setUsedAlgorithm(SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE));
  EXPECT_EQ(hvac.getUsedAlgorithm(),
            SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE);
  EXPECT_FALSE(hvac.setUsedAlgorithm(999));
  EXPECT_EQ(hvac.getUsedAlgorithm(),
            SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE);

  EXPECT_TRUE(hvac.setMinOnTimeS(10));
  EXPECT_EQ(hvac.getMinOnTimeS(), 10);
  EXPECT_FALSE(hvac.setMinOnTimeS(10000));
  EXPECT_EQ(hvac.getMinOnTimeS(), 10);

  EXPECT_TRUE(hvac.setMinOffTimeS(20));
  EXPECT_EQ(hvac.getMinOffTimeS(), 20);
  EXPECT_FALSE(hvac.setMinOffTimeS(10000));
  EXPECT_EQ(hvac.getMinOffTimeS(), 20);

  hvac.setAntiFreezeAndHeatProtectionEnabled(true);
  EXPECT_FALSE(hvac.isAntiFreezeAndHeatProtectionEnabled());
  hvac.getChannel()->setDefault(SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
  EXPECT_TRUE(hvac.isAntiFreezeAndHeatProtectionEnabled());
  hvac.setAntiFreezeAndHeatProtectionEnabled(false);
  EXPECT_FALSE(hvac.isAntiFreezeAndHeatProtectionEnabled());

  EXPECT_TRUE(hvac.setMainThermometerChannelNo(0));
  EXPECT_FALSE(hvac.setAuxThermometerChannelNo(10));
  EXPECT_EQ(hvac.getAuxThermometerType(),
            SUPLA_HVAC_AUX_THERMOMETER_TYPE_NOT_SET);

  EXPECT_TRUE(hvac.setMainThermometerChannelNo(1));
  EXPECT_EQ(hvac.getMainThermometerChannelNo(), 1);
  EXPECT_FALSE(hvac.setAuxThermometerChannelNo(1));
  EXPECT_EQ(hvac.getMainThermometerChannelNo(), 1);
  EXPECT_EQ(hvac.getAuxThermometerChannelNo(), -1);
  EXPECT_EQ(hvac.getAuxThermometerType(),
            SUPLA_HVAC_AUX_THERMOMETER_TYPE_NOT_SET);

  EXPECT_TRUE(hvac.setAuxThermometerChannelNo(2));
  EXPECT_EQ(hvac.getAuxThermometerChannelNo(), 2);
  EXPECT_EQ(hvac.getAuxThermometerType(),
            SUPLA_HVAC_AUX_THERMOMETER_TYPE_DISABLED);
  hvac.setAuxThermometerType(
      SUPLA_HVAC_AUX_THERMOMETER_TYPE_WATER);
  EXPECT_EQ(hvac.getAuxThermometerType(),
            SUPLA_HVAC_AUX_THERMOMETER_TYPE_WATER);

  // setting to the same channel number as hvac channel should remove
  // secondary thermometer
  EXPECT_TRUE(hvac.setAuxThermometerChannelNo(0));
  EXPECT_EQ(hvac.getAuxThermometerType(),
            SUPLA_HVAC_AUX_THERMOMETER_TYPE_NOT_SET);

  EXPECT_TRUE(hvac.setOutputValueOnError(0));
  EXPECT_EQ(hvac.getOutputValueOnError(), 0);
  EXPECT_TRUE(hvac.setOutputValueOnError(1));
  EXPECT_EQ(hvac.getOutputValueOnError(), 1);
  EXPECT_TRUE(hvac.setOutputValueOnError(100));
  EXPECT_EQ(hvac.getOutputValueOnError(), 100);
  EXPECT_TRUE(hvac.setOutputValueOnError(101));
  EXPECT_EQ(hvac.getOutputValueOnError(), 100);
  EXPECT_TRUE(hvac.setOutputValueOnError(-1));
  EXPECT_EQ(hvac.getOutputValueOnError(), -1);
  EXPECT_TRUE(hvac.setOutputValueOnError(-100));
  EXPECT_EQ(hvac.getOutputValueOnError(), -100);
  EXPECT_TRUE(hvac.setOutputValueOnError(-101));
  EXPECT_EQ(hvac.getOutputValueOnError(), -100);
}

TEST_F(HvacTestsF, thermometerChannelSettersValidateRawDisableSentinel) {
  OutputSimulator output;
  Supla::Control::HvacBase hvac(&output);
  Supla::Sensor::Thermometer mainThermometer;
  Supla::Sensor::ThermHygroMeter auxThermometer;
  Supla::Sensor::VirtualBinary nonThermometer;

  hvac.onInit();

  ASSERT_TRUE(hvac.setMainThermometerChannelNo(
      mainThermometer.getChannelNumber()));
  EXPECT_EQ(hvac.getMainThermometerChannelNo(),
            mainThermometer.getChannelNumber());
  EXPECT_FALSE(hvac.setMainThermometerChannelNo(
      nonThermometer.getChannelNumber()));
  EXPECT_EQ(hvac.getMainThermometerChannelNo(),
            mainThermometer.getChannelNumber());
  EXPECT_FALSE(hvac.setMainThermometerChannelNo(-2));
  EXPECT_EQ(hvac.getMainThermometerChannelNo(),
            mainThermometer.getChannelNumber());
  EXPECT_FALSE(hvac.setMainThermometerChannelNo(300));
  EXPECT_EQ(hvac.getMainThermometerChannelNo(),
            mainThermometer.getChannelNumber());

  EXPECT_TRUE(hvac.setMainThermometerChannelNo(-1));
  EXPECT_EQ(hvac.getMainThermometerChannelNo(), -1);
  EXPECT_TRUE(hvac.setMainThermometerChannelNo(hvac.getChannelNumber()));
  EXPECT_EQ(hvac.getMainThermometerChannelNo(), -1);
  EXPECT_TRUE(hvac.setMainThermometerChannelNo(
      mainThermometer.getChannelNumber()));

  ASSERT_TRUE(hvac.setAuxThermometerChannelNo(
      auxThermometer.getChannelNumber()));
  EXPECT_EQ(hvac.getAuxThermometerChannelNo(),
            auxThermometer.getChannelNumber());
  EXPECT_FALSE(hvac.setAuxThermometerChannelNo(
      nonThermometer.getChannelNumber()));
  EXPECT_EQ(hvac.getAuxThermometerChannelNo(),
            auxThermometer.getChannelNumber());
  EXPECT_FALSE(hvac.setAuxThermometerChannelNo(-2));
  EXPECT_EQ(hvac.getAuxThermometerChannelNo(),
            auxThermometer.getChannelNumber());
  EXPECT_FALSE(hvac.setAuxThermometerChannelNo(300));
  EXPECT_EQ(hvac.getAuxThermometerChannelNo(),
            auxThermometer.getChannelNumber());

  EXPECT_TRUE(hvac.setAuxThermometerChannelNo(-1));
  EXPECT_EQ(hvac.getAuxThermometerChannelNo(), -1);
  EXPECT_TRUE(hvac.setAuxThermometerChannelNo(hvac.getChannelNumber()));
  EXPECT_EQ(hvac.getAuxThermometerChannelNo(), -1);
  EXPECT_TRUE(hvac.setAuxThermometerChannelNo(
      auxThermometer.getChannelNumber()));
}

TEST_F(HvacTestsF, invalidThermometerAssignmentsAreClearedOnInit) {
  OutputSimulator output;
  Supla::Control::HvacBase hvac(&output);

  hvac.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
  hvac.initDefaultConfig();

  ASSERT_TRUE(hvac.setMainThermometerChannelNo(99));
  ASSERT_TRUE(hvac.setAuxThermometerChannelNo(98));
  ASSERT_EQ(hvac.getMainThermometerChannelNo(), 99);
  ASSERT_EQ(hvac.getAuxThermometerChannelNo(), 98);

  hvac.onInit();

  EXPECT_EQ(hvac.getMainThermometerChannelNo(), -1);
  EXPECT_EQ(hvac.getAuxThermometerChannelNo(), -1);
}

TEST_F(HvacTestsF, relayChannelSettersValidateRawDisableSentinel) {
  OutputSimulator output;
  Supla::Control::HvacBase hvac(&output);
  Supla::Control::Relay pumpRelay(1);
  Supla::Control::Relay sourceRelay(2);
  Supla::Sensor::Thermometer nonRelay;

  hvac.onInit();

  ASSERT_TRUE(hvac.setPumpSwitchChannelNo(pumpRelay.getChannelNumber()));
  EXPECT_EQ(hvac.getPumpSwitchChannelNo(), pumpRelay.getChannelNumber());
  EXPECT_TRUE(hvac.isPumpSwitchSet());
  EXPECT_FALSE(hvac.setPumpSwitchChannelNo(nonRelay.getChannelNumber()));
  EXPECT_EQ(hvac.getPumpSwitchChannelNo(), pumpRelay.getChannelNumber());
  EXPECT_FALSE(hvac.setPumpSwitchChannelNo(-2));
  EXPECT_EQ(hvac.getPumpSwitchChannelNo(), pumpRelay.getChannelNumber());
  EXPECT_FALSE(hvac.setPumpSwitchChannelNo(300));
  EXPECT_EQ(hvac.getPumpSwitchChannelNo(), pumpRelay.getChannelNumber());

  EXPECT_TRUE(hvac.setPumpSwitchChannelNo(-1));
  EXPECT_FALSE(hvac.isPumpSwitchSet());
  EXPECT_EQ(hvac.getPumpSwitchChannelNo(), -1);
  EXPECT_TRUE(hvac.setPumpSwitchChannelNo(hvac.getChannelNumber()));
  EXPECT_FALSE(hvac.isPumpSwitchSet());
  EXPECT_EQ(hvac.getPumpSwitchChannelNo(), -1);
  EXPECT_TRUE(hvac.setPumpSwitchChannelNo(pumpRelay.getChannelNumber()));

  ASSERT_TRUE(hvac.setHeatOrColdSourceSwitchChannelNo(
      sourceRelay.getChannelNumber()));
  EXPECT_EQ(hvac.getHeatOrColdSourceSwitchChannelNo(),
            sourceRelay.getChannelNumber());
  EXPECT_TRUE(hvac.isHeatOrColdSourceSwitchSet());
  EXPECT_FALSE(hvac.setHeatOrColdSourceSwitchChannelNo(
      nonRelay.getChannelNumber()));
  EXPECT_EQ(hvac.getHeatOrColdSourceSwitchChannelNo(),
            sourceRelay.getChannelNumber());
  EXPECT_FALSE(hvac.setHeatOrColdSourceSwitchChannelNo(-2));
  EXPECT_EQ(hvac.getHeatOrColdSourceSwitchChannelNo(),
            sourceRelay.getChannelNumber());
  EXPECT_FALSE(hvac.setHeatOrColdSourceSwitchChannelNo(300));
  EXPECT_EQ(hvac.getHeatOrColdSourceSwitchChannelNo(),
            sourceRelay.getChannelNumber());

  EXPECT_TRUE(hvac.setHeatOrColdSourceSwitchChannelNo(-1));
  EXPECT_FALSE(hvac.isHeatOrColdSourceSwitchSet());
  EXPECT_EQ(hvac.getHeatOrColdSourceSwitchChannelNo(), -1);
  EXPECT_TRUE(hvac.setHeatOrColdSourceSwitchChannelNo(
      hvac.getChannelNumber()));
  EXPECT_FALSE(hvac.isHeatOrColdSourceSwitchSet());
  EXPECT_EQ(hvac.getHeatOrColdSourceSwitchChannelNo(), -1);
  EXPECT_TRUE(hvac.setHeatOrColdSourceSwitchChannelNo(
      sourceRelay.getChannelNumber()));
}

TEST_F(HvacTestsF, invalidRelayAssignmentsAreClearedOnInit) {
  OutputSimulator output;
  Supla::Control::HvacBase hvac(&output);

  hvac.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
  hvac.initDefaultConfig();

  ASSERT_TRUE(hvac.setPumpSwitchChannelNo(99));
  ASSERT_TRUE(hvac.setHeatOrColdSourceSwitchChannelNo(98));
  ASSERT_TRUE(hvac.isPumpSwitchSet());
  ASSERT_TRUE(hvac.isHeatOrColdSourceSwitchSet());

  hvac.onInit();

  EXPECT_FALSE(hvac.isPumpSwitchSet());
  EXPECT_FALSE(hvac.isHeatOrColdSourceSwitchSet());
  EXPECT_EQ(hvac.getPumpSwitchChannelNo(), -1);
  EXPECT_EQ(hvac.getHeatOrColdSourceSwitchChannelNo(), -1);
}

TEST_F(HvacTestWithChannelSetupF, handleChannelConfigWithConfigStorage) {
  // This legacy validation/serialization fixture has no durable backend.
  // Ordinary ChannelConfig must neither commit nor roll back.
  EXPECT_CALL(cfg, commit()).Times(0);
  EXPECT_CALL(cfg, eraseKey(StrEq("0_hvac_cfg2"))).Times(0);
  EXPECT_CALL(cfg, init());
  TSD_ChannelConfig configFromServer = {};
  configFromServer.ConfigType = SUPLA_CONFIG_TYPE_DEFAULT;
  configFromServer.Func = SUPLA_CHANNELFNC_HVAC_THERMOSTAT;
  configFromServer.ConfigSize = sizeof(TChannelConfig_HVAC);
  TChannelConfig_HVAC *hvacConfig =
      reinterpret_cast<TChannelConfig_HVAC *>(&configFromServer.Config);
  hvacConfig->MainThermometerChannelNo = 1;
  hvacConfig->AuxThermometerType =
      SUPLA_HVAC_AUX_THERMOMETER_TYPE_FLOOR;
  hvacConfig->AuxThermometerChannelNo = 2;
  hvacConfig->AntiFreezeAndOverheatProtectionEnabled = 1;
  hvacConfig->MinOnTimeS = 10;
  hvacConfig->MinOffTimeS = 20;
  hvacConfig->OutputValueOnError = 100;
  hvacConfig->Subfunction = SUPLA_HVAC_SUBFUNCTION_HEAT;
  hvacConfig->UsedAlgorithm = SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE;
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_ECO, 1600);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_COMFORT, 2200);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_BOOST, 2500);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_FREEZE_PROTECTION, 1000);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_HEAT_PROTECTION, 3400);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_HISTERESIS, 100);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_BELOW_ALARM, 1800);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_ABOVE_ALARM, 3500);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_AUX_MAX_SETPOINT, 3000);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_AUX_MIN_SETPOINT, 2000);

  EXPECT_CALL(output, setOutputValueCheck(0)).Times(1);
  EXPECT_CALL(cfg, getInt32(StrEq("0_fnc"), _))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(cfg, getUInt32(StrEq("0_cfg_chng_t"), _))
      .WillOnce(Return(false));
  EXPECT_CALL(cfg, getUInt8(StrEq("0_cfg_chng"), _))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(cfg, getUInt8(StrEq("0_weekly_chng"), _))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(cfg,
              getBlob(StrEq("0_hvac_cfg"), _, sizeof(TChannelConfig_HVAC)))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(
      cfg,
      getBlob(
          StrEq("0_hvac_weekly"), _, sizeof(TChannelConfig_WeeklySchedule)))
      .Times(0);
  EXPECT_CALL(cfg, saveWithDelay(_)).Times(AtLeast(1));
  EXPECT_CALL(cfg,
              setInt32(StrEq("0_fnc"), SUPLA_CHANNELFNC_HVAC_THERMOSTAT))
      .Times(testing::AtLeast(1)).WillRepeatedly(Return(true));

  EXPECT_CALL(cfg,
              setUInt32(StrEq("0_cfg_chng_t"), 0))
      .Times(1).WillOnce(Return(true));

  EXPECT_CALL(cfg, setBlob(StrEq("0_hvac_cfg2"), _,
                      sizeof(Supla::Control::HvacStoredConfigV2)))
      .WillOnce(
          [this](const char *, const char *buf, int size) {
            TChannelConfig_HVAC expectedData = {};
            expectedData.MainThermometerChannelNo = 1;
            expectedData.AuxThermometerChannelNo = 2;
            expectedData.AuxThermometerType =
                SUPLA_HVAC_AUX_THERMOMETER_TYPE_FLOOR;
            expectedData.AntiFreezeAndOverheatProtectionEnabled = 1;
            expectedData.AvailableAlgorithms =
                SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE |
                SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_AT_MOST;
            expectedData.UsedAlgorithm =
                SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE;
            expectedData.MinOnTimeS = 10;
            expectedData.MinOffTimeS = 20;
            expectedData.OutputValueOnError = 100;
            expectedData.Subfunction = SUPLA_HVAC_SUBFUNCTION_HEAT;
            expectedData.Temperatures = {};

            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_ECO, 1600);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_COMFORT, 2200);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_BOOST, 2500);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures,
                TEMPERATURE_FREEZE_PROTECTION,
                1000);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_HEAT_PROTECTION, 3400);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_HISTERESIS, 100);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_BELOW_ALARM, 1800);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_ABOVE_ALARM, 3500);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures,
                TEMPERATURE_AUX_MAX_SETPOINT,
                3000);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures,
                TEMPERATURE_AUX_MIN_SETPOINT,
                2000);

            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_ROOM_MIN, 500);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_ROOM_MAX, 4000);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_HISTERESIS_MIN, 20);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_HISTERESIS_MAX, 1000);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures,
                TEMPERATURE_HEAT_COOL_OFFSET_MIN,
                200);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures,
                TEMPERATURE_HEAT_COOL_OFFSET_MAX,
                1000);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_AUX_MIN, 500);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures,
                TEMPERATURE_AUX_MAX,
                7500);

            const auto expectedRecord = Supla::Control::storeHvacConfig(
                Supla::Control::HvacConfiguration::fromLegacy(
                    expectedData, hvac->getChannelNumber()),
                hvac->getChannel()->getDefaultFunction());
            EXPECT_EQ(size, sizeof(expectedRecord));
            EXPECT_EQ(0, memcmp(buf, &expectedRecord, size));
            return 1;
          });
  EXPECT_CALL(cfg,
              setBlob(StrEq("0_hvac_weekly"), _, _))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(cfg,
              setBlob(StrEq("0_hvac_aweekly"), _, _))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(cfg,
              setUInt8(StrEq("0_weekly_chng"), _))
      .WillRepeatedly(Return(true));

  hvac->onLoadConfig(nullptr);
  hvac->onLoadState();
  hvac->onInit();
  hvac->onRegistered(nullptr);

  for (int i = 0; i < 10; ++i) {
    hvac->iterateAlways();
    hvac->iterateConnected();
  }
  EXPECT_EQ(hvac->handleChannelConfig(&configFromServer, false),
      SUPLA_CONFIG_RESULT_TRUE);
}

TEST_F(HvacTestWithChannelSetupF, startupProcedureWithEmptyConfig) {
  // This legacy validation/serialization fixture has no durable backend.
  // Ordinary ChannelConfig must neither commit nor roll back.
  EXPECT_CALL(cfg, commit()).Times(0);
  EXPECT_CALL(cfg, eraseKey(StrEq("0_hvac_cfg2"))).Times(0);
  EXPECT_CALL(cfg, init());
  // Config storage doesn't contain any data about HVAC channel, so it returns
  // false on each getxxx call. Then function is initialized and saved to
  // storage.
  EXPECT_CALL(output, setOutputValueCheck(0)).Times(1);
  EXPECT_CALL(cfg, saveWithDelay(_)).Times(AtLeast(1));
  EXPECT_CALL(cfg, getInt32(StrEq("0_fnc"), _))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(cfg, getUInt32(StrEq("0_cfg_chng_t"), _))
      .WillOnce(Return(false));
  EXPECT_CALL(cfg, getUInt8(StrEq("0_cfg_chng"), _))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(cfg, getUInt8(StrEq("0_weekly_chng"), _))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(cfg,
              getBlob(StrEq("0_hvac_cfg"), _, sizeof(TChannelConfig_HVAC)))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(
      cfg,
      getBlob(
          StrEq("0_hvac_weekly"), _, sizeof(TChannelConfig_WeeklySchedule)))
      .Times(0);
  EXPECT_CALL(cfg,
              setInt32(StrEq("0_fnc"), SUPLA_CHANNELFNC_HVAC_THERMOSTAT))
      .Times(testing::AtLeast(1))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(cfg, setUInt32(StrEq("0_cfg_chng_t"), 0))
      .Times(1)
      .WillOnce(Return(true));

  EXPECT_CALL(cfg,
              setBlob(StrEq("0_hvac_weekly"), _, _))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(cfg,
              setBlob(StrEq("0_hvac_aweekly"), _, _))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(cfg,
              setUInt8(StrEq("0_weekly_chng"), _))
      .WillRepeatedly(Return(true));

  EXPECT_CALL(cfg, setBlob(StrEq("0_hvac_cfg2"), _,
                      sizeof(Supla::Control::HvacStoredConfigV2)))
      .WillOnce(
          [this](const char *, const char *buf, int size) {
            TChannelConfig_HVAC expectedData = {};
            expectedData.MainThermometerChannelNo = 1;
            expectedData.AuxThermometerChannelNo = 2;
            expectedData.AuxThermometerType =
                SUPLA_HVAC_AUX_THERMOMETER_TYPE_FLOOR;
            expectedData.AntiFreezeAndOverheatProtectionEnabled = 1;
            expectedData.AvailableAlgorithms =
                SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE |
                SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_AT_MOST;
            expectedData.UsedAlgorithm =
                SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE;
            expectedData.MinOnTimeS = 10;
            expectedData.MinOffTimeS = 20;
            expectedData.Subfunction = SUPLA_HVAC_SUBFUNCTION_HEAT;
            expectedData.Temperatures = {};

            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_ECO, 1600);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_COMFORT, 2200);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_BOOST, 2500);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures,
                TEMPERATURE_FREEZE_PROTECTION,
                1000);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_HEAT_PROTECTION, 3400);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_HISTERESIS, 100);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_BELOW_ALARM, 1800);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_ABOVE_ALARM, 3500);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures,
                TEMPERATURE_AUX_MAX_SETPOINT,
                3000);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures,
                TEMPERATURE_AUX_MIN_SETPOINT,
                2000);

            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_ROOM_MIN, 500);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_ROOM_MAX, 4000);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_HISTERESIS_MIN, 20);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_HISTERESIS_MAX, 1000);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures,
                TEMPERATURE_HEAT_COOL_OFFSET_MIN,
                200);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures,
                TEMPERATURE_HEAT_COOL_OFFSET_MAX,
                1000);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_AUX_MIN, 500);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures,
                TEMPERATURE_AUX_MAX,
                7500);

            const auto expectedRecord = Supla::Control::storeHvacConfig(
                Supla::Control::HvacConfiguration::fromLegacy(
                    expectedData, hvac->getChannelNumber()),
                hvac->getChannel()->getDefaultFunction());
            EXPECT_EQ(size, sizeof(expectedRecord));
            EXPECT_EQ(0, memcmp(buf, &expectedRecord, size));
            return 1;
          });

  hvac->onLoadConfig(nullptr);
  hvac->onLoadState();
  hvac->onInit();
  hvac->onRegistered(nullptr);

  for (int i = 0; i < 10; ++i) {
    hvac->iterateAlways();
    hvac->iterateConnected();
  }

  // send config from server
  TSD_ChannelConfig configFromServer = {};
  configFromServer.ConfigType = SUPLA_CONFIG_TYPE_DEFAULT;
  configFromServer.Func = SUPLA_CHANNELFNC_HVAC_THERMOSTAT;
  configFromServer.ConfigSize = sizeof(TChannelConfig_HVAC);
  TChannelConfig_HVAC *hvacConfig =
      reinterpret_cast<TChannelConfig_HVAC *>(&configFromServer.Config);
  hvacConfig->MainThermometerChannelNo = 1;
  hvacConfig->AuxThermometerType =
      SUPLA_HVAC_AUX_THERMOMETER_TYPE_FLOOR;
  hvacConfig->AuxThermometerChannelNo = 2;
  hvacConfig->AntiFreezeAndOverheatProtectionEnabled = 1;
  hvacConfig->MinOnTimeS = 10;
  hvacConfig->MinOffTimeS = 20;
  hvacConfig->Subfunction = SUPLA_HVAC_SUBFUNCTION_HEAT;
  hvacConfig->UsedAlgorithm = SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE;
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_ECO, 1600);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_COMFORT, 2200);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_BOOST, 2500);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_FREEZE_PROTECTION, 1000);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_HEAT_PROTECTION, 3400);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_HISTERESIS, 100);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_BELOW_ALARM, 1800);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_ABOVE_ALARM, 3500);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_AUX_MAX_SETPOINT, 3000);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_AUX_MIN_SETPOINT, 2000);

  EXPECT_EQ(hvac->handleChannelConfig(&configFromServer, false),
      SUPLA_CONFIG_RESULT_TRUE);

  EXPECT_EQ(hvac->getMainThermometerChannelNo(), 1);
}

TEST_F(HvacTestWithChannelSetupF,
       startupProcedureWithConfigChangedBeforeConnection) {
  // This legacy validation/serialization fixture has no durable backend.
  // Ordinary ChannelConfig must neither commit nor roll back.
  EXPECT_CALL(cfg, commit()).Times(0);
  EXPECT_CALL(cfg, eraseKey(StrEq("0_hvac_cfg2"))).Times(0);
  EXPECT_CALL(cfg, init());
  ProtocolLayerMock proto;
  ::testing::Sequence s1, s2;
  // Config storage doesn't contain any data about HVAC channel, so it returns
  // false on each getxxx call. Then function is initialized and saved to
  // storage.
  EXPECT_CALL(proto, sendChannelValueChanged(0, _, _, _)).Times(1);
  EXPECT_CALL(output, setOutputValueCheck(0)).Times(1);
  EXPECT_CALL(cfg, saveWithDelay(_)).Times(AtLeast(1));
  EXPECT_CALL(cfg, getInt32(StrEq("0_fnc"), _))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(cfg, getUInt32(StrEq("0_cfg_chng_t"), _))
      .WillOnce(Return(false));
  EXPECT_CALL(cfg, getUInt8(StrEq("0_cfg_chng"), _))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(cfg, getUInt8(StrEq("0_weekly_chng"), _))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(cfg,
              getBlob(StrEq("0_hvac_cfg"), _, sizeof(TChannelConfig_HVAC)))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(
      cfg,
      getBlob(
          StrEq("0_hvac_weekly"), _, sizeof(TChannelConfig_WeeklySchedule)))
      .Times(0);
  EXPECT_CALL(cfg,
              setInt32(StrEq("0_fnc"), SUPLA_CHANNELFNC_HVAC_THERMOSTAT))
      .Times(testing::AtLeast(1))
      .WillRepeatedly(Return(true));

  EXPECT_CALL(cfg,
              setBlob(StrEq("0_hvac_cfg2"), _,
                      sizeof(Supla::Control::HvacStoredConfigV2)))
      .Times(1)
      .InSequence(s1)
      .WillOnce(Return(true));

  EXPECT_CALL(cfg, setUInt32(StrEq("0_cfg_chng_t"), 1))
      .Times(1)
      .InSequence(s2)
      .WillRepeatedly(Return(true));

  EXPECT_CALL(cfg, setUInt32(StrEq("0_cfg_chng_t"), 0))
      .Times(2)
      .InSequence(s2)
      .WillRepeatedly(Return(true));

  EXPECT_CALL(cfg,
              setBlob(StrEq("0_hvac_weekly"), _, _))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(cfg,
              setBlob(StrEq("0_hvac_aweekly"), _, _))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(cfg,
              setUInt8(StrEq("0_weekly_chng"), _))
      .WillRepeatedly(Return(true));

  EXPECT_CALL(cfg, setBlob(StrEq("0_hvac_cfg2"), _,
                      sizeof(Supla::Control::HvacStoredConfigV2)))
      .InSequence(s1)
      .WillOnce(
          [this](const char *, const char *buf, int size) {
            TChannelConfig_HVAC expectedData = {};
            expectedData.MainThermometerChannelNo = 1;
            expectedData.AuxThermometerChannelNo = 2;
            expectedData.AuxThermometerType =
                SUPLA_HVAC_AUX_THERMOMETER_TYPE_FLOOR;
            expectedData.AntiFreezeAndOverheatProtectionEnabled = 1;
            expectedData.AvailableAlgorithms =
                SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE |
                SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_AT_MOST;
            expectedData.UsedAlgorithm =
                SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE;
            expectedData.MinOnTimeS = 10;
            expectedData.MinOffTimeS = 20;
            expectedData.Subfunction = SUPLA_HVAC_SUBFUNCTION_HEAT;
            expectedData.Temperatures = {};

            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_ECO, 1600);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_COMFORT, 2200);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_BOOST, 2500);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures,
                TEMPERATURE_FREEZE_PROTECTION,
                1000);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_HEAT_PROTECTION, 3400);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_HISTERESIS, 100);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_BELOW_ALARM, 1800);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_ABOVE_ALARM, 3500);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures,
                TEMPERATURE_AUX_MAX_SETPOINT,
                3000);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures,
                TEMPERATURE_AUX_MIN_SETPOINT,
                2000);

            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_ROOM_MIN, 500);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_ROOM_MAX, 4000);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_HISTERESIS_MIN, 20);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_HISTERESIS_MAX, 1000);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures,
                TEMPERATURE_HEAT_COOL_OFFSET_MIN,
                200);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures,
                TEMPERATURE_HEAT_COOL_OFFSET_MAX,
                1000);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures, TEMPERATURE_AUX_MIN, 500);
            Supla::Control::HvacBase::setTemperatureInStruct(
                &expectedData.Temperatures,
                TEMPERATURE_AUX_MAX,
                7500);

            const auto expectedRecord = Supla::Control::storeHvacConfig(
                Supla::Control::HvacConfiguration::fromLegacy(
                    expectedData, hvac->getChannelNumber()),
                hvac->getChannel()->getDefaultFunction());
            EXPECT_EQ(size, sizeof(expectedRecord));
            EXPECT_EQ(0, memcmp(buf, &expectedRecord, size));
            return 1;
          });

  hvac->onLoadConfig(nullptr);
  hvac->onLoadState();
  hvac->onInit();

  hvac->setTemperatureEco(1600);

  hvac->onRegistered(nullptr);

  for (int i = 0; i < 10; ++i) {
    hvac->iterateAlways();
    hvac->iterateConnected();
  }

  // send config from server
  TSD_ChannelConfig configFromServer = {};
  configFromServer.ConfigType = SUPLA_CONFIG_TYPE_DEFAULT;
  configFromServer.Func = SUPLA_CHANNELFNC_HVAC_THERMOSTAT;
  configFromServer.ConfigSize = sizeof(TChannelConfig_HVAC);
  TChannelConfig_HVAC *hvacConfig =
      reinterpret_cast<TChannelConfig_HVAC *>(&configFromServer.Config);
  hvacConfig->MainThermometerChannelNo = 1;
  hvacConfig->AuxThermometerType =
      SUPLA_HVAC_AUX_THERMOMETER_TYPE_FLOOR;
  hvacConfig->AuxThermometerChannelNo = 2;
  hvacConfig->AntiFreezeAndOverheatProtectionEnabled = 1;
  hvacConfig->MinOnTimeS = 10;
  hvacConfig->MinOffTimeS = 20;
  hvacConfig->Subfunction = SUPLA_HVAC_SUBFUNCTION_HEAT;
  hvacConfig->UsedAlgorithm = SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE;
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_ECO, 1600);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_COMFORT, 2200);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_BOOST, 2500);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_FREEZE_PROTECTION, 1000);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_HEAT_PROTECTION, 3400);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_HISTERESIS, 100);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_BELOW_ALARM, 1800);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_ABOVE_ALARM, 3500);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_AUX_MAX_SETPOINT, 3000);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_AUX_MIN_SETPOINT, 2000);

  EXPECT_EQ(hvac->handleChannelConfig(&configFromServer, false),
      SUPLA_CONFIG_RESULT_TRUE);

  // above set config from server should be ignored
  EXPECT_EQ(hvac->getMainThermometerChannelNo(), -1);

  hvac->handleChannelConfigFinished();

  EXPECT_CALL(proto,
              setChannelConfig(0,
                               SUPLA_CHANNELFNC_HVAC_THERMOSTAT,
                               _,
                               sizeof(TChannelConfig_HVAC),
                               SUPLA_CONFIG_TYPE_DEFAULT))
      .Times(AtLeast(1))
      .WillRepeatedly([](uint8_t,
                         _supla_int_t,
                         void *buf,
                         int size,
                         uint8_t) {
        TChannelConfig_HVAC expectedData = {};
        expectedData.MainThermometerChannelNo = 0;
        expectedData.AuxThermometerChannelNo = 0;
        expectedData.AuxThermometerType =
            SUPLA_HVAC_AUX_THERMOMETER_TYPE_NOT_SET;
        expectedData.AntiFreezeAndOverheatProtectionEnabled = 0;
        expectedData.AvailableAlgorithms =
            SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE |
            SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_AT_MOST;
        expectedData.UsedAlgorithm =
            SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE;
        expectedData.MinOnTimeS = 0;
        expectedData.MinOffTimeS = 0;
        expectedData.Subfunction = SUPLA_HVAC_SUBFUNCTION_HEAT;
        expectedData.TemperatureSetpointChangeSwitchesToManualMode = 1;
        expectedData.Temperatures = {};

        Supla::Control::HvacBase::setTemperatureInStruct(
            &expectedData.Temperatures, TEMPERATURE_ECO, 1600);
        Supla::Control::HvacBase::setTemperatureInStruct(
            &expectedData.Temperatures, TEMPERATURE_ROOM_MIN, 500);
        Supla::Control::HvacBase::setTemperatureInStruct(
            &expectedData.Temperatures, TEMPERATURE_ROOM_MAX, 4000);
        Supla::Control::HvacBase::setTemperatureInStruct(
            &expectedData.Temperatures, TEMPERATURE_HISTERESIS_MIN, 20);
        Supla::Control::HvacBase::setTemperatureInStruct(
            &expectedData.Temperatures, TEMPERATURE_HISTERESIS_MAX, 1000);
        Supla::Control::HvacBase::setTemperatureInStruct(
            &expectedData.Temperatures,
            TEMPERATURE_HEAT_COOL_OFFSET_MIN,
            200);
        Supla::Control::HvacBase::setTemperatureInStruct(
            &expectedData.Temperatures,
            TEMPERATURE_HEAT_COOL_OFFSET_MAX,
            1000);
        Supla::Control::HvacBase::setTemperatureInStruct(
            &expectedData.Temperatures, TEMPERATURE_AUX_MIN, 500);
        Supla::Control::HvacBase::setTemperatureInStruct(
            &expectedData.Temperatures, TEMPERATURE_AUX_MAX, 7500);

        EXPECT_EQ(0, memcmp(buf, &expectedData, size));
        return true;
      });

  for (int i = 0; i < 10; ++i) {
    hvac->iterateAlways();
    hvac->iterateConnected();
  }

  // send reply from server
  TSDS_SetChannelConfigResult result = {
      .Result = SUPLA_CONFIG_RESULT_FALSE,
      .ConfigType = SUPLA_CONFIG_TYPE_DEFAULT,
      .ChannelNumber = 0
  };

  hvac->handleSetChannelConfigResult(&result);

  // send anothoer set channel config from server - this time it should be
  // applied to the channel
  EXPECT_EQ(hvac->handleChannelConfig(&configFromServer, false),
      SUPLA_CONFIG_RESULT_TRUE);
}

TEST_F(HvacTestsF, checkTemperatureConfigCopy) {
  Supla::Control::HvacBase hvac;
  // init min max ranges for tempreatures setting and check again setters
  // for temperatures
  hvac.setDefaultTemperatureRoomMin(0,
                                    500);  // 5 degrees
  hvac.setDefaultTemperatureRoomMax(0,
                                    5000);   // 50 degrees
  hvac.setTemperatureHisteresisMin(20);      // 0.2 degree
  hvac.setTemperatureHisteresisMax(1000);    // 10 degree
  hvac.setTemperatureHeatCoolOffsetMin(200);     // 2 degrees
  hvac.setTemperatureHeatCoolOffsetMax(1000);    // 10 degrees
  hvac.setTemperatureAuxMin(500);   // 5 degrees
  hvac.setTemperatureAuxMax(7500);  // 75 degrees
  hvac.addAvailableAlgorithm(SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE);
  hvac.onInit();

  EXPECT_EQ(hvac.getTemperatureRoomMin(), 500);
  EXPECT_EQ(hvac.getTemperatureRoomMax(), 5000);
  EXPECT_EQ(hvac.getTemperatureHisteresisMin(), 20);
  EXPECT_EQ(hvac.getTemperatureHisteresisMax(), 1000);
  EXPECT_EQ(hvac.getTemperatureHeatCoolOffsetMin(), 200);
  EXPECT_EQ(hvac.getTemperatureHeatCoolOffsetMax(), 1000);
  EXPECT_EQ(hvac.getTemperatureAuxMin(), 500);
  EXPECT_EQ(hvac.getTemperatureAuxMax(), 7500);
  EXPECT_EQ(hvac.getUsedAlgorithm(),
            SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE);

  Supla::Control::HvacBase hvac2;
  hvac.copyFixedChannelConfigTo(&hvac2);
  hvac2.setDefaultTemperatureRoomMin(0,
                                    500);  // 5 degrees
  hvac2.setDefaultTemperatureRoomMax(0,
                                    5000);   // 50 degrees
  hvac2.onInit();

  EXPECT_EQ(hvac2.getTemperatureRoomMin(), 500);
  EXPECT_EQ(hvac2.getTemperatureRoomMax(), 5000);
  EXPECT_EQ(hvac2.getTemperatureHisteresisMin(), 20);
  EXPECT_EQ(hvac2.getTemperatureHisteresisMax(), 1000);
  EXPECT_EQ(hvac2.getTemperatureHeatCoolOffsetMin(), 200);
  EXPECT_EQ(hvac2.getTemperatureHeatCoolOffsetMax(), 1000);
  EXPECT_EQ(hvac2.getTemperatureAuxMin(), 500);
  EXPECT_EQ(hvac2.getTemperatureAuxMax(), 7500);
  EXPECT_EQ(hvac.getUsedAlgorithm(),
            SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE);
}

TEST_F(HvacTestWithChannelSetupF,
       startupProcedureWithInvalidConfigFromServerAfterRegister) {
  // This legacy validation/serialization fixture has no durable backend.
  // Ordinary ChannelConfig must neither commit nor roll back.
  EXPECT_CALL(cfg, commit()).Times(0);
  EXPECT_CALL(cfg, eraseKey(StrEq("0_hvac_cfg2"))).Times(0);
  EXPECT_CALL(cfg, init());
  ProtocolLayerMock proto;
  // Config storage doesn't contain any data about HVAC channel, so it returns
  // false on each getxxx call. Then function is initialized and saved to
  // storage.
  EXPECT_CALL(proto, sendChannelValueChanged(0, _, _, _)).Times(1);
  EXPECT_CALL(output, setOutputValueCheck(0)).Times(1);
  EXPECT_CALL(cfg, saveWithDelay(_)).Times(AtLeast(1));
  EXPECT_CALL(cfg, getInt32(StrEq("0_fnc"), _))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(cfg, getUInt32(StrEq("0_cfg_chng_t"), _))
      .WillOnce(Return(false));
  EXPECT_CALL(cfg, getUInt8(StrEq("0_cfg_chng"), _))
      .Times(1)
      .WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getUInt8(StrEq("0_weekly_chng"), _))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(cfg,
              getBlob(StrEq("0_hvac_cfg"), _, sizeof(TChannelConfig_HVAC)))
      .Times(1)
      .WillOnce(Return(false));
  EXPECT_CALL(
      cfg,
      getBlob(
          StrEq("0_hvac_weekly"), _, sizeof(TChannelConfig_WeeklySchedule)))
      .Times(0);
  EXPECT_CALL(cfg,
              setInt32(StrEq("0_fnc"), SUPLA_CHANNELFNC_HVAC_THERMOSTAT))
      .Times(testing::AtLeast(1))
      .WillRepeatedly(Return(true));

  EXPECT_CALL(cfg,
              setBlob(StrEq("0_hvac_cfg2"), _,
                      sizeof(Supla::Control::HvacStoredConfigV2)))
      .Times(1)
      .WillOnce(Return(true));

  EXPECT_CALL(cfg,
              setBlob(StrEq("0_hvac_weekly"), _, _))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(cfg,
              setBlob(StrEq("0_hvac_aweekly"), _, _))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(cfg,
              setUInt8(StrEq("0_weekly_chng"), _))
      .WillRepeatedly(Return(true));

  hvac->onLoadConfig(nullptr);
  hvac->onLoadState();
  hvac->onInit();

  hvac->onRegistered(nullptr);

  for (int i = 0; i < 10; ++i) {
    hvac->iterateAlways();
    hvac->iterateConnected();
  }

  // send config from server
  TSD_ChannelConfig configFromServer = {};
  configFromServer.ConfigType = SUPLA_CONFIG_TYPE_DEFAULT;
  configFromServer.Func = SUPLA_CHANNELFNC_HVAC_THERMOSTAT;
  configFromServer.ConfigSize = sizeof(TChannelConfig_HVAC);
  TChannelConfig_HVAC *hvacConfig =
      reinterpret_cast<TChannelConfig_HVAC *>(&configFromServer.Config);
  hvacConfig->MainThermometerChannelNo = 1;
  hvacConfig->AuxThermometerType =
      SUPLA_HVAC_AUX_THERMOMETER_TYPE_FLOOR;
  hvacConfig->AuxThermometerChannelNo =
      1;  // error, aux has to be different from main
  hvacConfig->AntiFreezeAndOverheatProtectionEnabled = 1;
  hvacConfig->MinOnTimeS = 10;
  hvacConfig->MinOffTimeS = 20;
  hvacConfig->UsedAlgorithm = SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE;
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_ECO, 1600);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_COMFORT, 2200);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_BOOST, 2500);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_FREEZE_PROTECTION, 1000);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_HEAT_PROTECTION, 3400);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_HISTERESIS, 100);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_BELOW_ALARM, 1800);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_ABOVE_ALARM, 3500);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_AUX_MAX_SETPOINT, 3000);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_AUX_MIN_SETPOINT, 2000);

  EXPECT_EQ(hvac->handleChannelConfig(&configFromServer, false),
      SUPLA_CONFIG_RESULT_DATA_ERROR);

  // above set config from server should be ignored beacuse of error in config
  EXPECT_EQ(hvac->getMainThermometerChannelNo(), -1);

  hvac->handleChannelConfigFinished();

  {
    ::testing::InSequence seq;

    EXPECT_CALL(proto,
                setChannelConfig(0,
                                 SUPLA_CHANNELFNC_HVAC_THERMOSTAT,
                                 _,
                                 sizeof(TChannelConfig_HVAC),
                                 SUPLA_CONFIG_TYPE_DEFAULT))
        .Times(1)
        .WillRepeatedly(Return(false));
    EXPECT_CALL(proto,
                setChannelConfig(0,
                                 SUPLA_CHANNELFNC_HVAC_THERMOSTAT,
                                 _,
                                 sizeof(TChannelConfig_WeeklySchedule),
                                 SUPLA_CONFIG_TYPE_WEEKLY_SCHEDULE))
        .Times(0);
//        .WillRepeatedly(Return(false));

    EXPECT_CALL(proto,
                setChannelConfig(0,
                                 SUPLA_CHANNELFNC_HVAC_THERMOSTAT,
                                 _,
                                 sizeof(TChannelConfig_HVAC),
                                 SUPLA_CONFIG_TYPE_DEFAULT))
        .WillOnce([](uint8_t,
                     _supla_int_t,
                     void *buf,
                     int size,
                     uint8_t) {
          TChannelConfig_HVAC expectedData = {};
          expectedData.MainThermometerChannelNo = 0;
          expectedData.AuxThermometerChannelNo = 0;
          expectedData.AuxThermometerType =
              SUPLA_HVAC_AUX_THERMOMETER_TYPE_NOT_SET;
          expectedData.AntiFreezeAndOverheatProtectionEnabled = 0;
          expectedData.AvailableAlgorithms =
              SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE |
              SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_AT_MOST;
          expectedData.UsedAlgorithm =
              SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE;
          expectedData.MinOnTimeS = 0;
          expectedData.MinOffTimeS = 0;
          expectedData.Subfunction = SUPLA_HVAC_SUBFUNCTION_HEAT;
          expectedData.TemperatureSetpointChangeSwitchesToManualMode = 1;
          expectedData.Temperatures = {};

          Supla::Control::HvacBase::setTemperatureInStruct(
              &expectedData.Temperatures, TEMPERATURE_ROOM_MIN, 500);
          Supla::Control::HvacBase::setTemperatureInStruct(
              &expectedData.Temperatures, TEMPERATURE_ROOM_MAX, 4000);
          Supla::Control::HvacBase::setTemperatureInStruct(
              &expectedData.Temperatures, TEMPERATURE_HISTERESIS_MIN, 20);
          Supla::Control::HvacBase::setTemperatureInStruct(
              &expectedData.Temperatures, TEMPERATURE_HISTERESIS_MAX, 1000);
          Supla::Control::HvacBase::setTemperatureInStruct(
              &expectedData.Temperatures,
              TEMPERATURE_HEAT_COOL_OFFSET_MIN,
              200);
          Supla::Control::HvacBase::setTemperatureInStruct(
              &expectedData.Temperatures,
              TEMPERATURE_HEAT_COOL_OFFSET_MAX,
              1000);
          Supla::Control::HvacBase::setTemperatureInStruct(
              &expectedData.Temperatures, TEMPERATURE_AUX_MIN, 500);
          Supla::Control::HvacBase::setTemperatureInStruct(
              &expectedData.Temperatures, TEMPERATURE_AUX_MAX, 7500);

          EXPECT_EQ(0, memcmp(buf, &expectedData, size));
          return true;
        });
    EXPECT_CALL(proto,
                setChannelConfig(0,
                                 SUPLA_CHANNELFNC_HVAC_THERMOSTAT,
                                 _,
                                 sizeof(TChannelConfig_WeeklySchedule),
                                 SUPLA_CONFIG_TYPE_WEEKLY_SCHEDULE))
        .Times(0);
//        .WillRepeatedly(Return(true));
    EXPECT_CALL(proto,
                setChannelConfig(0,
                                 SUPLA_CHANNELFNC_HVAC_THERMOSTAT,
                                 _,
                                 sizeof(TChannelConfig_WeeklySchedule),
                                 SUPLA_CONFIG_TYPE_ALT_WEEKLY_SCHEDULE))
        .Times(0);
//        .WillRepeatedly(Return(true));
    EXPECT_CALL(cfg, setUInt32(StrEq("0_cfg_chng_t"), 0))
        .Times(1)
        .WillRepeatedly(Return(true));
  }

  for (int i = 0; i < 10; ++i) {
    hvac->iterateAlways();
    hvac->iterateConnected();
  }

  // send reply from server
  TSDS_SetChannelConfigResult result = {
    .Result = SUPLA_CONFIG_RESULT_FALSE,
    .ConfigType = SUPLA_CONFIG_TYPE_DEFAULT,
    .ChannelNumber = 0
  };

  hvac->handleSetChannelConfigResult(&result);

  // send anothoer set channel config from server - this time it should be
  // applied to the channel
  hvacConfig->AuxThermometerChannelNo = 2;
  EXPECT_EQ(hvac->handleChannelConfig(&configFromServer, false),
      SUPLA_CONFIG_RESULT_TRUE);
}

TEST_F(HvacTestsF, checkInitizationForDHW) {
  OutputSimulatorWithCheck output;
  Supla::Control::HvacBase hvac(&output);

  EXPECT_CALL(output, setOutputValueCheck(0)).Times(1);

  auto *ch = hvac.getChannel();
  EXPECT_EQ(ch->getDefaultFunction(), 0);
  hvac.getChannel()->setDefault(SUPLA_CHANNELFNC_HVAC_DOMESTIC_HOT_WATER);

  hvac.onInit();
  // check default function
  EXPECT_EQ(ch->getDefaultFunction(), SUPLA_CHANNELFNC_HVAC_DOMESTIC_HOT_WATER);

  EXPECT_EQ(hvac.getUsedAlgorithm(),
            SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_AT_MOST);
}

TEST_F(HvacTestsF, handleChannelConfigAndReadonlyParameters) {
  OutputSimulatorWithCheck output;
  Supla::Control::HvacBase hvac(&output);

  Supla::Sensor::Thermometer t1;
  Supla::Sensor::ThermHygroMeter t2;
  EXPECT_CALL(output, setOutputValueCheck(0)).Times(1);

  ASSERT_EQ(hvac.getChannelNumber(), 0);
  ASSERT_EQ(t1.getChannelNumber(), 1);
  ASSERT_EQ(t2.getChannelNumber(), 2);

  // init min max ranges for tempreatures setting and check again setters
  // for temperatures
  hvac.setTemperatureRoomMin(500);           // 5 degrees
  hvac.setTemperatureRoomMax(5000);          // 50 degrees
  hvac.setTemperatureHisteresisMin(20);      // 0.2 degree
  hvac.setTemperatureHisteresisMax(1000);    // 10 degree
  hvac.setTemperatureHeatCoolOffsetMin(200);     // 2 degrees
  hvac.setTemperatureHeatCoolOffsetMax(1000);    // 10 degrees
  hvac.setTemperatureAuxMin(500);   // 5 degrees
  hvac.setTemperatureAuxMax(7500);  // 75 degrees
  hvac.setSubfunction(SUPLA_HVAC_SUBFUNCTION_HEAT);

  TSD_ChannelConfig configFromServer = {};
  configFromServer.ConfigType = SUPLA_CONFIG_TYPE_DEFAULT;
  configFromServer.Func = SUPLA_CHANNELFNC_HVAC_THERMOSTAT;

  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);

  configFromServer.ConfigSize = sizeof(TChannelConfig_HVAC);

  TChannelConfig_HVAC *hvacConfig =
      reinterpret_cast<TChannelConfig_HVAC *>(&configFromServer.Config);

  hvacConfig->Subfunction = SUPLA_HVAC_SUBFUNCTION_HEAT;
  hvacConfig->MainThermometerChannelNo = 1;
  hvacConfig->AuxThermometerType =
      SUPLA_HVAC_AUX_THERMOMETER_TYPE_NOT_SET;
  hvacConfig->UsedAlgorithm = SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE;

  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_ECO, 1600);

  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_COMFORT, 2200);

  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_BOOST, 4000);

  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_FREEZE_PROTECTION, 1000);

  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_HEAT_PROTECTION, 3400);

  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_HISTERESIS, 100);

  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_BELOW_ALARM, 1800);

  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_ABOVE_ALARM, 3500);

  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_AUX_MAX_SETPOINT, 2000);

  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_AUX_MIN_SETPOINT, 1000);

  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);

  // check if themperatures and other paramters were set on the hvac config
  EXPECT_EQ(hvac.getTemperatureEco(),
            Supla::Control::HvacBase::getTemperatureFromStruct(
                &hvacConfig->Temperatures, TEMPERATURE_ECO));

  EXPECT_EQ(hvac.getTemperatureComfort(),
            Supla::Control::HvacBase::getTemperatureFromStruct(
                &hvacConfig->Temperatures, TEMPERATURE_COMFORT));

  EXPECT_EQ(hvac.getTemperatureBoost(),
            Supla::Control::HvacBase::getTemperatureFromStruct(
                &hvacConfig->Temperatures, TEMPERATURE_BOOST));

  EXPECT_EQ(hvac.getTemperatureFreezeProtection(),
            Supla::Control::HvacBase::getTemperatureFromStruct(
                &hvacConfig->Temperatures, TEMPERATURE_FREEZE_PROTECTION));

  EXPECT_EQ(hvac.getTemperatureHeatProtection(),
            Supla::Control::HvacBase::getTemperatureFromStruct(
                &hvacConfig->Temperatures, TEMPERATURE_HEAT_PROTECTION));

  EXPECT_EQ(hvac.getTemperatureHisteresis(),
            Supla::Control::HvacBase::getTemperatureFromStruct(
                &hvacConfig->Temperatures, TEMPERATURE_HISTERESIS));

  EXPECT_EQ(hvac.getTemperatureBelowAlarm(),
            Supla::Control::HvacBase::getTemperatureFromStruct(
                &hvacConfig->Temperatures, TEMPERATURE_BELOW_ALARM));

  EXPECT_EQ(hvac.getTemperatureAboveAlarm(),
            Supla::Control::HvacBase::getTemperatureFromStruct(
                &hvacConfig->Temperatures, TEMPERATURE_ABOVE_ALARM));

  EXPECT_EQ(
      hvac.getTemperatureAuxMaxSetpoint(),
      Supla::Control::HvacBase::getTemperatureFromStruct(
          &hvacConfig->Temperatures, TEMPERATURE_AUX_MAX_SETPOINT));

  EXPECT_EQ(
      hvac.getTemperatureAuxMinSetpoint(),
      Supla::Control::HvacBase::getTemperatureFromStruct(
          &hvacConfig->Temperatures, TEMPERATURE_AUX_MIN_SETPOINT));

  EXPECT_EQ(hvac.getChannel()->getDefaultFunction(),
            SUPLA_CHANNELFNC_HVAC_THERMOSTAT);

// Start of readonly testing
  hvac.parameterFlags.MainThermometerChannelNoReadonly = 1;
  hvacConfig->MainThermometerChannelNo = 2;

  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac.getMainThermometerChannelNo(), 1);

  hvac.parameterFlags.MainThermometerChannelNoReadonly = 0;
  hvacConfig->MainThermometerChannelNo = 2;
  hvac.clearChannelConfigChangedFlag();

  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac.getMainThermometerChannelNo(), 2);
  hvac.clearChannelConfigChangedFlag();

  EXPECT_EQ(hvac.getAuxThermometerChannelNo(), -1);
  hvac.parameterFlags.AuxThermometerChannelNoReadonly = 1;
  hvacConfig->AuxThermometerChannelNo = 1;
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac.getAuxThermometerChannelNo(), -1);
  hvac.clearChannelConfigChangedFlag();

  EXPECT_EQ(hvac.getBinarySensorChannelNo(), -1);
  hvac.parameterFlags.BinarySensorChannelNoReadonly = 1;
  hvacConfig->BinarySensorChannelNo = 1;
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac.getBinarySensorChannelNo(), -1);
  hvac.clearChannelConfigChangedFlag();

  EXPECT_EQ(hvac.getAuxThermometerType(), 0);
  hvac.parameterFlags.AuxThermometerTypeReadonly = 1;
  hvacConfig->AuxThermometerType = 1;
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac.getAuxThermometerType(), 0);
  hvac.clearChannelConfigChangedFlag();

  EXPECT_EQ(hvac.isAntiFreezeAndHeatProtectionEnabled(), 0);
  hvac.parameterFlags.AntiFreezeAndOverheatProtectionEnabledReadonly = 1;
  hvacConfig->AntiFreezeAndOverheatProtectionEnabled = 1;
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac.isAntiFreezeAndHeatProtectionEnabled(), 0);
  hvac.clearChannelConfigChangedFlag();

    EXPECT_EQ(hvac.getUsedAlgorithm(), 1);
  hvac.parameterFlags.UsedAlgorithmReadonly = 1;
  hvacConfig->UsedAlgorithm = 2;
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac.getUsedAlgorithm(), 1);
  hvac.clearChannelConfigChangedFlag();

  EXPECT_EQ(hvac.getMinOnTimeS(), 0);
  hvac.parameterFlags.MinOnTimeSReadonly = 1;
  hvacConfig->MinOnTimeS = 1;
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac.getMinOnTimeS(), 0);
  hvac.clearChannelConfigChangedFlag();

  EXPECT_EQ(hvac.getMinOffTimeS(), 0);
    hvac.parameterFlags.MinOffTimeSReadonly = 1;
  hvacConfig->MinOffTimeS = 1;
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac.getMinOffTimeS(), 0);
  hvac.clearChannelConfigChangedFlag();

  EXPECT_EQ(hvac.getOutputValueOnError(), 0);
  hvac.parameterFlags.OutputValueOnErrorReadonly = 1;
  hvacConfig->OutputValueOnError = 1;
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac.getOutputValueOnError(), 0);
  hvac.clearChannelConfigChangedFlag();

  EXPECT_TRUE(hvac.isHeatingSubfunction());
  hvac.parameterFlags.SubfunctionReadonly = 1;
  hvacConfig->Subfunction = SUPLA_HVAC_SUBFUNCTION_COOL;
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_TRUE(hvac.isHeatingSubfunction());
  hvac.clearChannelConfigChangedFlag();

  EXPECT_FALSE(hvac.isTemperatureSetpointChangeSwitchesToManualMode());
  hvac.parameterFlags.TemperatureSetpointChangeSwitchesToManualModeReadonly = 1;
  hvacConfig->TemperatureSetpointChangeSwitchesToManualMode = 1;
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_FALSE(hvac.isTemperatureSetpointChangeSwitchesToManualMode());
  hvac.clearChannelConfigChangedFlag();

  EXPECT_FALSE(hvac.isAuxMinMaxSetpointEnabled());
  hvac.parameterFlags.AuxMinMaxSetpointEnabledReadonly = 1;
  hvacConfig->AuxMinMaxSetpointEnabled = 1;
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_FALSE(hvac.isAuxMinMaxSetpointEnabled());
  hvac.clearChannelConfigChangedFlag();

  EXPECT_FALSE(hvac.isUseSeparateHeatCoolOutputs());
  hvac.parameterFlags.UseSeparateHeatCoolOutputsReadonly = 1;
  hvacConfig->UseSeparateHeatCoolOutputs = 1;
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_FALSE(hvac.isUseSeparateHeatCoolOutputs());
  hvac.clearChannelConfigChangedFlag();

  EXPECT_EQ(hvac.getTemperatureFreezeProtection(), 1000);
  hvac.parameterFlags.TemperaturesFreezeProtectionReadonly = 1;
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_FREEZE_PROTECTION, 2345);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac.getTemperatureFreezeProtection(), 1000);
  hvac.clearChannelConfigChangedFlag();

  EXPECT_EQ(hvac.getTemperatureEco(), 1600);
  hvac.parameterFlags.TemperaturesEcoReadonly = 1;
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_ECO, 2345);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac.getTemperatureEco(), 1600);
  hvac.clearChannelConfigChangedFlag();

  EXPECT_EQ(hvac.getTemperatureComfort(), 2200);
  hvac.parameterFlags.TemperaturesComfortReadonly = 1;
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_COMFORT, 2345);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac.getTemperatureComfort(), 2200);
  hvac.clearChannelConfigChangedFlag();

  EXPECT_EQ(hvac.getTemperatureBoost(), 4000);
  hvac.parameterFlags.TemperaturesBoostReadonly = 1;
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_BOOST, 2345);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac.getTemperatureBoost(), 4000);
  hvac.clearChannelConfigChangedFlag();

  EXPECT_EQ(hvac.getTemperatureHeatProtection(), 3400);
  hvac.parameterFlags.TemperaturesHeatProtectionReadonly = 1;
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_HEAT_PROTECTION, 2345);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac.getTemperatureHeatProtection(), 3400);
  hvac.clearChannelConfigChangedFlag();

  EXPECT_EQ(hvac.getTemperatureHisteresis(), 100);
  hvac.parameterFlags.TemperaturesHisteresisReadonly = 1;
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_HISTERESIS, 2345);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac.getTemperatureHisteresis(), 100);
  hvac.clearChannelConfigChangedFlag();

  EXPECT_EQ(hvac.getTemperatureBelowAlarm(), 1800);
  hvac.parameterFlags.TemperaturesBelowAlarmReadonly = 1;
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_BELOW_ALARM, 2345);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac.getTemperatureBelowAlarm(), 1800);
  hvac.clearChannelConfigChangedFlag();

  EXPECT_EQ(hvac.getTemperatureAboveAlarm(), 3500);
  hvac.parameterFlags.TemperaturesAboveAlarmReadonly = 1;
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_ABOVE_ALARM, 2345);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac.getTemperatureAboveAlarm(), 3500);
  hvac.clearChannelConfigChangedFlag();

  EXPECT_EQ(hvac.getTemperatureAuxMinSetpoint(), 1000);
  hvac.parameterFlags.TemperaturesAuxMinSetpointReadonly = 1;
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_AUX_MIN_SETPOINT, 2345);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac.getTemperatureAuxMinSetpoint(), 1000);
  hvac.clearChannelConfigChangedFlag();

  EXPECT_EQ(hvac.getTemperatureAuxMaxSetpoint(), 2000);
  hvac.parameterFlags.TemperaturesAuxMaxSetpointReadonly = 1;
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_AUX_MAX_SETPOINT, 2345);
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac.getTemperatureAuxMaxSetpoint(), 2000);
  hvac.clearChannelConfigChangedFlag();

  // pump switch
  hvac.parameterFlags.PumpSwitchReadonly = 1;
  hvacConfig->PumpSwitchChannelNo = 2;
  hvacConfig->PumpSwitchIsSet = 1;

  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_FALSE(hvac.isPumpSwitchSet());
  EXPECT_EQ(hvac.getPumpSwitchChannelNo(), -1);

  hvac.parameterFlags.PumpSwitchReadonly = 0;
  hvacConfig->PumpSwitchChannelNo = 2;
  hvacConfig->PumpSwitchIsSet = 1;
  hvac.clearChannelConfigChangedFlag();

  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_TRUE(hvac.isPumpSwitchSet());
  EXPECT_EQ(hvac.getPumpSwitchChannelNo(), 2);
  hvac.clearChannelConfigChangedFlag();

  // heat or cold source switch
  hvac.parameterFlags.HeatOrColdSourceSwitchReadonly = 1;
  hvacConfig->HeatOrColdSourceSwitchChannelNo = 3;
  hvacConfig->HeatOrColdSourceSwitchIsSet = 1;

  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_FALSE(hvac.isHeatOrColdSourceSwitchSet());
  EXPECT_EQ(hvac.getHeatOrColdSourceSwitchChannelNo(), -1);

  hvac.parameterFlags.HeatOrColdSourceSwitchReadonly = 0;
  hvacConfig->HeatOrColdSourceSwitchChannelNo = 3;
  hvacConfig->HeatOrColdSourceSwitchIsSet = 1;
  hvac.clearChannelConfigChangedFlag();

  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_TRUE(hvac.isHeatOrColdSourceSwitchSet());
  EXPECT_EQ(hvac.getHeatOrColdSourceSwitchChannelNo(), 3);
  hvac.clearChannelConfigChangedFlag();

  EXPECT_FALSE(hvac.isMasterThermostatSet());
  // master thermostat
  hvac.parameterFlags.MasterThermostatChannelNoReadonly = 1;
  hvacConfig->MasterThermostatChannelNo = 4;
  hvacConfig->MasterThermostatIsSet = 1;

  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_FALSE(hvac.isMasterThermostatSet());
  EXPECT_EQ(hvac.getMasterThermostatChannelNo(), -1);

  hvac.parameterFlags.MasterThermostatChannelNoReadonly = 0;
  hvacConfig->MasterThermostatChannelNo = 4;
  hvacConfig->MasterThermostatIsSet = 1;
  hvac.clearChannelConfigChangedFlag();

  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer),
            SUPLA_CONFIG_RESULT_DATA_ERROR);
  EXPECT_FALSE(hvac.isMasterThermostatSet());
  EXPECT_EQ(hvac.getMasterThermostatChannelNo(), -1);
  hvac.clearChannelConfigChangedFlag();
}

TEST_F(HvacTestsF, readonlyTemperatureFixesDoNotShortCircuit) {
  OutputSimulatorWithCheck output;
  Supla::Control::HvacBase hvac(&output);

  Supla::Sensor::Thermometer t1;
  Supla::Sensor::ThermHygroMeter t2;
  EXPECT_CALL(output, setOutputValueCheck(0)).Times(AtLeast(1));

  ASSERT_EQ(hvac.getChannelNumber(), 0);
  ASSERT_EQ(t1.getChannelNumber(), 1);
  ASSERT_EQ(t2.getChannelNumber(), 2);

  hvac.setTemperatureRoomMin(500);
  hvac.setTemperatureRoomMax(5000);
  hvac.setTemperatureHisteresisMin(20);
  hvac.setTemperatureHisteresisMax(1000);
  hvac.setTemperatureHeatCoolOffsetMin(200);
  hvac.setTemperatureHeatCoolOffsetMax(1000);
  hvac.setTemperatureAuxMin(500);
  hvac.setTemperatureAuxMax(7500);
  hvac.setSubfunction(SUPLA_HVAC_SUBFUNCTION_HEAT);

  TSD_ChannelConfig configFromServer = {};
  configFromServer.ConfigType = SUPLA_CONFIG_TYPE_DEFAULT;
  configFromServer.Func = SUPLA_CHANNELFNC_HVAC_THERMOSTAT;

  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer),
            SUPLA_CONFIG_RESULT_TRUE);

  configFromServer.ConfigSize = sizeof(TChannelConfig_HVAC);

  TChannelConfig_HVAC *hvacConfig =
      reinterpret_cast<TChannelConfig_HVAC *>(&configFromServer.Config);

  hvacConfig->Subfunction = SUPLA_HVAC_SUBFUNCTION_HEAT;
  hvacConfig->MainThermometerChannelNo = 1;
  hvacConfig->AuxThermometerType =
      SUPLA_HVAC_AUX_THERMOMETER_TYPE_NOT_SET;
  hvacConfig->UsedAlgorithm = SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE;

  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_ECO, 1600);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_COMFORT, 2200);

  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer),
            SUPLA_CONFIG_RESULT_TRUE);
  hvac.clearChannelConfigChangedFlag();

  hvac.parameterFlags.TemperaturesEcoReadonly = 1;
  hvac.parameterFlags.TemperaturesComfortReadonly = 1;
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_ECO, 1700);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_COMFORT, 2300);

  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac.getTemperatureEco(), 1600);
  EXPECT_EQ(hvac.getTemperatureComfort(), 2200);
  hvac.clearChannelConfigChangedFlag();

  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_HEAT_COOL_OFFSET_MIN, 300);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_HEAT_COOL_OFFSET_MAX, 1200);

  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac.getTemperatureHeatCoolOffsetMin(), 200);
  EXPECT_EQ(hvac.getTemperatureHeatCoolOffsetMax(), 1000);
}

TEST_F(HvacTestsF, PumpHeatSourceMasterNotSetCheck) {
  OutputSimulatorWithCheck output;

  Supla::Control::HvacBase hvac(&output);
  hvac.getChannel()->setChannelNumber(5);

  auto ch = hvac.getChannel();
  ASSERT_NE(ch, nullptr);

  EXPECT_EQ(ch->getChannelNumber(), 5);
  EXPECT_EQ(ch->getChannelType(), SUPLA_CHANNELTYPE_HVAC);
  // default function is set in onInit based on supported modes
  // or loaded from config
  EXPECT_EQ(ch->getDefaultFunction(), 0);
  EXPECT_EQ(ch->getFuncList(), SUPLA_BIT_FUNC_HVAC_THERMOSTAT);

  EXPECT_FALSE(hvac.isPumpSwitchSet());
  EXPECT_FALSE(hvac.isHeatOrColdSourceSwitchSet());
  EXPECT_FALSE(hvac.isMasterThermostatSet());
  EXPECT_EQ(hvac.getPumpSwitchChannelNo(), -1);
  EXPECT_EQ(hvac.getHeatOrColdSourceSwitchChannelNo(), -1);
  EXPECT_EQ(hvac.getMasterThermostatChannelNo(), -1);

  EXPECT_CALL(output, setOutputValueCheck(0));

  hvac.onInit();

  EXPECT_FALSE(hvac.isPumpSwitchSet());
  EXPECT_FALSE(hvac.isHeatOrColdSourceSwitchSet());
  EXPECT_FALSE(hvac.isMasterThermostatSet());
  EXPECT_EQ(hvac.getPumpSwitchChannelNo(), -1);
  EXPECT_EQ(hvac.getHeatOrColdSourceSwitchChannelNo(), -1);
  EXPECT_EQ(hvac.getMasterThermostatChannelNo(), -1);
}

TEST_F(HvacTestsF, PumpHeatSourceMasterSetAfterInitCheck) {
  OutputSimulatorWithCheck output;

  Supla::Control::HvacBase hvac(&output);
  Supla::Control::Relay pumpRelay(1);
  Supla::Control::Relay sourceRelay(2);
  Supla::Control::HvacBase master;
  hvac.getChannel()->setChannelNumber(5);
  master.getChannel()->setChannelNumber(3);

  auto ch = hvac.getChannel();
  ASSERT_NE(ch, nullptr);

  EXPECT_EQ(ch->getChannelNumber(), 5);
  EXPECT_EQ(ch->getChannelType(), SUPLA_CHANNELTYPE_HVAC);
  // default function is set in onInit based on supported modes
  // or loaded from config
  EXPECT_EQ(ch->getDefaultFunction(), 0);
  EXPECT_EQ(ch->getFuncList(), SUPLA_BIT_FUNC_HVAC_THERMOSTAT);

  EXPECT_FALSE(hvac.isPumpSwitchSet());
  EXPECT_FALSE(hvac.isHeatOrColdSourceSwitchSet());
  EXPECT_FALSE(hvac.isMasterThermostatSet());
  EXPECT_EQ(hvac.getPumpSwitchChannelNo(), -1);
  EXPECT_EQ(hvac.getHeatOrColdSourceSwitchChannelNo(), -1);
  EXPECT_EQ(hvac.getMasterThermostatChannelNo(), -1);

  EXPECT_CALL(output, setOutputValueCheck(0));

  hvac.onInit();

  EXPECT_FALSE(hvac.isPumpSwitchSet());
  EXPECT_FALSE(hvac.isHeatOrColdSourceSwitchSet());
  EXPECT_FALSE(hvac.isMasterThermostatSet());
  EXPECT_EQ(hvac.getPumpSwitchChannelNo(), -1);
  EXPECT_EQ(hvac.getHeatOrColdSourceSwitchChannelNo(), -1);
  EXPECT_EQ(hvac.getMasterThermostatChannelNo(), -1);

  hvac.setPumpSwitchChannelNo(1);
  hvac.setHeatOrColdSourceSwitchChannelNo(2);
  hvac.setMasterThermostatChannelNo(3);

  EXPECT_TRUE(hvac.isPumpSwitchSet());
  EXPECT_TRUE(hvac.isHeatOrColdSourceSwitchSet());
  EXPECT_TRUE(hvac.isMasterThermostatSet());
  EXPECT_EQ(hvac.getPumpSwitchChannelNo(), 1);
  EXPECT_EQ(hvac.getHeatOrColdSourceSwitchChannelNo(), 2);
  EXPECT_EQ(hvac.getMasterThermostatChannelNo(), 3);

  hvac.clearPumpSwitchChannelNo();
  EXPECT_FALSE(hvac.isPumpSwitchSet());
  EXPECT_TRUE(hvac.isHeatOrColdSourceSwitchSet());
  EXPECT_TRUE(hvac.isMasterThermostatSet());

  hvac.clearHeatOrColdSourceSwitchChannelNo();
  EXPECT_FALSE(hvac.isPumpSwitchSet());
  EXPECT_FALSE(hvac.isHeatOrColdSourceSwitchSet());
  EXPECT_TRUE(hvac.isMasterThermostatSet());

  hvac.clearMasterThermostatChannelNo();
  EXPECT_FALSE(hvac.isPumpSwitchSet());
  EXPECT_FALSE(hvac.isHeatOrColdSourceSwitchSet());
  EXPECT_FALSE(hvac.isMasterThermostatSet());

  EXPECT_EQ(hvac.getPumpSwitchChannelNo(), -1);
  EXPECT_EQ(hvac.getHeatOrColdSourceSwitchChannelNo(), -1);
  EXPECT_EQ(hvac.getMasterThermostatChannelNo(), -1);
}

TEST_F(HvacTestsF, PumpHeatSourceMasterSetBeforeInitCheck) {
  OutputSimulatorWithCheck output;

  Supla::Control::HvacBase hvac(&output);
  Supla::Control::Relay relay1(1);
  Supla::Control::Relay relay2(2);
  Supla::Control::HvacBase master;
  Supla::Control::HvacBase master13;
  Supla::Control::Relay relay11(11);
  Supla::Control::Relay relay12(12);
  relay11.getChannel()->setChannelNumber(11);
  relay12.getChannel()->setChannelNumber(12);
  hvac.getChannel()->setChannelNumber(5);
  master.getChannel()->setChannelNumber(3);
  master13.getChannel()->setChannelNumber(13);

  auto ch = hvac.getChannel();
  ASSERT_NE(ch, nullptr);

  EXPECT_EQ(ch->getChannelNumber(), 5);
  EXPECT_EQ(ch->getChannelType(), SUPLA_CHANNELTYPE_HVAC);
  // default function is set in onInit based on supported modes
  // or loaded from config
  EXPECT_EQ(ch->getDefaultFunction(), 0);
  EXPECT_EQ(ch->getFuncList(), SUPLA_BIT_FUNC_HVAC_THERMOSTAT);

  EXPECT_FALSE(hvac.isPumpSwitchSet());
  EXPECT_FALSE(hvac.isHeatOrColdSourceSwitchSet());
  EXPECT_FALSE(hvac.isMasterThermostatSet());
  EXPECT_EQ(hvac.getPumpSwitchChannelNo(), -1);
  EXPECT_EQ(hvac.getHeatOrColdSourceSwitchChannelNo(), -1);
  EXPECT_EQ(hvac.getMasterThermostatChannelNo(), -1);

  EXPECT_CALL(output, setOutputValueCheck(0)).Times(::testing::AtLeast(1));

  hvac.setPumpSwitchChannelNo(1);
  hvac.setHeatOrColdSourceSwitchChannelNo(2);
  hvac.setMasterThermostatChannelNo(3);

  hvac.onInit();

  EXPECT_TRUE(hvac.isPumpSwitchSet());
  EXPECT_TRUE(hvac.isHeatOrColdSourceSwitchSet());
  EXPECT_TRUE(hvac.isMasterThermostatSet());
  EXPECT_EQ(hvac.getPumpSwitchChannelNo(), 1);
  EXPECT_EQ(hvac.getHeatOrColdSourceSwitchChannelNo(), 2);
  EXPECT_EQ(hvac.getMasterThermostatChannelNo(), 3);

  hvac.setPumpSwitchChannelNo(11);
  hvac.setHeatOrColdSourceSwitchChannelNo(12);
  hvac.setMasterThermostatChannelNo(13);

  EXPECT_TRUE(hvac.isPumpSwitchSet());
  EXPECT_TRUE(hvac.isHeatOrColdSourceSwitchSet());
  EXPECT_TRUE(hvac.isMasterThermostatSet());
  EXPECT_EQ(hvac.getPumpSwitchChannelNo(), 11);
  EXPECT_EQ(hvac.getHeatOrColdSourceSwitchChannelNo(), 12);
  EXPECT_EQ(hvac.getMasterThermostatChannelNo(), 13);

  // resetting function will initialize defualt configuration
  hvac.changeFunction(0, true);
  hvac.changeFunction(SUPLA_CHANNELFNC_HVAC_THERMOSTAT, true);

  EXPECT_TRUE(hvac.isPumpSwitchSet());
  EXPECT_TRUE(hvac.isHeatOrColdSourceSwitchSet());
  EXPECT_TRUE(hvac.isMasterThermostatSet());
  EXPECT_EQ(hvac.getPumpSwitchChannelNo(), 1);
  EXPECT_EQ(hvac.getHeatOrColdSourceSwitchChannelNo(), 2);
  EXPECT_EQ(hvac.getMasterThermostatChannelNo(), 3);
}

TEST_F(HvacTestsF, LocalUILockCheck) {
  OutputSimulatorWithCheck output;

  Supla::Control::HvacBase hvac(&output);
  EXPECT_CALL(output, setOutputValueCheck(0)).Times(::testing::AtLeast(1));
  hvac.getChannel()->setChannelNumber(5);

  auto ch = hvac.getChannel();
  ASSERT_NE(ch, nullptr);

  EXPECT_EQ(ch->getChannelNumber(), 5);
  EXPECT_EQ(ch->getChannelType(), SUPLA_CHANNELTYPE_HVAC);
  EXPECT_EQ(ch->getDefaultFunction(), 0);
  EXPECT_EQ(ch->getFuncList(), SUPLA_BIT_FUNC_HVAC_THERMOSTAT);

  EXPECT_EQ(hvac.getLocalUILockCapabilities(), 0);
  EXPECT_TRUE(hvac.setLocalUILock(Supla::LocalUILock::None));
  EXPECT_FALSE(hvac.setLocalUILock(Supla::LocalUILock::Full));
  EXPECT_FALSE(hvac.setLocalUILock(Supla::LocalUILock::Temperature));
  EXPECT_FALSE(hvac.setLocalUILock(Supla::LocalUILock::NotSupported));
  EXPECT_EQ(hvac.getLocalUILockTemperatureMax(), INT16_MIN);
  EXPECT_EQ(hvac.getLocalUILockTemperatureMin(), INT16_MIN);
  EXPECT_EQ(hvac.getLocalUILock(), Supla::LocalUILock::None);

  hvac.addLocalUILockCapability(Supla::LocalUILock::Full);

  EXPECT_EQ(hvac.getLocalUILockCapabilities(), 1);
  EXPECT_TRUE(hvac.setLocalUILock(Supla::LocalUILock::Full));
  EXPECT_FALSE(hvac.setLocalUILock(Supla::LocalUILock::Temperature));
  EXPECT_FALSE(hvac.setLocalUILock(Supla::LocalUILock::NotSupported));
  EXPECT_EQ(hvac.getLocalUILockTemperatureMax(), INT16_MIN);
  EXPECT_EQ(hvac.getLocalUILockTemperatureMin(), INT16_MIN);

  hvac.addLocalUILockCapability(Supla::LocalUILock::Temperature);

  EXPECT_EQ(hvac.getLocalUILockCapabilities(), 3);
  EXPECT_TRUE(hvac.setLocalUILock(Supla::LocalUILock::Temperature));
  EXPECT_EQ(hvac.getLocalUILock(), Supla::LocalUILock::Temperature);
  EXPECT_TRUE(hvac.setLocalUILock(Supla::LocalUILock::Full));
  EXPECT_EQ(hvac.getLocalUILock(), Supla::LocalUILock::Full);
  EXPECT_FALSE(hvac.setLocalUILock(Supla::LocalUILock::NotSupported));
  EXPECT_EQ(hvac.getLocalUILock(), Supla::LocalUILock::Full);
  EXPECT_EQ(hvac.getLocalUILockTemperatureMax(), INT16_MIN);
  EXPECT_EQ(hvac.getLocalUILockTemperatureMin(), INT16_MIN);

  hvac.setLocalUILockTemperatureMax(2300);

  EXPECT_EQ(hvac.getLocalUILockTemperatureMax(), 2300);
  EXPECT_EQ(hvac.getLocalUILockTemperatureMin(), 0);

  hvac.setLocalUILockTemperatureMin(1000);

  EXPECT_EQ(hvac.getLocalUILockTemperatureMax(), 2300);
  EXPECT_EQ(hvac.getLocalUILockTemperatureMin(), 1000);

  hvac.onInit();

  // after onInit, room min and max is set to default 5-40, so local ui
  // limit setters will adjust setting to limits
  hvac.setLocalUILockTemperatureMax(23000);
  hvac.setLocalUILockTemperatureMin(-1000);

  EXPECT_EQ(hvac.getLocalUILockTemperatureMax(), 4000);
  EXPECT_EQ(hvac.getLocalUILockTemperatureMin(), 500);

  hvac.setLocalUILockTemperatureMax(2150);
  hvac.setLocalUILockTemperatureMin(1000);

  EXPECT_EQ(hvac.getLocalUILockTemperatureMax(), 2150);
  EXPECT_EQ(hvac.getLocalUILockTemperatureMin(), 1000);
}

TEST_F(HvacTestsF, handleChannelConfigWithTemperatureControlTypes) {
  OutputSimulatorWithCheck output;
  Supla::Control::HvacBase hvac(&output);

  Supla::Sensor::Thermometer t1;
  Supla::Sensor::ThermHygroMeter t2;
  EXPECT_CALL(output, setOutputValueCheck(0)).Times(1);

  ASSERT_EQ(hvac.getChannelNumber(), 0);
  ASSERT_EQ(t1.getChannelNumber(), 1);
  ASSERT_EQ(t2.getChannelNumber(), 2);

  // init min max ranges for tempreatures setting and check again setters
  // for temperatures
  hvac.setTemperatureRoomMin(500);           // 5 degrees
  hvac.setTemperatureRoomMax(5000);          // 50 degrees
  hvac.setTemperatureHisteresisMin(20);      // 0.2 degree
  hvac.setTemperatureHisteresisMax(1000);    // 10 degree
  hvac.setTemperatureHeatCoolOffsetMin(200);     // 2 degrees
  hvac.setTemperatureHeatCoolOffsetMax(1000);    // 10 degrees
  hvac.setTemperatureAuxMin(500);   // 5 degrees
  hvac.setTemperatureAuxMax(7500);  // 75 degrees

  TSD_ChannelConfig configFromServer = {};
  configFromServer.ConfigType = SUPLA_CONFIG_TYPE_DEFAULT;
  configFromServer.Func = SUPLA_CHANNELFNC_HVAC_THERMOSTAT;
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);

  TChannelConfig_HVAC *hvacConfig =
      reinterpret_cast<TChannelConfig_HVAC *>(&configFromServer.Config);

  configFromServer.ConfigSize = sizeof(TChannelConfig_HVAC);
  hvacConfig->Subfunction = SUPLA_HVAC_SUBFUNCTION_HEAT;
  hvacConfig->MainThermometerChannelNo = 1;
  hvacConfig->AuxThermometerType =
      SUPLA_HVAC_AUX_THERMOMETER_TYPE_NOT_SET;
  hvacConfig->UsedAlgorithm = SUPLA_HVAC_ALGORITHM_ON_OFF_SETPOINT_MIDDLE;
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_HISTERESIS, 100);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_AUX_MAX_SETPOINT, 2000);
  Supla::Control::HvacBase::setTemperatureInStruct(
      &hvacConfig->Temperatures, TEMPERATURE_AUX_MIN_SETPOINT, 1000);

  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);

  EXPECT_TRUE(hvac.isTemperatureControlTypeMain());
  EXPECT_FALSE(hvac.isTemperatureControlTypeAux());

  hvacConfig->TemperatureControlType =
      SUPLA_HVAC_TEMPERATURE_CONTROL_TYPE_AUX_HEATER_COOLER_TEMPERATURE;
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);

  EXPECT_TRUE(hvac.isTemperatureControlTypeMain());
  EXPECT_FALSE(hvac.isTemperatureControlTypeAux());

  hvac.setTemperatureControlType(
      SUPLA_HVAC_TEMPERATURE_CONTROL_TYPE_ROOM_TEMPERATURE);
  hvac.clearChannelConfigChangedFlag();

  EXPECT_TRUE(hvac.isTemperatureControlTypeMain());
  EXPECT_FALSE(hvac.isTemperatureControlTypeAux());

  hvacConfig->TemperatureControlType =
      SUPLA_HVAC_TEMPERATURE_CONTROL_TYPE_AUX_HEATER_COOLER_TEMPERATURE;
  EXPECT_EQ(hvac.handleChannelConfig(&configFromServer, false),
            SUPLA_CONFIG_RESULT_TRUE);

  EXPECT_FALSE(hvac.isTemperatureControlTypeMain());
  EXPECT_TRUE(hvac.isTemperatureControlTypeAux());
}
