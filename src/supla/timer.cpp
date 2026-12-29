// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include <SuplaDevice.h>

#include <supla/auto_lock.h>
#include <supla/log_wrapper.h>

#include "timer.h"

#ifdef ARDUINO
#include <Arduino.h>
#ifdef ARDUINO_ARCH_AVR
#include <avr/interrupt.h>
#endif

#ifdef ARDUINO_ARCH_ESP32
#include <Ticker.h>
#endif

#ifdef ARDUINO_ARCH_ESP8266
#include <os_type.h>
#endif

#elif defined(ESP_PLATFORM)
#include <esp_timer.h>
#elif defined(SUPLA_LINUX)
#include <linux_timers.h>
#endif

namespace {
// On AVR callbacks run in ISRs and the SDK mutex is a no-op.
#ifdef ARDUINO_ARCH_AVR
class TimerLock {
 public:
  explicit TimerLock(Supla::Mutex *) : savedStatus(SREG) {
    cli();
  }
  ~TimerLock() {
    SREG = savedStatus;
  }

 private:
  uint8_t savedStatus;
};
#else
using TimerLock = Supla::AutoLock;
#endif

#if defined(ARDUINO_ARCH_ESP8266)
ETSTimer supla_esp_timer;
ETSTimer supla_esp_fastTimer;

void esp_timer_cb(void *timer_arg) {
  (void)(timer_arg);
  SuplaDevice.onTimer();
}

void esp_fastTimer_cb(void *timer_arg) {
  (void)(timer_arg);
  SuplaDevice.onFastTimer();
}
#elif defined(ARDUINO_ARCH_ESP32)
Ticker supla_esp_timer;
Ticker supla_esp_fastTimer;

void esp_timer_cb() {
  SuplaDevice.onTimer();
}

void esp_fastTimer_cb() {
  SuplaDevice.onFastTimer();
}
#elif defined(ARDUINO_ARCH_AVR)
ISR(TIMER1_COMPA_vect) {
  SuplaDevice.onTimer();
}
ISR(TIMER2_COMPA_vect) {
  SuplaDevice.onFastTimer();
}
#elif defined(ESP_PLATFORM)
// TimerHandle_t slowerTimer;
// TimerHandle_t fasterTimer;

void slowerTimerCb(void*) {
  SuplaDevice.onTimer();
}

void fasterTimerCb(void*) {
  SuplaDevice.onFastTimer();
}
#endif
};  // namespace

namespace Supla {
// Set immediately before platform timers start. Static constructors must
// not depend on the initialization order of the global SuplaDevice.
Mutex *Timer::accessMutex = nullptr;
Timer *Timer::firstTimer = nullptr;

Timer::Timer(bool autoStart) noexcept {
  if (autoStart && !Timer::accessMutex) {
    startTimer();
  }
}

Timer::~Timer() {
  if (nextTimer != this) {
    stopTimer();
    if (Timer::accessMutex) {
      SUPLA_LOG_WARNING("Timer destroyed without stopTimer()");
    }
  }
}

void Timer::startTimer() {
  TimerLock lock(Timer::accessMutex);
  if (nextTimer != this) {
    return;
  }
  auto **tail = &firstTimer;
  while (*tail) {
    tail = &(*tail)->nextTimer;
  }
  nextTimer = nullptr;
  *tail = this;
}

void Timer::stopTimer() {
  TimerLock lock(Timer::accessMutex);
  if (nextTimer == this) {
    return;
  }
  auto **link = &firstTimer;
  while (*link != this) {
    link = &(*link)->nextTimer;
  }
  *link = nextTimer;
  nextTimer = this;
}

bool Timer::isTimerActive() const {
  TimerLock lock(Timer::accessMutex);
  return nextTimer != this;
}

FastTimer *FastTimer::firstFastTimer = nullptr;

FastTimer::FastTimer(bool autoStart) noexcept {
  if (autoStart && !Timer::accessMutex) {
    startFastTimer();
  }
}

FastTimer::~FastTimer() {
  if (nextFastTimer != this) {
    stopFastTimer();
    if (Timer::accessMutex) {
      SUPLA_LOG_WARNING("FastTimer destroyed without stopFastTimer()");
    }
  }
}

void FastTimer::startFastTimer() {
  TimerLock lock(Timer::accessMutex);
  if (nextFastTimer != this) {
    return;
  }
  auto **tail = &firstFastTimer;
  while (*tail) {
    tail = &(*tail)->nextFastTimer;
  }
  nextFastTimer = nullptr;
  *tail = this;
}

void FastTimer::stopFastTimer() {
  TimerLock lock(Timer::accessMutex);
  if (nextFastTimer == this) {
    return;
  }
  auto **link = &firstFastTimer;
  while (*link != this) {
    link = &(*link)->nextFastTimer;
  }
  *link = nextFastTimer;
  nextFastTimer = this;
}

bool FastTimer::isFastTimerActive() const {
  TimerLock lock(Timer::accessMutex);
  return nextFastTimer != this;
}

void initTimers() {
#if defined(ARDUINO_ARCH_ESP8266)

  os_timer_disarm(&supla_esp_timer);
  os_timer_setfn(&supla_esp_timer,
      reinterpret_cast<os_timer_func_t *>(esp_timer_cb),
      NULL);
  os_timer_arm(&supla_esp_timer, 10, 1);

  os_timer_disarm(&supla_esp_fastTimer);
  os_timer_setfn(&supla_esp_fastTimer,
      reinterpret_cast<os_timer_func_t *>(esp_fastTimer_cb),
      NULL);
  os_timer_arm(&supla_esp_fastTimer, 1, 1);

#elif defined(ARDUINO_ARCH_ESP32)
  supla_esp_timer.attach_ms(10, esp_timer_cb);
  supla_esp_fastTimer.attach_ms(1, esp_fastTimer_cb);
#elif defined(ARDUINO_ARCH_AVR)
  // Timer 1 for interrupt frequency 100 Hz (10 ms)
  TCCR1A = 0;  // set entire TCCR1A register to 0
  TCCR1B = 0;  // same for TCCR1B
  TCNT1 = 0;   // initialize counter value to 0
  // set compare match register for 1hz increments
  OCR1A = 155;  // (16*10^6) / (100*1024) - 1 (must be <65536) == 155.25
  // turn on CTC mode
  TCCR1B |= (1 << WGM12);
  // Set CS12 and CS10 bits for 1024 prescaler
  TCCR1B |= (1 << CS12) | (1 << CS10);
  // enable timer compare interrupt
  TIMSK1 |= (1 << OCIE1A);
  sei();  // enable interrupts

  // TIMER 2 for interrupt frequency 2000 Hz (0.5 ms)
  cli();       // stop interrupts
  TCCR2A = 0;  // set entire TCCR2A register to 0
  TCCR2B = 0;  // same for TCCR2B
  TCNT2 = 0;   // initialize counter value to 0
  // set compare match register for 2000 Hz increments
  OCR2A = 249;  // = 16000000 / (32 * 2000) - 1 (must be <256)
  // turn on CTC mode
  TCCR2B |= (1 << WGM21);
  // Set CS22, CS21 and CS20 bits for 32 prescaler
  TCCR2B |= (0 << CS22) | (1 << CS21) | (1 << CS20);
  // enable timer compare interrupt
  TIMSK2 |= (1 << OCIE2A);
  sei();  // allow interrupts
#elif defined(ESP_PLATFORM)
  // ESP-IDF (non Arduino)

  const esp_timer_create_args_t timerArgsSlow = {
      .callback = &slowerTimerCb,
      .arg = NULL,
      .dispatch_method = ESP_TIMER_TASK,
      .name = "SuplaSlowerTm",
      .skip_unhandled_events = true};

  esp_timer_handle_t slowTimer;
  ESP_ERROR_CHECK(esp_timer_create(&timerArgsSlow, &slowTimer));
  ESP_ERROR_CHECK(esp_timer_start_periodic(slowTimer, 10000));

  const esp_timer_create_args_t timerArgsFast = {
      .callback = &fasterTimerCb,
      .arg = NULL,
      .dispatch_method = ESP_TIMER_TASK,
      .name = "SuplaFasterTm",
      .skip_unhandled_events = true};

  esp_timer_handle_t fastTimer;
  ESP_ERROR_CHECK(esp_timer_create(&timerArgsFast, &fastTimer));
  ESP_ERROR_CHECK(esp_timer_start_periodic(fastTimer, 1000));

#elif defined(SUPLA_LINUX)
  Supla::Linux::Timers::init();
#elif defined(SUPLA_FREERTOS)
  SUPLA_LOG_ERROR("Timers initialication: TODO");
#elif defined(SUPLA_TEST)
  // skip
#else
#error Please implement timers
#endif
}

};  // namespace Supla
