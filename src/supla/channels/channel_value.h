// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef SRC_SUPLA_CHANNELS_CHANNEL_VALUE_H_
#define SRC_SUPLA_CHANNELS_CHANNEL_VALUE_H_

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <supla-common/proto.h>
#include <supla/tools.h>

namespace Supla {

#if __SIZEOF_DOUBLE__ == 4
static_assert(sizeof(double) == 4, "Expected a four-byte double");
#else
static_assert(sizeof(double) == 8, "Expected an eight-byte double");
#endif

// The same unaligned eight bytes occur in Channel, snapshots and event
// baselines. This view only knows the wire layout. ChannelState checks
// availability, type and function before interpreting a reading.
class ChannelValue {
 public:
  explicit ChannelValue(const void *data)
      : data_(static_cast<const uint8_t *>(data)) {}

  static void putDouble(void *data, double value) {
#if __SIZEOF_DOUBLE__ == 4
    float2DoublePacked(value, static_cast<uint8_t *>(data));
#else
    memcpy(data, &value, sizeof(value));
#endif
  }

  double asDouble() const {
#if __SIZEOF_DOUBLE__ == 4
    return doublePacked2float(data_);
#else
    return load<double>();
#endif
  }

  int32_t asInt32() const { return load<int32_t>(); }
  uint64_t asUInt64() const { return load<uint64_t>(); }
  bool asBool() const { return data_[0] != 0; }
  double first() const { return asInt32() / 1000.0; }
  int32_t secondMilli() const { return load<int32_t>(sizeof(int32_t)); }
  double second() const { return secondMilli() / 1000.0; }

  static bool hvacOn(const THVACValue &value) {
    return value.IsOn == 1 || value.IsOn > 2;
  }

  int8_t fillLevel() const {
    return data_[0] > 0 && data_[0] <= 101 ? data_[0] - 1 : -1;
  }

  uint16_t containerFlags() const {
    return load<uint16_t>(offsetof(TContainerChannel_Value, flags));
  }

  int8_t valveOpenPercent(uint32_t type) const {
    const auto closed = data_[offsetof(TValve_Value, closed)];
    if (type == SUPLA_CHANNELTYPE_VALVE_OPENCLOSE) return closed ? 0 : 100;
    if (type == SUPLA_CHANNELTYPE_VALVE_PERCENTAGE && closed <= 100) {
      return 100 - closed;
    }
    return -1;
  }
  uint8_t valveFlags() const { return data_[offsetof(TValve_Value, flags)]; }

  uint8_t brightness() const {
    return data_[offsetof(TRGBW_Value, brightness)];
  }
  uint8_t colorBrightness() const {
    return data_[offsetof(TRGBW_Value, colorBrightness)];
  }
  // Components are contiguous B, G, R in the protocol.
  uint8_t color(uint8_t index) const {
    return data_[offsetof(TRGBW_Value, B) + index];
  }
  uint8_t blue() const { return color(0); }
  uint8_t green() const { return color(1); }
  uint8_t red() const { return color(2); }
  uint8_t whiteTemperature() const {
    return data_[offsetof(TRGBW_Value, whiteTemperature)];
  }

 private:
  template <typename T>
  T load(uint8_t offset = 0) const {
    T result;
    memcpy(&result, data_ + offset, sizeof(result));
    return result;
  }

  const uint8_t *data_;
};

}  // namespace Supla

#endif  // SRC_SUPLA_CHANNELS_CHANNEL_VALUE_H_
