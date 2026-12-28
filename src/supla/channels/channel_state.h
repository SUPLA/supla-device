// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef SRC_SUPLA_CHANNELS_CHANNEL_STATE_H_
#define SRC_SUPLA_CHANNELS_CHANNEL_STATE_H_

#include <stdint.h>
#include <supla-common/proto.h>

namespace Supla {
class Channel;
namespace Device { class RemoteChannelManager; }

enum class ChannelCapability : uint8_t {
  Temperature, BinaryState, FloodDetection, ContainerLevel, HvacMaster,
  HvacDemand, Humidity, Relay, Shutter, Counter, Rgbw, Valve, Container
};

// One side-effect-free, Source-owned materialization boundary.
bool buildChannelSnapshot(const Channel *channel,
                          TDS_SuplaDeviceChannel_E *output);

// A borrowed read-only view. Never registers a Channel or owns its lifecycle.
class ChannelState {
 public:
  explicit ChannelState(const Channel *local = nullptr) : local_(local) {}
  ChannelState(const TDS_SuplaDeviceChannel_E *snapshot, bool usable,
               uint32_t receivedMs = 0, const uint32_t *generation = nullptr)
      : snapshot_(snapshot), usable_(usable), receivedMs_(receivedMs)
#ifndef ARDUINO_ARCH_AVR
        , generation_(generation), expectedGeneration_(generation ? *generation
                                                                 : 0)
#endif
  {
#ifdef ARDUINO_ARCH_AVR
    (void)generation;
#endif
  }
#ifndef ARDUINO_ARCH_AVR
  // Dynamic slots use the manager's stable lifetime, never a pointer into a
  // freed cache node. The manager must outlive this borrowed view.
  ChannelState(const TDS_SuplaDeviceChannel_E *snapshot, bool usable,
               uint32_t receivedMs,
               const Device::RemoteChannelManager *manager, uint32_t generation)
      : snapshot_(snapshot), usable_(usable), managerGuard_(true),
        receivedMs_(receivedMs), manager_(manager),
        expectedGeneration_(generation) {}
#endif
  // OTA preserves the last reading. Remote freshness is checked separately.
  static bool allowsReading(uint8_t offlineFlag) {
    return offlineFlag == SUPLA_CHANNEL_OFFLINE_FLAG_ONLINE ||
           offlineFlag == SUPLA_CHANNEL_OFFLINE_FLAG_FIRMWARE_UPDATE_ONGOING;
  }
  bool isFirmwareUpdateOngoing() const;
  bool available() const;
  bool availableFor(ChannelCapability capability) const;
  // Floating-point reads return NaN if unavailable, invalid or unsupported.
  double temperature() const;
  double humidity() const;
  double numeric(bool secondary = false) const;
  // False leaves result untouched (unavailable or unsupported). A supported
  // measurement with an invalid sample returns true and writes NaN.
  bool readNumeric(double *result, bool secondary = false) const;

  // Typed reads return success and leave the output untouched on failure.
  bool binary(bool *result) const;
  bool relay(bool *result) const;
  struct Shutter {
    int8_t position;  // 0..100 % closed, -1 during calibration
    int8_t tilt;      // 0..100 %, -1 if unused or calibrating
  };
  bool shutter(Shutter *result) const;
  struct Valve {
    uint8_t openPercent;  // 0..100 % open, also for an on/off valve
    uint8_t flags;        // SUPLA_VALVE_FLAG_*
  };
  bool valve(Valve *result) const;
  struct Container {
    int8_t level;    // 0..100 % full, -1 if unknown
    uint16_t flags;  // CONTAINER_FLAG_*
  };
  bool container(Container *result) const;
  bool counter(uint64_t *result) const;
  bool hvac(THVACValue *result) const;
  bool hvacDemand(bool *result) const;
  bool rgbw(TRGBW_Value *result) const;

  uint32_t receivedMs() const { return receivedMs_; }
  uint32_t type() const;
  uint32_t function() const;
  uint32_t validityTimeSec() const;
  // Copy the eight effective bytes, including any invalid-reading sentinel.
  bool value(uint8_t output[SUPLA_CHANNELVALUE_SIZE]) const;

 private:
  // Only after checking availability (including remote generation).
  const void *data() const;
  bool readable() const;
  const Channel *local_ = nullptr;
  const TDS_SuplaDeviceChannel_E *snapshot_ = nullptr;
  bool usable_ = false;
#ifndef ARDUINO_ARCH_AVR
  bool managerGuard_ = false;
#endif
  uint32_t receivedMs_ = 0;
#ifndef ARDUINO_ARCH_AVR
  union {
    const uint32_t *generation_ = nullptr;
    const Device::RemoteChannelManager *manager_;
  };
  uint32_t expectedGeneration_ = 0;
#endif
  bool current() const;
};
class ChannelStateProvider {
 public:
  virtual ~ChannelStateProvider() = default;
  virtual ChannelState state() = 0;
  virtual Channel *localChannel() = 0;
};
}  // namespace Supla
#endif  // SRC_SUPLA_CHANNELS_CHANNEL_STATE_H_
