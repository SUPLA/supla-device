// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "linux_remote_channel.h"

#include <cmath>
#include <memory>

#include <nlohmann/json.hpp>

#include "linux_mqtt_client.h"

namespace Supla {

LinuxRemoteChannel::LinuxRemoteChannel(const LinuxRemoteConfig& config)
    : config(config) {
  if (config.key.delivery == RemoteDelivery::ServerStream)
    handle = std::make_unique<ServerRemoteChannel>(config.key.channelId);
  else
    handle = std::make_unique<RemoteChannel>(config.key.channelId, READ);
}

void LinuxRemoteChannel::received(uint32_t now) {
  ++snapshots;
  receivedMs = now;
  dirty = true;
}

LinuxRemoteChannel::Reading::Reading(ChannelAccessStatus status,
                                    const ChannelState& state) {
  access = status;
  type = state.type();
  function = state.function();
  validity = state.validityTimeSec();
  available = access == ChannelAccessStatus::AUTHORIZED && function &&
              state.value(bytes.data());
}

bool LinuxRemoteChannel::Reading::operator==(const Reading& other) const {
  return access == other.access && type == other.type &&
         function == other.function && validity == other.validity &&
         available == other.available && bytes == other.bytes;
}

nlohmann::json LinuxRemoteChannel::describe(const Reading& reading,
                                           const ChannelState& state) const {
  nlohmann::json result = {
      {"name", config.name}, {"channel_id", config.key.channelId},
      {"delivery", config.key.delivery == RemoteDelivery::ServerStream
                       ? "ServerStream" : "SupLanPeer"},
      {"access", channelAccessStatusName(reading.access)},
      {"available", reading.available}, {"type", reading.type},
      {"function", reading.function}, {"validity_sec", reading.validity},
      {"value", nullptr}, {"raw", nullptr}};
  if (reading.available) {
    result["raw"] = reading.bytes;
    bool binary;
    uint64_t counter;
    if (state.binary(&binary) || state.relay(&binary)) {
      result["value"] = binary;
    } else if (state.counter(&counter)) {
      result["value"] = counter;
    } else {
      const auto value = state.numeric();
      if (std::isfinite(value)) result["value"] = value;
    }
  }
  return result;
}

nlohmann::json LinuxRemoteChannel::diagnostics() {
  const auto access = handle->accessStatus();
  const auto state = handle->state();
  auto result = describe(Reading(access, state), state);
  result["snapshots"] = snapshots;
  result["received_ms"] = snapshots ? nlohmann::json(receivedMs)
                                    : nlohmann::json(nullptr);
  return result;
}

void LinuxRemoteChannel::iterate(uint32_t now) {
  // Admission, disconnects and D2D lease expiry can change without a packet.
  if (!dirty && now - checkedMs < 100) return;
  dirty = false;
  checkedMs = now;
  const auto access = handle->accessStatus();
  if (!config.output) return;
  if (config.mqtt) {
    const auto& client = LinuxMqttClient::getInstance();
    if (!client || !client->isConnected()) {
      published.reset();
      return;
    }
  }
  publish(access, handle->state(), now);
}

void LinuxRemoteChannel::publish(ChannelAccessStatus access,
                                 const ChannelState& state, uint32_t now) {
  if (!config.output || (failed && now - failedMs < 1000)) return;
  const Reading reading(access, state);
  if (!failed && published && *published == reading) return;
  failed = !config.output->putContent(describe(reading, state).dump());
  if (failed) {
    failedMs = now;
    return;
  }
  published = reading;
}

}  // namespace Supla
