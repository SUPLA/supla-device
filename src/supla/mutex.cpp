// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "mutex.h"

#ifdef SUPLA_TEST
#include <mutex>  // NOLINT(build/c++11)

namespace {
class TestRecursiveMutex final : public Supla::Mutex {
 public:
  void lock() override { mutex.lock(); }
  void unlock() override { mutex.unlock(); }

 private:
  std::recursive_mutex mutex;
};
}  // namespace

Supla::Mutex *Supla::Mutex::CreateRecursive() {
  return new TestRecursiveMutex;
}
#elif !defined(ESP32) && !defined(SUPLA_DEVICE_ESP32)
Supla::Mutex *Supla::Mutex::CreateRecursive() {
  return Create();
}
#endif

#if defined(ARDUINO_ARCH_ESP8266) || defined(SUPLA_TEST) || \
    defined(SUPLA_FREERTOS) || defined(ARDUINO_ARCH_AVR)
// TODO(klew): implement mutex for Arduino targets on ESP
Supla::Mutex *Supla::Mutex::Create() {
  // put target specific stuff here
  return new Supla::Mutex;
}
#endif

Supla::Mutex::~Mutex() {
  unlock();
}

Supla::Mutex::Mutex() {
}


void Supla::Mutex::lock() {
}

void Supla::Mutex::unlock() {
}
