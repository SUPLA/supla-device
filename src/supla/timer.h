// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef SRC_SUPLA_TIMER_H_
#define SRC_SUPLA_TIMER_H_

class SuplaDeviceClass;

namespace Supla {
class Mutex;

void initTimers();

// Before device timer startup, construction subscribes by default. Later
// instances always start inactive. Start after full initialization and stop
// before destruction, from the owning task. Stop waits for callbacks to finish.
// Never call the timer control methods from a timer callback or while holding
// the timer mutex. They take the same lock as the dispatcher.
class Timer {
 public:
  explicit Timer(bool autoStart = true) noexcept;
  Timer(const Timer &) = delete;
  Timer &operator=(const Timer &) = delete;

  void startTimer();
  void stopTimer();
  bool isTimerActive() const;

 protected:
  ~Timer();

  // Normally every 10 ms.
  virtual void onTimer() = 0;

 private:
  friend class ::SuplaDeviceClass;
  friend class FastTimer;
  friend class ActionListLock;
  static Mutex *accessMutex;
  static Timer *firstTimer;
  Timer *nextTimer = this;  // Self when inactive, nullptr at the tail.
};

// Independent of Timer, with the same startup and lifetime rules.
class FastTimer {
 public:
  explicit FastTimer(bool autoStart = true) noexcept;
  FastTimer(const FastTimer &) = delete;
  FastTimer &operator=(const FastTimer &) = delete;

  void startFastTimer();
  void stopFastTimer();
  bool isFastTimerActive() const;

 protected:
  ~FastTimer();

  // Normally every 1 ms (0.5 ms on Arduino Mega).
  virtual void onFastTimer() = 0;

 private:
  friend class ::SuplaDeviceClass;
  static FastTimer *firstFastTimer;
  FastTimer *nextFastTimer = this;  // Self when inactive, nullptr at the tail.
};

}  // namespace Supla

#endif  // SRC_SUPLA_TIMER_H_
