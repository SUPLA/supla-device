// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include <SuplaDevice.h>
#include <gtest/gtest.h>
#include <interrupt_ac_to_dc_io.h>
#include <interrupt_ac_to_dc_io_esp_idf_stubs.h>
#include <simple_time.h>
#include <supla/element.h>
#include <supla/input_noise_guard.h>

extern "C" const char *supla_test_get_last_log();
extern "C" void supla_test_clear_last_log();

namespace {
constexpr int kGpio = 4;
constexpr int kMinOffTimeoutMs = 20;
}  // namespace

class InterruptAcToDcIoFixture : public testing::Test {
 protected:
  void SetUp() override {
    time.value = 1;
    InterruptAcToDcIoTestSupport::reset();
    Supla::InputNoiseGuard::Clear();
  }

  void TearDown() override {
    Supla::InputNoiseGuard::Clear();
  }

  void initialize(Supla::InterruptAcToDcIo *io, int initialLevel) {
    InterruptAcToDcIoTestSupport::setGpioLevel(kGpio, initialLevel);
    io->addGpio(kGpio, kMinOffTimeoutMs);
    io->enableInputNoiseGuardForGpio(kGpio);
    io->initialize();
  }

  void triggerAcSample(Supla::InterruptAcToDcIo *io) {
    InterruptAcToDcIoTestSupport::triggerInterrupt(kGpio, 3);
    io->onFastTimer();
  }

  SimpleTime time;
};

TEST_F(InterruptAcToDcIoFixture, ReadsHighestValidGpio) {
  constexpr int gpio = INTERRUPT_AC_TO_DC_IO_MAX_GPIOS - 1;
  Supla::InterruptAcToDcIo io;
  InterruptAcToDcIoTestSupport::setGpioLevel(gpio, 1);
  io.addGpio(gpio, kMinOffTimeoutMs);
  io.initialize();

  EXPECT_EQ(1, io.customDigitalRead(0, gpio));
}

TEST_F(InterruptAcToDcIoFixture, RejectsFirstInvalidGpio) {
  Supla::InterruptAcToDcIo io;
  io.initialize();
  supla_test_clear_last_log();

  EXPECT_EQ(0, io.customDigitalRead(0, INTERRUPT_AC_TO_DC_IO_MAX_GPIOS));
  EXPECT_STREQ(supla_test_get_last_log(),
               "InterruptAcToDcIo: Invalid GPIO number 50");
}

TEST_F(InterruptAcToDcIoFixture, RejectsLargerInvalidGpio) {
  constexpr uint8_t gpio = 255;
  Supla::InterruptAcToDcIo io;
  io.initialize();
  supla_test_clear_last_log();

  EXPECT_EQ(0, io.customDigitalRead(0, gpio));
  EXPECT_STREQ(supla_test_get_last_log(),
               "InterruptAcToDcIo: Invalid GPIO number 255");
}

TEST_F(InterruptAcToDcIoFixture, DcOffToOnDuringGuardIsRecovered) {
  auto *lastElement = Supla::Element::last();
  Supla::InterruptAcToDcIo io;
  initialize(&io, 0);
  EXPECT_EQ(lastElement, Supla::Element::last());
  Supla::InputNoiseGuard::IgnoreForMs(100);

  InterruptAcToDcIoTestSupport::setGpioLevel(kGpio, 1);
  InterruptAcToDcIoTestSupport::triggerInterrupt(kGpio);
  SuplaDevice.onFastTimer();

  time.advance(100);
  SuplaDevice.onFastTimer();
  EXPECT_EQ(0, io.customDigitalRead(0, kGpio));

  time.advance(kMinOffTimeoutMs + 1);
  SuplaDevice.onFastTimer();
  EXPECT_EQ(1, io.customDigitalRead(0, kGpio));
}

TEST_F(InterruptAcToDcIoFixture, DcOnToOffDuringGuardIsRecovered) {
  Supla::InterruptAcToDcIo io;
  initialize(&io, 1);
  Supla::InputNoiseGuard::IgnoreForMs(100);

  InterruptAcToDcIoTestSupport::setGpioLevel(kGpio, 0);
  InterruptAcToDcIoTestSupport::triggerInterrupt(kGpio);
  io.onFastTimer();

  time.advance(100);
  io.onFastTimer();
  EXPECT_EQ(1, io.customDigitalRead(0, kGpio));

  time.advance(kMinOffTimeoutMs + 1);
  io.onFastTimer();
  EXPECT_EQ(0, io.customDigitalRead(0, kGpio));
}

TEST_F(InterruptAcToDcIoFixture, GuardNoiseEndingOffDoesNotTurnInputOn) {
  Supla::InterruptAcToDcIo io;
  initialize(&io, 0);
  Supla::InputNoiseGuard::IgnoreForMs(100);

  InterruptAcToDcIoTestSupport::setGpioLevel(kGpio, 1);
  InterruptAcToDcIoTestSupport::triggerInterrupt(kGpio, 20);
  InterruptAcToDcIoTestSupport::setGpioLevel(kGpio, 0);
  io.onFastTimer();

  time.advance(100);
  io.onFastTimer();
  time.advance(kMinOffTimeoutMs + 1);
  io.onFastTimer();

  EXPECT_EQ(0, io.customDigitalRead(0, kGpio));
}

TEST_F(InterruptAcToDcIoFixture, AcDetectionStillWorksAfterGuard) {
  Supla::InterruptAcToDcIo io;
  initialize(&io, 0);
  Supla::InputNoiseGuard::IgnoreForMs(100);

  InterruptAcToDcIoTestSupport::triggerInterrupt(kGpio, 20);
  io.onFastTimer();
  time.advance(100);
  io.onFastTimer();

  InterruptAcToDcIoTestSupport::setGpioLevel(kGpio, 1);
  triggerAcSample(&io);
  time.advance(10);
  triggerAcSample(&io);
  time.advance(10);
  triggerAcSample(&io);
  time.advance(10);
  triggerAcSample(&io);
  time.advance(10);
  triggerAcSample(&io);
  time.advance(10);
  triggerAcSample(&io);

  EXPECT_EQ(1, io.customDigitalRead(0, kGpio));

  InterruptAcToDcIoTestSupport::setGpioLevel(kGpio, 0);
  time.advance(kMinOffTimeoutMs + 1);
  io.onFastTimer();
  EXPECT_EQ(0, io.customDigitalRead(0, kGpio));
}

TEST_F(InterruptAcToDcIoFixture, AcDetectionAcceptsExactQuietBoundary) {
  Supla::InterruptAcToDcIo io;
  initialize(&io, 0);
  InterruptAcToDcIoTestSupport::setGpioLevel(kGpio, 1);

  for (int i = 0; i < 10; i++) {
    InterruptAcToDcIoTestSupport::triggerInterrupt(kGpio);
    io.onFastTimer();
    time.advance(5);
  }
  EXPECT_EQ(0, io.customDigitalRead(0, kGpio));

  InterruptAcToDcIoTestSupport::triggerInterrupt(kGpio);
  io.onFastTimer();
  EXPECT_EQ(1, io.customDigitalRead(0, kGpio));
}

TEST_F(InterruptAcToDcIoFixture, AcDetectionAcceptsLowEdgeCountActivity) {
  Supla::InterruptAcToDcIo io;
  initialize(&io, 0);
  InterruptAcToDcIoTestSupport::setGpioLevel(kGpio, 1);

  for (int i = 0; i < 6; i++) {
    InterruptAcToDcIoTestSupport::triggerInterrupt(kGpio);
    io.onFastTimer();
    time.advance(10);
  }
  EXPECT_EQ(1, io.customDigitalRead(0, kGpio));
}

TEST_F(InterruptAcToDcIoFixture, AcDetectionAcceptsObservedSparseEdgeSequence) {
  Supla::InterruptAcToDcIo io;
  initialize(&io, 0);
  InterruptAcToDcIoTestSupport::setGpioLevel(kGpio, 1);

  InterruptAcToDcIoTestSupport::triggerInterrupt(kGpio, 2);
  io.onFastTimer();
  time.advance(2);
  InterruptAcToDcIoTestSupport::triggerInterrupt(kGpio);
  io.onFastTimer();
  time.advance(2);
  InterruptAcToDcIoTestSupport::triggerInterrupt(kGpio);
  io.onFastTimer();

  for (int i = 0; i < 5; i++) {
    time.advance(10);
    InterruptAcToDcIoTestSupport::triggerInterrupt(kGpio);
    io.onFastTimer();
  }

  EXPECT_EQ(1, io.customDigitalRead(0, kGpio));
}

TEST_F(InterruptAcToDcIoFixture, AcDetectionRejectsShortLowEdgeBurst) {
  Supla::InterruptAcToDcIo io;
  initialize(&io, 0);
  InterruptAcToDcIoTestSupport::setGpioLevel(kGpio, 1);

  for (int i = 0; i < 4; i++) {
    InterruptAcToDcIoTestSupport::triggerInterrupt(kGpio);
    io.onFastTimer();
    time.advance(10);
  }

  EXPECT_EQ(0, io.customDigitalRead(0, kGpio));
}

TEST_F(InterruptAcToDcIoFixture, AcDetectionRejectsIrregularActivity) {
  Supla::InterruptAcToDcIo io;
  initialize(&io, 0);
  InterruptAcToDcIoTestSupport::setGpioLevel(kGpio, 1);

  for (int i = 0; i < 3; i++) {
    InterruptAcToDcIoTestSupport::triggerInterrupt(kGpio);
    io.onFastTimer();
    time.advance(10);
  }

  time.advance(21);
  InterruptAcToDcIoTestSupport::triggerInterrupt(kGpio);
  io.onFastTimer();
  time.advance(10);
  InterruptAcToDcIoTestSupport::triggerInterrupt(kGpio);
  io.onFastTimer();
  time.advance(10);
  InterruptAcToDcIoTestSupport::triggerInterrupt(kGpio);
  io.onFastTimer();

  EXPECT_EQ(0, io.customDigitalRead(0, kGpio));
}
