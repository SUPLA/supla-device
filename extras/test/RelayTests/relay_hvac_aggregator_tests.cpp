// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <arduino_mock.h>
#include <simple_time.h>
#include <supla/channel.h>
#include <supla/control/relay.h>
#include <protocol_layer_mock.h>
#include <supla/device/register_device.h>
#include <supla/control/hvac_base.h>
#include <supla/control/internal_pin_output.h>
#include <supla/control/relay_hvac_aggregator.h>

using ::testing::_;
using ::testing::Return;
using ::testing::SetArgPointee;
using ::testing::DoAll;
using ::testing::Pointee;
using ::testing::AtLeast;

class RelayHvacFixture : public testing::Test {
 public:
  DigitalInterfaceMock ioMock;
  SimpleTime time;
  ProtocolLayerMock protoMock;

  RelayHvacFixture() {
  }

  virtual ~RelayHvacFixture() {
  }

  void SetUp() {
    Supla::Channel::resetToDefaults();
  }

  void TearDown() {
    Supla::Channel::resetToDefaults();
  }
};

TEST_F(RelayHvacFixture, heatingTest) {
  int gpio1 = 1;
  int gpio2 = 2;
  int gpio3 = 3;
  Supla::Control::Relay r1(gpio1);
  Supla::Control::Relay r2(gpio2);
  Supla::Control::Relay r3(gpio3);

  int number1 = r1.getChannelNumber();
  int number2 = r2.getChannelNumber();
  int number3 = r3.getChannelNumber();
  ASSERT_EQ(number1, 0);
  ASSERT_EQ(number2, 1);
  ASSERT_EQ(number3, 2);

  auto io1 = Supla::Control::InternalPinOutput(4);
  auto io2 = Supla::Control::InternalPinOutput(5);
  auto io3 = Supla::Control::InternalPinOutput(6);
  Supla::Control::HvacBase hvac1(&io1);
  Supla::Control::HvacBase hvac2(&io2);
  Supla::Control::HvacBase hvac3(&io3);

  int gpio1Value = 0;
  EXPECT_CALL(ioMock, digitalRead(gpio1))
      .WillRepeatedly(::testing::ReturnPointee(&gpio1Value));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, _))
      .WillRepeatedly(::testing::SaveArg<1>(&gpio1Value));

  EXPECT_CALL(ioMock, pinMode(gpio1, OUTPUT));
  EXPECT_CALL(ioMock, pinMode(gpio2, OUTPUT));
  EXPECT_CALL(ioMock, pinMode(gpio3, OUTPUT));
  EXPECT_CALL(ioMock, digitalWrite(gpio2, 0)).Times(2);
  EXPECT_CALL(ioMock, digitalWrite(gpio3, 0)).Times(2);
  r1.onInit();
  r2.onInit();
  r3.onInit();

  EXPECT_FALSE(Supla::Control::RelayHvacAggregator::Remove(number1));

  auto aggregator = Supla::Control::RelayHvacAggregator::Add(number1, &r1);
  EXPECT_NE(aggregator, nullptr);
  EXPECT_EQ(aggregator,
            Supla::Control::RelayHvacAggregator::GetInstance(number1));

  aggregator->registerHvac(&hvac1);
  aggregator->registerHvac(&hvac2);

  // no time advance, nothing happens
  aggregator->iterateAlways();

  // hvacs are off, initial step of relay -> off
  time.advance(2000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 0);

  hvac1.getChannel()->setHvacFlagHeating(true);
  // hvac1 is on and relay is off, so relay -> turn on
  time.advance(2000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 1);

  // hvacs are off, but relay is on, so relay -> turn off
  hvac1.getChannel()->setHvacFlagHeating(false);
  time.advance(2000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 0);

  hvac1.getChannel()->setHvacFlagHeating(true);
  hvac2.getChannel()->setHvacFlagHeating(true);
  // hvac1/2 is on and relay is off, so relay -> turn on
  time.advance(2000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 1);

  hvac1.getChannel()->setHvacFlagHeating(false);
  // hvac1 is off, hvac2 is on and relay is on
  time.advance(2000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 1);

  hvac2.getChannel()->setHvacFlagHeating(false);
  hvac3.getChannel()->setHvacFlagHeating(true);
  // hvac1/2 is off and relay is on, so relay -> off
  time.advance(2000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 0);

  aggregator->registerHvac(&hvac3);
  // hvac3 is on and relay is off, so relay turn on
  time.advance(2000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 1);

  aggregator->unregisterHvac(&hvac3);
  // hvac1/2 is off and relay is on, so relay turn off
  time.advance(2000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 0);

  hvac1.getChannel()->setHvacFlagHeating(true);
  aggregator->unregisterHvac(&hvac1);
  time.advance(2000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 0);

  // turn on
  hvac2.getChannel()->setHvacFlagHeating(true);
  time.advance(2000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 1);

  // turn off on empty list
  aggregator->unregisterHvac(&hvac2);
  time.advance(2000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 0);

  EXPECT_TRUE(Supla::Control::RelayHvacAggregator::Remove(number1));
  EXPECT_FALSE(Supla::Control::RelayHvacAggregator::Remove(number1));
  EXPECT_FALSE(Supla::Control::RelayHvacAggregator::Remove(number2));
}

TEST_F(RelayHvacFixture, mixedTest) {
  int gpio1 = 1;
  int gpio2 = 2;
  int gpio3 = 3;
  Supla::Control::Relay r1(gpio1);
  Supla::Control::Relay r2(gpio2);
  Supla::Control::Relay r3(gpio3);

  int number1 = r1.getChannelNumber();
  int number2 = r2.getChannelNumber();
  int number3 = r3.getChannelNumber();
  ASSERT_EQ(number1, 0);
  ASSERT_EQ(number2, 1);
  ASSERT_EQ(number3, 2);

  int gpio1Value = 0;
  EXPECT_CALL(ioMock, digitalRead(gpio1))
      .WillRepeatedly(::testing::ReturnPointee(&gpio1Value));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, _))
      .WillRepeatedly(::testing::SaveArg<1>(&gpio1Value));

  auto io1 = Supla::Control::InternalPinOutput(4);
  auto io2 = Supla::Control::InternalPinOutput(5);
  auto io3 = Supla::Control::InternalPinOutput(6);
  Supla::Control::HvacBase hvac1(&io1);
  Supla::Control::HvacBase hvac2(&io2);
  Supla::Control::HvacBase hvac3(&io3);

  EXPECT_CALL(ioMock, pinMode(gpio1, OUTPUT));
  EXPECT_CALL(ioMock, pinMode(gpio2, OUTPUT));
  EXPECT_CALL(ioMock, pinMode(gpio3, OUTPUT));
  EXPECT_CALL(ioMock, digitalWrite(gpio2, 0)).Times(2);
  EXPECT_CALL(ioMock, digitalWrite(gpio3, 0)).Times(2);
  r1.onInit();
  r2.onInit();
  r3.onInit();

  EXPECT_FALSE(Supla::Control::RelayHvacAggregator::Remove(number1));

  auto aggregator = Supla::Control::RelayHvacAggregator::Add(number1, &r1);
  EXPECT_NE(aggregator, nullptr);
  EXPECT_EQ(aggregator,
            Supla::Control::RelayHvacAggregator::GetInstance(number1));

  aggregator->registerHvac(&hvac1);
  aggregator->registerHvac(&hvac2);

  // no time advance, nothing happens
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 0);

  // hvacs are off and relay initial off
  time.advance(2000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 0);

  // hvac is on, relay turn on
  hvac1.getChannel()->setHvacFlagCooling(true);
  // hvac1 is on and relay is off, so relay -> turn on
  time.advance(2000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 1);

  // hvacs are off, but relay is on, so relay -> turn off
  hvac1.getChannel()->setHvacFlagCooling(false);
  time.advance(2000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 0);


  hvac2.getChannel()->setHvacFlagHeating(true);
  // hvac2 is on and relay is off, so relay -> turn on
  time.advance(2000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 1);

  hvac1.getChannel()->setHvacFlagCooling(false);
  // hvac2 is on, so relay remains on
  time.advance(2000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 1);

  hvac2.getChannel()->setHvacFlagHeating(false);
  hvac3.getChannel()->setHvacFlagCooling(true);
  // hvac1/2 is off, so relay -> turn off
  time.advance(2000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 0);

  aggregator->registerHvac(&hvac3);
  // hvac3 is on and relay is off, so relay turn on
  time.advance(2000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 1);

  aggregator->unregisterHvac(&hvac3);
  // hvac1/2 is off and relay is on, so relay turn off
  time.advance(2000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 0);

  hvac1.getChannel()->setHvacFlagHeating(true);
  aggregator->unregisterHvac(&hvac1);
  time.advance(2000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 0);

  hvac2.getChannel()->setHvacFlagHeating(true);
  aggregator->unregisterHvac(&hvac2);
  time.advance(2000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 0);

  EXPECT_TRUE(Supla::Control::RelayHvacAggregator::Remove(number1));
  EXPECT_FALSE(Supla::Control::RelayHvacAggregator::Remove(number1));
  EXPECT_FALSE(Supla::Control::RelayHvacAggregator::Remove(number2));
}

TEST_F(RelayHvacFixture, turnOffWhenEmptyTest) {
  int gpio1 = 1;
  int gpio2 = 2;
  int gpio3 = 3;
  Supla::Control::Relay r1(gpio1);
  Supla::Control::Relay r2(gpio2);
  Supla::Control::Relay r3(gpio3);

  int number1 = r1.getChannelNumber();
  int number2 = r2.getChannelNumber();
  int number3 = r3.getChannelNumber();
  ASSERT_EQ(number1, 0);
  ASSERT_EQ(number2, 1);
  ASSERT_EQ(number3, 2);

  auto io1 = Supla::Control::InternalPinOutput(4);
  auto io2 = Supla::Control::InternalPinOutput(5);
  auto io3 = Supla::Control::InternalPinOutput(6);
  Supla::Control::HvacBase hvac1(&io1);
  Supla::Control::HvacBase hvac2(&io2);
  Supla::Control::HvacBase hvac3(&io3);

  int gpio1Value = 0;
  EXPECT_CALL(ioMock, digitalRead(gpio1))
      .WillRepeatedly(::testing::ReturnPointee(&gpio1Value));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, _))
      .WillRepeatedly(::testing::SaveArg<1>(&gpio1Value));

  EXPECT_CALL(ioMock, pinMode(gpio1, OUTPUT));
  EXPECT_CALL(ioMock, pinMode(gpio2, OUTPUT));
  EXPECT_CALL(ioMock, pinMode(gpio3, OUTPUT));
  EXPECT_CALL(ioMock, digitalWrite(gpio2, 0)).Times(2);
  EXPECT_CALL(ioMock, digitalWrite(gpio3, 0)).Times(2);
  r1.onInit();
  r2.onInit();
  r3.onInit();

  EXPECT_FALSE(Supla::Control::RelayHvacAggregator::Remove(number1));

  auto aggregator = Supla::Control::RelayHvacAggregator::Add(number1, &r1);
  EXPECT_NE(aggregator, nullptr);
  EXPECT_EQ(aggregator,
            Supla::Control::RelayHvacAggregator::GetInstance(number1));

  aggregator->registerHvac(&hvac1);
  aggregator->registerHvac(&hvac2);

  // no time advance, nothing happens
  aggregator->iterateAlways();

  // hvacs are off , intial turn off
  time.advance(2000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 0);

  hvac1.getChannel()->setHvacFlagHeating(true);
  // hvac1 is on and relay is off, so relay -> turn on
  time.advance(2000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 1);

  aggregator->unregisterHvac(&hvac1);
  aggregator->unregisterHvac(&hvac2);
  // no hvac registered, but output is on -> turn off
  time.advance(2000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 0);

  // no hvac registered, output is off -> nothing
  time.advance(2000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 0);

  // change aggregator behavior -> turnOffWhenEmpty(false)
  // nothing should happen, regardless of relay output state
  aggregator->setTurnOffWhenEmpty(false);
  time.advance(2000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 0);

  time.advance(2000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 0);

  EXPECT_TRUE(Supla::Control::RelayHvacAggregator::Remove(number1));
  EXPECT_FALSE(Supla::Control::RelayHvacAggregator::Remove(number1));
  EXPECT_FALSE(Supla::Control::RelayHvacAggregator::Remove(number2));
}

TEST_F(RelayHvacFixture, turnOffWhenHvacIsOffline) {
  int gpio1 = 1;
  Supla::Control::Relay r1(gpio1);

  int number1 = r1.getChannelNumber();
  ASSERT_EQ(number1, 0);

  auto io1 = Supla::Control::InternalPinOutput(4);
  auto io2 = Supla::Control::InternalPinOutput(5);
  auto io3 = Supla::Control::InternalPinOutput(6);
  Supla::Control::HvacBase hvac1(&io1);
  Supla::Control::HvacBase hvac2(&io2);
  Supla::Control::HvacBase hvac3(&io3);

  int gpio1Value = 0;
  EXPECT_CALL(ioMock, digitalRead(gpio1))
      .WillRepeatedly(::testing::ReturnPointee(&gpio1Value));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, _))
      .WillRepeatedly(::testing::SaveArg<1>(&gpio1Value));

  EXPECT_CALL(ioMock, pinMode(gpio1, OUTPUT));
  r1.onInit();

  EXPECT_FALSE(Supla::Control::RelayHvacAggregator::Remove(number1));

  auto aggregator = Supla::Control::RelayHvacAggregator::Add(number1, &r1);
  EXPECT_NE(aggregator, nullptr);
  EXPECT_EQ(aggregator,
            Supla::Control::RelayHvacAggregator::GetInstance(number1));

  aggregator->registerHvac(&hvac1);
  aggregator->registerHvac(&hvac2);
  aggregator->registerHvac(&hvac3);

  // no time advance, nothing happens
  aggregator->iterateAlways();

  // hvacs are off , intial turn off
  time.advance(2000);
  EXPECT_EQ(gpio1Value, 0);
  aggregator->iterateAlways();

  EXPECT_EQ(gpio1Value, 0);
  hvac1.getChannel()->setHvacFlagHeating(true);
  // hvac1 is on and relay is off, so relay -> turn on
  time.advance(2000);
  aggregator->iterateAlways();

  EXPECT_EQ(gpio1Value, 1);
  // hvac1 go offline
  hvac1.getChannel()->setStateOffline();

  // after 2s no change
  time.advance(2000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 1);

  time.advance(14 * 60 * 1000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 1);

  // it should turn off (since > 15 min elapsed)
  time.advance(1 * 60 * 1000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 0);

  hvac2.getChannel()->setHvacFlagHeating(true);
  time.advance(10000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 1);

  hvac2.getChannel()->setHvacFlagHeating(false);
  time.advance(10000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 0);

  hvac1.getChannel()->setStateOnline();
  time.advance(10000);
  aggregator->iterateAlways();
  EXPECT_EQ(gpio1Value, 1);
}

TEST_F(RelayHvacFixture, observedDemandSurvivesUnavailableStates) {
  int gpio1 = 1;
  Supla::Control::Relay r1(gpio1);

  int number1 = r1.getChannelNumber();
  ASSERT_EQ(number1, 0);

  auto io1 = Supla::Control::InternalPinOutput(4);
  Supla::Control::HvacBase hvac1(&io1);

  int gpio1Value = 0;
  EXPECT_CALL(ioMock, digitalRead(gpio1))
      .WillRepeatedly(::testing::ReturnPointee(&gpio1Value));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, _))
      .WillRepeatedly(::testing::SaveArg<1>(&gpio1Value));
  EXPECT_CALL(ioMock, pinMode(gpio1, OUTPUT));
  r1.onInit();

  auto aggregator = Supla::Control::RelayHvacAggregator::Add(number1, &r1);
  ASSERT_NE(aggregator, nullptr);

  aggregator->registerHvac(&hvac1);
  hvac1.getChannel()->setStateFirmwareUpdateOngoing();
  for (bool heating : {true, false}) {
    hvac1.getChannel()->setHvacFlagHeating(heating);
    time.advance(2000);
    aggregator->iterateAlways();
    EXPECT_EQ(gpio1Value, heating ? 1 : 0);
  }
  using StateSetter = void (Supla::Channel::*)();
  const StateSetter unavailableStates[] = {
      &Supla::Channel::setStateOffline,
      &Supla::Channel::setStateOfflineRemoteWakeupNotSupported,
      &Supla::Channel::setStateOnlineAndNotAvailable};
  for (auto setUnavailable : unavailableStates) {
    auto channel = hvac1.getChannel();
    channel->setStateOnline();
    channel->setHvacFlagHeating(true);
    time.advance(2000);
    aggregator->iterateAlways();
    ASSERT_EQ(gpio1Value, 1);

    (channel->*setUnavailable)();
    // Unusable live values must not replace the last observed demand.
    channel->setHvacFlagHeating(false);
    time.advance(2000);
    aggregator->iterateAlways();
    EXPECT_EQ(gpio1Value, 1);

    time.advance(14 * 60 * 1000);
    aggregator->iterateAlways();
    EXPECT_EQ(gpio1Value, 1);
    // Repeated unavailability must not extend the grace period.
    (channel->*setUnavailable)();
    time.advance(60 * 1000);
    aggregator->iterateAlways();
    EXPECT_EQ(gpio1Value, 0);

    channel->setStateOnline();
    time.advance(2000);
    aggregator->iterateAlways();
    EXPECT_EQ(gpio1Value, 0);
    // A demand never sampled while usable does not start a fallback.
    channel->setHvacFlagHeating(true);
    (channel->*setUnavailable)();
    time.advance(2000);
    aggregator->iterateAlways();
    EXPECT_EQ(gpio1Value, 0);
  }

  EXPECT_TRUE(Supla::Control::RelayHvacAggregator::Remove(number1));
}

TEST_F(RelayHvacFixture, overrideRelayInternalState) {
  int gpio1 = 1;
  Supla::Control::Relay r1(gpio1);

  int number1 = r1.getChannelNumber();
  ASSERT_EQ(number1, 0);

  auto io1 = Supla::Control::InternalPinOutput(4);
  auto io2 = Supla::Control::InternalPinOutput(5);
  auto io3 = Supla::Control::InternalPinOutput(6);
  Supla::Control::HvacBase hvac1(&io1);
  Supla::Control::HvacBase hvac2(&io2);
  Supla::Control::HvacBase hvac3(&io3);

  int gpio1Value = 0;
  EXPECT_CALL(ioMock, digitalRead(gpio1))
      .WillRepeatedly(::testing::ReturnPointee(&gpio1Value));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, _))
      .WillRepeatedly(::testing::SaveArg<1>(&gpio1Value));

  EXPECT_CALL(ioMock, pinMode(gpio1, OUTPUT));
  r1.onInit();

  EXPECT_FALSE(Supla::Control::RelayHvacAggregator::Remove(number1));

  auto aggregator = Supla::Control::RelayHvacAggregator::Add(number1, &r1);
  EXPECT_NE(aggregator, nullptr);
  EXPECT_EQ(aggregator,
            Supla::Control::RelayHvacAggregator::GetInstance(number1));

  aggregator->registerHvac(&hvac1);
  aggregator->registerHvac(&hvac2);
  aggregator->registerHvac(&hvac3);

  // no time advance, nothing happens
  aggregator->iterateAlways();

  // hvacs are off , intial turn off
  time.advance(2000);
  EXPECT_EQ(gpio1Value, 0);
  aggregator->iterateAlways();

  EXPECT_EQ(gpio1Value, 0);
  hvac1.getChannel()->setHvacFlagHeating(true);
  // hvac1 is on and relay is off, so relay -> turn on
  time.advance(2000);
  aggregator->iterateAlways();

  EXPECT_EQ(gpio1Value, 1);

  for (int i = 0; i < 11; i++) {
    time.advance(1000);
    aggregator->iterateAlways();
  }

  EXPECT_EQ(gpio1Value, 1);

  r1.turnOff();
  EXPECT_EQ(gpio1Value, 0);
  for (int i = 0; i < 11; i++) {
    time.advance(1000);
    aggregator->iterateAlways();
  }
  EXPECT_EQ(gpio1Value, 1);
}
