// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "thermometer_driver.h"

#include <supla/sensor/measurement_conversion.h>

using Supla::Sensor::ThermometerDriver;

ThermometerDriver::ThermometerDriver() {
}

int16_t ThermometerDriver::getTempInt16() {
  return toHundredths(getValue(), TEMPERATURE_NOT_AVAILABLE);
}
