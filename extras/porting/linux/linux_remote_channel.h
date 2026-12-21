// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef EXTRAS_PORTING_LINUX_LINUX_REMOTE_CHANNEL_H_
#define EXTRAS_PORTING_LINUX_LINUX_REMOTE_CHANNEL_H_

#include <supla/channels/channel_handle.h>

#include <array>
#include <memory>
#include <optional>

#include <nlohmann/json_fwd.hpp>

#include "linux_yaml_config.h"

namespace Supla {

// One named read-only consumer. The SDK owns the live snapshot and its lease.
class LinuxRemoteChannel {
 public:
  explicit LinuxRemoteChannel(const LinuxRemoteConfig& config);
  void received(uint32_t now);
  void iterate(uint32_t now);
  nlohmann::json diagnostics();
  const LinuxRemoteConfig& config;

  // Separate export from reception. Outputs may perform synchronous I/O.
  void publish(ChannelAccessStatus access, const ChannelState& state,
               uint32_t now);

 private:
  struct Reading {
    ChannelAccessStatus access;
    uint32_t type;
    uint32_t function;
    uint32_t validity;
    bool available;
    std::array<uint8_t, 8> bytes = {};
    Reading(ChannelAccessStatus access, const ChannelState& state);
    bool operator==(const Reading& other) const;
  };
  nlohmann::json describe(const Reading& reading,
                          const ChannelState& state) const;
  std::unique_ptr<ChannelHandle> handle;
  std::optional<Reading> published;
  uint64_t snapshots = 0;
  uint32_t receivedMs = 0;
  uint32_t checkedMs = 0;
  uint32_t failedMs = 0;
  bool dirty = true;
  bool failed = false;
};

}  // namespace Supla
#endif  // EXTRAS_PORTING_LINUX_LINUX_REMOTE_CHANNEL_H_
