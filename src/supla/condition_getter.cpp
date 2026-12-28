// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "condition_getter.h"

#include <math.h>
#include <supla/element.h>
#include <supla/sensor/electricity_meter.h>

namespace {
using Supla::ConditionGetter;
using Supla::Element;
using Supla::Sensor::ElectricityMeter;
using ReadMeasurement = double (*)(const TElectricityMeter_ExtendedValue_V3 &,
                                   int, bool);

// Bind the requested quantity at compile time. Linking a current condition
// does not require the voltage or power readers.
template <ReadMeasurement read>
class MeterGetter : public ConditionGetter {
 public:
  explicit MeterGetter(int8_t phase, bool total = false)
      : phase(phase), total(total) {}

  double getValue(Element *element, bool *isValid) override {
    auto meter = ElectricityMeter::measurementFor(element);
    const double value = meter ? read(*meter, phase, total) : NAN;
    *isValid = isfinite(value);
    return *isValid ? value : 0;
  }

 private:
  int8_t phase;
  bool total;
};

class CountdownTimerRemainingSecGetter : public ConditionGetter {
 public:
  double getValue(Supla::Element *element, bool *isValid) override {
    *isValid = false;
    uint32_t remainingSec = 0;
    if (element && element->getRemainingCountdownTimerSec(&remainingSec)) {
      *isValid = true;
      return remainingSec;
    }
    return 0;
  }
};

}  // namespace

Supla::ConditionGetter *EmVoltage(int8_t phase) {
  return new MeterGetter<ElectricityMeter::readVoltageV>(phase);
}

Supla::ConditionGetter *EmCurrent(int8_t phase) {
  return new MeterGetter<ElectricityMeter::readCurrentA>(phase);
}

Supla::ConditionGetter *EmTotalCurrent() {
  return new MeterGetter<ElectricityMeter::readCurrentA>(0, true);
}

Supla::ConditionGetter *EmPowerActiveW(int8_t phase) {
  return new MeterGetter<ElectricityMeter::readPowerActiveW>(phase);
}

Supla::ConditionGetter *EmTotalPowerActiveW() {
  return new MeterGetter<ElectricityMeter::readPowerActiveW>(0, true);
}

Supla::ConditionGetter *EmPowerApparentVA(int8_t phase) {
  return new MeterGetter<ElectricityMeter::readPowerApparentVA>(phase);
}

Supla::ConditionGetter *EmTotalPowerApparentVA() {
  return new MeterGetter<ElectricityMeter::readPowerApparentVA>(0, true);
}

Supla::ConditionGetter *EmPowerReactiveVar(int8_t phase) {
  return new MeterGetter<ElectricityMeter::readPowerReactiveVar>(phase);
}

Supla::ConditionGetter *EmTotalPowerReactiveVar() {
  return new MeterGetter<ElectricityMeter::readPowerReactiveVar>(0, true);
}

Supla::ConditionGetter *CountdownTimerRemainingSec() {
  return new CountdownTimerRemainingSecGetter();
}
