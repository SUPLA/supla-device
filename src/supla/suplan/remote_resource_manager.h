// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef SRC_SUPLA_SUPLAN_REMOTE_RESOURCE_MANAGER_H_
#define SRC_SUPLA_SUPLAN_REMOTE_RESOURCE_MANAGER_H_
#ifndef ARDUINO_ARCH_AVR
#include <memory>
#include <supla/channels/remote_channel_manager.h>
#include <suplan/suplan_runtime.h>
namespace Supla {
namespace Device {
class ServerAssociations;
class ResourceBindingManager;
// Existing name/API retained for component integrations. Common management is
// inherited; only the SupLAN backend and its bounded storage live here.
class RemoteResourceManager : public RemoteChannelManager,
                              private RemoteChannelBackend {
 public:
  static const int kCapacity = SUPLAN_MAX_READ_DEPENDENCIES;
  static const int kConsumerCapacity = SUPLAN_MAX_D2D_CONSUMERS;
  static_assert(kCapacity <= UINT16_MAX,
                "Consumer resource slot must fit uint16");
  struct Presence {
    uint32_t awakeUntilMs_ = 0;
    uint32_t nextPresenceMs_ = 0;
    uint16_t awakeWindowMs_ = 0;
    uint8_t presenceCursor_ = 0;
    bool resetPending_ = false;
    bool awakePending_ = false;
  };
  Presence &presence() { return presence_; }
  ServerAssociations *associations = nullptr;
  ResourceBindingManager *bindings = nullptr;
  RemoteResourceManager(SupLan::PeerTable *peers, SupLan::Runtime *runtime,
                        RemoteAccessPort *access);
  ~RemoteResourceManager() override;
  void attachRuntime(SupLan::Runtime *runtime) { runtime_ = runtime; }
  void receive(uint8_t peerIndex, const SupLan::ResourceId &resource,
               const uint8_t *payload, size_t length, uint32_t nowMs);
  void authorizationChanged();
  void sessionChanged(uint8_t peerIndex);
  bool allowPresence(uint8_t peerIndex, uint32_t nowMs);
  void peerAwake(uint8_t peerIndex, uint16_t windowMs, bool reset,
                 const uint8_t nonce[16], uint32_t nowMs);

  struct SnapshotSummary {
    uint16_t resources = 0;
    uint16_t consumers = 0;
    uint16_t sessionReady = 0;
    uint16_t awaitingFirst = 0;
    uint16_t awaitingSnapshot = 0;
    uint16_t received = 0;
    uint16_t available = 0;
  };
  // Read-only counters, evaluated only for a diagnostic report.
  SnapshotSummary snapshotSummary(uint32_t nowMs) const;

  // Existing D2D component API remains source-compatible and explicitly peer.
  ChannelState state(const SupLan::ResourceId &id, uint32_t now) {
    return RemoteChannelManager::state(peerKey(id), now);
  }
  RemoteAccess access(const SupLan::ResourceId &id) {
    return RemoteChannelManager::access(peerKey(id));
  }
  uint32_t continuity(const SupLan::ResourceId &id) {
    return RemoteChannelManager::continuity(peerKey(id));
  }
  uint8_t effectivePermissions(const SupLan::ResourceId &id) {
    return RemoteChannelManager::effectivePermissions(peerKey(id));
  }
  bool peerAvailable(const SupLan::ResourceId &id) {
    return transportAvailable(peerKey(id));
  }
  uint8_t approvalStatus(const SupLan::ResourceId &id,
                         uint8_t permissions = 0) {
    return RemoteChannelManager::approvalStatus(peerKey(id), permissions);
  }
  bool control(const SupLan::ResourceId &id, const uint8_t *value, size_t size,
               uint32_t owner = 0) {
    return RemoteChannelManager::control(peerKey(id), value, size, owner);
  }
  bool action(const SupLan::ResourceId &id, uint32_t actionId,
              const uint8_t *params, size_t size, uint32_t owner = 0) {
    return RemoteChannelManager::action(peerKey(id), actionId, params, size,
                                         owner);
  }

 private:
  static RemoteChannelKey peerKey(const SupLan::ResourceId &id) {
    return {id.type == SupLan::kResourceTypeChannel ? id.id : 0,
            RemoteDelivery::SupLanPeer};
  }
  struct Resource : RemoteChannelResource {
    uint32_t nextReadMs = 0;
    uint8_t peerIndex = 0xff;
    bool readAttempted = false;
    // Requested rights at the last reconcile; 0xff forces one.
    uint8_t reconciledPermissions = 0xff;
  };
  // One authenticated association per stable PeerTable slot. The full locator
  // binds authority, direction, context generations and credential. Replacing
  // it fences every bound Resource generation before any new slot is used.
  struct PeerPresence {
    uint32_t wakeUntilMs = 0;
    uint32_t hintEpochMs = 0;
    uint8_t locator[16] = {};
    uint8_t lastHintNonce[16] = {};
    PeerPresence() : hintCount(0), bound(false), hasHintNonce(false),
                     awake(false) {}
    uint8_t hintCount : 2;
    uint8_t bound : 1;
    uint8_t hasHintNonce : 1;
    uint8_t awake : 1;
  };
  static_assert(sizeof(Resource) == 60, "D2D slot gained retained state");
  static_assert(sizeof(PeerPresence) == 44, "Peer presence gained state");
  PeerPresence *peerPresence(uint8_t index);
  PeerPresence *reconcilePeer(uint8_t index,
                             const SupLan::PeerRecord *eligiblePeer);
  Resource *find(const SupLan::ResourceId &resource);
  int readyPeer(const Resource &resource, uint8_t *effective) const;
  void reconcile(Resource *resource);
  bool usable(const Resource &resource, uint32_t nowMs) const {
    return RemoteChannelManager::usable(
        {resource.channelId, RemoteDelivery::SupLanPeer}, resource, nowMs);
  }
  int capacity() const override { return kCapacity; }
  int consumerCapacity() const override { return kConsumerCapacity; }
  bool allocateResource(int index) override;
  ConsumeIntent intentAt(int index) override {
    if (!cache_) return {};
    const auto &consumer = cache_->consumers[index];
    return consumer.intent(RemoteDelivery::SupLanPeer,
                           cache_->resources[consumer.resourceSlot].channelId);
  }
  bool storeIntent(int index, const ConsumeIntent &intent,
                   uint16_t resourceSlot) override {
    cache_->consumers[index].assign(intent, resourceSlot);
    return true;
  }
  RemoteChannelResource &resourceAt(int index) override {
    if (!cache_) return emptyResource_;
    return cache_->resources[index];
  }
  void clearResource(int index) override { cache_->resources[index] = {}; }
  void reconcileResource(RemoteChannelResource &resource) override;
  void releaseResource(RemoteChannelResource &resource) override;
  void cancelControls(uint32_t owner) override;
  void refreshResource(RemoteChannelResource &resource,
                        uint32_t nowMs) override;
  bool fresh(const RemoteChannelResource &resource,
              uint32_t nowMs) const override;
  bool reachable(const RemoteChannelResource &resource) const override;
  bool controlResource(RemoteChannelResource &resource, const uint8_t *value,
                        size_t length, uint32_t owner) override;
  bool actionResource(RemoteChannelResource &resource, uint32_t actionId,
                       const uint8_t *params, size_t length,
                       uint32_t owner) override;
  Presence presence_;
  SupLan::PeerTable *peers_;
  SupLan::Runtime *runtime_;
  // PeerTable::revision() at the last full reconcile; 0 forces one.
  uint32_t authorizationRevision_ = 0;
  // Allocate on first local demand. Keep slots stable even after the last
  // removal: borrowed ChannelState views can still hold generation pointers.
  struct Cache {
    ChannelConsumer consumers[kConsumerCapacity] = {};
    Resource resources[kCapacity];
    PeerPresence presence[SUPLAN_MAX_PERSISTENT_PEERS];
  };
  std::unique_ptr<Cache> cache_;
  RemoteChannelResource emptyResource_;
};
// Fixed part includes the 4-byte authorization revision of the last sweep.
static_assert(sizeof(RemoteResourceManager) <=
                  (sizeof(void *) == 8 ? 108 : 72) +
                  RemoteChannelManager::kConsumerFilterBytes + 8 +
                  sizeof(void *) + 3 * sizeof(uint32_t) +
                  sizeof(RemoteChannelResource) + sizeof(void *) +
                  alignof(RemoteResourceManager) - 1,
              "Remote resources exceed their bounded workspace");
}  // namespace Device
}  // namespace Supla
#endif  // !ARDUINO_ARCH_AVR
#endif  // SRC_SUPLA_SUPLAN_REMOTE_RESOURCE_MANAGER_H_
