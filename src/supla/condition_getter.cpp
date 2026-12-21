// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "condition_getter.h"

#include <supla/element.h>
#include <supla/channels/channel.h>

namespace Supla {

const TElectricityMeter_Measurement *ConditionGetter::getMeasurement(
      Supla::Element *element, _supla_int_t *measuredValues) {
  if (!element) {
    return nullptr;
  }

  auto emValue = element->getLocalMeterValue();
  if (!emValue) {
    auto channel = element->getChannel();
    if (!channel ||
        channel->getChannelType() != SUPLA_CHANNELTYPE_ELECTRICITY_METER) {
      return nullptr;
    }
    auto extValue = channel->getExtValue();
    if (!extValue ||
        extValue->type != EV_TYPE_ELECTRICITY_METER_MEASUREMENT_V3) {
      return nullptr;
    }
    emValue = reinterpret_cast<const TElectricityMeter_ExtendedValue_V3 *>(
        extValue->value);
  }

  if (emValue->m_count < 1) {
    return nullptr;
  }

  *measuredValues = emValue->measured_values;
  return &(emValue->m[0]);
}

class VoltageGetter : public ConditionGetter {
 public:
  explicit VoltageGetter(int8_t phase) : phase(phase) {}

  double getValue(Supla::Element *element, bool *isValid) override {
    *isValid = false;
    if (phase < 0 || phase >= 3 /* MAX_PHASES */) {
      return 0;
    }

    _supla_int_t measuredValues = 0;
    if (auto measurement = getMeasurement(element, &measuredValues)) {
      if (measuredValues & EM_VAR_VOLTAGE) {
        *isValid = true;
        return measurement->voltage[phase] / 100.0;
      }
    }

    return 0;
  }

 protected:
  int8_t phase = 0;
};

class CurrentGetter : public ConditionGetter {
 public:
  explicit CurrentGetter(int8_t phase) : phase(phase) {
  }

  double getValue(Supla::Element *element, bool *isValid) override {
    *isValid = false;
    if (phase < 0 || phase >= 3 /* MAX_PHASES */) {
      return 0;
    }

    _supla_int_t measuredValues = 0;
    if (auto measurement = getMeasurement(element, &measuredValues)) {
      if (measuredValues & EM_VAR_CURRENT) {
        *isValid = true;
        return measurement->current[phase] / 1000.0;
      }
      if (measuredValues & EM_VAR_CURRENT_OVER_65A) {
        *isValid = true;
        return measurement->current[phase] / 100.0;
      }
    }

    return 0;
  }

 protected:
  int8_t phase = 0;
};

class TotalCurrentGetter : public ConditionGetter {
 public:
  double getValue(Supla::Element *element, bool *isValid) override {
    *isValid = false;

    _supla_int_t measuredValues = 0;
    if (auto measurement = getMeasurement(element, &measuredValues)) {
      double totalCurrent =
        (measurement->current[0] + measurement->current[1] +
         measurement->current[2]);
      if (measuredValues & EM_VAR_CURRENT) {
        *isValid = true;
        return totalCurrent / 1000.0;
      }
      if (measuredValues & EM_VAR_CURRENT_OVER_65A) {
        *isValid = true;
        return totalCurrent / 100.0;
      }
    }

    return 0;
  }
};

class PowerActiveWGetter : public ConditionGetter {
 public:
  explicit PowerActiveWGetter(int8_t phase) : phase(phase) {}

  double getValue(Supla::Element *element, bool *isValid) override {
    *isValid = false;
    if (phase < 0 || phase >= 3 /* MAX_PHASES */) {
      return 0;
    }

    _supla_int_t measuredValues = 0;
    if (auto measurement = getMeasurement(element, &measuredValues)) {
      if (measuredValues & EM_VAR_POWER_ACTIVE) {
        *isValid = true;
        return measurement->power_active[phase] / 100000.0;
      } else if (measuredValues & EM_VAR_POWER_ACTIVE_KW) {
        *isValid = true;
        return measurement->power_active[phase] / 100.0;
      }
    }
    return 0;
  }

 protected:
  int8_t phase = 0;
};

class TotalPowerActiveWGetter : public ConditionGetter {
 public:
  double getValue(Supla::Element *element, bool *isValid) override {
    *isValid = false;

    _supla_int_t measuredValues = 0;
    if (auto measurement = getMeasurement(element, &measuredValues)) {
      double totalPower =
        measurement->power_active[0] + measurement->power_active[1] +
        measurement->power_active[2];
      if (measuredValues & EM_VAR_POWER_ACTIVE) {
        *isValid = true;
        return totalPower / 100000.0;
      } else if (measuredValues & EM_VAR_POWER_ACTIVE_KW) {
        *isValid = true;
        return totalPower / 100.0;
      }
    }

    return 0;
  }
};

class PowerApparentVAGetter : public ConditionGetter {
 public:
  explicit PowerApparentVAGetter(int8_t phase) : phase(phase) {}

  double getValue(Supla::Element *element, bool *isValid) override {
    *isValid = false;
    if (phase < 0 || phase >= 3 /* MAX_PHASES */) {
      return 0;
    }

    _supla_int_t measuredValues = 0;
    if (auto measurement = getMeasurement(element, &measuredValues)) {
      if (measuredValues & EM_VAR_POWER_APPARENT) {
        *isValid = true;
        return measurement->power_apparent[phase] / 100000.0;
      } else if (measuredValues & EM_VAR_POWER_APPARENT_KVA) {
        *isValid = true;
        return measurement->power_apparent[phase] / 100.0;
      }
    }

    return 0;
  }

 protected:
  int8_t phase = 0;
};

class TotalPowerApparentVAGetter : public ConditionGetter {
 public:
  double getValue(Supla::Element *element, bool *isValid) override {
    *isValid = false;

    _supla_int_t measuredValues = 0;
    if (auto measurement = getMeasurement(element, &measuredValues)) {
      double totalPower =
        measurement->power_apparent[0] + measurement->power_apparent[1] +
        measurement->power_apparent[2];
      if (measuredValues & EM_VAR_POWER_APPARENT) {
        *isValid = true;
        return totalPower / 100000.0;
      } else if (measuredValues & EM_VAR_POWER_APPARENT_KVA) {
        *isValid = true;
        return totalPower / 100.0;
      }
    }

    return 0;
  }
};

class PowerReactiveVarGetter : public ConditionGetter {
 public:
  explicit PowerReactiveVarGetter(int8_t phase) : phase(phase) {}

  double getValue(Supla::Element *element, bool *isValid) override {
    *isValid = false;
    if (phase < 0 || phase >= 3 /* MAX_PHASES */) {
      return 0;
    }

    _supla_int_t measuredValues = 0;
    if (auto measurement = getMeasurement(element, &measuredValues)) {
      if (measuredValues & EM_VAR_POWER_REACTIVE) {
        *isValid = true;
        return measurement->power_reactive[phase] / 100000.0;
      } else if (measuredValues & EM_VAR_POWER_REACTIVE_KVAR) {
        *isValid = true;
        return measurement->power_reactive[phase] / 100.0;
      }
    }
    return 0;
  }

 protected:
  int8_t phase = 0;
};

class TotalPowerReactiveVarGetter : public ConditionGetter {
 public:
  double getValue(Supla::Element *element, bool *isValid) override {
    *isValid = false;

    _supla_int_t measuredValues = 0;
    if (auto measurement = getMeasurement(element, &measuredValues)) {
      double totalPower =
        measurement->power_reactive[0] + measurement->power_reactive[1] +
        measurement->power_reactive[2];
      if (measuredValues & EM_VAR_POWER_REACTIVE) {
        *isValid = true;
        return totalPower / 100000.0;
      } else if (measuredValues & EM_VAR_POWER_REACTIVE_KVAR) {
        *isValid = true;
        return totalPower / 100.0;
      }
    }

    return 0;
  }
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

};  // namespace Supla

Supla::ConditionGetter *EmVoltage(int8_t phase) {
  return new Supla::VoltageGetter(phase);
}

Supla::ConditionGetter *EmCurrent(int8_t phase) {
  return new Supla::CurrentGetter(phase);
}

Supla::ConditionGetter *EmTotalCurrent() {
  return new Supla::TotalCurrentGetter();
}

Supla::ConditionGetter *EmPowerActiveW(int8_t phase) {
  return new Supla::PowerActiveWGetter(phase);
}

Supla::ConditionGetter *EmTotalPowerActiveW() {
  return new Supla::TotalPowerActiveWGetter();
}

Supla::ConditionGetter *EmPowerApparentVA(int8_t phase) {
  return new Supla::PowerApparentVAGetter(phase);
}

Supla::ConditionGetter *EmTotalPowerApparentVA() {
  return new Supla::TotalPowerApparentVAGetter();
}

Supla::ConditionGetter *EmPowerReactiveVar(int8_t phase) {
  return new Supla::PowerReactiveVarGetter(phase);
}

Supla::ConditionGetter *EmTotalPowerReactiveVar() {
  return new Supla::TotalPowerReactiveVarGetter();
}

Supla::ConditionGetter *CountdownTimerRemainingSec() {
  return new Supla::CountdownTimerRemainingSecGetter();
}
