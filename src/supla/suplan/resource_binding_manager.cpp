// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "resource_binding_manager.h"
#ifndef ARDUINO_ARCH_AVR
#include <string.h>
#include <stdio.h>
#include <supla/channels/channel_reference.h>
#include <supla/control/hvac_base.h>
#include <supla/control/relay_hvac_aggregator.h>
#include <supla/element.h>
#include <supla/storage/config.h>
#include <supla/storage/storage.h>
#include <supla/suplan/bootstrap.h>
#include <supla/suplan/remote_resource_manager.h>
#include <supla/suplan/suplan_server_associations.h>
#include <supla/suplan/suplan_server_identity.h>
#include <supla/suplan/suplan_peer_store.h>
#include <supla/suplan/suplan_server_migration.h>
#include <supla/time.h>
#include <suplan/suplan_wire.h>
#include <memory>

namespace Supla {
namespace Device {
namespace {
bool sameRelation(const SupLan::PeerContext &a,
                  const SupLan::PeerContext &b) {
  return a.authorityType == b.authorityType && a.authorityId == b.authorityId &&
      a.source.nameSpace == b.source.nameSpace &&
      a.source.nodeId == b.source.nodeId &&
      a.destination.nameSpace == b.destination.nameSpace &&
      a.destination.nodeId == b.destination.nodeId;
}
}  // namespace

ResourceBindingManager::ResourceBindingManager(SupLan::PeerTable *peers,
    RemoteResourceManager *resources)
    : peers_(peers), resources_(resources) {}
ResourceBindingManager::~ResourceBindingManager() {
  clearDestination();
}
void ResourceBindingManager::invalidateServerScope() {
  rightsRevision_ = 0;  // Binding sets change: recheck every peer.
  configChanged();
  clearDestination();
  loaded_ = false;
  loadAttempted_ = false;
}
void ResourceBindingManager::migrate(const ServerIdentity *identity,
                                     const ServerMigration &migration) {
  rightsRevision_ = 0;  // Binding sets change: recheck every peer.
  if (!associations_ || associations_->identity() != identity) return;
  configChanged();
  auto removed = [&migration](uint32_t id) {
    return id && migration.translate(ChannelReference::server(id)).kind ==
                     ChannelReferenceKind::NONE;
  };
  for (int i = 0; destination_ && i < SUPLAN_MAX_RESOURCE_BINDINGS; ++i) {
    auto &entry = destination_->contributors[i];
    if (entry.source && removed(entry.target)) {
      if (resources_) resources_->remove(0x40000 + i);
      entry = {};
    }
  }
  if (!destination_) return;
  for (int slot = 0; slot < SUPLAN_MAX_PERSISTENT_PEERS; ++slot) {
    bool retained = false;
    for (const auto &entry : destination_->contributors)
      retained = retained || (entry.source && entry.set == slot);
    if (!retained) destination_->sets[slot] = {};
  }
  if (!bindingCount()) destination_.reset();
}
void ResourceBindingManager::attachAssociations(ServerAssociations *state) {
  rightsRevision_ = 0;  // Binding sets change: recheck every peer.
  configChanged();
  clearDestination();
  associations_ = state;
  loaded_ = false;
  loadAttempted_ = false;
}
void ResourceBindingManager::clearDestination() {
  if (!destination_) return;
  for (int i = 0; i < SUPLAN_MAX_RESOURCE_BINDINGS; ++i) {
    if (resources_ && destination_->contributors[i].source)
      resources_->remove(0x40000 + i);
  }
  destination_.reset();
}
int ResourceBindingManager::bindingCount() const {
  if (!destination_) return 0;
  int count = 0;
  for (const auto &entry : destination_->contributors)
    if (entry.source) ++count;
  return count;
}
int ResourceBindingManager::peerForSet(uint8_t set) const {
  const auto &owner = destination_->sets[set];
  if (!owner.used) return -1;
  for (int i = 0; i < SUPLAN_MAX_PERSISTENT_PEERS; ++i) {
    const auto peer = peers_->get(i);
    if (peer && peer->destination &&
        !memcmp(peer->contextBytes, owner.context, sizeof(owner.context)))
      return i;
  }
  return -1;
}
int ResourceBindingManager::targetNumber(uint32_t id, uint8_t *hint) const {
  const auto identity = associations_ ? associations_->identity() : nullptr;
  if (!identity || !identity->identityAvailable()) return -1;
  // Configuration acceptance is allowed inside the transition barrier, but
  // activation still uses the normal resolver and remains unavailable there.
  const auto matches = [id](int n) {
    const auto channel = Channel::GetByChannelNumber(n);
    return channel && channel->getServerChannelId() == id &&
        channel->getChannelType() == SUPLA_CHANNELTYPE_RELAY &&
        (channel->getDefaultFunction() == SUPLA_CHANNELFNC_PUMPSWITCH ||
         channel->getDefaultFunction() ==
             SUPLA_CHANNELFNC_HEATORCOLDSOURCESWITCH) &&
        Control::RelayHvacAggregator::GetInstance(n);
  };
  // Server Channel ids are unique, so a still matching hint is the answer.
  if (hint && matches(*hint)) return *hint;
  for (int n = 0; n < 255; ++n) {
    if (matches(n)) {
      if (hint) *hint = static_cast<uint8_t>(n);
      return n;
    }
  }
  return -1;
}
void ResourceBindingManager::activate(uint8_t set, const uint8_t *body) {
  rightsRevision_ = 0;  // Binding sets change: recheck every peer.
  // Preserve genuinely fresh sample history only for retained exact bindings.
  for (int i = 0; i < SUPLAN_MAX_RESOURCE_BINDINGS; ++i) {
    auto &old = destination_->contributors[i];
    if (!old.source || old.set != set) continue;
    bool retained = false;
    for (int j = 0; j < body[0]; ++j) {
      const auto entry = body + 1 + 8 * j;
      retained = retained || (old.source == SupLan::getUint32(entry) &&
                              old.target == SupLan::getUint32(entry + 4));
    }
    if (!retained) {
      if (resources_) resources_->remove(0x40000 + i);
      old = {};
    }
  }
  for (int j = 0; j < body[0]; ++j) {
    const auto wire = body + 1 + 8 * j;
    const auto source = SupLan::getUint32(wire);
    const auto target = SupLan::getUint32(wire + 4);
    Contributor *slot = nullptr;
    bool exists = false;
    for (auto &entry : destination_->contributors) {
      if (entry.source == source && entry.target == target && entry.set == set)
        exists = true;
      if (!entry.source) slot = &entry;
    }
    if (!exists && slot) {
      *slot = {};
      slot->source = source;
      slot->target = target;
      slot->set = set;
    }
  }
}
uint8_t ResourceBindingManager::accept(
    const ResourceBindingSnapshot &request) {
  using namespace SupLan;  // NOLINT(build/namespaces)
  const auto wire = request.context();
  const PeerContext context = {
      wire.AuthorityType, wire.AuthorityId,
      {wire.SourceNodeIdNamespace, wire.SourceNodeId},
      {wire.DestinationNodeIdNamespace, wire.DestinationNodeId},
      wire.RootEpoch, wire.PeerGeneration};
  const auto count = request.count();
  const auto revision = request.changeRevision();
  if (!request.aclRevision() || !revision ||
      count > SUPLA_SUPLAN_MAX_BINDINGS ||
      context.authorityType != kAuthorityServer || !validPeerContext(&context))
    return SUPLA_SUPLAN_RESULT_INVALID_ARGUMENT;
  const auto identity = associations_ ? associations_->identity() : nullptr;
  if (!identity || !identity->configurationReady() ||
      context.destination.nodeId !=
          static_cast<uint32_t>(identity->serverDeviceId()))
    return SUPLA_SUPLAN_RESULT_NOT_AUTHORIZED;
  uint8_t encoded[27];
  encodePeerContext(&context, encoded);
  int peer = 0;
  for (; peer < SUPLAN_MAX_PERSISTENT_PEERS; ++peer) {
    const auto owner = peers_->get(peer);
    if (!owner || !owner->destination ||
        memcmp(owner->contextBytes, encoded, sizeof(encoded))) continue;
    if (!owner->aclCount) return SUPLA_SUPLAN_RESULT_NOT_AUTHORIZED;
    if (owner->aclRevision != request.aclRevision())
      return SUPLA_SUPLAN_RESULT_STALE_REVISION;
    break;
  }
  const bool transitioning = identity->identityTransition();
  if (peer == SUPLAN_MAX_PERSISTENT_PEERS ||
      (!transitioning && !peers_->hasActiveGrants(peer)))
    return SUPLA_SUPLAN_RESULT_NOT_AUTHORIZED;
  if (count > SUPLAN_MAX_BINDINGS_PER_PEER)
    return SUPLA_SUPLAN_RESULT_CAPACITY_EXCEEDED;
  for (int i = 0; i < count; ++i) {
    const auto edge = request.binding(i);
    if (!edge.SourceChannelId || edge.SourceChannelId > INT32_MAX ||
        !edge.TargetChannelId || edge.TargetChannelId > INT32_MAX ||
        targetNumber(edge.TargetChannelId) < 0)
      return SUPLA_SUPLAN_RESULT_NOT_AUTHORIZED;
    if (transitioning) {
      // Only configuration may use the accepted map before DEVICE_SYNC_DONE.
      // A device-wide READ must never cover one of our own channels.
      if (!peers_->expectsRead(peer, edge.SourceChannelId))
        return SUPLA_SUPLAN_RESULT_NOT_AUTHORIZED;
      for (auto ch = Channel::Begin(); ch; ch = ch->next()) {
        if (ch->getServerChannelId() == edge.SourceChannelId)
          return SUPLA_SUPLAN_RESULT_NOT_AUTHORIZED;
      }
    } else if (!peers_->authorize(
                   peer, {kResourceTypeChannel, edge.SourceChannelId},
                   kPermissionRead)) {
      return SUPLA_SUPLAN_RESULT_NOT_AUTHORIZED;
    }
    if (i) {
      const auto prev = request.binding(i - 1);
      if (prev.SourceChannelId > edge.SourceChannelId ||
          (prev.SourceChannelId == edge.SourceChannelId &&
           prev.TargetChannelId >= edge.TargetChannelId))
        return SUPLA_SUPLAN_RESULT_INVALID_ARGUMENT;
    }
  }
  if (!loaded_ && !loadRecords()) return SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR;
  // The durable watermark also covers empty snapshots, without per-peer RAM.
  SupLanPeerStore store(Storage::ConfigInstance());
  const size_t length = 37 + 8 * count;
  if (!store.load(length + 4, false))
    return SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR;
  int slot = -1;
  for (int i = 0; i < SUPLAN_MAX_PERSISTENT_PEERS; ++i) {
    size_t size = 0;
    const auto old = store.get(SupLanPeerStore::Bindings, i, &size);
    if (!old && slot < 0) slot = i;
    if (!old || memcmp(old + 1, encoded, 27)) continue;
    slot = i;
    const auto storedRevision = getUint64(old + 28);
    if (storedRevision > revision)
      return SUPLA_SUPLAN_RESULT_STALE_REVISION;
    if (storedRevision == revision) {
      if (old[36] != count) return SUPLA_SUPLAN_RESULT_REVISION_CONFLICT;
      for (int j = 0; j < count; ++j) {
        const auto edge = request.binding(j);
        if (getUint32(old + 37 + 8 * j) != edge.SourceChannelId ||
            getUint32(old + 41 + 8 * j) != edge.TargetChannelId)
          return SUPLA_SUPLAN_RESULT_REVISION_CONFLICT;
      }
      // Some Config backends retain a staged write after a failed commit.
      // Only a confirmed snapshot may skip persistence on replay.
      if (!(commitPending_[slot / 8] & (1U << (slot % 8))))
        return SUPLA_SUPLAN_RESULT_OK;
    }
    break;
  }
  int total = count;
  if (destination_) {
    for (const auto &entry : destination_->contributors)
      if (entry.source && entry.set != slot) ++total;
  }
  if (slot < 0 || total > SUPLAN_MAX_RESOURCE_BINDINGS)
    return SUPLA_SUPLAN_RESULT_CAPACITY_EXCEEDED;
  std::unique_ptr<Destination> pending;
  if (count && !destination_) {
    pending.reset(allocateSupLan<Destination>());
    if (!pending) return SUPLA_SUPLAN_RESULT_CAPACITY_EXCEEDED;
  }
  uint8_t *record;
  if (!store.prepareRecord(SupLanPeerStore::Bindings, slot, length, &record))
    return SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR;
  record[0] = 2;
  memcpy(record + 1, encoded, 27);
  putUint64(record + 28, revision);
  record[36] = count;
  for (int i = 0; i < count; ++i) {
    const auto edge = request.binding(i);
    putUint32(record + 37 + 8 * i, edge.SourceChannelId);
    putUint32(record + 41 + 8 * i, edge.TargetChannelId);
  }
  const uint8_t mask = 1U << (slot % 8);
  commitPending_[slot / 8] |= mask;
  if (!store.save()) return SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR;
  commitPending_[slot / 8] &= ~mask;
  if (pending) destination_.swap(pending);
  if (destination_) {
    memcpy(destination_->sets[slot].context, encoded, 27);
    destination_->sets[slot].used = count != 0;
    activate(slot, record + 36);
    if (!total) destination_.reset();
  }
  return SUPLA_SUPLAN_RESULT_OK;
}
bool ResourceBindingManager::loadRecords() {
  rightsRevision_ = 0;  // Binding sets change: recheck every peer.
  if (!associations_ || !associations_->identity() ||
      associations_->identity()->fullScopeFenced()) return false;
  const auto now = millis();
  if (loadAttempted_ && static_cast<uint32_t>(now - loadRetryMs_) < 1000)
    return false;
  loadAttempted_ = true;
  loadRetryMs_ = now;
  SupLanPeerStore store(Storage::ConfigInstance());
  if (!store.load()) return false;
  clearDestination();
  if (store.hasBindings()) {
    if (!destination_) destination_.reset(allocateSupLan<Destination>());
    if (!destination_) return false;
    for (int i = 0; i < SUPLAN_MAX_PERSISTENT_PEERS; ++i) {
      size_t size = 0;
      const auto bytes = store.get(SupLanPeerStore::Bindings, i, &size);
      if (!bytes || !bytes[36]) continue;
      memcpy(destination_->sets[i].context, bytes + 1, 27);
      destination_->sets[i].used = true;
      activate(i, bytes + 36);
    }
  }
  loaded_ = true;
  return true;
}
void ResourceBindingManager::authorizationReplacing(
    const SupLan::PeerContext &context, const SupLan::AclEntry *expected,
    uint16_t count) {
  rightsRevision_ = 0;  // Binding sets change: recheck every peer.
  if (!destination_) return;
  // Persistence already committed. Prune existing RAM only: reconstruction
  // belongs to iterate(), and cannot make this post-commit step fail.
  uint8_t encoded[27];
  SupLan::encodePeerContext(&context, encoded);
  for (int slot = 0; slot < SUPLAN_MAX_PERSISTENT_PEERS; ++slot) {
    if (!destination_->sets[slot].used) continue;
    SupLan::PeerContext old;
    if (!SupLan::decodePeerContext(destination_->sets[slot].context, &old) ||
        !sameRelation(context, old)) continue;
    bool retained = false;
    for (int i = 0; i < SUPLAN_MAX_RESOURCE_BINDINGS; ++i) {
      auto &entry = destination_->contributors[i];
      if (!entry.source || entry.set != slot) continue;
      bool allowed = false;
      if (!memcmp(encoded, destination_->sets[slot].context, 27)) {
        for (int j = 0; j < count; ++j) {
          allowed = allowed ||
              ((expected[j].permissions & (SupLan::kPermissionRead |
                                            SupLan::kPermissionControl)) &&
               ((expected[j].resource.type == SupLan::kResourceTypeChannel &&
                 expected[j].resource.id == entry.source) ||
                (expected[j].resource.type == SupLan::kResourceTypeDevice &&
                 expected[j].resource.id == context.source.nodeId)));
        }
      }
      if (allowed) {
        retained = true;
      } else {
        if (resources_) resources_->remove(0x40000 + i);
        entry = {};
      }
    }
    destination_->sets[slot].used = retained;
  }
  if (!bindingCount()) destination_.reset();
}
void ResourceBindingManager::refreshContributors(uint32_t now) {
  if (!destination_) return;
  const auto identity = associations_ ? associations_->identity() : nullptr;
  const uint32_t identityRevision = identity ? identity->revision() : 0;
  const uint32_t topology = Channel::registrationGeneration();
  const uint32_t aggregators = Control::RelayHvacAggregator::topologyRevision();
  const bool rightsChanged = peers_->revision() != rightsRevision_;
  const bool reconcile = contributorsDirty_ || rightsChanged ||
      identityRevision != contributorIdentityRevision_ ||
      topology != contributorTopologyRevision_ ||
      aggregators != aggregatorRevision_ ||
      resources_->admissionGeneration() != admissionGeneration_ ||
      (retryContributors_ &&
       static_cast<int32_t>(now - contributorRetryMs_) >= 0);
  if (!reconcile && !samplesDirty_) return;
  contributorsDirty_ = samplesDirty_ = false;
  if (rightsChanged) {
    rightsRevision_ = peers_->revision();
    for (auto &entry : destination_->contributors) entry.peer = kPeerUnknown;
  }
  if (reconcile) retryContributors_ = false;
  // Restore READ demand offline. Only fresh samples can drive the output.
  for (int i = 0; i < SUPLAN_MAX_RESOURCE_BINDINGS; ++i) {
    auto &entry = destination_->contributors[i];
    if (!entry.source) continue;
    if (reconcile && entry.peer == kPeerUnknown) {
      const auto peer = peerForSet(entry.set);
      entry.peer = peer >= 0 && peers_->authorize(peer,
          {SupLan::kResourceTypeChannel, entry.source}, SupLan::kPermissionRead)
          ? static_cast<uint8_t>(peer) : kPeerDenied;
    }
    if (reconcile && (entry.peer == kPeerDenied ||
        targetNumber(entry.target, &entry.number) < 0)) {
      resources_->remove(0x40000 + i);
      entry.active = false;
      // Not a Channel number: sample-only passes skip this entry as well.
      if (entry.peer != kPeerDenied) entry.number = kNoTarget;
      continue;
    }
    if (reconcile && !resources_->consume({
        static_cast<uint32_t>(0x40000 + i),
        {SupLan::kResourceTypeChannel, entry.source},
        SupLan::kPermissionRead})) {
      retryContributors_ = true;
      continue;
    }
    if (entry.peer == kPeerDenied || entry.number == kNoTarget) continue;
    const auto state =
        resources_->state({SupLan::kResourceTypeChannel, entry.source}, now);
    THVACValue value;
    if (state.availableFor(ChannelCapability::HvacDemand) &&
        state.hvac(&value)) {
      entry.freshMs = state.receivedMs();
      entry.active = value.Flags & (SUPLA_HVAC_VALUE_FLAG_HEATING |
                                    SUPLA_HVAC_VALUE_FLAG_COOLING);
    }
  }
  contributorIdentityRevision_ = identityRevision;
  contributorTopologyRevision_ = topology;
  aggregatorRevision_ = aggregators;
  // Admission in this pass changes the generation itself. Retain the final
  // one; later releases/readiness changes retry previously rejected owners.
  admissionGeneration_ = resources_->admissionGeneration();
  if (reconcile) contributorRetryMs_ = now + 1000;
}

void ResourceBindingManager::iterate(uint32_t now) {
  if (!loaded_ && !loadRecords()) return;
  refreshContributors(now);
}
RelayBindingStatus ResourceBindingManager::relayBindingStatus(
    uint8_t target) const {
  if (!loaded_ || !associations_ || !associations_->identity() ||
      associations_->identity()->fullScopeFenced()) {
    return RelayBindingStatus::Unknown;
  }
  if (!destination_) return RelayBindingStatus::None;
  const auto channel = Channel::GetByChannelNumber(target);
  if (!channel) return RelayBindingStatus::None;
  if (channel->getChannelType() != SUPLA_CHANNELTYPE_RELAY ||
      (channel->getDefaultFunction() != SUPLA_CHANNELFNC_PUMPSWITCH &&
       channel->getDefaultFunction() !=
           SUPLA_CHANNELFNC_HEATORCOLDSOURCESWITCH))
    return RelayBindingStatus::None;
  const uint32_t targetId = channel->getServerChannelId();
  // With no mapping, an empty durable topology proves None. Otherwise its
  // provenance is uncertain; never guess a binding from a reused local number.
  if (!targetId) return bindingCount() ? RelayBindingStatus::Unknown
                                      : RelayBindingStatus::None;
  for (const auto &entry : destination_->contributors) {
    if (!entry.source || entry.target != targetId) continue;
    SupLan::PeerContext context;
    const auto &set = destination_->sets[entry.set];
    if (!SupLan::decodePeerContext(set.context, &context))
      return RelayBindingStatus::Unknown;
    if (!associations_->identity()->identityAvailable())
      return RelayBindingStatus::Unknown;
    if (context.destination.nodeId != static_cast<uint32_t>(
            associations_->identity()->serverDeviceId())) continue;
    return RelayBindingStatus::Configured;
  }
  return RelayBindingStatus::None;
}
bool ResourceBindingManager::relayDemand(uint8_t target, bool *configured) {
  bool demand = false;
  if (configured) *configured = false;
  if (!destination_) return false;
  if (!associations_ || !associations_->identity() ||
      associations_->identity()->identityTransition()) return false;
  const auto channel = Channel::GetByChannelNumber(target);
  if (!channel) return false;
  uint8_t hint = target;
  const uint32_t id = channel->getServerChannelId();
  if (targetNumber(id, &hint) != target) return false;
  refreshContributors(millis());
  for (int index = 0; index < SUPLAN_MAX_RESOURCE_BINDINGS; ++index) {
    const auto &entry = destination_->contributors[index];
    if (!entry.source || entry.target != id) continue;
    if (entry.peer == kPeerDenied || entry.peer == kPeerUnknown) continue;
    // Mutable role/context changes need no PeerTable revision bump.
    const auto peer = peers_->get(entry.peer);
    const auto &set = destination_->sets[entry.set];
    if (!peer || !peer->destination ||
        memcmp(peer->contextBytes, set.context, sizeof(set.context))) continue;
    if (configured) *configured = true;
    if (!resources_->hasConsumer(0x40000 + index)) continue;
    const auto state = resources_->state(
        {SupLan::kResourceTypeChannel, entry.source}, millis());
    THVACValue value;
    const bool usable = state.availableFor(ChannelCapability::HvacDemand) &&
                        state.hvac(&value);
    demand = demand || (usable
        ? (value.Flags & (SUPLA_HVAC_VALUE_FLAG_HEATING |
                          SUPLA_HVAC_VALUE_FLAG_COOLING)) != 0
        : entry.active && millis() - entry.freshMs < 900000);
  }
  return demand;
}
}  // namespace Device
}  // namespace Supla
#endif  // !ARDUINO_ARCH_AVR
