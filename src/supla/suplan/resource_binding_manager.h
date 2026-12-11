// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef SRC_SUPLA_SUPLAN_RESOURCE_BINDING_MANAGER_H_
#define SRC_SUPLA_SUPLAN_RESOURCE_BINDING_MANAGER_H_
#ifndef ARDUINO_ARCH_AVR
#include <memory>
#include <suplan/suplan_runtime.h>
#include <supla/suplan/remote_access_port.h>

namespace Supla {
namespace Device {
class ServerAssociations;
class ServerIdentity;
struct ServerMigration;
class RemoteResourceManager;
// Destination topology is durable; Source routing is derived volatile state.
enum class RelayBindingStatus : uint8_t { Unknown, None, Configured };

class ResourceBindingManager {
 public:
  ResourceBindingManager(SupLan::PeerTable *peers,
                         SupLan::Runtime *runtime,
                         RemoteResourceManager *resources,
                         RemoteAccessPort *port);
  ~ResourceBindingManager();
  void attachRuntime(SupLan::Runtime *runtime);
  void attachAssociations(ServerAssociations *associations);
  void iterate(uint32_t now);
  void configChanged() { configDirty_ = contributorsDirty_ = true; }
  // Snapshot events are distinct even when several arrive in one millis tick.
  void snapshotChanged() { samplesDirty_ = true; }
  void ensureShareResult(const TSD_SuplaEnsureResourceShareResult &result);
  uint8_t accept(uint8_t peer, const uint8_t *body, size_t size);
  void authorizationReplacing(const SupLan::PeerContext &context,
      const SupLan::AclEntry *expected, uint16_t count);
  bool relayDemand(uint8_t target, bool *configured);
  // Stored assignment only, not permission to actuate. Unknown means storage
  // or SERVER-scope provenance cannot currently be established.
  RelayBindingStatus relayBindingStatus(uint8_t target) const;
  void acknowledged(uint8_t peer, uint8_t result);
  void serverReconnected();
  void invalidateServerScope();
  void migrate(const ServerIdentity *identity,
               const ServerMigration &migration);
  int bindingCount() const;
  bool sessionNeeded(uint8_t peer) const;
  SupLan::BindingRetry *retryStorage() { return &retry_; }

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
  struct Intent {
    uint32_t source = 0;
    uint32_t target = 0;
    uint32_t destination = 0;
    uint32_t nextEnsure = 0;
    bool retained = false;
    bool attempted = false;
    bool blocked = false;
  };
  struct IntentTable {
    Intent entries[SUPLAN_MAX_BINDING_INTENTS];
  };
  std::unique_ptr<IntentTable> intents_;
  // Sources also send authoritative empty sets without any HVAC intents.
  struct Sent {
    uint32_t hash = 0;
    uint32_t time = 0;
    bool attempted = false;
  } sent_[SUPLAN_MAX_PERSISTENT_PEERS];
  SupLan::BindingRetry retry_;
  SupLan::PeerTable *peers_;
  SupLan::Runtime *runtime_;
  RemoteResourceManager *resources_;
  RemoteAccessPort *port_;
  ServerAssociations *associations_ = nullptr;
  int pendingIntent_ = -1;
  uint32_t ensureDeadline_ = 0;
  bool loaded_ = false;
  bool loadAttempted_ = false;
  uint32_t loadRetryMs_ = 0;
  bool intentOverflow_ = false;
  bool configDirty_ = true;
  uint32_t identityRevision_ = 0;
  uint32_t topologyRevision_ = 0;
  bool loadRecords();
  bool persist(uint8_t set, const uint8_t *context, const uint8_t *body,
               size_t size);
  void clearDestination(bool keepLocal = false);
  bool validateBody(uint8_t peer, const uint8_t *body, size_t size) const;
  void activate(uint8_t set, const uint8_t *body);
  int peerForSet(uint8_t set) const;
  void collectIntents();
  void refreshContributors(uint32_t now);
  void addIntent(uint32_t source, uint32_t target);
  int targetNumber(uint32_t id, uint8_t *hint = nullptr) const;
  bool hasCompleteIntents(uint8_t peer) const;
  void sendDesired(uint32_t now);
};
// The common part retains only per-peer send history and one protected retry.
static_assert(sizeof(ResourceBindingManager) <=
                  12 * SUPLAN_MAX_PERSISTENT_PEERS +
                  sizeof(SupLan::BindingRetry) + 7 * sizeof(void *) + 80,
              "Resource bindings exceed their bounded workspace");
}  // namespace Device
}  // namespace Supla
#endif
#endif  // SRC_SUPLA_SUPLAN_RESOURCE_BINDING_MANAGER_H_
