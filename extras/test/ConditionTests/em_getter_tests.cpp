// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include <gtest/gtest.h>
#include <gmock/gmock.h>

#include <supla/condition_getter.h>
#include <supla/control/virtual_relay.h>
#include <supla/element.h>
#include <supla/channel_element.h>
#include <supla/sensor/electricity_meter.h>
#include <simple_time.h>

#include <cmath>

using ::testing::_;
using ::testing::ElementsAreArray;
using ::testing::Args;
using ::testing::ElementsAre;

TEST(EmGetterTests, VoltageGetter) {
  SimpleTime time;
  auto getter = EmVoltage();

  bool isValid = true;
  EXPECT_EQ(getter->getValue(nullptr, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  Supla::Element element;
  isValid = true;
  EXPECT_EQ(getter->getValue(&element, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  Supla::ChannelElement chElement;
  isValid = true;
  EXPECT_EQ(getter->getValue(&chElement, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  Supla::Sensor::ElectricityMeter em;
  isValid = true;
  EXPECT_EQ(getter->getValue(&em, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  em.setVoltage(0, 220.5 * 100);
  em.updateChannelValues();
  EXPECT_NEAR(getter->getValue(&em, &isValid), 220.5, 0.05);
  EXPECT_TRUE(isValid);

  isValid = false;
  em.setVoltage(0, 120 * 100);
  em.updateChannelValues();
  EXPECT_NEAR(getter->getValue(&em, &isValid), 120, 0.05);
  EXPECT_TRUE(isValid);

  isValid = false;
  em.setVoltage(1, 320 * 100);  // set voltage on another phase
  em.updateChannelValues();
  EXPECT_NEAR(getter->getValue(&em, &isValid), 120, 0.05);
  EXPECT_TRUE(isValid);

  auto getterPhase2 = EmVoltage(1);

  EXPECT_NEAR(getterPhase2->getValue(&em, &isValid), 320, 0.05);
  EXPECT_TRUE(isValid);

  delete getter;
  delete getterPhase2;
}

TEST(EmGetterTests, CurrentGetter) {
  SimpleTime time;
  auto getter = EmCurrent();

  bool isValid = true;
  EXPECT_EQ(getter->getValue(nullptr, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  Supla::Element element;
  isValid = true;
  EXPECT_EQ(getter->getValue(&element, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  Supla::ChannelElement chElement;
  isValid = true;
  EXPECT_EQ(getter->getValue(&chElement, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  Supla::Sensor::ElectricityMeter em;
  isValid = true;
  EXPECT_EQ(getter->getValue(&em, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  em.setCurrent(0, 12 * 1000);
  em.updateChannelValues();
  EXPECT_NEAR(getter->getValue(&em, &isValid), 12.0, 0.005);
  EXPECT_TRUE(isValid);

  isValid = false;
  em.setCurrent(0, 8.52 * 1000);
  em.updateChannelValues();
  EXPECT_NEAR(getter->getValue(&em, &isValid), 8.52, 0.005);
  EXPECT_TRUE(isValid);

  isValid = false;
  em.setCurrent(1, 66 * 1000);  // set voltage on another phase
  em.updateChannelValues();
  EXPECT_NEAR(getter->getValue(&em, &isValid), 8.52, 0.005);
  EXPECT_TRUE(isValid);

  auto getterPhase2 = EmCurrent(1);

  EXPECT_NEAR(getterPhase2->getValue(&em, &isValid), 66, 0.05);
  EXPECT_TRUE(isValid);

  delete getter;
  delete getterPhase2;
}

TEST(EmGetterTests, TotalCurrentGetter) {
  SimpleTime time;
  auto getter = EmTotalCurrent();

  bool isValid = true;
  EXPECT_EQ(getter->getValue(nullptr, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  Supla::Element element;
  isValid = true;
  EXPECT_EQ(getter->getValue(&element, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  Supla::ChannelElement chElement;
  isValid = true;
  EXPECT_EQ(getter->getValue(&chElement, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  Supla::Sensor::ElectricityMeter em;
  isValid = true;
  EXPECT_EQ(getter->getValue(&em, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  em.setCurrent(0, 12 * 1000);
  em.updateChannelValues();
  EXPECT_NEAR(getter->getValue(&em, &isValid), 12.0, 0.005);
  EXPECT_TRUE(isValid);

  isValid = false;
  em.setCurrent(0, 8.52 * 1000);
  em.updateChannelValues();
  EXPECT_NEAR(getter->getValue(&em, &isValid), 8.52, 0.005);
  EXPECT_TRUE(isValid);

  isValid = false;
  em.setCurrent(1, 66 * 1000);  // set voltage on another phase
  em.updateChannelValues();
  EXPECT_NEAR(getter->getValue(&em, &isValid), 8.52 + 66, 0.005);
  EXPECT_TRUE(isValid);

  delete getter;
}

TEST(EmGetterTests, PowerActiveWGetter) {
  SimpleTime time;
  auto getter = EmPowerActiveW();

  bool isValid = true;
  EXPECT_EQ(getter->getValue(nullptr, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  Supla::Element element;
  isValid = true;
  EXPECT_EQ(getter->getValue(&element, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  Supla::ChannelElement chElement;
  isValid = true;
  EXPECT_EQ(getter->getValue(&chElement, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  Supla::Sensor::ElectricityMeter em;
  // current is set, so EM considers that we have measurements
  em.setCurrent(0, 12 * 1000);
  isValid = true;
  EXPECT_EQ(getter->getValue(&em, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  em.setPowerActive(0, 300 * 100000);  // 300 W
  em.updateChannelValues();
  EXPECT_NEAR(getter->getValue(&em, &isValid), 300.0, 0.005);
  EXPECT_TRUE(isValid);

  isValid = false;
  em.setPowerActive(0, 8.52 * 100000);
  em.updateChannelValues();
  EXPECT_NEAR(getter->getValue(&em, &isValid), 8.52, 0.005);
  EXPECT_TRUE(isValid);

  isValid = false;
  em.setPowerActive(1, 66 * 100000);
  em.updateChannelValues();
  EXPECT_NEAR(getter->getValue(&em, &isValid), 8.52, 0.005);
  EXPECT_TRUE(isValid);

  auto getterPhase2 = EmPowerActiveW(1);

  EXPECT_NEAR(getterPhase2->getValue(&em, &isValid), 66, 0.05);
  EXPECT_TRUE(isValid);

  delete getter;
  delete getterPhase2;
}

TEST(EmGetterTests, TotalPowerActiveWGetter) {
  SimpleTime time;
  auto getter = EmTotalPowerActiveW();

  bool isValid = true;
  EXPECT_EQ(getter->getValue(nullptr, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  Supla::Element element;
  isValid = true;
  EXPECT_EQ(getter->getValue(&element, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  Supla::ChannelElement chElement;
  isValid = true;
  EXPECT_EQ(getter->getValue(&chElement, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  Supla::Sensor::ElectricityMeter em;
  // current is set, so EM considers that we have measurements
  em.setCurrent(0, 12 * 1000);
  isValid = true;
  EXPECT_EQ(getter->getValue(&em, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  em.setPowerActive(0, 300 * 100000);
  em.updateChannelValues();
  EXPECT_NEAR(getter->getValue(&em, &isValid), 300.0, 0.005);
  EXPECT_TRUE(isValid);

  isValid = false;
  em.setPowerActive(0, 8.52 * 100000);
  em.updateChannelValues();
  EXPECT_NEAR(getter->getValue(&em, &isValid), 8.52, 0.005);
  EXPECT_TRUE(isValid);

  isValid = false;
  em.setPowerActive(1, 66 * 100000);
  em.updateChannelValues();
  EXPECT_NEAR(getter->getValue(&em, &isValid), 8.52 + 66, 0.005);
  EXPECT_TRUE(isValid);

  delete getter;
}

TEST(EmGetterTests, PowerApparentGetter) {
  SimpleTime time;
  auto getter = EmPowerApparentVA();

  bool isValid = true;
  EXPECT_EQ(getter->getValue(nullptr, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  Supla::Element element;
  isValid = true;
  EXPECT_EQ(getter->getValue(&element, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  Supla::ChannelElement chElement;
  isValid = true;
  EXPECT_EQ(getter->getValue(&chElement, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  Supla::Sensor::ElectricityMeter em;
  // current is set, so EM considers that we have measurements
  em.setCurrent(0, 12 * 1000);
  isValid = true;
  EXPECT_EQ(getter->getValue(&em, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  em.setPowerApparent(0, 300 * 100000);  // 300
  em.updateChannelValues();
  EXPECT_NEAR(getter->getValue(&em, &isValid), 300.0, 0.005);
  EXPECT_TRUE(isValid);

  isValid = false;
  em.setPowerApparent(0, 8.52 * 100000);
  em.updateChannelValues();
  EXPECT_NEAR(getter->getValue(&em, &isValid), 8.52, 0.005);
  EXPECT_TRUE(isValid);

  isValid = false;
  em.setPowerApparent(1, 66 * 100000);
  em.updateChannelValues();
  EXPECT_NEAR(getter->getValue(&em, &isValid), 8.52, 0.005);
  EXPECT_TRUE(isValid);

  auto getterPhase2 = EmPowerApparentVA(1);

  EXPECT_NEAR(getterPhase2->getValue(&em, &isValid), 66, 0.05);
  EXPECT_TRUE(isValid);

  delete getter;
  delete getterPhase2;
}

TEST(EmGetterTests, TotalPowerApparentGetter) {
  SimpleTime time;
  auto getter = EmTotalPowerApparentVA();

  bool isValid = true;
  EXPECT_EQ(getter->getValue(nullptr, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  Supla::Element element;
  isValid = true;
  EXPECT_EQ(getter->getValue(&element, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  Supla::ChannelElement chElement;
  isValid = true;
  EXPECT_EQ(getter->getValue(&chElement, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  Supla::Sensor::ElectricityMeter em;
  // current is set, so EM considers that we have measurements
  em.setCurrent(0, 12 * 1000);
  isValid = true;
  EXPECT_EQ(getter->getValue(&em, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  em.setPowerApparent(0, 300 * 100000);
  em.updateChannelValues();
  EXPECT_NEAR(getter->getValue(&em, &isValid), 300.0, 0.005);
  EXPECT_TRUE(isValid);

  isValid = false;
  em.setPowerApparent(0, 8.52 * 100000);
  em.updateChannelValues();
  EXPECT_NEAR(getter->getValue(&em, &isValid), 8.52, 0.005);
  EXPECT_TRUE(isValid);

  isValid = false;
  em.setPowerApparent(1, 66 * 100000);
  em.updateChannelValues();
  EXPECT_NEAR(getter->getValue(&em, &isValid), 8.52 + 66, 0.005);
  EXPECT_TRUE(isValid);

  delete getter;
}

TEST(EmGetterTests, PowerReactiveGetter) {
  SimpleTime time;
  auto getter = EmPowerReactiveVar();

  bool isValid = true;
  EXPECT_EQ(getter->getValue(nullptr, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  Supla::Element element;
  isValid = true;
  EXPECT_EQ(getter->getValue(&element, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  Supla::ChannelElement chElement;
  isValid = true;
  EXPECT_EQ(getter->getValue(&chElement, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  Supla::Sensor::ElectricityMeter em;
  // current is set, so EM considers that we have measurements
  em.setCurrent(0, 12 * 1000);
  isValid = true;
  EXPECT_EQ(getter->getValue(&em, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  em.setPowerReactive(0, 300 * 100000);  // 300 W
  em.updateChannelValues();
  EXPECT_NEAR(getter->getValue(&em, &isValid), 300.0, 0.005);
  EXPECT_TRUE(isValid);

  isValid = false;
  em.setPowerReactive(0, 8.52 * 100000);
  em.updateChannelValues();
  EXPECT_NEAR(getter->getValue(&em, &isValid), 8.52, 0.005);
  EXPECT_TRUE(isValid);

  isValid = false;
  em.setPowerReactive(1, 66 * 100000);
  em.updateChannelValues();
  EXPECT_NEAR(getter->getValue(&em, &isValid), 8.52, 0.005);
  EXPECT_TRUE(isValid);

  auto getterPhase2 = EmPowerReactiveVar(1);

  EXPECT_NEAR(getterPhase2->getValue(&em, &isValid), 66, 0.05);
  EXPECT_TRUE(isValid);

  delete getter;
  delete getterPhase2;
}

TEST(EmGetterTests, TotalPowerReactiveGetter) {
  SimpleTime time;
  auto getter = EmTotalPowerReactiveVar();

  bool isValid = true;
  EXPECT_EQ(getter->getValue(nullptr, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  Supla::Element element;
  isValid = true;
  EXPECT_EQ(getter->getValue(&element, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  Supla::ChannelElement chElement;
  isValid = true;
  EXPECT_EQ(getter->getValue(&chElement, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  Supla::Sensor::ElectricityMeter em;
  // current is set, so EM considers that we have measurements
  em.setCurrent(0, 12 * 1000);
  isValid = true;
  EXPECT_EQ(getter->getValue(&em, &isValid), 0.0);
  EXPECT_FALSE(isValid);

  em.setPowerReactive(0, 300 * 100000);
  em.updateChannelValues();
  EXPECT_NEAR(getter->getValue(&em, &isValid), 300.0, 0.005);
  EXPECT_TRUE(isValid);

  isValid = false;
  em.setPowerReactive(0, 8.52 * 100000);
  em.updateChannelValues();
  EXPECT_NEAR(getter->getValue(&em, &isValid), 8.52, 0.005);
  EXPECT_TRUE(isValid);

  isValid = false;
  em.setPowerReactive(1, 66 * 100000);
  em.updateChannelValues();
  EXPECT_NEAR(getter->getValue(&em, &isValid), 8.52 + 66, 0.005);
  EXPECT_TRUE(isValid);

  delete getter;
}

TEST(EmGetterTests, PhaseTotalsWidenBeforeAddingAndUseTheMeterScale) {
  SimpleTime time;
  Supla::Sensor::ElectricityMeter meter;
  for (int phase = 0; phase < MAX_PHASES; ++phase) {
    meter.setCurrent(phase, 50000);
    meter.setPowerActive(phase, 1500000000);
    meter.setPowerReactive(phase, -1000000000);
    meter.setPowerApparent(phase, 3000000000LL);
  }
  meter.updateChannelValues();
  auto expect = [&](Supla::ConditionGetter *getter, double expected) {
    bool valid = false;
    EXPECT_DOUBLE_EQ(getter->getValue(&meter, &valid), expected);
    EXPECT_TRUE(valid);
    delete getter;
  };
  expect(EmTotalCurrent(), 150.0);
  expect(EmTotalPowerActiveW(), 45000.0);
  expect(EmTotalPowerReactiveVar(), -30000.0);
  expect(EmTotalPowerApparentVA(), 90000.0);
  expect(EmPowerApparentVA(1), 30000.0);
}

TEST(EmGetterTests, EmptyOrUnsupportedSamplesAreUnavailable) {
  using Meter = Supla::Sensor::ElectricityMeter;
  TElectricityMeter_ExtendedValue_V3 value = {};
  value.measured_values = EM_VAR_POWER_ACTIVE_KW;
  value.m[0].power_active[0] = 123456;
  EXPECT_TRUE(std::isnan(Meter::readPowerActiveW(value, 0)));
  value.m_count = 1;
  EXPECT_DOUBLE_EQ(Meter::readPowerActiveW(value, 0), 1234.56);
  EXPECT_TRUE(std::isnan(Meter::readPowerActiveW(value, -1)));
  EXPECT_TRUE(std::isnan(Meter::readPowerActiveW(value, MAX_PHASES)));
  EXPECT_TRUE(std::isnan(Meter::readPowerReactiveVar(value, 0)));
}

TEST(EmGetterTests, PublishedSampleNeedsAnExactV3Payload) {
  using Meter = Supla::Sensor::ElectricityMeter;
  SimpleTime time;
  Meter meter;
  meter.setCurrent(0, 1000);
  meter.updateChannelValues();
  auto ext = meter.getChannel()->getExtValue();
  ASSERT_NE(nullptr, ext);
  ASSERT_NE(nullptr, Meter::measurementFor(&meter));
  --ext->size;
  EXPECT_EQ(nullptr, Meter::measurementFor(&meter));
  ++ext->size;
  auto value =
      reinterpret_cast<TElectricityMeter_ExtendedValue_V3 *>(ext->value);
  value->m_count = 0;
  EXPECT_EQ(nullptr, Meter::measurementFor(&meter));
  value->m_count = EM_MEASUREMENT_COUNT + 1;
  EXPECT_EQ(nullptr, Meter::measurementFor(&meter));
  value->m_count = 1;
  ext->type = EV_TYPE_TIMER_STATE_V1;
  EXPECT_EQ(nullptr, Meter::measurementFor(&meter));
}

TEST(EmGetterTests, RelayUsesFirstPhaseInExactHundredthsOfAnAmpere) {
  SimpleTime time;
  Supla::Sensor::ElectricityMeter meter;
  Supla::Control::VirtualRelay relay;
  relay.setDefaultRelatedMeterChannelNo(meter.getChannelNumber());
  EXPECT_EQ(relay.getCurrentValueFromMeter(), 0u);
  meter.setVoltage(0, 23000);
  meter.updateChannelValues();
  EXPECT_EQ(relay.getCurrentValueFromMeter(), 0u);

  meter.setCurrent(0, 290);
  meter.setCurrent(1, 1500);
  meter.updateChannelValues();
  EXPECT_EQ(relay.getCurrentValueFromMeter(), 29u);
  meter.setCurrent(0, 299);
  meter.updateChannelValues();
  EXPECT_EQ(relay.getCurrentValueFromMeter(), 29u);
  meter.setCurrent(0, 70000);
  meter.updateChannelValues();
  EXPECT_EQ(relay.getCurrentValueFromMeter(), 7000u);
}
