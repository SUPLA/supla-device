// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include <gtest/gtest.h>

#include <supla/channel.h>
#include <gmock/gmock.h>
#include <config_mock.h>
#include <srpc_mock.h>
#include <supla/condition.h>
#include <supla/events.h>
#include <supla/sensor/electricity_meter.h>
#include <simple_time.h>
#include <supla/device/register_device.h>

class EMForTest : public Supla::Sensor::ElectricityMeter {
 public:
  TElectricityMeter_ExtendedValue_V3 *getEmValue() {
    return &emValue;
  }

  int8_t getUsedCtType() const {
    return usedCtType;
  }

  int8_t getUsedPhaseLedType() const {
    return usedPhaseLedType;
  }
};

static TSD_ChannelConfig makeElectricityMeterConfig(
    uint64_t usedCtType,
    uint64_t usedPhaseLedType,
    uint64_t availableCtTypes,
    uint64_t availablePhaseLedTypes) {
  TSD_ChannelConfig result = {};
  result.ConfigType = SUPLA_CONFIG_TYPE_DEFAULT;
  result.ConfigSize = sizeof(TChannelConfig_ElectricityMeter);
  result.Func = SUPLA_CHANNELFNC_ELECTRICITY_METER;

  auto config = reinterpret_cast<TChannelConfig_ElectricityMeter *>(
      &result.Config);
  config->UsedCTType = usedCtType;
  config->UsedPhaseLedType = usedPhaseLedType;
  config->AvailableCTTypes = availableCtTypes;
  config->AvailablePhaseLedTypes = availablePhaseLedTypes;
  return result;
}

static void addElectricityMeterTestTypes(EMForTest *em) {
  em->addCtType(1ULL);
  em->addCtType(2ULL);
  em->addPhaseLedType(1ULL);
  em->addPhaseLedType(2ULL);
}

TEST(ElectricityMeterTests,
     ClearingVoltagePhaseSequenceRefreshesExtendedValue) {
  Supla::Channel::resetToDefaults();
  SimpleTime time;
  Supla::Sensor::ElectricityMeter em;
  time.advance(1);

  em.setVoltagePhaseSequence(true);
  em.updateChannelValues();

  auto extValue = em.getChannel()->getExtValue();
  auto emExtValue = reinterpret_cast<TElectricityMeter_ExtendedValue_V3 *>(
      extValue->value);
  EXPECT_NE(emExtValue->measured_values & EM_VAR_VOLTAGE_PHASE_SEQUENCE, 0);

  em.clearVoltagePhaseSequenceFlag();
  em.updateChannelValues();

  EXPECT_EQ(emExtValue->measured_values & EM_VAR_VOLTAGE_PHASE_SEQUENCE, 0);
}

TEST(ElectricityMeterTests,
     ClearingCurrentPhaseSequenceRefreshesExtendedValue) {
  Supla::Channel::resetToDefaults();
  SimpleTime time;
  Supla::Sensor::ElectricityMeter em;
  time.advance(1);

  em.setCurrentPhaseSequence(true);
  em.updateChannelValues();

  auto extValue = em.getChannel()->getExtValue();
  auto emExtValue = reinterpret_cast<TElectricityMeter_ExtendedValue_V3 *>(
      extValue->value);
  EXPECT_NE(emExtValue->measured_values & EM_VAR_CURRENT_PHASE_SEQUENCE, 0);

  em.clearCurrentPhaseSequenceFlag();
  em.updateChannelValues();

  EXPECT_EQ(emExtValue->measured_values & EM_VAR_CURRENT_PHASE_SEQUENCE, 0);
}

TEST(ElectricityMeterTests, SettersAndGetters) {
  Supla::Channel::resetToDefaults();
  SimpleTime time;
  Supla::Sensor::ElectricityMeter em;

  int number = em.getChannel()->getChannelNumber();
  EXPECT_EQ(number, 0);

  // common
  EXPECT_EQ(em.getFwdBalancedActEnergy(), 0);
  EXPECT_EQ(em.getRvrBalancedActEnergy(), 0);
  EXPECT_EQ(em.getFreq(), 0);

  // phase 0
  EXPECT_EQ(em.getFwdActEnergy(0), 0);
  EXPECT_EQ(em.getRvrActEnergy(0), 0);
  EXPECT_EQ(em.getFwdReactEnergy(0), 0);
  EXPECT_EQ(em.getRvrReactEnergy(0), 0);
  EXPECT_EQ(em.getVoltage(0), 0);
  EXPECT_EQ(em.getCurrent(0), 0);
  EXPECT_EQ(em.getPowerActive(0), 0);
  EXPECT_EQ(em.getPowerReactive(0), 0);
  EXPECT_EQ(em.getPowerApparent(0), 0);
  EXPECT_EQ(em.getPowerFactor(0), 0);
  EXPECT_EQ(em.getPhaseAngle(0), 0);

  // phase 1
  EXPECT_EQ(em.getFwdActEnergy(1), 0);
  EXPECT_EQ(em.getRvrActEnergy(1), 0);
  EXPECT_EQ(em.getFwdReactEnergy(1), 0);
  EXPECT_EQ(em.getRvrReactEnergy(1), 0);
  EXPECT_EQ(em.getVoltage(1), 0);
  EXPECT_EQ(em.getCurrent(1), 0);
  EXPECT_EQ(em.getPowerActive(1), 0);
  EXPECT_EQ(em.getPowerReactive(1), 0);
  EXPECT_EQ(em.getPowerApparent(1), 0);
  EXPECT_EQ(em.getPowerFactor(1), 0);
  EXPECT_EQ(em.getPhaseAngle(1), 0);

  // phase 2
  EXPECT_EQ(em.getFwdActEnergy(2), 0);
  EXPECT_EQ(em.getRvrActEnergy(2), 0);
  EXPECT_EQ(em.getFwdReactEnergy(2), 0);
  EXPECT_EQ(em.getRvrReactEnergy(2), 0);
  EXPECT_EQ(em.getVoltage(2), 0);
  EXPECT_EQ(em.getCurrent(2), 0);
  EXPECT_EQ(em.getPowerActive(2), 0);
  EXPECT_EQ(em.getPowerReactive(2), 0);
  EXPECT_EQ(em.getPowerApparent(2), 0);
  EXPECT_EQ(em.getPowerFactor(2), 0);
  EXPECT_EQ(em.getPhaseAngle(2), 0);

  em.setFwdBalancedEnergy(101);
  em.setRvrBalancedEnergy(102);

  em.setFwdActEnergy(0, 1);
  em.setRvrActEnergy(0, 2);
  em.setFwdReactEnergy(0, 3);
  em.setRvrReactEnergy(0, 4);
  em.setVoltage(0, 5);
  em.setCurrent(0, 6);
  em.setFreq(7);
  em.setPowerActive(0, 8);
  em.setPowerReactive(0, 9);
  em.setPowerApparent(0, 10);
  em.setPowerFactor(0, 11);
  em.setPhaseAngle(0, 12);

  em.setFwdActEnergy(1, 13);
  em.setRvrActEnergy(1, 14);
  em.setFwdReactEnergy(1, 15);
  em.setRvrReactEnergy(1, 16);
  em.setVoltage(1, 17);
  em.setCurrent(1, 18);
  em.setPowerActive(1, 20);
  em.setPowerReactive(1, 21);
  em.setPowerApparent(1, 22);
  em.setPowerFactor(1, 23);
  em.setPhaseAngle(1, 24);

  em.setFwdActEnergy(2, 25);
  em.setRvrActEnergy(2, 26);
  em.setFwdReactEnergy(2, 27);
  em.setRvrReactEnergy(2, 28);
  em.setVoltage(2, 29);
  em.setCurrent(2, 30);
  em.setPowerActive(2, 32);
  em.setPowerReactive(2, 33);
  em.setPowerApparent(2, 34);
  em.setPowerFactor(2, 35);
  em.setPhaseAngle(2, 36);

  // common
  EXPECT_EQ(em.getFwdBalancedActEnergy(), 101);
  EXPECT_EQ(em.getRvrBalancedActEnergy(), 102);
  EXPECT_EQ(em.getFreq(), 7);

  // phase 0
  EXPECT_EQ(em.getFwdActEnergy(0), 1);
  EXPECT_EQ(em.getRvrActEnergy(0), 2);
  EXPECT_EQ(em.getFwdReactEnergy(0), 3);
  EXPECT_EQ(em.getRvrReactEnergy(0), 4);
  EXPECT_EQ(em.getVoltage(0), 5);
  EXPECT_EQ(em.getCurrent(0), 6);
  EXPECT_EQ(em.getPowerActive(0), 8);
  EXPECT_EQ(em.getPowerReactive(0), 9);
  EXPECT_EQ(em.getPowerApparent(0), 10);
  EXPECT_EQ(em.getPowerFactor(0), 11);
  EXPECT_EQ(em.getPhaseAngle(0), 12);

  // phase 1
  EXPECT_EQ(em.getFwdActEnergy(1), 13);
  EXPECT_EQ(em.getRvrActEnergy(1), 14);
  EXPECT_EQ(em.getFwdReactEnergy(1), 15);
  EXPECT_EQ(em.getRvrReactEnergy(1), 16);
  EXPECT_EQ(em.getVoltage(1), 17);
  EXPECT_EQ(em.getCurrent(1), 18);
  EXPECT_EQ(em.getPowerActive(1), 20);
  EXPECT_EQ(em.getPowerReactive(1), 21);
  EXPECT_EQ(em.getPowerApparent(1), 22);
  EXPECT_EQ(em.getPowerFactor(1), 23);
  EXPECT_EQ(em.getPhaseAngle(1), 24);

  // phase 2
  EXPECT_EQ(em.getFwdActEnergy(2), 25);
  EXPECT_EQ(em.getRvrActEnergy(2), 26);
  EXPECT_EQ(em.getFwdReactEnergy(2), 27);
  EXPECT_EQ(em.getRvrReactEnergy(2), 28);
  EXPECT_EQ(em.getVoltage(2), 29);
  EXPECT_EQ(em.getCurrent(2), 30);
  EXPECT_EQ(em.getPowerActive(2), 32);
  EXPECT_EQ(em.getPowerReactive(2), 33);
  EXPECT_EQ(em.getPowerApparent(2), 34);
  EXPECT_EQ(em.getPowerFactor(2), 35);
  EXPECT_EQ(em.getPhaseAngle(2), 36);
}

TEST(ElectricityMeterTests, ChannelConfigAcceptsSupportedSingleBitTypes) {
  Supla::Channel::resetToDefaults();
  testing::NiceMock<ConfigMock> cfg;
  EMForTest em;
  addElectricityMeterTestTypes(&em);

  auto config = makeElectricityMeterConfig(2, 2, 3, 3);

  EXPECT_EQ(em.applyChannelConfig(&config, false),
            Supla::ApplyConfigResult::Success);
  EXPECT_EQ(em.getUsedCtType(), 1);
  EXPECT_EQ(em.getPhaseLedType(), 1);
}

TEST(ElectricityMeterTests, ChannelConfigRejectsUnsupportedSingleBitTypes) {
  Supla::Channel::resetToDefaults();
  testing::NiceMock<ConfigMock> cfg;
  EMForTest em;
  addElectricityMeterTestTypes(&em);

  auto config = makeElectricityMeterConfig(4, 1, 3, 3);

  EXPECT_EQ(em.applyChannelConfig(&config, false),
            Supla::ApplyConfigResult::SetChannelConfigNeeded);
  EXPECT_EQ(em.getUsedCtType(), 0);

  config = makeElectricityMeterConfig(1, 4, 3, 3);

  EXPECT_EQ(em.applyChannelConfig(&config, false),
            Supla::ApplyConfigResult::SetChannelConfigNeeded);
  EXPECT_EQ(em.getPhaseLedType(), 0);
}

TEST(ElectricityMeterTests, ChannelConfigRejectsMalformedTypeMasks) {
  Supla::Channel::resetToDefaults();
  testing::NiceMock<ConfigMock> cfg;
  EMForTest em;
  addElectricityMeterTestTypes(&em);

  auto config = makeElectricityMeterConfig(2, 2, 3, 3);
  ASSERT_EQ(em.applyChannelConfig(&config, false),
            Supla::ApplyConfigResult::Success);
  ASSERT_EQ(em.getUsedCtType(), 1);
  ASSERT_EQ(em.getPhaseLedType(), 1);

  config = makeElectricityMeterConfig(0, 2, 3, 3);
  EXPECT_EQ(em.applyChannelConfig(&config, false),
            Supla::ApplyConfigResult::SetChannelConfigNeeded);
  EXPECT_EQ(em.getUsedCtType(), 1);

  config = makeElectricityMeterConfig(3, 2, 3, 3);
  EXPECT_EQ(em.applyChannelConfig(&config, false),
            Supla::ApplyConfigResult::SetChannelConfigNeeded);
  EXPECT_EQ(em.getUsedCtType(), 1);

  config = makeElectricityMeterConfig(2, 0, 3, 3);
  EXPECT_EQ(em.applyChannelConfig(&config, false),
            Supla::ApplyConfigResult::SetChannelConfigNeeded);
  EXPECT_EQ(em.getPhaseLedType(), 1);

  config = makeElectricityMeterConfig(2, 3, 3, 3);
  EXPECT_EQ(em.applyChannelConfig(&config, false),
            Supla::ApplyConfigResult::SetChannelConfigNeeded);
  EXPECT_EQ(em.getPhaseLedType(), 1);
}

TEST(ElectricityMeterTests, ChannelConfigAcceptsUnavailableOptionalTypes) {
  Supla::Channel::resetToDefaults();
  testing::NiceMock<ConfigMock> cfg;
  EMForTest em;
  em.addPhaseLedType(1ULL);

  auto config = makeElectricityMeterConfig(0, 1, 0, 1);

  EXPECT_EQ(em.applyChannelConfig(&config, false),
            Supla::ApplyConfigResult::Success);
  EXPECT_EQ(em.getUsedCtType(), -1);
  EXPECT_EQ(em.getUsedPhaseLedType(), 0);
}

TEST(ElectricityMeterTests,
     ChannelConfigAcceptsUnavailablePhaseLedType) {
  Supla::Channel::resetToDefaults();
  testing::NiceMock<ConfigMock> cfg;
  EMForTest em;
  em.addCtType(1ULL);

  auto config = makeElectricityMeterConfig(1, 0, 1, 0);

  EXPECT_EQ(em.applyChannelConfig(&config, false),
            Supla::ApplyConfigResult::Success);
  EXPECT_EQ(em.getUsedCtType(), 0);
  EXPECT_EQ(em.getUsedPhaseLedType(), -1);
}

TEST(ElectricityMeterTests, ChannelConfigAcceptsBothUnavailableTypes) {
  Supla::Channel::resetToDefaults();
  testing::NiceMock<ConfigMock> cfg;
  EMForTest em;

  auto config = makeElectricityMeterConfig(0, 0, 0, 0);

  EXPECT_EQ(em.applyChannelConfig(&config, false),
            Supla::ApplyConfigResult::Success);
  EXPECT_EQ(em.getUsedCtType(), -1);
  EXPECT_EQ(em.getUsedPhaseLedType(), -1);
}

TEST(ElectricityMeterTests, ChannelConfigRejectsUnavailableCtType) {
  Supla::Channel::resetToDefaults();
  testing::NiceMock<ConfigMock> cfg;
  EMForTest em;
  em.addPhaseLedType(1ULL);

  auto config = makeElectricityMeterConfig(1, 1, 0, 1);

  EXPECT_EQ(em.applyChannelConfig(&config, false),
            Supla::ApplyConfigResult::SetChannelConfigNeeded);
  EXPECT_EQ(em.getUsedCtType(), -1);
  EXPECT_EQ(em.getUsedPhaseLedType(), 0);
}

TEST(ElectricityMeterTests, ChannelConfigRejectsUnavailablePhaseLedType) {
  Supla::Channel::resetToDefaults();
  testing::NiceMock<ConfigMock> cfg;
  EMForTest em;
  em.addCtType(1ULL);

  auto config = makeElectricityMeterConfig(1, 1, 1, 0);

  EXPECT_EQ(em.applyChannelConfig(&config, false),
            Supla::ApplyConfigResult::SetChannelConfigNeeded);
  EXPECT_EQ(em.getUsedCtType(), 0);
  EXPECT_EQ(em.getUsedPhaseLedType(), -1);
}

TEST(ElectricityMeterTests, ClearMeasurmentsInCaseOfError) {
  Supla::Channel::resetToDefaults();
  SimpleTime time;
  Supla::Sensor::ElectricityMeter em;

  int number = em.getChannel()->getChannelNumber();
  EXPECT_EQ(number, 0);

  // phase 0
  EXPECT_EQ(em.getFwdActEnergy(0), 0);
  EXPECT_EQ(em.getRvrActEnergy(0), 0);
  EXPECT_EQ(em.getFwdReactEnergy(0), 0);
  EXPECT_EQ(em.getRvrReactEnergy(0), 0);
  EXPECT_EQ(em.getVoltage(0), 0);
  EXPECT_EQ(em.getCurrent(0), 0);
  EXPECT_EQ(em.getFreq(), 0);
  EXPECT_EQ(em.getPowerActive(0), 0);
  EXPECT_EQ(em.getPowerReactive(0), 0);
  EXPECT_EQ(em.getPowerApparent(0), 0);
  EXPECT_EQ(em.getPowerFactor(0), 0);
  EXPECT_EQ(em.getPhaseAngle(0), 0);
  EXPECT_EQ(em.getVoltagePhaseAngle12(), 0);
  EXPECT_EQ(em.getVoltagePhaseAngle13(), 0);
  EXPECT_FALSE(em.isVoltagePhaseSequenceSet());
  EXPECT_FALSE(em.isCurrentPhaseSequenceSet());
  EXPECT_FALSE(em.isVoltagePhaseSequenceClockwise());
  EXPECT_FALSE(em.isCurrentPhaseSequenceClockwise());

  em.setFwdActEnergy(0, 2000);
  em.setRvrActEnergy(0, 2);
  em.setFwdReactEnergy(0, 3);
  em.setRvrReactEnergy(0, 4);
  em.setVoltage(0, 5);
  em.setCurrent(0, 6);
  em.setFreq(7);
  em.setPowerActive(0, 8);
  em.setPowerReactive(0, 9);
  em.setPowerApparent(0, 10);
  em.setPowerFactor(0, 11);
  em.setPhaseAngle(0, 12);
  em.setVoltagePhaseAngle12(13);
  em.setVoltagePhaseAngle13(14);
  em.setVoltagePhaseSequence(true);

  EXPECT_EQ(em.getFwdActEnergy(0), 2000);
  EXPECT_EQ(em.getRvrActEnergy(0), 2);
  EXPECT_EQ(em.getFwdReactEnergy(0), 3);
  EXPECT_EQ(em.getRvrReactEnergy(0), 4);
  EXPECT_EQ(em.getVoltage(0), 5);
  EXPECT_EQ(em.getCurrent(0), 6);
  EXPECT_EQ(em.getFreq(), 7);
  EXPECT_EQ(em.getPowerActive(0), 8);
  EXPECT_EQ(em.getPowerReactive(0), 9);
  EXPECT_EQ(em.getPowerApparent(0), 10);
  EXPECT_EQ(em.getPowerFactor(0), 11);
  EXPECT_EQ(em.getPhaseAngle(0), 12);
  EXPECT_EQ(em.getVoltagePhaseAngle12(), 13);
  EXPECT_EQ(em.getVoltagePhaseAngle13(), 14);
  EXPECT_TRUE(em.isVoltagePhaseSequenceSet());
  EXPECT_TRUE(em.isVoltagePhaseSequenceClockwise());
  EXPECT_FALSE(em.isCurrentPhaseSequenceSet());
  EXPECT_FALSE(em.isCurrentPhaseSequenceClockwise());

  em.setVoltagePhaseSequence(false);
  EXPECT_TRUE(em.isVoltagePhaseSequenceSet());
  EXPECT_FALSE(em.isVoltagePhaseSequenceClockwise());
  EXPECT_FALSE(em.isCurrentPhaseSequenceSet());
  EXPECT_FALSE(em.isCurrentPhaseSequenceClockwise());

  em.setCurrentPhaseSequence(false);
  EXPECT_TRUE(em.isVoltagePhaseSequenceSet());
  EXPECT_FALSE(em.isVoltagePhaseSequenceClockwise());
  EXPECT_TRUE(em.isCurrentPhaseSequenceSet());
  EXPECT_FALSE(em.isCurrentPhaseSequenceClockwise());

  em.setCurrentPhaseSequence(true);
  EXPECT_TRUE(em.isVoltagePhaseSequenceSet());
  EXPECT_FALSE(em.isVoltagePhaseSequenceClockwise());
  EXPECT_TRUE(em.isCurrentPhaseSequenceSet());
  EXPECT_TRUE(em.isCurrentPhaseSequenceClockwise());

  char emptyArray[SUPLA_CHANNELVALUE_SIZE] = {};
  auto channel = em.getChannel();

  EXPECT_EQ(0,
            memcmp(Supla::RegisterDevice::getChannelValuePtr(number),
                   emptyArray,
                   SUPLA_CHANNELVALUE_SIZE));
  EXPECT_FALSE(channel->isUpdateReady());

  em.updateChannelValues();

  TElectricityMeter_Value *emValue =
      reinterpret_cast<TElectricityMeter_Value *>(
          Supla::RegisterDevice::getChannelValuePtr(number));

  EXPECT_EQ(emValue->total_forward_active_energy, 2);
  EXPECT_EQ(emValue->flags, EM_VALUE_FLAG_PHASE1_ON);
  EXPECT_TRUE(channel->isUpdateReady());

  auto extValue = em.getChannel()->getExtValue();
  EXPECT_EQ(extValue->type,
            EV_TYPE_ELECTRICITY_METER_MEASUREMENT_V3);
  // data structre under extValue->value is actually smaller than
  // TElectricityMeter_ExtendedValue_V3, however we'll only read in a limit
  // of valid bytes
  TElectricityMeter_ExtendedValue_V3 *emExtValue =
      reinterpret_cast<TElectricityMeter_ExtendedValue_V3 *>(extValue->value);
  EXPECT_EQ(emExtValue->measured_values,
            EM_VAR_FREQ | EM_VAR_VOLTAGE | EM_VAR_CURRENT |
                EM_VAR_POWER_ACTIVE | EM_VAR_POWER_REACTIVE |
                EM_VAR_POWER_APPARENT | EM_VAR_POWER_FACTOR |
                EM_VAR_PHASE_ANGLE | EM_VAR_FORWARD_ACTIVE_ENERGY |
                EM_VAR_REVERSE_ACTIVE_ENERGY | EM_VAR_FORWARD_REACTIVE_ENERGY |
                EM_VAR_REVERSE_REACTIVE_ENERGY |
                EM_VAR_VOLTAGE_PHASE_ANGLE_12 | EM_VAR_VOLTAGE_PHASE_ANGLE_13 |
                EM_VAR_VOLTAGE_PHASE_SEQUENCE | EM_VAR_CURRENT_PHASE_SEQUENCE);
  EXPECT_EQ(emExtValue->m_count, 1);

  em.resetReadParameters();

  EXPECT_EQ(em.getFwdActEnergy(0), 2000);
  EXPECT_EQ(em.getRvrActEnergy(0), 2);
  EXPECT_EQ(em.getFwdReactEnergy(0), 3);
  EXPECT_EQ(em.getRvrReactEnergy(0), 4);
  EXPECT_EQ(em.getVoltage(0), 0);
  EXPECT_EQ(em.getCurrent(0), 0);
  EXPECT_EQ(em.getFreq(), 0);
  EXPECT_EQ(em.getPowerActive(0), 0);
  EXPECT_EQ(em.getPowerReactive(0), 0);
  EXPECT_EQ(em.getPowerApparent(0), 0);
  EXPECT_EQ(em.getPowerFactor(0), 0);
  EXPECT_EQ(em.getPhaseAngle(0), 0);
  EXPECT_EQ(em.getVoltagePhaseAngle12(), 0);
  EXPECT_EQ(em.getVoltagePhaseAngle13(), 0);
  EXPECT_TRUE(em.isVoltagePhaseSequenceSet());
  EXPECT_TRUE(em.isCurrentPhaseSequenceSet());
  EXPECT_TRUE(em.isVoltagePhaseSequenceClockwise());
  EXPECT_TRUE(em.isCurrentPhaseSequenceClockwise());

  em.updateChannelValues();

  EXPECT_EQ(extValue->type,
            EV_TYPE_ELECTRICITY_METER_MEASUREMENT_V3);

  // measured values shouldn't be cleared
  EXPECT_EQ(emExtValue->measured_values,
            EM_VAR_FREQ | EM_VAR_VOLTAGE | EM_VAR_CURRENT |
                EM_VAR_POWER_ACTIVE | EM_VAR_POWER_REACTIVE |
                EM_VAR_POWER_APPARENT | EM_VAR_POWER_FACTOR |
                EM_VAR_PHASE_ANGLE | EM_VAR_FORWARD_ACTIVE_ENERGY |
                EM_VAR_REVERSE_ACTIVE_ENERGY | EM_VAR_FORWARD_REACTIVE_ENERGY |
                EM_VAR_REVERSE_REACTIVE_ENERGY |
                EM_VAR_VOLTAGE_PHASE_ANGLE_12 | EM_VAR_VOLTAGE_PHASE_ANGLE_13 |
                EM_VAR_VOLTAGE_PHASE_SEQUENCE | EM_VAR_CURRENT_PHASE_SEQUENCE);
  // m_count is set to 0
  EXPECT_EQ(emExtValue->m_count, 0);
}

TEST(ElectricityMeterTests, ParametersOverBasicRange) {
  Supla::Channel::resetToDefaults();
  SimpleTime time;
  EMForTest em;

  int number = em.getChannel()->getChannelNumber();
  EXPECT_EQ(number, 0);

  // common
  EXPECT_EQ(em.getFwdBalancedActEnergy(), 0);
  EXPECT_EQ(em.getRvrBalancedActEnergy(), 0);
  EXPECT_EQ(em.getFreq(), 0);

  EXPECT_EQ(em.getCurrent(0), 0);
  EXPECT_EQ(em.getCurrent(1), 0);
  EXPECT_EQ(em.getCurrent(2), 0);

  EXPECT_EQ(em.getPowerActive(0), 0);
  EXPECT_EQ(em.getPowerActive(1), 0);
  EXPECT_EQ(em.getPowerActive(2), 0);

  EXPECT_EQ(em.getPowerReactive(0), 0);
  EXPECT_EQ(em.getPowerReactive(1), 0);
  EXPECT_EQ(em.getPowerReactive(2), 0);

  EXPECT_EQ(em.getPowerApparent(0), 0);
  EXPECT_EQ(em.getPowerApparent(1), 0);
  EXPECT_EQ(em.getPowerApparent(2), 0);

  em.setCurrent(0, 60000);
  em.setCurrent(1, 70000);
  em.setCurrent(2, 655350);

// int 32 power_active[3];  * 0.00001W (0.01kW WHEN EM_VAR_POWER_ACTIVE_KW)
  em.setPowerReactive(0, 1000000);
  em.setPowerReactive(1, 2000000);
  em.setPowerReactive(2, 30000000000);

  em.setPowerApparent(0, 40000000000);
  em.setPowerApparent(1, 5000000);
  em.setPowerApparent(2, 6000000);

  em.setPowerActive(0, 7000000);
  em.setPowerActive(1, 8000000);
  em.setPowerActive(2, 9000000);

  EXPECT_EQ(em.getEmValue()->m[0].current[0], 0);
  EXPECT_EQ(em.getEmValue()->m[0].current[1], 0);
  EXPECT_EQ(em.getEmValue()->m[0].current[2], 0);

  em.updateChannelValues();

  EXPECT_EQ(em.getCurrent(0), 60000);
  EXPECT_EQ(em.getCurrent(1), 70000);
  EXPECT_EQ(em.getCurrent(2), 655350);

  EXPECT_EQ(em.getEmValue()->measured_values & EM_VAR_CURRENT, 0);
  EXPECT_EQ(em.getEmValue()->measured_values & EM_VAR_CURRENT_OVER_65A,
            EM_VAR_CURRENT_OVER_65A);
  EXPECT_EQ(em.getEmValue()->m[0].current[0], 6000);
  EXPECT_EQ(em.getEmValue()->m[0].current[1], 7000);
  EXPECT_EQ(em.getEmValue()->m[0].current[2], 65535);

  EXPECT_EQ(em.getEmValue()->measured_values & EM_VAR_POWER_ACTIVE,
            EM_VAR_POWER_ACTIVE);
  EXPECT_EQ(em.getEmValue()->measured_values & EM_VAR_POWER_ACTIVE_KW, 0);
  EXPECT_EQ(em.getEmValue()->m[0].power_active[0], 7000000);
  EXPECT_EQ(em.getEmValue()->m[0].power_active[1], 8000000);
  EXPECT_EQ(em.getEmValue()->m[0].power_active[2], 9000000);

  EXPECT_EQ(em.getEmValue()->measured_values & EM_VAR_POWER_REACTIVE, 0);
  EXPECT_EQ(em.getEmValue()->measured_values & EM_VAR_POWER_REACTIVE_KVAR,
            EM_VAR_POWER_REACTIVE_KVAR);
  EXPECT_EQ(em.getEmValue()->m[0].power_reactive[0], 1000);
  EXPECT_EQ(em.getEmValue()->m[0].power_reactive[1], 2000);
  EXPECT_EQ(em.getEmValue()->m[0].power_reactive[2], 30000000);

  EXPECT_EQ(em.getEmValue()->measured_values & EM_VAR_POWER_APPARENT, 0);
  EXPECT_EQ(em.getEmValue()->measured_values & EM_VAR_POWER_APPARENT_KVA,
            EM_VAR_POWER_APPARENT_KVA);

  EXPECT_EQ(em.getEmValue()->m[0].power_apparent[0], 40000000);
  EXPECT_EQ(em.getEmValue()->m[0].power_apparent[1], 5000);
  EXPECT_EQ(em.getEmValue()->m[0].power_apparent[2], 6000);

  em.setCurrent(1, 1000);
  em.setCurrent(2, 2000);
  em.setPowerActive(1, 5000000000);
  em.setPowerReactive(2, 3000000);
  em.setPowerApparent(0, 4000000);

  em.updateChannelValues();

  EXPECT_EQ(em.getEmValue()->measured_values & EM_VAR_CURRENT, EM_VAR_CURRENT);
  EXPECT_EQ(em.getEmValue()->measured_values & EM_VAR_CURRENT_OVER_65A, 0);
  EXPECT_EQ(em.getEmValue()->m[0].current[0], 60000);
  EXPECT_EQ(em.getEmValue()->m[0].current[1], 1000);
  EXPECT_EQ(em.getEmValue()->m[0].current[2], 2000);

  EXPECT_EQ(em.getEmValue()->measured_values & EM_VAR_POWER_ACTIVE, 0);
  EXPECT_EQ(em.getEmValue()->measured_values & EM_VAR_POWER_ACTIVE_KW,
            EM_VAR_POWER_ACTIVE_KW);
  EXPECT_EQ(em.getEmValue()->m[0].power_active[0], 7000);
  EXPECT_EQ(em.getEmValue()->m[0].power_active[1], 5000000);
  EXPECT_EQ(em.getEmValue()->m[0].power_active[2], 9000);

  EXPECT_EQ(em.getEmValue()->measured_values & EM_VAR_POWER_REACTIVE,
            EM_VAR_POWER_REACTIVE);
  EXPECT_EQ(em.getEmValue()->measured_values & EM_VAR_POWER_REACTIVE_KVAR,
            0);

  EXPECT_EQ(em.getEmValue()->m[0].power_reactive[0], 1000000);
  EXPECT_EQ(em.getEmValue()->m[0].power_reactive[1], 2000000);
  EXPECT_EQ(em.getEmValue()->m[0].power_reactive[2], 3000000);

  EXPECT_EQ(em.getEmValue()->measured_values & EM_VAR_POWER_APPARENT,
            EM_VAR_POWER_APPARENT);
  EXPECT_EQ(em.getEmValue()->measured_values & EM_VAR_POWER_APPARENT_KVA,
            0);

  EXPECT_EQ(em.getEmValue()->m[0].power_apparent[0], 4000000);
  EXPECT_EQ(em.getEmValue()->m[0].power_apparent[1], 5000000);
  EXPECT_EQ(em.getEmValue()->m[0].power_apparent[2], 6000000);
}

TEST(ElectricityMeterTests, PowerThresholdUsesLastQueuedMeasurement) {
  Supla::Channel::resetToDefaults();
  SimpleTime time;
  Supla::Sensor::ElectricityMeter meter;
  ASSERT_TRUE(meter.setPowerUpdateThreshold(100, 1));

  auto publishedPower = [&](int phase) {
    TElectricityMeter_ExtendedValue_V3 value = {};
    EXPECT_TRUE(meter.getChannel()->getExtValueAsElectricityMeter(&value));
    return Supla::Sensor::ElectricityMeter::getPowerActive(value, phase);
  };

  time.advance(1);
  meter.setPowerActive(0, 10000000);
  meter.updateChannelValues();
  EXPECT_EQ(publishedPower(0), 10000000);

  time.advance(500);
  meter.setPowerActive(0, 16000000);
  meter.updateChannelValues();
  EXPECT_EQ(publishedPower(0), 10000000);
  meter.setPowerActive(0, 20000000);
  time.advance(499);
  meter.updateChannelValues();
  EXPECT_EQ(publishedPower(0), 10000000);

  time.advance(1);
  meter.updateChannelValues();
  EXPECT_EQ(publishedPower(0), 20000000);

  meter.setPowerActive(0, 20100000);
  time.advance(4999);
  meter.updateChannelValues();
  EXPECT_EQ(publishedPower(0), 20000000);

  time.advance(1);
  meter.updateChannelValues();
  EXPECT_EQ(publishedPower(0), 20100000);

  meter.getChannel()->clearSendValue();
  meter.setPowerActive(0, 20200000);
  meter.updateChannelValues();
  meter.setPowerActive(0, 20100000);
  time.advance(5000);
  meter.updateChannelValues();
  EXPECT_FALSE(meter.getChannel()->isUpdateReady());
}

TEST(ElectricityMeterTests, PowerThresholdHandlesPhasesAndSignedKilowatts) {
  Supla::Channel::resetToDefaults();
  SimpleTime time;
  Supla::Sensor::ElectricityMeter meter;
  ASSERT_TRUE(meter.setPowerUpdateThreshold(100, 1));

  auto published = [&] {
    TElectricityMeter_ExtendedValue_V3 value = {};
    EXPECT_TRUE(meter.getChannel()->getExtValueAsElectricityMeter(&value));
    return value;
  };

  time.advance(1);
  meter.setPowerActive(0, -2500000000LL);
  meter.setPowerActive(1, 10000000);
  meter.updateChannelValues();
  EXPECT_NE(published().measured_values & EM_VAR_POWER_ACTIVE_KW, 0);

  time.advance(500);
  meter.setPowerActive(0, -2480000000LL);
  meter.setPowerActive(1, 19000000);
  meter.setPowerActive(0, -2500000000LL);
  time.advance(500);
  meter.updateChannelValues();
  EXPECT_EQ(published().m[0].power_active[1], 10000);

  meter.setPowerActive(1, 20000000);
  meter.updateChannelValues();
  EXPECT_EQ(published().m[0].power_active[1], 20000);

  time.advance(1000);
  meter.setPowerActive(0, -2510000000LL);
  meter.updateChannelValues();
  EXPECT_EQ(published().m[0].power_active[0], -2510000);
}

TEST(ElectricityMeterTests, PowerThresholdKeepsLocalConditionsCurrent) {
  class Client : public Supla::ActionHandler {
   public:
    MOCK_METHOD(void, handleAction, (int, int), (override));
  };

  Supla::Channel::resetToDefaults();
  SimpleTime time;
  Client client;
  Supla::Sensor::ElectricityMeter meter;
  ASSERT_TRUE(meter.setPowerUpdateThreshold(100, 1));
  constexpr int action = 15;
  meter.addAction(action, client, OnGreater(2.0, EmCurrent(0)));

  time.advance(1);
  meter.setCurrent(0, 1000);
  meter.updateChannelValues();
  meter.getChannel()->clearSendValue();

  EXPECT_CALL(client, handleAction(Supla::ON_CHANGE, action)).Times(1);
  time.advance(500);
  meter.setCurrent(0, 3000);
  meter.updateChannelValues();

  TElectricityMeter_ExtendedValue_V3 published = {};
  ASSERT_TRUE(meter.getChannel()->getExtValueAsElectricityMeter(&published));
  EXPECT_EQ(published.m[0].current[0], 1000);
  EXPECT_FALSE(meter.getChannel()->isUpdateReady());

  time.advance(4500);
  meter.updateChannelValues();
  ASSERT_TRUE(meter.getChannel()->getExtValueAsElectricityMeter(&published));
  EXPECT_EQ(published.m[0].current[0], 3000);
  EXPECT_TRUE(meter.getChannel()->isUpdateReady());
}

TEST(ElectricityMeterTests, DelayedPublicationUsesDriversCompletedUpdate) {
  class Meter : public Supla::Sensor::ElectricityMeter {
   public:
    void iterateAlways() override {}
    void readValuesFromDevice() override {
      setPowerActive(0, 10000000);
    }
  };

  Supla::Channel::resetToDefaults();
  SimpleTime time;
  Meter meter;
  meter.setRefreshRate(20);
  ASSERT_TRUE(meter.setPowerUpdateThreshold(100, 10));

  time.advance(1);
  meter.readValuesFromDevice();
  meter.updateChannelValues();
  meter.getChannel()->clearSendValue();
  meter.sendDataWithDelay(6500);

  time.advance(6499);
  meter.readValuesFromDevice();
  meter.updateChannelValues();
  EXPECT_FALSE(meter.getChannel()->isUpdateReady());

  time.advance(1);
  meter.iterateAlways();
  EXPECT_FALSE(meter.getChannel()->isUpdateReady());
  meter.readValuesFromDevice();
  meter.updateChannelValues();
  EXPECT_TRUE(meter.getChannel()->isUpdateReady());

  meter.getChannel()->clearSendValue();
  meter.updateChannelValues();
  EXPECT_FALSE(meter.getChannel()->isUpdateReady());
}

TEST(ElectricityMeterTests, PowerThresholdUsesValidZeroAfterPhaseReset) {
  Supla::Channel::resetToDefaults();
  SimpleTime time;
  Supla::Sensor::ElectricityMeter meter;
  ASSERT_TRUE(meter.setPowerUpdateThreshold(100, 1));
  auto publishedPower = [&] {
    TElectricityMeter_ExtendedValue_V3 published = {};
    EXPECT_TRUE(meter.getChannel()->getExtValueAsElectricityMeter(&published));
    return Supla::Sensor::ElectricityMeter::getPowerActive(published, 0);
  };

  time.advance(1);
  meter.setPowerActive(0, 50000000);
  meter.updateChannelValues();

  meter.resetReadParametersForPhase(0);
  time.advance(1000);
  meter.updateChannelValues();
  EXPECT_EQ(publishedPower(), 50000000);

  meter.setPowerActive(0, 0);
  meter.updateChannelValues();
  EXPECT_EQ(publishedPower(), 0);
}

TEST(ElectricityMeterTests, FirstForcedReadPublishesZeroCurrent) {
  class Meter : public Supla::Sensor::ElectricityMeter {
   public:
    void readValuesFromDevice() override {
      setCurrent(0, 0);
    }
  };

  Supla::Channel::resetToDefaults();
  SimpleTime time;
  Meter meter;
  ASSERT_TRUE(meter.setPowerUpdateThreshold(100, 1));
  meter.sendDataWithDelay();
  meter.iterateAlways();

  TElectricityMeter_ExtendedValue_V3 published = {};
  ASSERT_TRUE(meter.getChannel()->getExtValueAsElectricityMeter(&published));
  ASSERT_EQ(published.m_count, 1);
  EXPECT_NE(published.measured_values & EM_VAR_CURRENT, 0);
  EXPECT_EQ(published.m[0].current[0], 0);
}

TEST(ElectricityMeterTests, ForcedPublicationSurvivesFailedRead) {
  class Meter : public Supla::Sensor::ElectricityMeter {
   public:
    void readValuesFromDevice() override {
      if (readFails) {
        resetReadParameters();
        return;
      }
      setFwdActEnergy(0, 42);
      setPowerActive(0, 10000000);
    }

    bool readFails = false;
  };

  Supla::Channel::resetToDefaults();
  SimpleTime time;
  Meter meter;
  ASSERT_TRUE(meter.setPowerUpdateThreshold(100, 1));

  time.advance(1);
  meter.readValuesFromDevice();
  meter.updateChannelValues();
  meter.getChannel()->clearSendValue();

  meter.sendDataWithDelay();
  meter.readFails = true;
  time.advance(1);
  meter.iterateAlways();
  EXPECT_FALSE(meter.getChannel()->isUpdateReady());

  meter.readFails = false;
  time.advance(5001);
  meter.iterateAlways();
  EXPECT_TRUE(meter.getChannel()->isUpdateReady());
  TElectricityMeter_ExtendedValue_V3 published = {};
  ASSERT_TRUE(meter.getChannel()->getExtValueAsElectricityMeter(&published));
  EXPECT_EQ(published.m_count, 1);
}

TEST(ElectricityMeterTests, EnergyOnlyReadCompletesForcedPublication) {
  Supla::Channel::resetToDefaults();
  SimpleTime time;
  Supla::Sensor::ElectricityMeter meter;
  ASSERT_TRUE(meter.setPowerUpdateThreshold(100, 1));

  time.advance(1);
  meter.setFwdActEnergy(0, 42);
  meter.updateChannelValues();
  meter.getChannel()->clearSendValue();

  meter.sendDataWithDelay();
  meter.resetReadParameters();
  meter.updateChannelValues();
  EXPECT_FALSE(meter.getChannel()->isUpdateReady());

  meter.setFwdActEnergy(0, 42);
  meter.updateChannelValues();
  EXPECT_TRUE(meter.getChannel()->isUpdateReady());
}
