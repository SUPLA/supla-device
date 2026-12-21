// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef SRC_SUPLA_SENSOR_MEASUREMENT_CONVERSION_H_
#define SRC_SUPLA_SENSOR_MEASUREMENT_CONVERSION_H_

#include <math.h>
#include <stdint.h>

namespace Supla {
namespace Sensor {

// INT16_MIN is reserved for an unavailable reading.
inline int16_t toHundredths(double value, double unavailable) {
  if (!isfinite(value) || value <= unavailable) return INT16_MIN;
  const double scaled = (round)(value * 100.0);
  if (scaled > INT16_MAX) return INT16_MAX;
  if (scaled <= INT16_MIN) return INT16_MIN + 1;
  return static_cast<int16_t>(scaled);
}

}  // namespace Sensor
}  // namespace Supla

#endif  // SRC_SUPLA_SENSOR_MEASUREMENT_CONVERSION_H_
