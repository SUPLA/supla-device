// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "remote_resource_manager.h"
#ifndef ARDUINO_ARCH_AVR
#include <supla/channels/channel_handle.h>
#include <string.h>
#include <inttypes.h>
#include <supla/log_wrapper.h>
#include <supla/suplan/bootstrap.h>
#include <supla/suplan/suplan_server_associations.h>
#include <supla/suplan/resource_binding_manager.h>
namespace Supla {
namespace Device {
namespace {
// Spread healthy refreshes earlier, never beyond the existing finite maximum.
// Stable per ChannelId: no RNG dependency or additional per-resource state.
uint32_t healthyRefreshMs(uint32_t channelId, uint32_t ttl) {
  const uint32_t maximum = ttl && ttl < 120 ? ttl * 500 : 60000;
  uint32_t hash = channelId;
  hash ^= hash >> 16;
  hash *= UINT32_C(0x7feb352d);
  hash ^= hash >> 15;
  hash *= UINT32_C(0x846ca68b);
  hash ^= hash >> 16;
  return maximum - hash % (maximum / 4 + 1);
}
// A lost requested grant may be a withdrawn Cloud decision. Allow one more
// approval-enabled ENSURE; the Server keeps an explicit rejection sticky.
void grantLost(RemoteChannelResource *resource, uint8_t remaining) {
  if (resource->effective & resource->permissions & ~remaining)
    resource->manualAttempted = false;
}
}  // namespace
RemoteResourceManager::RemoteResourceManager(SupLan::PeerTable *peers,
    SupLan::Runtime *runtime, RemoteAccessPort *access)
    : RemoteChannelManager(access), peers_(peers), runtime_(runtime) {
  registerBackend(RemoteDelivery::SupLanPeer, this);
}
RemoteResourceManager::~RemoteResourceManager() {
  unregisterBackend(RemoteDelivery::ServerStream);
  unregisterBackend(RemoteDelivery::SupLanPeer);
}
bool RemoteResourceManager::allocateResource(int index) {
  if (!cache_) cache_.reset(allocateSupLan<Cache>());
  if (!cache_) return false;
  clearResource(index);
  return true;
}
RemoteResourceManager::Resource *RemoteResourceManager::find(
    const SupLan::ResourceId &id) {
  if (id.type != SupLan::kResourceTypeChannel) return nullptr;
  return static_cast<Resource *>(
      findResource({id.id, RemoteDelivery::SupLanPeer}));
}
int RemoteResourceManager::readyPeer(const Resource &resource,
                                     uint8_t *effective) const {
  constexpr uint8_t kResourceRights = SupLan::kPermissionRead |
      SupLan::kPermissionControl | SupLan::kPermissionActionTrigger;
  if (!peers_) return -1;
  for (int i = 0; i < SUPLAN_MAX_PERSISTENT_PEERS; ++i) {
    const auto *peer = peers_->get(i);
    if (!peer || !peer->destination ||
        peer->contextBytes[0] != SupLan::kAuthorityServer) continue;
    // One ACL evaluation yields every right; per-bit authorize() is
    // equivalent.
    *effective =
        peers_->effectivePermissions(i, resource.resource()) & kResourceRights;
    if (*effective && peers_->runtimeEligible(i)) return i;
  }
  return -1;
}

RemoteResourceManager::PeerPresence *RemoteResourceManager::peerPresence(
    uint8_t index) {
  if (!cache_ || !peers_ || index >= SUPLAN_MAX_PERSISTENT_PEERS)
    return nullptr;
  const auto peer = peers_->get(index);
  const bool eligible = peer && peer->destination &&
      peer->contextBytes[0] == SupLan::kAuthorityServer &&
      peers_->runtimeEligible(index);
  return reconcilePeer(index, eligible ? peer : nullptr);
}

RemoteResourceManager::PeerPresence *RemoteResourceManager::reconcilePeer(
    uint8_t index, const SupLan::PeerRecord *peer) {
  // The caller has already checked this slot's SERVER Destination ownership.
  // No callbacks or PeerTable mutation occur between that check and this call.
  auto &state = cache_->presence[index];
  if (peer && state.bound &&
      memcmp(state.locator, peer->peerLocator, 16) == 0) return &state;
  if (state.bound) {
    // Synchronous invalidation replaces the old per-resource locator check.
    // Also fence other borrowed views, not just the resource being reconciled.
    // Its transport cleanup only queries the production read-only
    // bindingSessionNeeded hook; it cannot reenter resource admission.
    for (auto &resource : cache_->resources) {
      if (!resource.used() || resource.peerIndex != index) continue;
      if (runtime_) runtime_->removeReadDependency(index, resource.resource());
      invalidate(&resource);
      grantLost(&resource, 0);
      resource.peerIndex = 0xff;
      resource.effective = 0;
      resource.readAttempted = false;
      resource.ensureAttempted = false;
      resource.access = RemoteAccess::PENDING;
      // Not reconciled by its own pass; let the next lookup rebind it.
      resource.reconciledPermissions = 0xff;
    }
    state = {};
  }
  if (!peer) return nullptr;
  memcpy(state.locator, peer->peerLocator, 16);
  state.bound = true;
  return &state;
}

void RemoteResourceManager::reconcileResource(
    RemoteChannelResource &resource) {
  // ACL and ownership are reevaluated after a PeerTable revision change.
  // The bound peer's role is rechecked every time; it costs no ACL scan.
  // A BLOCKED outcome is reconsidered with the next revision change, which
  // covers the peer becoming ready.
  auto entry = static_cast<Resource *>(&resource);
  if (associations) associations->refreshOwnership();
  const auto peer = entry->peerIndex != 0xff && peers_
                        ? peers_->get(entry->peerIndex) : nullptr;
  if (peers_ && peers_->revision() != authorizationRevision_) {
    authorizationChanged();
  } else if (entry->reconciledPermissions != entry->permissions ||
             (entry->peerIndex != 0xff &&
              !(peer && peer->destination &&
                peer->contextBytes[0] == SupLan::kAuthorityServer))) {
    reconcile(entry);
  }
}

void RemoteResourceManager::reconcile(Resource *resource) {
  resource->reconciledPermissions = resource->permissions;
  uint8_t effective = 0;
  const int peerIndex = readyPeer(*resource, &effective);
  if (resource->peerIndex != 0xff && resource->peerIndex != peerIndex)
    peerPresence(resource->peerIndex);
  if (peerIndex < 0) {
    if (resource->effective || resource->peerIndex != 0xff) {
      if (runtime_ && resource->peerIndex != 0xff)
        runtime_->removeReadDependency(resource->peerIndex,
                                       resource->resource());
      invalidate(resource);
      grantLost(resource, 0);
      resource->readAttempted = false;
      resource->ensureAttempted = false;
      resource->access = RemoteAccess::PENDING;
    }
    resource->peerIndex = 0xff;
    resource->effective = 0;
    return;
  }
  // readyPeer has validated role/authority/ownership and precise rights.
  reconcilePeer(peerIndex, peers_->get(peerIndex));
  if (resource->peerIndex != peerIndex) {
    if (runtime_ && resource->peerIndex != 0xff)
      runtime_->removeReadDependency(resource->peerIndex, resource->resource());
    invalidate(resource);
    resource->readAttempted = false;
  }
  const uint8_t previous = resource->effective;
  grantLost(resource, effective);
  resource->effective = effective;
  if ((previous & SupLan::kPermissionRead) &&
      !(resource->effective & resource->permissions &
        SupLan::kPermissionRead)) {
    invalidate(resource);
    resource->readAttempted = false;
    if (runtime_)
      runtime_->removeReadDependency(peerIndex, resource->resource());
  }
  resource->peerIndex = peerIndex;
  resource->access = (resource->effective & resource->permissions) ==
                            resource->permissions
                        ? RemoteAccess::READY : RemoteAccess::PENDING;
}

bool RemoteResourceManager::fresh(const RemoteChannelResource &resource,
                                   uint32_t nowMs) const {
  // Once expired, only an accepted snapshot can restore this lease. In
  // particular another millis() cycle must not revive the old cached value.
  if (resource.leaseExpired) return false;
  const uint32_t ttl = resource.snapshot.ValueValidityTimeSec;
  const bool valid = ttl == 0 || (nowMs - resource.receivedMs) / 1000 < ttl;
  if (!valid && resource.hasSnapshot && !resource.leaseExpired &&
      resource.snapshot.Default != SUPLA_CHANNELFNC_NONE &&
      resource.snapshot.Offline == SUPLA_CHANNEL_OFFLINE_FLAG_ONLINE) {
    resource.leaseExpired = true;
    ChannelHandle::observationsChanged();
    SUPLA_LOG_WARNING("SupLAN SUPLAN_PEER ChannelId=%" PRIu32
        " cache expired age_ms=%" PRIu32 " ttl_s=%" PRIu32,
        resource.channelId, nowMs - resource.receivedMs, ttl);
  }
  return valid;
}
void RemoteResourceManager::refreshResource(RemoteChannelResource &entry,
                                           uint32_t nowMs) {
  auto &resource = static_cast<Resource &>(entry);
  if (resource.hasSnapshot) (void)fresh(resource, nowMs);
  if (!(resource.effective & resource.permissions & SupLan::kPermissionRead) ||
      !runtime_ || (resource.readAttempted &&
      (static_cast<int32_t>(nowMs - resource.nextReadMs) < 0 ||
       runtime_->readNeedsRefresh(resource.peerIndex, resource.resource()))) ||
      runtime_->recoveryStatus(resource.peerIndex).sleeping ||
      !runtime_->requestRead(resource.peerIndex, resource.resource())) return;
  auto &peer = cache_->presence[resource.peerIndex];
  const int32_t awakeRemaining = peer.wakeUntilMs - nowMs;
  if (peer.awake && awakeRemaining > 0)
    runtime_->refreshPeer(resource.peerIndex, awakeRemaining, false);
  else
    peer.awake = false;
  resource.nextReadMs = nowMs + healthyRefreshMs(resource.channelId,
      resource.hasSnapshot ? resource.snapshot.ValueValidityTimeSec : 0);
  resource.readAttempted = true;
}
void RemoteResourceManager::releaseResource(RemoteChannelResource &entry) {
  auto &resource = static_cast<Resource &>(entry);
  if (runtime_ && resource.peerIndex != 0xff)
    runtime_->removeReadDependency(resource.peerIndex, resource.resource());
}
void RemoteResourceManager::cancelControls(uint32_t owner) {
  if (runtime_) runtime_->cancelOwnedControls(owner);
}
bool RemoteResourceManager::reachable(
    const RemoteChannelResource &entry) const {
  const auto &resource = static_cast<const Resource &>(entry);
  return runtime_ && resource.peerIndex != 0xff &&
      runtime_->hasSession(resource.peerIndex) &&
      !runtime_->recoveryStatus(resource.peerIndex).sleeping;
}
bool RemoteResourceManager::controlResource(RemoteChannelResource &entry,
    const uint8_t *value, size_t length, uint32_t owner) {
  const auto &resource = static_cast<Resource &>(entry);
  return runtime_ && runtime_->sendControl(resource.peerIndex,
                                           resource.resource(),
                                           value, length, owner);
}
bool RemoteResourceManager::actionResource(RemoteChannelResource &entry,
    uint32_t actionId, const uint8_t *params, size_t length, uint32_t owner) {
  const auto &resource = static_cast<Resource &>(entry);
  return runtime_ && runtime_->sendControlAction(
      resource.peerIndex, resource.resource(), actionId, params, length, owner);
}
void RemoteResourceManager::receive(uint8_t peerIndex,
                                    const SupLan::ResourceId &id,
                                    const uint8_t *payload, size_t length,
                                    uint32_t nowMs) {
  auto *resource = find(id);
  if (!resource || !payload || length != sizeof(resource->snapshot) ||
      payload[0] != 0xff) return;
  reconcileResource(*resource);
  if (!(resource->effective & resource->permissions &
        SupLan::kPermissionRead) || resource->peerIndex != peerIndex)
    return;
  const bool wasAvailable = usable(*resource, nowMs) &&
      resource->snapshot.Offline == SUPLA_CHANNEL_OFFLINE_FLAG_ONLINE;
  // Break observer continuity even when no poll occurred during the gap.
  if (resource->hasSnapshot && !fresh(*resource, nowMs)) invalidate(resource);
  const bool first = !resource->hasSnapshot;
  const auto previousOffline = resource->snapshot.Offline;
  const auto previousTtl = resource->snapshot.ValueValidityTimeSec;
  acceptSnapshot(resource, payload, length, nowMs);
  if (!resource->hasSnapshot) return;
  if (bindings) bindings->snapshotChanged();
  const uint32_t refreshMs = healthyRefreshMs(id.id,
      resource->snapshot.ValueValidityTimeSec);
  // A shorter advertised TTL may advance the deadline. Unsolicited updates
  // must never keep postponing healthy refresh indefinitely.
  if (first || static_cast<int32_t>(resource->nextReadMs - nowMs) >
                   static_cast<int32_t>(refreshMs))
    resource->nextReadMs = nowMs + refreshMs;
  resource->leaseExpired = false;
  const bool available = usable(*resource, nowMs) &&
      resource->snapshot.Offline == SUPLA_CHANNEL_OFFLINE_FLAG_ONLINE;
  if (SUPLAN_READ_TRACE_ENABLED || first || wasAvailable != available ||
      previousOffline != resource->snapshot.Offline ||
      previousTtl != resource->snapshot.ValueValidityTimeSec) {
    SUPLA_LOG_DEBUG("SupLAN SUPLAN_PEER peer=%u ChannelId=%" PRIu32
        " snapshot state=%s Offline=%u ttl_s=%" PRIu32 " lease renewed",
        peerIndex, id.id,
        available ? "ONLINE" : "UNAVAILABLE",
        resource->snapshot.Offline,
        resource->snapshot.ValueValidityTimeSec);
  }
}
RemoteResourceManager::SnapshotSummary
RemoteResourceManager::snapshotSummary(uint32_t nowMs) const {
  SnapshotSummary result;
  if (!cache_) return result;
  for (const auto &intent : cache_->consumers)
    if (intent.consumerId && (intent.permissions & SupLan::kPermissionRead))
      ++result.consumers;
  for (const auto &resource : cache_->resources) {
    if (!resource.used() || !(resource.permissions & SupLan::kPermissionRead))
      continue;
    ++result.resources;
    const bool admitted = resource.peerIndex != 0xff &&
        (resource.effective & SupLan::kPermissionRead);
    const bool waiting = admitted && runtime_ &&
        runtime_->readNeedsRefresh(resource.peerIndex, resource.resource());
    result.sessionReady += admitted && runtime_ &&
        runtime_->hasSession(resource.peerIndex);
    result.awaitingFirst += admitted && !resource.hasSnapshot;
    result.awaitingSnapshot += waiting;
    result.received += resource.hasSnapshot;
    // Never call fresh()/state() here: those can latch expiry and notify users.
    const uint32_t ttl = resource.snapshot.ValueValidityTimeSec;
    result.available += admitted && resource.hasSnapshot &&
        resource.generation && !resource.leaseExpired &&
        resource.snapshot.Default != SUPLA_CHANNELFNC_NONE &&
        resource.snapshot.Offline == SUPLA_CHANNEL_OFFLINE_FLAG_ONLINE &&
        (!ttl || (nowMs - resource.receivedMs) / 1000 < ttl);
  }
  return result;
}

void RemoteResourceManager::sessionChanged(uint8_t peerIndex) {
  ChannelHandle::observationsChanged();
  if (!cache_) return;
  for (auto &resource : cache_->resources) {
    if (resource.used() && resource.peerIndex == peerIndex &&
        resource.hasSnapshot) {
      resource.continuityPending = true;
      resource.generation = nextGeneration_ == UINT32_MAX
                                ? 0 : ++nextGeneration_;
    }
  }
}
void RemoteResourceManager::authorizationChanged() {
  // A change during this sweep makes the next reconcileResource() sweep again.
  if (peers_) authorizationRevision_ = peers_->revision();
  if (!cache_) return;
  // Removed peers can have no resources left; retain a same-identity quota
  // through ACL edits, but never through an observed association replacement.
  for (int i = 0; i < SUPLAN_MAX_PERSISTENT_PEERS; ++i)
    if (cache_->presence[i].bound) peerPresence(i);
  for (auto &resource : cache_->resources) {
    if (!resource.used()) continue;
    reconcile(&resource);
  }
}
bool RemoteResourceManager::allowPresence(uint8_t index, uint32_t nowMs) {
  auto peer = peerPresence(index);
  if (!peer) return false;
  for (auto &resource : cache_->resources) {
    if (!resource.used()) continue;
    reconcileResource(resource);
    if (!(resource.effective & resource.permissions &
        SupLan::kPermissionRead) ||
        resource.peerIndex != index) {
      continue;
    }
    if (static_cast<uint32_t>(nowMs - peer->hintEpochMs) >= 1000) {
      peer->hintCount = 0;
      peer->hintEpochMs = nowMs;
    }
    return peer->hintCount < 2;
  }
  return false;
}
void RemoteResourceManager::peerAwake(uint8_t index, uint16_t window,
                                      bool reset, const uint8_t nonce[16],
                                      uint32_t nowMs) {
  if (!nonce || (!reset && !window) || !allowPresence(index, nowMs)) return;
  auto &peer = cache_->presence[index];
  if (peer.hasHintNonce && memcmp(nonce, peer.lastHintNonce, 16) == 0) return;
  // Admission/release of a Channel cannot reset this association's quota.
  ++peer.hintCount;
  memcpy(peer.lastHintNonce, nonce, 16);
  peer.hasHintNonce = true;
  if (!reset) {
    peer.wakeUntilMs = nowMs + window;
    peer.awake = true;
  }
  bool refresh = false;
  for (auto &resource : cache_->resources) {
    if (!resource.used()) continue;
    reconcileResource(resource);
    if (!(resource.effective & resource.permissions &
        SupLan::kPermissionRead) ||
        resource.peerIndex != index)
      continue;
    if (reset || !usable(resource, nowMs)) {
      resource.readAttempted = false;
      refresh = true;
    }
  }
  if (runtime_) {
    runtime_->refreshPeer(index, window, reset && refresh);
  }
}

}  // namespace Device
}  // namespace Supla
#endif  // !ARDUINO_ARCH_AVR
