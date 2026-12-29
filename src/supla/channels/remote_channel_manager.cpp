// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "remote_channel_manager.h"
#include <supla/channels/channel_reference.h>
#include <supla/suplan/suplan_server_identity.h>
#ifndef ARDUINO_ARCH_AVR
#include <supla/channels/channel_handle.h>
#include <supla/channels/server_stream.h>
#include <supla/protocol/protocol_layer.h>
#include <supla/time.h>
#include <string.h>
#include <inttypes.h>
#include <supla/log_wrapper.h>
#include <supla/element.h>
#include <supla/channels/channel.h>

namespace Supla {
const char *channelAccessStatusName(ChannelAccessStatus status) {
  switch (status) {
    case ChannelAccessStatus::INVALID: return "INVALID";
    case ChannelAccessStatus::IDENTITY_UNRESOLVED: return "IDENTITY_UNRESOLVED";
    case ChannelAccessStatus::LOCAL_CHANNEL: return "LOCAL_CHANNEL";
    case ChannelAccessStatus::RESOURCE_LIMIT: return "RESOURCE_LIMIT";
    case ChannelAccessStatus::PENDING_APPROVAL: return "PENDING_APPROVAL";
    case ChannelAccessStatus::REJECTED: return "REJECTED";
    case ChannelAccessStatus::PROVISIONING: return "PROVISIONING";
    case ChannelAccessStatus::AUTHORIZED: return "AUTHORIZED";
  }
  return "UNKNOWN";
}
namespace Device {
namespace {
const RemoteDelivery kDeliveries[] = {
  RemoteDelivery::SupLanPeer, RemoteDelivery::ServerStream
};
bool sameResource(const SupLan::ResourceId &a, const SupLan::ResourceId &b) {
  return a.type == b.type && a.id == b.id;
}
}  // namespace

RemoteChannelManager *RemoteChannelManager::current() {
  for (auto layer = Protocol::ProtocolLayer::first(); layer;
       layer = layer->next()) {
    if (auto resources = layer->remoteChannels()) return resources;
  }
  return nullptr;
}
RemoteChannelBackend *RemoteChannelManager::backend(RemoteDelivery mode) const {
  for (int i = 0; i < 2; ++i)
    if (kDeliveries[i] == mode) return backends_[i];
  return nullptr;
}
bool RemoteChannelManager::supports(RemoteDelivery mode) const {
  return backend(mode) != nullptr;
}
bool RemoteChannelManager::registerBackend(RemoteDelivery mode,
                                           RemoteChannelBackend *adapter) {
  if (!adapter || adapter->capacity() <= 0 ||
      adapter->consumerCapacity() <= 0) return false;
  for (int i = 0; i < 2; ++i)
    if (backends_[i] == adapter && kDeliveries[i] != mode) return false;
  for (int i = 0; i < 2; ++i) {
    if (kDeliveries[i] != mode) continue;
    if (backends_[i] && backends_[i] != adapter) return false;
    ChannelHandle::observationsChanged();
    backends_[i] = adapter;
    rebuildConsumerFilter();
    retryDeferredConsumers();
    return true;
  }
  return false;
}
void RemoteChannelManager::rebuildConsumerFilter() {
  memset(consumerFilter_, 0, sizeof(consumerFilter_));
  for (auto adapter : backends_) {
    if (!adapter) continue;
    for (int i = 0; i < adapter->consumerCapacity(); ++i) {
      const auto owner = adapter->intentAt(i).consumerId;
      if (owner) noteConsumer(owner);
    }
  }
}
void RemoteChannelManager::unregisterBackend(RemoteDelivery mode) {
  auto adapter = backend(mode);
  if (!adapter) return;
  for (int i = 0; i < adapter->consumerCapacity(); ++i) {
    const auto owner = adapter->intentAt(i).consumerId;
    if (owner) remove(owner);
  }
  for (int i = 0; i < 2; ++i)
    if (kDeliveries[i] == mode) backends_[i] = nullptr;
  adapter->detached();
  retryDeferredConsumers();
}
RemoteChannelResource *RemoteChannelManager::findResource(
    RemoteChannelKey key, uint16_t *slot) const {
  auto adapter = backend(key.delivery);
  if (!adapter || !key.channelId) return nullptr;
  const int capacity = adapter->capacity();
  // A Channel has at most one entry per backend; try the likely slots first.
  for (int probe = -1; probe <= 1; ++probe) {
    const int i = resourceHint_ + probe;
    if (i < 0 || i >= capacity) continue;
    auto &entry = adapter->resourceAt(i);
    if (entry.used() && entry.channelId == key.channelId) {
      resourceHint_ = static_cast<uint16_t>(i);
      if (slot) *slot = static_cast<uint16_t>(i);
      return &entry;
    }
  }
  for (int i = 0; i < capacity; ++i) {
    auto &entry = adapter->resourceAt(i);
    if (entry.used() && entry.channelId == key.channelId) {
      resourceHint_ = static_cast<uint16_t>(i);
      if (slot) *slot = static_cast<uint16_t>(i);
      return &entry;
    }
  }
  return nullptr;
}
void RemoteChannelManager::streamAllocationFailed() {
  streamFailureTick_ = static_cast<uint8_t>(millis() >> 8);
  streamRetryArmed_ = true;
}
RemoteChannelBackend *RemoteChannelManager::prepare(RemoteDelivery delivery) {
  auto adapter = backend(delivery);
  if (!adapter && delivery == RemoteDelivery::ServerStream && streamRetryArmed_)
    return nullptr;
  if (!adapter && access_ &&
      access_->prepareBackend(static_cast<uint8_t>(delivery), this))
    adapter = backend(delivery);
  return adapter;
}
RemoteChannelResource *RemoteChannelManager::acquire(
    RemoteChannelKey key, RemoteChannelBackend *adapter, uint16_t *slot) {
  if (auto resource = findResource(key, slot)) return resource;
  if (key.delivery == RemoteDelivery::ServerStream && streamRetryArmed_)
    return nullptr;
  for (int i = 0; i < adapter->capacity(); ++i) {
    if (adapter->resourceAt(i).used()) continue;
    if (nextGeneration_ == UINT32_MAX) return nullptr;
    if (!adapter->allocateResource(i)) {
      if (key.delivery == RemoteDelivery::ServerStream)
        streamAllocationFailed();
      return nullptr;
    }
    auto &resource = adapter->resourceAt(i);
    *slot = static_cast<uint16_t>(i);
    resource.generation = ++nextGeneration_;
    resource.channelId = key.channelId;
    return &resource;
  }
  // A full table can only admit new direct demand after a slot release.
  return nullptr;
}
void RemoteChannelManager::setDirectStream(uint32_t id, bool enabled) {
  const RemoteChannelKey key{id, RemoteDelivery::ServerStream};
  uint16_t slot = 0;
  if (!enabled) {
    auto resource = findResource(key, &slot);
    if (!resource || !resource->directStream) return;
    if (resource->hasSnapshot) ServerStream::detail::notify(id);
    resource->directStream = false;
    retryDeferredConsumers();
    reconcileSlot(key.delivery, slot);
    return;
  }
  const auto scope = acceptedReferenceIdentity();
  if (!id || id > INT32_MAX || (scope && scope->scopeFenced())) return;
  auto adapter = prepare(key.delivery);
  if (!adapter) return;
  auto resource = acquire(key, adapter, &slot);
  if (!resource || resource->directStream) return;
  resource->directStream = true;
  reconcileSlot(key.delivery, slot);
  // A handle may already own the snapshot. No new ENSURE follows in that case.
  if (resource->hasSnapshot && (resource->effective & SupLan::kPermissionRead))
    ServerStream::detail::notify(id);
}
void RemoteChannelManager::reconcileSlot(RemoteDelivery delivery, int slot) {
  auto adapter = backend(delivery);
  auto &resource = adapter->resourceAt(slot);
  const auto previous = resource.manualPermissions;
  demand(&resource, delivery);
  if (resource.permissions) {
    if (previous != resource.manualPermissions)
      resource.manualAttempted = false;
    adapter->reconcileResource(resource);
    return;
  }
  if (ensurePending_ &&
      ensureResource_ == RemoteChannelKey{resource.channelId, delivery}) {
    if (access_) access_->cancelEnsure();
    ensurePending_ = false;
    ensureNextMs_ = 0;
  }
  adapter->releaseResource(resource);
  adapter->clearResource(slot);
}
bool RemoteChannelManager::consume(const ConsumeIntent &intent,
                                   uint16_t *slotHint) {
  const auto scope = acceptedReferenceIdentity();
  if (scope && scope->scopeFenced()) return false;
  if (!intent.consumerId ||
      intent.resource.type != SupLan::kResourceTypeChannel ||
      !intent.resource.id || intent.resource.id > INT32_MAX ||
      !intent.permissions || (intent.permissions & ~7)) return false;
  if (intent.delivery == RemoteDelivery::ServerStream &&
      intent.permissions != SupLan::kPermissionRead) return false;
  auto adapter = prepare(intent.delivery);
  if (!adapter) return false;
  // Steady state: an owner re-asserts its unchanged intent on every pass. It
  // holds exactly one contribution, so no other backend needs a scan.
  auto &hint = slotHint ? *slotHint : consumerHint_;
  for (int probe = slotHint ? 0 : -1; probe <= 1; ++probe) {
    const int i = static_cast<int>(hint) + probe;
    if (i < 0 || i >= adapter->consumerCapacity()) continue;
    const auto entry = adapter->intentAt(i);
    if (entry.consumerId == intent.consumerId &&
        sameResource(entry.resource, intent.resource) &&
        entry.permissions == intent.permissions &&
        entry.approvalEligible == intent.approvalEligible) {
      hint = static_cast<uint16_t>(i);
      return true;
    }
  }
  // The owner token denotes exactly one contribution, including its mode.
  for (auto other : backends_) {
    if (!other || other == adapter) continue;
    for (int i = 0; i < other->consumerCapacity(); ++i)
      if (other->intentAt(i).consumerId == intent.consumerId) {
        remove(intent.consumerId);
        break;
      }
  }
  int slot = -1;
  for (int i = 0; i < adapter->consumerCapacity(); ++i) {
    const auto entry = adapter->intentAt(i);
    if (entry.consumerId == intent.consumerId) {
      hint = static_cast<uint16_t>(i);
      if (sameResource(entry.resource, intent.resource) &&
          entry.permissions == intent.permissions &&
          entry.approvalEligible == intent.approvalEligible) return true;
      if (sameResource(entry.resource, intent.resource)) {
        if ((entry.permissions & SupLan::kPermissionControl) &&
            !(intent.permissions & SupLan::kPermissionControl))
          adapter->cancelControls(intent.consumerId);
        uint16_t resourceSlot = 0;
        auto resource = findResource({intent.resource.id, intent.delivery},
                                     &resourceSlot);
        if (!resource || !adapter->storeIntent(i, intent, resourceSlot))
          return false;
        noteConsumer(intent.consumerId);
        const uint8_t previous = resource->manualPermissions;
        demand(resource, intent.delivery);
        if (previous != resource->manualPermissions) {
          resource->manualAttempted = false;
          resource->approval = SUPLA_SUPLAN_ACCESS_STATUS_INVALID;
        }
        adapter->reconcileResource(*resource);
        return true;
      }
      remove(intent.consumerId);
      slot = i;
      break;
    }
    if (!entry.consumerId) slot = i;
  }
  if (slot < 0) {
    admissionExhausted_ = true;
    return false;
  }
  // Even a cached stream needs a new consumer entry for a new handle.
  const bool stream = intent.delivery == RemoteDelivery::ServerStream;
  if (stream && streamRetryArmed_) return false;
  uint16_t resourceSlot = 0;
  auto resource = acquire({intent.resource.id, intent.delivery}, adapter,
                          &resourceSlot);
  if (!resource) {
    if (!stream || !streamRetryArmed_) admissionExhausted_ = true;
    return false;
  }
  if (!adapter->storeIntent(slot, intent, resourceSlot)) {
    // No consumer owns a freshly allocated entry yet.
    if (!resource->permissions) adapter->clearResource(resourceSlot);
    if (stream) {
      streamAllocationFailed();
    } else {
      admissionExhausted_ = true;
    }
    return false;
  }
  hint = static_cast<uint16_t>(slot);
  noteConsumer(intent.consumerId);
  reconcileSlot(intent.delivery, resourceSlot);
  return true;
}
void RemoteChannelManager::remove(uint32_t consumerId) {
  if (!consumerId) return;
  bool removed = false;
  const uint32_t bit = consumerFilterBit(consumerId);
  const bool stored = consumerFilter_[bit / 8] & (1U << (bit % 8));
  for (auto adapter : backends_) {
    if (!adapter) continue;
    adapter->cancelControls(consumerId);
    if (!stored) continue;  // Certainly holds no intent in any backend.
    for (int i = 0; i < adapter->consumerCapacity(); ++i) {
      const auto intent = adapter->intentAt(i);
      if (intent.consumerId == consumerId) {
        removed = true;
        adapter->storeIntent(i, {}, 0);
        if (nextGeneration_ != UINT32_MAX) ++nextGeneration_;
      }
    }
  }
  // Local/unset dependencies release their token on every reconciliation.
  // No demand changed when that token was absent; keep control cancellation
  // above, but leave resource authorization to state/access and iterate.
  if (!removed) return;
  ChannelHandle::observationsChanged();
  rebuildConsumerFilter();
  for (int mode = 0; mode < 2; ++mode) {
    auto adapter = backends_[mode];
    if (!adapter) continue;
    for (int i = 0; i < adapter->capacity(); ++i) {
      auto &resource = adapter->resourceAt(i);
      if (!resource.used()) continue;
      reconcileSlot(kDeliveries[mode], i);
    }
  }
}
void RemoteChannelManager::invalidateServerScope() {
  if (ensurePending_ && access_) access_->cancelEnsure();
  ensurePending_ = false;
  ensureNextMs_ = 0;
  ServerStream::detail::reconcile(this, false);
  for (auto adapter : backends_) {
    if (!adapter) continue;
    for (int i = 0; i < adapter->consumerCapacity(); ++i) {
      const auto intent = adapter->intentAt(i);
      if (intent.consumerId) remove(intent.consumerId);
    }
  }
  retryDeferredConsumers();
}
void RemoteChannelManager::demand(RemoteChannelResource *resource,
                                  RemoteDelivery delivery) {
  resource->permissions = resource->directStream ? SupLan::kPermissionRead : 0;
  resource->manualPermissions = resource->permissions;
  if (resource->directStream) return;  // STREAM only permits READ.
  auto adapter = backend(delivery);
  for (int i = 0; i < adapter->consumerCapacity(); ++i) {
    const auto intent = adapter->intentAt(i);
    if (!intent.consumerId ||
        !sameResource(intent.resource, resource->resource()))
      continue;
    uint8_t rights = intent.permissions;
    if (rights & SupLan::kPermissionControl) rights |= SupLan::kPermissionRead;
    resource->permissions |= rights;
    if (intent.approvalEligible) resource->manualPermissions |= rights;
  }
}
void RemoteChannelManager::invalidate(RemoteChannelResource *resource) {
  ChannelHandle::observationsChanged();
  resource->hasSnapshot = false;
  resource->generation = nextGeneration_ == UINT32_MAX ? 0 : ++nextGeneration_;
}
bool RemoteChannelManager::usable(RemoteChannelKey key,
    const RemoteChannelResource &resource, uint32_t nowMs) const {
  auto adapter = backend(key.delivery);
  return adapter && (resource.effective & resource.permissions &
                     SupLan::kPermissionRead) && resource.hasSnapshot &&
      resource.snapshot.Default != SUPLA_CHANNELFNC_NONE &&
      resource.generation && adapter->fresh(resource, nowMs);
}
void RemoteChannelManager::iterate(uint32_t nowMs) {
  // Share one cooldown across all stream allocations. Five 256 ms ticks
  // guarantee at least one second even at the end of the first tick.
  if (streamRetryArmed_ &&
      static_cast<uint8_t>((millis() >> 8) - streamFailureTick_) >= 5) {
    streamRetryArmed_ = false;
    retryDeferredConsumers();
  }
  // Allocation can fail transiently (e.g. a dynamic backend). Keep retrying
  // unsuccessful demand even if no pool/identity revision changed.
  const bool retryAdmission = admissionExhausted_;
  admissionExhausted_ = false;
  // Cloud Remove of a PENDING/REJECTED decision is not pushed to the Device.
  // Rarely repeat approval-enabled ENSURE (~15 min plus up to ~1 min jitter)
  // for requested access that is still missing; the Server keeps it idempotent.
  constexpr uint16_t kApprovalRefreshTicks = 879;  // 15 min in 1024 ms ticks.
  const uint16_t tick = static_cast<uint16_t>(nowMs >> 10);
  const bool refresh = approvalRefreshArmed_ &&
      static_cast<int16_t>(tick - approvalRefreshAt_) >= 0;
  if (refresh || !approvalRefreshArmed_) {
    approvalRefreshArmed_ = true;
    approvalRefreshAt_ = tick + kApprovalRefreshTicks + (nowMs & 63);
  }
  const auto identity = acceptedReferenceIdentity();
  const uint32_t identityRevision = identity ? identity->revision() : 0;
  const uint32_t topology = Channel::registrationGeneration();
  const uint32_t admission = admissionGeneration();
  if (identity != dependencyIdentity_ ||
      identityRevision != dependencyIdentityRevision_ ||
      topology != dependencyTopology_ || admission != dependencyAdmission_ ||
      admission == UINT32_MAX || retryAdmission) {
    // Capture before callbacks: allocation/release can require another pass
    // for consumers that could not obtain a slot earlier in this sweep.
    ChannelHandle::observationsChanged();
    dependencyIdentity_ = identity;
    dependencyIdentityRevision_ = identityRevision;
    dependencyTopology_ = topology;
    dependencyAdmission_ = admission;
    ServerStream::detail::reconcile(this);
    for (auto element = Element::begin(); element; element = element->next()) {
      if (element->getChannelNumber() >= 0 ||
          element->getSecondaryChannelNumber() >= 0)
        element->reconcileChannelDependencies();
    }
  }
  if (ensurePending_ && static_cast<int32_t>(nowMs - ensureNextMs_) >= 0) {
    if (access_) access_->cancelEnsure();
    ensurePending_ = false;
    if (auto resource = findResource(ensureResource_))
      resource->ensureAttempted = false;
    ensureNextMs_ = nowMs + 1000;
  }
  // Rotate after the previous key across backend and resource boundaries.
  const int firstMode = ensureResource_.delivery == RemoteDelivery::SupLanPeer
                            ? 1 : 0;
  for (int offset = 0; offset < 2; ++offset) {
    const int mode = (firstMode + offset) % 2;
    auto adapter = backends_[mode];
    if (!adapter) continue;
    int start = 0;
    if (ensureResource_.delivery == kDeliveries[mode]) {
      for (int i = 0; i < adapter->capacity(); ++i)
        if (adapter->resourceAt(i).channelId == ensureResource_.channelId &&
            ensureResource_.channelId)
          start = (i + 1) % adapter->capacity();
    }
    for (int i = 0; i < adapter->capacity(); ++i) {
      auto &resource = adapter->resourceAt((start + i) % adapter->capacity());
      if (!resource.used()) continue;
      adapter->reconcileResource(resource);
      adapter->refreshResource(resource, nowMs);
      if (refresh && (resource.effective & resource.manualPermissions) !=
                         resource.manualPermissions)
        resource.manualAttempted = false;
      const bool manual =
          resource.manualPermissions && !resource.manualAttempted;
      const bool missing =
          (resource.effective & resource.permissions) != resource.permissions;
      if (ensurePending_ ||
          !(manual || (missing && !resource.ensureAttempted)) ||
          !access_ || (ensureNextMs_ &&
          static_cast<int32_t>(nowMs - ensureNextMs_) < 0)) continue;
      TDS_SuplaEnsureResourceAccess request = {};
      request.Resource.ResourceType = SupLan::kResourceTypeChannel;
      request.Resource.ResourceId = resource.channelId;
      request.Permissions =
          manual ? resource.manualPermissions : resource.permissions;
      if (manual)
        request.Flags = SUPLA_SUPLAN_ENSURE_ACCESS_FLAG_ALLOW_APPROVAL;
      request.DeliveryMode = static_cast<uint8_t>(kDeliveries[mode]);
      if (access_->ensure(request)) {
        ensurePending_ = true;
        ensureNextMs_ = nowMs + 10000;
        ensureResource_ = {resource.channelId, kDeliveries[mode]};
        ensurePermissions_ = request.Permissions;
        adapter->ensureStarted(resource);
        if (manual) resource.manualAttempted = true;
        resource.ensureAttempted =
            !manual || request.Permissions == resource.permissions;
      } else {
        ensureNextMs_ = nowMs + 1000;
      }
    }
  }
}
ChannelState RemoteChannelManager::state(RemoteChannelKey key, uint32_t nowMs) {
  auto resource = findResource(key);
  if (!resource) return ChannelState();
  backend(key.delivery)->reconcileResource(*resource);
  if (backend(key.delivery)->stableStorage())
    return ChannelState(&resource->snapshot, usable(key, *resource, nowMs),
                        resource->receivedMs, &resource->generation);
  return ChannelState(&resource->snapshot, usable(key, *resource, nowMs),
                      resource->receivedMs, this, resource->generation);
}
RemoteAccess RemoteChannelManager::access(RemoteChannelKey key) {
  auto resource = findResource(key);
  if (!resource) return RemoteAccess::PENDING;
  backend(key.delivery)->reconcileResource(*resource);
  return resource->access;
}
uint32_t RemoteChannelManager::continuity(RemoteChannelKey key) {
  auto resource = findResource(key);
  return resource && !resource->continuityPending ? resource->generation : 0;
}
uint8_t RemoteChannelManager::effectivePermissions(RemoteChannelKey key) {
  auto resource = findResource(key);
  if (!resource) return 0;
  backend(key.delivery)->reconcileResource(*resource);
  return resource->effective;
}
bool RemoteChannelManager::transportAvailable(RemoteChannelKey key) {
  auto resource = findResource(key);
  if (!resource) return false;
  auto adapter = backend(key.delivery);
  adapter->reconcileResource(*resource);
  return adapter->reachable(*resource);
}
uint8_t RemoteChannelManager::approvalStatus(RemoteChannelKey key,
                                            uint8_t permissions) {
  auto resource = findResource(key);
  if (resource && permissions) {
    backend(key.delivery)->reconcileResource(*resource);
    if ((permissions & ~resource->effective) !=
        (resource->approvalPermissions & ~resource->effective))
      return SUPLA_SUPLAN_ACCESS_STATUS_INVALID;
  }
  return resource ? resource->approval : SUPLA_SUPLAN_ACCESS_STATUS_INVALID;
}
ChannelAccessStatus RemoteChannelManager::status(RemoteChannelKey key,
                                                 uint8_t permissions) {
  if (!key.channelId || key.channelId > INT32_MAX || !permissions ||
      (permissions & ~7) || !supports(key.delivery))
    return ChannelAccessStatus::INVALID;
  if (!findResource(key)) return ChannelAccessStatus::RESOURCE_LIMIT;
  if (permissions & SupLan::kPermissionControl)
    permissions |= SupLan::kPermissionRead;
  if ((effectivePermissions(key) & permissions) == permissions)
    return ChannelAccessStatus::AUTHORIZED;
  switch (approvalStatus(key, permissions)) {
    case SUPLA_SUPLAN_ACCESS_STATUS_PENDING_APPROVAL:
      return ChannelAccessStatus::PENDING_APPROVAL;
    case SUPLA_SUPLAN_ACCESS_STATUS_REJECTED:
      return ChannelAccessStatus::REJECTED;
    default: return ChannelAccessStatus::PROVISIONING;
  }
}
bool RemoteChannelManager::control(RemoteChannelKey key, const uint8_t *value,
                                   size_t length, uint32_t owner) {
  if (key.delivery != RemoteDelivery::SupLanPeer) return false;
  auto resource = findResource(key);
  if (!resource) return false;
  auto adapter = backend(key.delivery);
  adapter->reconcileResource(*resource);
  return (resource->effective & SupLan::kPermissionControl) &&
      adapter->controlResource(*resource, value, length, owner);
}
bool RemoteChannelManager::action(RemoteChannelKey key, uint32_t actionId,
    const uint8_t *params, size_t length, uint32_t owner) {
  if (key.delivery != RemoteDelivery::SupLanPeer) return false;
  auto resource = findResource(key);
  if (!resource) return false;
  auto adapter = backend(key.delivery);
  adapter->reconcileResource(*resource);
  return (resource->effective & SupLan::kPermissionControl) &&
      adapter->actionResource(*resource, actionId, params, length, owner);
}
void RemoteChannelManager::acceptSnapshot(RemoteDelivery delivery,
    RemoteChannelResource *resource,
    const uint8_t *payload, size_t length, uint32_t nowMs) {
  if (!resource || !payload || length != sizeof(resource->snapshot)) return;
  TDS_SuplaDeviceChannel_E snapshot;
  memcpy(&snapshot, payload, sizeof(snapshot));
  if (snapshot.Number != 0xff) return;
  if ((!ChannelState::allowsReading(snapshot.Offline) ||
       snapshot.Default == SUPLA_CHANNELFNC_NONE) && resource->hasSnapshot)
    invalidate(resource);
  ChannelHandle::observationsChanged();
  resource->snapshot = snapshot;
  resource->receivedMs = nowMs;
  resource->continuityPending = false;
  resource->hasSnapshot = true;
#ifdef __linux__
  if (access_)
    access_->onRemoteSnapshot({resource->channelId, delivery}, nowMs);
#else
  (void)delivery;
#endif
}
void RemoteChannelManager::ensureResult(
    const TSD_SuplaEnsureResourceAccessResult &result) {
  if (!ensurePending_ || result.DeliveryMode !=
      static_cast<uint8_t>(ensureResource_.delivery)) return;
  ensurePending_ = false;
  ensureNextMs_ = 0;
  auto resource = findResource(ensureResource_);
  if (!resource) return;
  backend(ensureResource_.delivery)->ensureCompleted(*resource, result);
  backend(ensureResource_.delivery)->reconcileResource(*resource);
  const char *mode =
      result.DeliveryMode == SUPLA_RESOURCE_DELIVERY_SERVER_STREAM
          ? "SERVER_STREAM" : "SUPLAN_PEER";
  const char *approval = "INVALID";
  switch (result.AccessStatus) {
    case SUPLA_SUPLAN_ACCESS_STATUS_GRANTED: approval = "GRANTED"; break;
    case SUPLA_SUPLAN_ACCESS_STATUS_PENDING_APPROVAL:
      approval = "PENDING_APPROVAL"; break;
    case SUPLA_SUPLAN_ACCESS_STATUS_REJECTED: approval = "REJECTED"; break;
  }
  (void)mode;  // Log arguments are compiled out with SUPLA_DISABLE_LOGS.
  (void)approval;
  SUPLA_LOG_DEBUG("SupLAN %s ChannelId=%" PRIu32
      " ENSURE access=%s result=%s code=%u", mode, resource->channelId,
      approval,
      result.Result == SUPLA_SUPLAN_RESULT_OK ? "OK" :
      result.Result == SUPLA_SUPLAN_RESULT_NOT_AUTHORIZED ? "NOT_AUTHORIZED" :
      "FAILED", result.Result);
  resource->approval = result.AccessStatus;
  resource->approvalPermissions = ensurePermissions_;
  if (resource->access == RemoteAccess::READY) return;
  if (result.Result != SUPLA_SUPLAN_RESULT_OK ||
      result.AccessStatus != SUPLA_SUPLAN_ACCESS_STATUS_GRANTED)
    resource->access = RemoteAccess::BLOCKED;
}
void RemoteChannelManager::serverReconnected() {
  retryDeferredConsumers();
  approvalRefreshArmed_ = false;  // Reconnect itself re-ENSUREs every request.
  ensurePending_ = false;
  ensureNextMs_ = 0;
  for (auto adapter : backends_) {
    if (!adapter) continue;
    for (int i = 0; i < adapter->capacity(); ++i) {
      auto &resource = adapter->resourceAt(i);
      if (!resource.used()) continue;
      resource.ensureAttempted = false;
      resource.manualAttempted = false;
      if (resource.access == RemoteAccess::BLOCKED)
        resource.access = RemoteAccess::PENDING;
    }
  }
}
bool RemoteChannelManager::currentGeneration(uint32_t generation) const {
  if (!generation) return false;
  // Dynamic STREAM views use this guard; fixed D2D views have a direct guard.
  // Search STREAM first so its live views never scan unused D2D capacity.
  // Generations are issued once by this manager across both modes. A missing
  // or stale generation still checks both backends without touching a freed
  // node, and reconciliation remains authoritative before snapshot access.
  for (int mode = 1; mode >= 0; --mode) {
    auto adapter = backends_[mode];
    if (!adapter) continue;
    for (int i = 0; i < adapter->capacity(); ++i) {
      auto &resource = adapter->resourceAt(i);
      if (resource.used() && resource.generation == generation) {
        adapter->reconcileResource(resource);
        return resource.generation == generation && resource.hasSnapshot &&
            (resource.effective & resource.permissions &
             SupLan::kPermissionRead) &&
            resource.snapshot.Default != SUPLA_CHANNELFNC_NONE;
      }
    }
  }
  return false;
}
int RemoteChannelManager::consumerCount() const {
  int count = 0;
  for (auto adapter : backends_) {
    if (!adapter) continue;
    for (int i = 0; i < adapter->consumerCapacity(); ++i)
      count += adapter->intentAt(i).consumerId != 0;
  }
  return count;
}
bool RemoteChannelManager::hasConsumer(uint32_t consumer) const {
  if (!consumer) return false;
  for (auto adapter : backends_) {
    if (!adapter) continue;
    for (int i = 0; i < adapter->consumerCapacity(); ++i)
      if (adapter->intentAt(i).consumerId == consumer) return true;
  }
  return false;
}
int RemoteChannelManager::resourceCount() const {
  int count = 0;
  for (auto adapter : backends_) {
    if (!adapter) continue;
    for (int i = 0; i < adapter->capacity(); ++i)
      count += adapter->resourceAt(i).used();
  }
  return count;
}
}  // namespace Device
}  // namespace Supla
#endif  // !ARDUINO_ARCH_AVR
