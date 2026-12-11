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
const uint8_t kInstalled = 3;
const uint8_t kRejected = 24;
const uint8_t kCapacity = 26;
}  // namespace

ResourceBindingManager::ResourceBindingManager(SupLan::PeerTable *peers,
    SupLan::Runtime *runtime, RemoteResourceManager *resources,
    RemoteAccessPort *port)
    : peers_(peers), runtime_(runtime), resources_(resources), port_(port) {
  attachRuntime(runtime);
}
ResourceBindingManager::~ResourceBindingManager() {
  clearDestination();
}
void ResourceBindingManager::attachRuntime(SupLan::Runtime *runtime) {
  retry_.length = 0;
  runtime_ = runtime;
}
void ResourceBindingManager::invalidateServerScope() {
  rightsRevision_ = 0;  // Binding sets change: recheck every peer.
  configChanged();
  if (pendingIntent_ >= 0 && port_) port_->cancelShare();
  pendingIntent_ = -1;
  const auto retryPeer = peers_->get(retry_.peerIndex);
  if (!retryPeer || retryPeer->contextBytes[0] == SupLan::kAuthorityServer)
    retry_.length = 0;
  if (intents_) {
    for (auto &intent : intents_->entries) intent = {};
  }
  intentOverflow_ = false;
  for (auto &sent : sent_) sent = {};
  clearDestination(true);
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
    const bool local = entry.source &&
        destination_->sets[entry.set].context[0] == SupLan::kAuthorityLocal;
    if (entry.source && !(migration.record[2] && local) &&
        removed(entry.target)) {
      if (resources_) resources_->remove(0x40000 + i);
      entry = {};
    }
  }
  for (int i = 0; intents_ && i < SUPLAN_MAX_BINDING_INTENTS; ++i) {
    auto &intent = intents_->entries[i];
    if (intent.source && (removed(intent.source) || removed(intent.target))) {
      if (pendingIntent_ == i) {
        if (port_) port_->cancelShare();
        pendingIntent_ = -1;
      }
      intent = {};
    }
  }
  // A retry contains an old complete set. Rebuild through the existing path.
  retry_.length = 0;
  for (auto &sent : sent_) sent = {};
  if (!destination_) return;
  for (int slot = 0; slot < SUPLAN_MAX_PERSISTENT_PEERS; ++slot) {
    bool retained = false;
    for (const auto &entry : destination_->contributors)
      retained = retained || (entry.source && entry.set == slot);
    if (!retained) destination_->sets[slot] = {};
  }
}
void ResourceBindingManager::attachAssociations(ServerAssociations *state) {
  rightsRevision_ = 0;  // Binding sets change: recheck every peer.
  configChanged();
  clearDestination();
  associations_ = state;
  loaded_ = false;
  loadAttempted_ = false;
}
void ResourceBindingManager::clearDestination(bool keepLocal) {
  if (!destination_) return;
  for (auto &set : destination_->sets) {
    SupLan::PeerContext context = {};
    if (keepLocal && set.used &&
        SupLan::decodePeerContext(set.context, &context) &&
        context.authorityType == SupLan::kAuthorityLocal) continue;
    set = {};
  }
  for (int i = 0; i < SUPLAN_MAX_RESOURCE_BINDINGS; ++i) {
    auto &entry = destination_->contributors[i];
    if (!entry.source || destination_->sets[entry.set].used) continue;
    if (resources_) resources_->remove(0x40000 + i);
    entry = {};
  }
}
int ResourceBindingManager::bindingCount() const {
  if (!destination_) return 0;
  int count = 0;
  for (const auto &entry : destination_->contributors)
    if (entry.source) ++count;
  return count;
}
bool ResourceBindingManager::sessionNeeded(uint8_t peer) const {
  const auto owner = peers_->get(peer);
  return associations_ && associations_->identity() &&
      associations_->identity()->serverSyncComplete() && owner &&
      !owner->destination && peers_->hasActiveGrants(peer);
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
bool ResourceBindingManager::validateBody(uint8_t peer, const uint8_t *body,
                                         size_t size) const {
  if (!body || !size || size != 1U + body[0] * 12U) return false;
  for (uint16_t i = 0; i < body[0]; ++i) {
    const auto entry = body + 1 + 12 * i;
    const SupLan::ResourceId source = {entry[1], SupLan::getUint32(entry + 2)};
    if (entry[0] != 1 || entry[11] != 0 ||
        source.type != SupLan::kResourceTypeChannel || !source.id ||
        source.id > INT32_MAX || entry[6] != SupLan::kResourceTypeChannel ||
        !peers_->authorize(peer, source, SupLan::kPermissionRead) ||
        targetNumber(SupLan::getUint32(entry + 7)) < 0) return false;
    for (uint16_t j = 0; j < i; ++j)
      if (!memcmp(entry, body + 1 + 12 * j, 12)) return false;
  }
  return true;
}
void ResourceBindingManager::activate(uint8_t set, const uint8_t *body) {
  rightsRevision_ = 0;  // Binding sets change: recheck every peer.
  // Preserve genuinely fresh sample history only for retained exact bindings.
  for (int i = 0; i < SUPLAN_MAX_RESOURCE_BINDINGS; ++i) {
    auto &old = destination_->contributors[i];
    if (!old.source || old.set != set) continue;
    bool retained = false;
    for (int j = 0; j < body[0]; ++j) {
      const auto entry = body + 1 + 12 * j;
      retained = retained || (old.source == SupLan::getUint32(entry + 2) &&
                              old.target == SupLan::getUint32(entry + 7));
    }
    if (!retained) {
      if (resources_) resources_->remove(0x40000 + i);
      old = {};
    }
  }
  for (int j = 0; j < body[0]; ++j) {
    const auto wire = body + 1 + 12 * j;
    const auto source = SupLan::getUint32(wire + 2);
    const auto target = SupLan::getUint32(wire + 7);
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
bool ResourceBindingManager::persist(uint8_t set, const uint8_t *context,
                                     const uint8_t *body, size_t size) {
  SupLanPeerStore store(Storage::ConfigInstance());
  const size_t length = body[0] ? size + 28 : 0;
  uint8_t *record;
  if (!store.load(length ? length + 4 : 0) ||
      !store.prepareRecord(SupLanPeerStore::Bindings, set, length, &record))
    return false;
  if (length) {
    record[0] = 1;
    memcpy(record + 1, context, 27);
    memcpy(record + 28, body, size);
  }
  return store.save();
}
uint8_t ResourceBindingManager::accept(uint8_t peer, const uint8_t *body,
                                      size_t size) {
  if (!loaded_ && !loadRecords()) return kRejected;
  const auto owner = peers_->get(peer);
  if (!owner || !owner->destination || !validateBody(peer, body, size))
    return kRejected;
  if (body[0] > SUPLAN_MAX_BINDINGS_PER_PEER) return kCapacity;
  if (!destination_) {
    if (!body[0]) return kInstalled;
    destination_.reset(allocateSupLan<Destination>());
    if (!destination_) return kCapacity;
  }
  int slot = -1;
  for (int i = 0; i < SUPLAN_MAX_PERSISTENT_PEERS; ++i) {
    const auto &set = destination_->sets[i];
    if (set.used && !memcmp(set.context, owner->contextBytes,
                            sizeof(set.context))) {
      slot = i;
      break;
    }
  }
  if (!body[0] && slot < 0) return kInstalled;
  int previousCount = 0;
  for (const auto &entry : destination_->contributors)
    if (entry.source && entry.set == slot) ++previousCount;
  if (bindingCount() - previousCount + body[0] > SUPLAN_MAX_RESOURCE_BINDINGS)
    return kCapacity;
  // Sources repeat their complete set once a minute. An identical one is
  // already installed durably, so it is acknowledged without another write.
  bool installed = slot >= 0 && previousCount == body[0];
  for (int j = 0; installed && j < body[0]; ++j) {
    const auto wire = body + 1 + 12 * j;
    bool found = false;
    for (const auto &entry : destination_->contributors)
      found = found || (entry.set == slot &&
          entry.source == SupLan::getUint32(wire + 2) &&
          entry.target == SupLan::getUint32(wire + 7));
    installed = found;
  }
  if (installed) return kInstalled;
  if (slot < 0) {
    for (int i = 0; i < SUPLAN_MAX_PERSISTENT_PEERS; ++i)
      if (!destination_->sets[i].used) {
        slot = i;
        break;
      }
  }
  if (slot < 0) return kCapacity;
  if (!persist(slot, owner->contextBytes, body, size)) return 0;
  memcpy(destination_->sets[slot].context, owner->contextBytes, 27);
  destination_->sets[slot].used = body[0] != 0;
  activate(slot, body);
  return kInstalled;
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
      if (!bytes) continue;
      memcpy(destination_->sets[i].context, bytes + 1, 27);
      destination_->sets[i].used = true;
      activate(i, bytes + 28);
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
}
void ResourceBindingManager::addIntent(uint32_t source, uint32_t target) {
  Intent *slot = nullptr;
  for (auto &entry : intents_->entries) {
    if (entry.source == source && entry.target == target) {
      entry.retained = true;
      return;
    }
    if (!entry.source) slot = &entry;
  }
  if (slot) {
    *slot = {};
    slot->source = source;
    slot->target = target;
    slot->retained = true;
  } else {
    intentOverflow_ = true;
  }
}
void ResourceBindingManager::collectIntents() {
  const auto identity = associations_->identity();
  intentOverflow_ = false;
  if (intents_) {
    for (auto &intent : intents_->entries) intent.retained = false;
  }
  for (int n = 0; n < 255; ++n) {
    const auto element = Element::getElementByChannelNumber(n);
    const auto hvac = element ? element->getHvacBase() : nullptr;
    if (!hvac) continue;
    uint32_t source;
    if (!identity->reverse(n, &source)) continue;
    for (uint8_t field = 0; field < 2; ++field) {
      const auto reference = hvac->bindingTarget(field);
      const auto resolved = resolveChannelReference(reference, identity);
      if (resolved.kind != ChannelResolutionKind::kRemote) continue;
      if (!intents_) {
        intents_.reset(allocateSupLan<IntentTable>());
        if (!intents_) {
          // A failed discovery must never withdraw existing remote bindings.
          configDirty_ = true;
          return;
        }
      }
      addIntent(source, reference.id);
    }
  }
  if (!intents_) return;
  for (int i = 0; i < SUPLAN_MAX_BINDING_INTENTS; ++i) {
    auto &intent = intents_->entries[i];
    if (intent.source && !intent.retained && i != pendingIntent_) {
      intent = {};
      // An obsolete slot may have prevented admitting a new target above.
      if (intentOverflow_) configChanged();
    }
  }
}
void ResourceBindingManager::ensureShareResult(
    const TSD_SuplaEnsureResourceShareResult &result) {
  if (pendingIntent_ < 0) return;
  auto &intent = intents_->entries[pendingIntent_];
  intent.destination = result.Result == SUPLA_SUPLAN_RESULT_OK &&
      result.DestinationDeviceId > 0 ? result.DestinationDeviceId : 0;
  // A denied relation is BLOCKED, not an indefinitely unresolved route.
  // It cannot contribute a binding or hold unrelated provisioned peers.
  intent.blocked = !intent.destination;
  if (result.Result == SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR) {
    intent.blocked = false;
    intent.attempted = false;
    intent.nextEnsure = millis() + 1000;
  }
  if (!intent.retained) configChanged();
  pendingIntent_ = -1;
}
void ResourceBindingManager::acknowledged(uint8_t peer, uint8_t result) {
  if (result != kInstalled) {
    sent_[peer].attempted = false;
    sent_[peer].time = millis();
  }
}
bool ResourceBindingManager::hasCompleteIntents(uint8_t peer) const {
  if (!intentOverflow_) return true;
  const auto identity = associations_ ? associations_->identity() : nullptr;
  if (!identity) return false;
  // An omitted target has no resolved owner. Only a peer whose ACL excludes
  // its Source can safely receive a complete snapshot without that target.
  // Rescan canonical config rather than store another routing table.
  for (int n = 0; n < 255; ++n) {
    const auto element = Element::getElementByChannelNumber(n);
    const auto hvac = element ? element->getHvacBase() : nullptr;
    uint32_t source;
    if (!hvac || !identity->reverse(n, &source) ||
        !peers_->authorize(peer, {SupLan::kResourceTypeChannel, source},
                           SupLan::kPermissionRead)) continue;
    for (uint8_t field = 0; field < 2; ++field) {
      const auto reference = hvac->bindingTarget(field);
      if (resolveChannelReference(reference, identity).kind !=
          ChannelResolutionKind::kRemote) continue;
      bool present = false;
      for (const auto &intent : intents_->entries)
        present = present || (intent.retained && intent.source == source &&
                              intent.target == reference.id);
      if (!present) return false;
    }
  }
  return true;
}
void ResourceBindingManager::sendDesired(uint32_t now) {
  if (!runtime_ || runtime_->bindingsInFlight()) return;
  for (int peer = 0; peer < SUPLAN_MAX_PERSISTENT_PEERS; ++peer) {
    const auto owner = peers_->get(peer);
    if (!owner || owner->destination || !peers_->hasActiveGrants(peer))
      continue;
    if (!hasCompleteIntents(peer)) continue;
    SupLan::PeerContext context;
    if (!SupLan::decodePeerContext(owner->contextBytes, &context)) continue;
    uint8_t body[1 + 12 * SUPLAN_MAX_BINDINGS_PER_PEER] = {};
    bool overflow = false;
    // Wait for routing resolution before declaring an authoritative empty set.
    for (int i = 0; intents_ && i < SUPLAN_MAX_BINDING_INTENTS; ++i) {
      const auto &intent = intents_->entries[i];
      if (intent.source && intent.retained && !intent.destination &&
          !intent.blocked &&
          peers_->authorize(peer,
              {SupLan::kResourceTypeChannel, intent.source},
              SupLan::kPermissionRead)) {
        overflow = true;
        break;
      }
      if (!intent.source || !intent.retained || intent.blocked ||
          intent.destination != context.destination.nodeId)
        continue;
      if (!peers_->authorize(peer,
                             {SupLan::kResourceTypeChannel, intent.source},
                             SupLan::kPermissionRead)) {
        overflow = true;
        break;
      }
      if (body[0] == SUPLAN_MAX_BINDINGS_PER_PEER) {
        overflow = true;
        break;
      }
      auto wire = body + 1 + 12 * body[0]++;
      wire[0] = 1;
      wire[1] = wire[6] = SupLan::kResourceTypeChannel;
      SupLan::putUint32(wire + 2, intent.source);
      SupLan::putUint32(wire + 7, intent.target);
    }
    if (overflow) continue;
    uint32_t hash = 2166136261U;
    for (uint8_t byte : owner->contextBytes) hash = (hash ^ byte) * 16777619U;
    const size_t length = 1 + 12 * body[0];
    for (size_t i = 0; i < length; ++i) hash = (hash ^ body[i]) * 16777619U;
    auto &sent = sent_[peer];
    if (!sent.attempted && now - sent.time < 1000) continue;
    if (sent.attempted && sent.hash == hash && now - sent.time < 60000)
      continue;
    if (runtime_->sendBindings(peer, body, length)) {
      sent.hash = hash;
      sent.time = now;
      sent.attempted = true;
      return;
    }
  }
}
void ResourceBindingManager::serverReconnected() {
  if (!intents_) return;
  if (pendingIntent_ >= 0 && !intents_->entries[pendingIntent_].retained)
    configChanged();
  if (pendingIntent_ >= 0 && port_) port_->cancelShare();
  pendingIntent_ = -1;
  for (auto &intent : intents_->entries) {
    intent.attempted = false;
    intent.blocked = false;
    intent.nextEnsure = 0;
  }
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
  // Restore intents even without Server; binding persistence is not a value.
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
  if (!loaded_) return;
  refreshContributors(now);
  const auto identity = associations_->identity();
  if (!identity || !identity->serverSyncComplete()) return;
  // Lifecycle revisions also cover direct identity/topology API users.
  // Comparing them is constant-time; canonical HVAC discovery is event-driven.
  const auto revision = identity->revision();
  const auto topology = Channel::registrationGeneration();
  if (revision != identityRevision_ || topology != topologyRevision_) {
    identityRevision_ = revision;
    topologyRevision_ = topology;
    configChanged();
  }
  if (configDirty_) {
    configDirty_ = false;
    collectIntents();
    if (configDirty_) return;
  }
  if (pendingIntent_ >= 0 && static_cast<int32_t>(now - ensureDeadline_) >= 0) {
    if (port_) port_->cancelShare();
    auto &intent = intents_->entries[pendingIntent_];
    intent.attempted = false;
    intent.nextEnsure = now + 1000;
    if (!intent.retained) configChanged();
    pendingIntent_ = -1;
  }
  if (intents_ && pendingIntent_ < 0 && port_) {
    for (int i = 0; i < SUPLAN_MAX_BINDING_INTENTS; ++i) {
      auto &intent = intents_->entries[i];
      if (!intent.source || !intent.retained || intent.destination ||
          intent.attempted || static_cast<int32_t>(now - intent.nextEnsure) < 0)
        continue;
      TDS_SuplaEnsureResourceShare request = {};
      request.SourceResource.ResourceType = SupLan::kResourceTypeChannel;
      request.SourceResource.ResourceId = intent.source;
      request.DestinationResource.ResourceType = SupLan::kResourceTypeChannel;
      request.DestinationResource.ResourceId = intent.target;
      request.Permissions = SupLan::kPermissionRead;
      if (port_->share(request)) {
        pendingIntent_ = i;
        ensureDeadline_ = now + 10000;
        intent.attempted = true;
      } else {
        intent.nextEnsure = now + 1000;
      }
      break;
    }
  }
  sendDesired(now);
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
    if (context.authorityType == SupLan::kAuthorityServer) {
      if (!associations_->identity()->identityAvailable())
        return RelayBindingStatus::Unknown;
      if (context.destination.nodeId != static_cast<uint32_t>(
              associations_->identity()->serverDeviceId())) continue;
    }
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
