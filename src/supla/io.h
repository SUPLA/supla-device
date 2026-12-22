// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef SRC_SUPLA_IO_H_
#define SRC_SUPLA_IO_H_

#include <stdint.h>

#include "definitions.h"
#include "io/io_pin.h"

namespace Supla {
// This class can be used to override digitalRead and digitalWrite methods.
// If you want to add custom behavior i.e. during read/write from some
// digital pin, you can inherit from Supla::Io::Base class, implement your
// own customDigitalRead and customDigitalWrite methods and create instance
// of this class. It will automatically register and SuplaDevice will use it.
//
// Example use: implement some additional logic, when relay state is
// changed.
namespace Io {

class Base {
 public:
  Base();
  virtual ~Base();
  virtual bool isReady() const;

  virtual void customPrepareOutput(int channelNumber, uint8_t pin, uint8_t val);
  virtual void customPinMode(int channelNumber, uint8_t pin, uint8_t mode);
  virtual int customDigitalRead(int channelNumber, uint8_t pin);
  virtual unsigned int customPulseIn(int channelNumber,
                                     uint8_t pin,
                                     uint8_t value,
                                     uint64_t timeoutMicro);
  virtual void customDigitalWrite(int channelNumber, uint8_t pin, uint8_t val);
  virtual void customAnalogWrite(int channelNumber, uint8_t pin, int val);
  virtual void customSetPwmResolutionBits(uint8_t pin,
                                          uint8_t resolutionBits);
  virtual void customConfigureAnalogOutput(int channelNumber,
                                           uint8_t pin,
                                           bool outputInvert = false);
  virtual void customSetPwmFrequency(uint16_t pwmFrequency);
  virtual uint8_t customDefaultPwmResolutionBits(uint8_t pin) const;
  virtual bool customCanSetPwmResolutionBits(uint8_t pin) const;
  virtual uint8_t customPwmResolutionBits(uint8_t pin) const;
  virtual uint32_t customPwmMaxValue(uint8_t pin) const;
  virtual uint16_t customPwmFrequency() const;
  virtual int customAnalogRead(int channelNumber, uint8_t pin);
  virtual void customAttachInterrupt(uint8_t pin, void (*func)(void), int mode);
  virtual void customDetachInterrupt(uint8_t pin);
  virtual uint8_t customPinToInterrupt(uint8_t pin);

 private:
  mutable uint8_t pwmResolutionBitsValue;
  mutable uint16_t pwmFrequencyHzValue;
};

void pinMode(uint8_t pin, uint8_t mode, Supla::Io::Base *io = nullptr);
int digitalRead(uint8_t pin, Supla::Io::Base *io = nullptr);
void digitalWrite(uint8_t pin,
                  uint8_t val,
                  Supla::Io::Base *io = nullptr);
void analogWrite(uint8_t pin,
                 int value,
                 Supla::Io::Base *io = nullptr);
int analogRead(uint8_t pin, Supla::Io::Base *io = nullptr);
unsigned int pulseIn(uint8_t pin,
                     uint8_t value,
                     uint64_t timeoutMicro,
                     Supla::Io::Base *io = nullptr);

void prepareOutput(int channelNumber,
                   uint8_t pin,
                   uint8_t val,
                   Supla::Io::Base *io = nullptr);
void pinMode(int channelNumber,
             uint8_t pin,
             uint8_t mode,
             Supla::Io::Base *io = nullptr);
int digitalRead(int channelNumber,
                uint8_t pin,
                Supla::Io::Base *io = nullptr);
void digitalWrite(int channelNumber,
                  uint8_t pin,
                  uint8_t val,
                  Supla::Io::Base *io = nullptr);
void analogWrite(int channelNumber,
                 uint8_t pin,
                 int value,
                 Supla::Io::Base *io = nullptr);
int analogRead(int channelNumber,
               uint8_t pin,
               Supla::Io::Base *io = nullptr);
unsigned int pulseIn(int channelNumber,
                     uint8_t pin,
                     uint8_t value,
                     uint64_t timeoutMicro,
                     Supla::Io::Base *io = nullptr);

void attachInterrupt(uint8_t pin,
                     void (*func)(void),
                     int mode,
                     Io::Base *io = nullptr);
void detachInterrupt(uint8_t pin, Io::Base *io = nullptr);
uint8_t pinToInterrupt(uint8_t pin, Io::Base *io = nullptr);

void setPwmFrequency(uint8_t pin,
                     uint16_t pwmFrequency,
                     Io::Base *io = nullptr);
void setPwmResolutionBits(uint8_t pin,
                          uint8_t resolutionBits,
                          Io::Base *io = nullptr);
uint8_t defaultPwmResolutionBits(uint8_t pin, Io::Base *io = nullptr);
bool canSetPwmResolutionBits(uint8_t pin, Io::Base *io = nullptr);
uint8_t pwmResolutionBits(uint8_t pin, Io::Base *io = nullptr);
uint32_t pwmMaxValue(uint8_t pin, Io::Base *io = nullptr);
uint8_t pwmResolutionBits(Io::Base *io = nullptr);
uint32_t pwmMaxValue(Io::Base *io = nullptr);
uint16_t pwmFrequency(Io::Base *io = nullptr);
}  // namespace Io
};  // namespace Supla

#endif  // SRC_SUPLA_IO_H_
