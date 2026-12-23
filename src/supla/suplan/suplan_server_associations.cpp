// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef ARDUINO_ARCH_AVR
#include <stdio.h>
#include <inttypes.h>
#include <supla/log_wrapper.h>
#include <string.h>
#include <supla/crypto.h>
#include <supla/channels/channel.h>
#include <supla/crc16.h>
#include <supla/storage/config.h>
#include <supla/suplan/bootstrap.h>
#include <supla/suplan/suplan_server_associations.h>
#include <supla/suplan/suplan_server_identity.h>
#include <supla/suplan/suplan_peer_store.h>
#include <suplan/suplan_crypto.h>
#include <suplan/suplan_wire.h>
#include <memory>

namespace {
using Supla::SupLan::PeerContext;
using Supla::SupLan::ResourceId;
PeerContext fromWire(const TSuplaSuplanPeerContext &wire) {
  return {wire.AuthorityType,
          wire.AuthorityId,
          {wire.SourceNodeIdNamespace, wire.SourceNodeId},
          {wire.DestinationNodeIdNamespace, wire.DestinationNodeId},
          wire.RootEpoch,
          wire.PeerGeneration};
}
bool sameRelation(const PeerContext &a, const PeerContext &b) {
  return a.authorityType == b.authorityType && a.authorityId == b.authorityId &&
         a.source.nameSpace == b.source.nameSpace &&
         a.source.nodeId == b.source.nodeId &&
         a.destination.nameSpace == b.destination.nameSpace &&
         a.destination.nodeId == b.destination.nodeId;
}
void seal(uint8_t *record, int size) {
  uint16_t crc = calculateCrc16(record, size - 2);
  record[size - 2] = crc;
  record[size - 1] = crc >> 8;
}
bool keyValid(const uint8_t *key) {
  if (!key) return false;
  bool zero = true;
  bool ones = true;
  for (int i = 0; i < 32; ++i) {
    zero = zero && key[i] == 0;
    ones = ones && key[i] == 0xff;
  }
  return !zero && !ones;
}
}  // namespace

namespace Supla {
namespace Device {
using namespace SupLan;  // NOLINT(build/namespaces)

namespace {
struct DecodedAcl {
  AclEntry entries[ServerAssociations::kMaxEntries];
};
}  // namespace

ServerAssociations *ServerAssociations::first_ = nullptr;
void ServerAssociations::scopeChanged(ServerIdentity *identity) {
  for (auto state = first_; state; state = state->next_)
    if (state->identity_ == identity) state->identityChanged();
}
void ServerAssociations::storageChanged(Config *config, bool bindings) {
  for (auto state = first_; state; state = state->next_) {
    if (state->config_ != config) continue;
    state->bindingsStored_ = bindings;
    state->removalPending_ = false;
  }
}
ServerAssociations::ServerAssociations(PeerTable *peers, Runtime *runtime)
    : peers_(peers), runtime_(runtime) {
  next_ = first_;
  first_ = this;
  memset(slots_, 0xff, sizeof(slots_));
}
ServerAssociations::~ServerAssociations() {
  auto link = &first_;
  while (*link && *link != this) link = &(*link)->next_;
  if (*link) *link = next_;
  if (peers_) {
    for (uint16_t i = 0; i < SUPLAN_MAX_PERSISTENT_PEERS; ++i) clear(i);
    peers_->setOwnershipCheck(nullptr, nullptr);
  }
}
void ServerAssociations::clear(uint8_t index) {
  if (slots_[index] != 0xff) {
    runtime_->clearPeer(index);
    peers_->removePeer(index);
    slots_[index] = 0xff;
  }
}

void ServerAssociations::refreshOwnership() {
  const uint32_t seen = identity_ ? identity_->revision() : 0;
  if (seen != ownershipSeen_) identityChanged();
}

bool ServerAssociations::owns(void *self, const PeerContext &context,
                              const ResourceId &resource) {
  auto state = static_cast<ServerAssociations *>(self);
  if (context.authorityType != kAuthorityServer) {
    return resource.type == kResourceTypeDevice
               ? resource.id == context.source.nodeId
               : resource.type == kResourceTypeChannel &&
                     (resource.id >> 16) == context.source.nodeId;
  }
  auto identity = state->identity_;
  if (!identity || !identity->identityAvailable() ||
      identity->identityTransition())
    return false;
  auto local = static_cast<uint32_t>(identity->serverDeviceId());
  if (context.source.nodeId == local) {
    if (context.rootEpoch != identity->rootEpoch()) return false;
    if (resource.type == kResourceTypeDevice) return resource.id == local;
    return resource.type == kResourceTypeChannel &&
           identity->resolve(resource.id).location ==
               ServerChannelLocation::kLocal;
  }
  if (context.destination.nodeId != local) return false;
  // Remote ownership is asserted by authenticated Source, whose matcher uses
  // its identity map. Destination additionally enforces its complete Expected.
  return resource.type == kResourceTypeDevice
             ? resource.id == context.source.nodeId
             : resource.type == kResourceTypeChannel && resource.id > 0 &&
                   resource.id <= INT32_MAX &&
                   identity->resolve(resource.id).location ==
                       ServerChannelLocation::kRemote;
}

uint8_t ServerAssociations::validate(const PeerContext &context,
                                     uint32_t revision,
                                     const AclEntry *entries,
                                     uint16_t count, bool destination) const {
  if (context.authorityType != kAuthorityServer) {
    return SUPLA_SUPLAN_RESULT_UNSUPPORTED;
  }
  if (!validPeerContext(&context) || context.authorityId != 0 ||
      context.source.nameSpace != kNodeIdDevice ||
      context.destination.nameSpace != kNodeIdDevice ||
      !context.source.nodeId || !context.destination.nodeId ||
      !context.rootEpoch || context.rootEpoch == UINT32_MAX ||
      !context.peerGeneration || context.source.nodeId > INT32_MAX ||
      context.destination.nodeId > INT32_MAX ||
      context.source.nodeId == context.destination.nodeId || !revision ||
      count > SUPLA_SUPLAN_MAX_ACL_ENTRIES)
    return SUPLA_SUPLAN_RESULT_INVALID_ARGUMENT;
  if (!identity_->identityAvailable()) return SUPLA_SUPLAN_RESULT_NOT_FOUND;
  auto local = static_cast<uint32_t>(identity_->serverDeviceId());
  if ((destination ? context.destination.nodeId : context.source.nodeId) !=
      local)
    return SUPLA_SUPLAN_RESULT_NOT_AUTHORIZED;
  if (!destination && context.rootEpoch != identity_->rootEpoch()) {
    return SUPLA_SUPLAN_RESULT_ROOT_EPOCH_MISMATCH;
  }
  if (count > kMaxEntries) return SUPLA_SUPLAN_RESULT_CAPACITY_EXCEEDED;
  for (uint16_t i = 0; i < count; ++i) {
    const auto &entry = entries[i];
    if (entry.resource.type != kResourceTypeChannel &&
        entry.resource.type != kResourceTypeDevice) {
      return SUPLA_SUPLAN_RESULT_UNSUPPORTED;
    }
    if (!entry.resource.id || entry.resource.id > INT32_MAX ||
        !entry.permissions || (entry.permissions & ~7) ||
        ((entry.permissions & kPermissionControl) &&
         (entry.permissions & kPermissionRead))) {
      return SUPLA_SUPLAN_RESULT_INVALID_ARGUMENT;
    }
    if (i && (entries[i - 1].resource.type > entry.resource.type ||
              (entries[i - 1].resource.type == entry.resource.type &&
               entries[i - 1].resource.id >= entry.resource.id))) {
      return SUPLA_SUPLAN_RESULT_INVALID_ARGUMENT;
    }
    if (entry.resource.type == kResourceTypeDevice) {
      if (entry.resource.id != context.source.nodeId) {
        return SUPLA_SUPLAN_RESULT_NOT_AUTHORIZED;
      }
    } else if (!destination) {
      // Provisioning may run behind a transition barrier using the NEW map.
      bool found = false;
      for (auto ch = Channel::Begin(); ch; ch = ch->next()) {
        found = found || ch->getServerChannelId() == entry.resource.id;
      }
      if (!found) return SUPLA_SUPLAN_RESULT_NOT_AUTHORIZED;
    } else {
      for (auto ch = Channel::Begin(); ch; ch = ch->next()) {
        if (ch->getServerChannelId() == entry.resource.id) {
          return SUPLA_SUPLAN_RESULT_NOT_AUTHORIZED;
        }
      }
    }
  }
  return SUPLA_SUPLAN_RESULT_OK;
}

uint8_t ServerAssociations::persist(int &slot, const PeerContext &context,
                                    uint32_t revision, const AclEntry *entries,
                                    uint8_t count, bool destination,
                                    const uint8_t *key) {
  constexpr uint8_t error = SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR;
  const int prefix = destination ? kDestinationPrefix : kSourcePrefix;
  const int size = count ? prefix + 6 * count + 2 : 0;
  SupLanPeerStore store(config_);
  if (!store.load(size ? size + 4 : 0)) return error;
  const auto previousSize = store.size();
  const auto result = store.discardAssociations(
      identity_->serverDeviceId(), identity_->rootEpoch(), context,
      count ? 0 : revision);
  if (result != SUPLA_SUPLAN_RESULT_OK) return result;
  if (destination && !store.prune(context, entries, count)) return error;
  if (!count && slot < 0) {
    // Both operations above only remove records on revocation. A failed
    // commit can leave the removal visible in RAM but missing on disk.
    if (store.size() == previousSize && !removalPending_)
      return SUPLA_SUPLAN_RESULT_OK;
    removalPending_ = !store.save();
    return removalPending_ ? error : SUPLA_SUPLAN_RESULT_OK;
  }
  if (slot < 0) {
    for (uint16_t candidate = 0; candidate < SUPLAN_MAX_PERSISTENT_PEERS;
         ++candidate) {
      size_t length = 0;
      if (store.get(SupLanPeerStore::Source, candidate, &length)) continue;
      bool used = false;
      for (const auto occupied : slots_) used = used || occupied == candidate;
      if (!used) {
        slot = candidate;
        break;
      }
    }
  }
  const auto type = destination ? SupLanPeerStore::Destination
                                : SupLanPeerStore::Source;
  uint8_t *record;
  if (slot < 0 || !store.prepareRecord(type, slot, size, &record)) return error;
  if (count) {
    record[0] = 1;
    record[1] = type;
    encodePeerContext(&context, record + 2);
    putUint32(record + 29, revision);
    record[33] = count;
    if (destination) memcpy(record + kSourcePrefix, key, kKeySize);
    for (uint8_t i = 0; i < count; ++i) {
      auto entry = record + prefix + 6 * i;
      entry[0] = entries[i].resource.type;
      putUint32(entry + 1, entries[i].resource.id);
      entry[5] = entries[i].permissions;
    }
    seal(record, size);
  }
  return store.save() ? SUPLA_SUPLAN_RESULT_OK : error;
}

bool ServerAssociations::decodeRecord(const uint8_t *record,
                                      PeerContext *context,
                                      AclEntry *entries) const {
  // The store checked structure, CRC and totals. Recheck live ownership.
  decodePeerContext(record + 2, context);
  const bool destination = record[1] == SupLanPeerStore::Destination;
  const int prefix = destination ? kDestinationPrefix : kSourcePrefix;
  const uint8_t count = record[33];
  if (count > kMaxEntries) return false;
  for (uint8_t i = 0; i < count; ++i) {
    const auto entry = record + prefix + 6 * i;
    entries[i] = {{entry[0], getUint32(entry + 1)}, entry[5]};
  }
  return validate(*context, getUint32(record + 29), entries, count,
                  destination) == SUPLA_SUPLAN_RESULT_OK;
}

void ServerAssociations::load(Config *config, ServerIdentity *identity) {
  for (uint16_t i = 0; i < SUPLAN_MAX_PERSISTENT_PEERS; ++i) clear(i);
  config_ = config;
  identity_ = identity;
  if (peers_) peers_->ownershipChanged();
  storageReady_ = false;
  loadAttempted_ = true;
  loadRetryMs_ = runtime_ ? runtime_->nowMs() : 0;
  if (!available() || !identity_->retryLegacyCleanup()) return;
  peers_->setOwnershipCheck(owns, this);
  runtime_->setLocalAddress(
      {kNodeIdDevice, static_cast<uint32_t>(identity_->serverDeviceId())});
  SupLanPeerStore store(config_);
  if (!store.load()) return;
  storageReady_ = true;
  bindingsStored_ = store.hasBindings();
  if (identity_->fullScopeFenced()) return;
  std::unique_ptr<DecodedAcl> acl;
  for (uint16_t slot = 0; slot < SUPLAN_MAX_PERSISTENT_PEERS; ++slot) {
    size_t length = 0;
    const auto record = store.get(SupLanPeerStore::Source, slot, &length);
    if (!record) continue;
    if (!acl) {
      acl.reset(allocateSupLan<DecodedAcl>());
      if (!acl) {
        storageReady_ = false;
        return;
      }
    }
    PeerContext context = {};
    if (!decodeRecord(record, &context, acl->entries)) continue;
    const bool destination = record[1] == SupLanPeerStore::Destination;
    const auto revision = getUint32(record + 29);
    const auto count = record[33];
    uint8_t index = 0;
    bool added =
        destination
            ? peers_->addPeer(&context, record + kSourcePrefix, revision,
                              acl->entries, count, &index, true)
            : peers_->addPeerFromRoot(&context, identity_->rootKey(), revision,
                                      acl->entries, count, &index);
    if (added) {
      slots_[index] = slot;
    }
    SUPLA_LOG_INFO("SupLAN association restored peer=%u role=%s revision=%"
        PRIu32 " resources=%u result=%s", index,
        destination ? "Destination" : "Source", revision, count,
        added ? "OK" : "REJECTED");
  }
}

void ServerAssociations::retryLoad(uint32_t now) {
  if (storageReady_) return;
  // Use the same live monotonic clock as load(), not an older loop timestamp.
  if (runtime_) now = runtime_->nowMs();
  if (!loadAttempted_ || static_cast<uint32_t>(now - loadRetryMs_) >= 1000)
    load(config_, identity_);
}

bool ServerAssociations::reloadSourceRights(ServerIdentity *identity) {
  for (auto state = first_; state; state = state->next_) {
    if (state->identity_ != identity || !state->available()) continue;
    if (state->busy_) return false;
    SupLanPeerStore store(state->config_);
    if (!store.load()) return false;
    std::unique_ptr<DecodedAcl> acl;
    for (uint16_t i = 0; i < SUPLAN_MAX_PERSISTENT_PEERS; ++i) {
      const auto peer = state->peers_->get(i);
      if (!peer || state->slots_[i] == 0xff) continue;
      if (!acl) acl.reset(allocateSupLan<DecodedAcl>());
      size_t length = 0;
      const auto record = store.get(SupLanPeerStore::Source, state->slots_[i],
                                    &length);
      PeerContext context = {};
      if (!acl || !record ||
          !state->decodeRecord(record, &context, acl->entries) ||
          getUint32(record + 29) != peer->aclRevision ||
          memcmp(peer->contextBytes, record + 2, kPeerContextSize))
        return false;
      if (record[1] == SupLanPeerStore::Destination) continue;
      const auto count = record[33];
      if (state->peers_->sameAcl(i, acl->entries, count)) continue;
      // Cancel pending operations, keeping credential/revision and slot stable.
      state->runtime_->clearPeer(i);
      if (!state->peers_->restrictAcl(i, acl->entries, count)) return false;
    }
  }
  return true;
}

void ServerAssociations::identityChanged() {
  if (!available()) return;
  const auto revision = identity_->revision();
  if (ownershipSeen_ != revision) {
    ownershipSeen_ = revision;
    peers_->ownershipChanged();
  }
  runtime_->setLocalAddress(
      {kNodeIdDevice, static_cast<uint32_t>(identity_->serverDeviceId())});
  for (uint16_t i = 0; i < SUPLAN_MAX_PERSISTENT_PEERS; ++i) {
    auto peer = peers_->get(i);
    if (!peer) continue;
    PeerContext context = {};
    decodePeerContext(peer->contextBytes, &context);
    if (identity_->fullScopeFenced() &&
        context.authorityType == kAuthorityServer) {
      runtime_->clearPeer(i);
      peers_->removePeer(i);
      slots_[i] = 0xff;
      continue;
    }
    if (slots_[i] == 0xff) continue;
    uint32_t local = static_cast<uint32_t>(identity_->serverDeviceId());
    // Authority roles come from the immutable context, not a mutable hint.
    const bool destination = context.destination.nodeId == local;
    if ((destination ? context.destination.nodeId : context.source.nodeId) !=
            local ||
        (!destination && context.rootEpoch != identity_->rootEpoch())) {
      clear(i);
    } else if (!owns(this, context,
                     {kResourceTypeDevice, context.source.nodeId})) {
      runtime_->clearPeer(i);
    }
  }
}

uint8_t ServerAssociations::apply(const TSuplaSuplanPeerContext &wire,
                                  uint32_t revision,
                                  const TSuplaSuplanAclEntry *entries,
                                  uint16_t count, bool destination,
                                  const uint8_t *key) {
  if (!available()) return SUPLA_SUPLAN_RESULT_UNSUPPORTED;
  if (!storageReady_) return SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR;
  if (busy_) return SUPLA_SUPLAN_RESULT_INVALID_ARGUMENT;
  PeerContext context = fromWire(wire);
  // Revocation and oversized requests need no workspace. validate() rejects
  // oversized counts before reading entries, preserving error precedence.
  std::unique_ptr<DecodedAcl> acl;
  if (count && count <= kMaxEntries) {
    acl.reset(allocateSupLan<DecodedAcl>());
    if (!acl) return SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR;
    for (uint16_t i = 0; i < count; ++i) {
      acl->entries[i] = {{entries[i].ResourceType, entries[i].ResourceId},
                         entries[i].Permissions};
    }
  }
  const auto decoded = acl ? acl->entries : nullptr;
  uint8_t result = validate(context, revision, decoded, count, destination);
  if (result != SUPLA_SUPLAN_RESULT_OK) return result;
  int index = -1;
  bool exact = false;
  for (uint16_t i = 0; i < SUPLAN_MAX_PERSISTENT_PEERS; ++i) {
    const PeerRecord *peer = peers_->get(i);
    PeerContext stored = {};
    if (!peer || slots_[i] == 0xff ||
        !decodePeerContext(peer->contextBytes, &stored) ||
        !sameRelation(context, stored))
      continue;
    index = i;
    if (context.rootEpoch == stored.rootEpoch) {
      if (context.peerGeneration < stored.peerGeneration) {
        return SUPLA_SUPLAN_RESULT_STALE_GENERATION;
      }
      exact = context.peerGeneration == stored.peerGeneration;
    }
    break;
  }
  const PeerRecord *old = index < 0 ? nullptr : peers_->get(index);
  if (exact && revision < old->aclRevision) {
    return SUPLA_SUPLAN_RESULT_STALE_REVISION;
  }
  bool identical = false;
  if (exact && revision == old->aclRevision) {
    identical = peers_->sameAcl(index, decoded, count);
    if (!identical ||
        (destination && key && memcmp(key, old->peerKey, kKeySize))) {
      return SUPLA_SUPLAN_RESULT_REVISION_CONFLICT;
    }
  }
  if (destination && count && !key && !exact) {
    return SUPLA_SUPLAN_RESULT_PEER_KEY_REQUIRED;
  }
  if (destination && count && key && !keyValid(key)) {
    return SUPLA_SUPLAN_RESULT_INVALID_ARGUMENT;
  }
  if (exact && destination && key && memcmp(key, old->peerKey, kKeySize)) {
    return SUPLA_SUPLAN_RESULT_REVISION_CONFLICT;
  }
  if (identical) {
    return SUPLA_SUPLAN_RESULT_OK;
  }
  // A failed first commit may have stored a grant without activating it.
  if (!count && index < 0) {
    int slot = -1;
    busy_ = true;
    result = persist(slot, context, revision, nullptr, 0, destination, nullptr);
    busy_ = false;
    return result;
  }
  if (count + peers_->entryCount(destination) - (old ? old->aclCount : 0) >
      (destination ? SUPLAN_MAX_TOTAL_EXPECTED_ENTRIES
                   : SUPLAN_MAX_TOTAL_ACL_ENTRIES)) {
    return SUPLA_SUPLAN_RESULT_CAPACITY_EXCEEDED;
  }
  if (count && index < 0 && peers_->freeSlot() < 0) {
    return SUPLA_SUPLAN_RESULT_CAPACITY_EXCEEDED;
  }
  int slot = index < 0 ? -1 : slots_[index];
  // Precompute cryptographic material before the persistence boundary.
  PeerMaterial material = {};
  Supla::Crypto::ScopedWipe<PeerMaterial> wipeMaterial(material);
  bool derived = destination ? derivePeerMaterialFromKey(&context,
                                                         key   ? key
                                                         : old ? old->peerKey
                                                               : nullptr,
                                                         &material)
                             : derivePeerMaterial(
                                   &context, identity_->rootKey(), &material);
  if (count && !derived) return SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR;
  busy_ = true;
  result = persist(slot, context, revision, decoded, count, destination,
                   material.peerKey);
  if (result != SUPLA_SUPLAN_RESULT_OK) {
    SUPLA_LOG_WARNING("SupLAN association not saved role=%s revision=%"
        PRIu32 " resources=%u", destination ? "Destination" : "Source",
        revision, count);
    busy_ = false;
    memset(&material, 0, sizeof(material));
    return result;
  }
  // The complete topology and association are durable together. Only now
  // detach obsolete runtime contributors; no second persistent write.
  if (destination)
    runtime_->authorizationReplacing(context, decoded, count);
  bool activated = true;
  if (!count) {
    clear(index);
  } else if (exact) {
    activated = peers_->replaceAcl(index, revision, decoded, count);
    runtime_->authorizationChanged(index);
  } else {
    if (index >= 0) clear(index);
    uint8_t added = 0;
    activated = peers_->addPeer(&context, material.peerKey, revision, decoded,
                                count, &added, destination);
    if (activated) {
      slots_[added] = slot;
    }
  }
  identityChanged();
  busy_ = false;
  memset(&material, 0, sizeof(material));
  SUPLA_LOG_INFO("SupLAN association/rights changed slot=%d Source=%" PRIu32
      " Destination=%" PRIu32 " role=%s revision=%" PRIu32
      " resources=%u result=%s", slot, context.source.nodeId,
      context.destination.nodeId,
      destination ? "Destination" : "Source", revision, count,
      activated ? "OK" : "ACTIVATION_FAILED");
  return activated ? SUPLA_SUPLAN_RESULT_OK
                   : SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR;
}

TDS_SuplaSetSuplanSourceAssociationResult ServerAssociations::accept(
    const TSDS_SuplaSetSuplanSourceAssociation &request) {
  TDS_SuplaSetSuplanSourceAssociationResult result = {};
  result.PeerContext = request.PeerContext;
  result.AclRevision = request.AclRevision;
  if ((request.Flags & ~SUPLA_SUPLAN_SOURCE_FLAG_RETURN_PEER_KEY) ||
      (request.Flags && request.AclEntryCount == 0)) {
    result.Result = SUPLA_SUPLAN_RESULT_INVALID_ARGUMENT;
    return result;
  }
  result.Result = apply(request.PeerContext, request.AclRevision, request.Acl,
                        request.AclEntryCount, false, nullptr);
  if (result.Result == SUPLA_SUPLAN_RESULT_OK && request.Flags) {
    PeerContext context = fromWire(request.PeerContext);
    PeerMaterial material = {};
    Supla::Crypto::ScopedWipe<PeerMaterial> wipeMaterial(material);
    if (!derivePeerMaterial(&context, identity_->rootKey(), &material)) {
      result.Result = SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR;
    } else {
      memcpy(result.PeerKey, material.peerKey, kKeySize);
      result.PeerKeySize = kKeySize;
    }
    memset(&material, 0, sizeof(material));
  }
  return result;
}
TDS_SuplaSetSuplanDestinationAssociationResult ServerAssociations::accept(
    const TSDS_SuplaSetSuplanDestinationAssociation &request) {
  TDS_SuplaSetSuplanDestinationAssociationResult result = {};
  result.PeerContext = request.PeerContext;
  result.AclRevision = request.AclRevision;
  if (request.PeerKeySize != 0 && request.PeerKeySize != kKeySize) {
    result.Result = SUPLA_SUPLAN_RESULT_INVALID_ARGUMENT;
  } else {
    result.Result = apply(request.PeerContext, request.AclRevision,
                          request.Resources, request.ResourceCount, true,
                          request.PeerKeySize ? request.PeerKey : nullptr);
  }
  return result;
}
}  // namespace Device
}  // namespace Supla
#endif  // !ARDUINO_ARCH_AVR
