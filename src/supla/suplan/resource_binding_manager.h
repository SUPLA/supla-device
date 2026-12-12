// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef SRC_SUPLA_SUPLAN_RESOURCE_BINDING_MANAGER_H_
#define SRC_SUPLA_SUPLAN_RESOURCE_BINDING_MANAGER_H_
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <supla-common/proto.h>

namespace Supla {
namespace Device {
// Non-owning view of a length-checked SRPC payload. Short packets do not
// contain a full TSD_SuplaSetSuplanResourceBindings object.
class ResourceBindingSnapshot {
 public:
  explicit ResourceBindingSnapshot(const unsigned char *data) : data_(data) {}
  explicit ResourceBindingSnapshot(
      const TSD_SuplaSetSuplanResourceBindings &packet)
      : data_(reinterpret_cast<const unsigned char *>(&packet)) {}
  TSuplaSuplanPeerContext context() const {
    return read<TSuplaSuplanPeerContext>(offsetof(Packet, PeerContext));
  }
  uint32_t aclRevision() const {
    return read<uint32_t>(offsetof(Packet, AclRevision));
  }
  uint64_t changeRevision() const {
    return read<uint64_t>(offsetof(Packet, ChangeRevision));
  }
  uint8_t count() const { return data_[offsetof(Packet, BindingCount)]; }
  TSuplaSuplanResourceBinding binding(size_t index) const {
    return read<TSuplaSuplanResourceBinding>(
        offsetof(Packet, Bindings) +
        index * sizeof(TSuplaSuplanResourceBinding));
  }

 private:
  using Packet = TSD_SuplaSetSuplanResourceBindings;
  template <typename T>
  T read(size_t offset) const {
    T value;
    memcpy(&value, data_ + offset, sizeof(value));
    return value;
  }
  const unsigned char *data_;
};
}  // namespace Device
}  // namespace Supla

#ifndef ARDUINO_ARCH_AVR
#include <suplan/suplan_acl.h>
#include <memory>

namespace Supla {
namespace Device {
class ServerAssociations;
class ServerIdentity;
struct ServerMigration;
class RemoteResourceManager;
enum class RelayBindingStatus : uint8_t { Unknown, None, Configured };

class ResourceBindingManager {
 public:
  ResourceBindingManager(SupLan::PeerTable *peers,
                         RemoteResourceManager *resources);
  ~ResourceBindingManager();
  void attachAssociations(ServerAssociations *associations);
  void iterate(uint32_t now);
  void configChanged() { contributorsDirty_ = true; }
  // Snapshot events are distinct even when several arrive in one millis tick.
  void snapshotChanged() { samplesDirty_ = true; }
  uint8_t accept(const ResourceBindingSnapshot &request);
  uint8_t accept(const TSD_SuplaSetSuplanResourceBindings &packet) {
    return accept(ResourceBindingSnapshot(packet));
  }
  void authorizationReplacing(const SupLan::PeerContext &context,
      const SupLan::AclEntry *expected, uint16_t count);
  bool relayDemand(uint8_t target, bool *configured);
  // Stored assignment only, not permission to actuate. Unknown means storage
  // or SERVER-scope provenance cannot currently be established.
  RelayBindingStatus relayBindingStatus(uint8_t target) const;
  void invalidateServerScope();
  void migrate(const ServerIdentity *identity,
               const ServerMigration &migration);
  int bindingCount() const;

 private:
  struct Set {
    uint8_t context[27] = {};
    bool used = false;
  };
  struct Contributor {
    uint32_t source = 0;
    uint32_t target = 0;
    uint32_t freshMs = 0;
    uint8_t set = 0xff;
    bool active = false;
    // Authorized Source peer at rightsRevision_, kPeerDenied or kPeerUnknown.
    uint8_t peer = 0xff;
    // Channel number where the target was last found; verified on every use.
    uint8_t number = 0;
  };
  struct Destination {
    Set sets[SUPLAN_MAX_PERSISTENT_PEERS];
    Contributor contributors[SUPLAN_MAX_RESOURCE_BINDINGS];
  };
  std::unique_ptr<Destination> destination_;
  static const uint8_t kPeerUnknown = 0xff, kPeerDenied = 0xfe;
  // Contributor::number of a binding whose target is currently not valid.
  static const uint8_t kNoTarget = 0xff;
  // PeerTable::revision() of the cached peers; 0 forces a recheck.
  uint32_t rightsRevision_ = 0;
  uint32_t contributorIdentityRevision_ = 0;
  uint32_t contributorTopologyRevision_ = 0;
  uint32_t aggregatorRevision_ = 0;
  uint32_t admissionGeneration_ = 0;
  bool contributorsDirty_ = true;
  bool samplesDirty_ = true;
  bool retryContributors_ = false;
  uint32_t contributorRetryMs_ = 0;
  SupLan::PeerTable *peers_;
  RemoteResourceManager *resources_;
  ServerAssociations *associations_ = nullptr;
  // A backend may expose staged bytes even after commit failed.
  uint8_t commitPending_[(SUPLAN_MAX_PERSISTENT_PEERS + 7) / 8] = {};
  bool loaded_ = false;
  bool loadAttempted_ = false;
  uint32_t loadRetryMs_ = 0;
  bool loadRecords();
  void clearDestination();
  void activate(uint8_t set, const uint8_t *body);
  int peerForSet(uint8_t set) const;
  void refreshContributors(uint32_t now);
  int targetNumber(uint32_t id, uint8_t *hint = nullptr) const;
};
}  // namespace Device
}  // namespace Supla
#endif
#endif  // SRC_SUPLA_SUPLAN_RESOURCE_BINDING_MANAGER_H_
