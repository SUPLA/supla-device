// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "server_stream.h"
#ifndef ARDUINO_ARCH_AVR
#include <supla/channels/server_stream_backend.h>
#include <supla/time.h>
#include <new>

namespace Supla {
namespace ServerStream {
namespace {
using Device::RemoteChannelManager;
// Keep declarations across stack startup and identity resets. Channel IDs
// are positive int32 values, leaving the high bit for deferred notification.
constexpr uint32_t kUpdated = 1U << 31;
uint32_t *ids = nullptr;
UpdateCallback callback = nullptr;
bool pending = false;

uint32_t *find(uint32_t id) {
  if (!ids || id > INT32_MAX) return nullptr;
  for (int i = 0; i < SUPLA_SERVER_STREAM_MAX_CHANNELS; ++i)
    if ((ids[i] & ~kUpdated) == id) return &ids[i];
  return nullptr;
}
}  // namespace

bool subscribe(uint32_t id) {
  if (!id || id > INT32_MAX) return false;
  if (find(id)) return true;
  if (!ids)
    ids = new (std::nothrow) uint32_t[SUPLA_SERVER_STREAM_MAX_CHANNELS]();
  auto slot = find(0);
  if (!slot) return false;
  *slot = id;
  if (auto manager = RemoteChannelManager::current())
    manager->setDirectStream(id, true);
  return true;
}
bool isSubscribed(uint32_t id) {
  return id && find(id);
}
void unsubscribe(uint32_t id) {
  auto slot = find(id);
  if (!slot || !id) return;
  *slot = 0;
  if (auto manager = RemoteChannelManager::current())
    manager->setDirectStream(id, false);
  for (int i = 0; i < SUPLA_SERVER_STREAM_MAX_CHANNELS; ++i)
    if (ids[i]) return;
  delete[] ids;
  ids = nullptr;
}
ChannelAccessStatus accessStatus(uint32_t id) {
  if (!isSubscribed(id)) return ChannelAccessStatus::INVALID;
  auto manager = RemoteChannelManager::current();
  if (!manager) return ChannelAccessStatus::IDENTITY_UNRESOLVED;
  if (!manager->supports(RemoteDelivery::ServerStream))
    return manager->streamAllocationPending()
        ? ChannelAccessStatus::RESOURCE_LIMIT
        : ChannelAccessStatus::IDENTITY_UNRESOLVED;
  return manager->status({id, RemoteDelivery::ServerStream},
                         SupLan::kPermissionRead);
}
ChannelState state(uint32_t id) {
  auto manager = RemoteChannelManager::current();
  return manager && isSubscribed(id)
      ? manager->state({id, RemoteDelivery::ServerStream}, millis())
      : ChannelState();
}
void onUpdate(UpdateCallback handler) {
  callback = handler;
}
namespace detail {
void reconcile(RemoteChannelManager *manager, bool enable) {
  if (!ids || manager != RemoteChannelManager::current()) return;
  for (int i = 0; i < SUPLA_SERVER_STREAM_MAX_CHANNELS; ++i)
    if (ids[i]) manager->setDirectStream(ids[i] & ~kUpdated, enable);
}
void notify(uint32_t id) {
  if (!callback) return;
  if (auto slot = find(id)) {
    *slot |= kUpdated;
    pending = true;
  }
}
void dispatch() {
  if (!pending) return;
  pending = false;
  // A callback may release even the last subscription.
  for (int i = 0; ids && i < SUPLA_SERVER_STREAM_MAX_CHANNELS; ++i) {
    if (!(ids[i] & kUpdated)) continue;
    ids[i] &= ~kUpdated;
    if (callback) callback(ids[i]);
  }
}
}  // namespace detail
}  // namespace ServerStream
}  // namespace Supla
#endif
