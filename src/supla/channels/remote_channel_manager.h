// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef SRC_SUPLA_CHANNELS_REMOTE_CHANNEL_MANAGER_H_
#define SRC_SUPLA_CHANNELS_REMOTE_CHANNEL_MANAGER_H_
#ifndef ARDUINO_ARCH_AVR

#include <supla/channels/channel_state.h>
#include <supla/suplan/remote_access_port.h>
#include <suplan/suplan_types.h>

namespace Supla {
enum class RemoteDelivery : uint8_t {
  SupLanPeer = SUPLA_RESOURCE_DELIVERY_SUPLAN_PEER,
  ServerStream = SUPLA_RESOURCE_DELIVERY_SERVER_STREAM
};
struct RemoteChannelKey {
  uint32_t channelId;
  RemoteDelivery delivery;
  bool operator==(const RemoteChannelKey &other) const {
    return channelId == other.channelId && delivery == other.delivery;
  }
};
// Authorization/admission status, independent of session and data availability.
enum class ChannelAccessStatus : uint8_t {
  INVALID, IDENTITY_UNRESOLVED, LOCAL_CHANNEL, RESOURCE_LIMIT, PENDING_APPROVAL,
  REJECTED, PROVISIONING, AUTHORIZED
};
const char *channelAccessStatusName(ChannelAccessStatus status);

namespace Device {
class ServerIdentity;
enum class RemoteAccess : uint8_t { PENDING, READY, BLOCKED };
struct ConsumeIntent {
  uint32_t consumerId;
  SupLan::ResourceId resource;
  uint8_t permissions;
  bool approvalEligible = false;
  RemoteDelivery delivery = RemoteDelivery::SupLanPeer;
};

// Only validated Channel demand is retained. Type and delivery belong to the
// admitting manager/backend; the public request still validates both in full.
// Tokens retain all 32 bits. Each consumer owns a stable resource slot; the
// manager clears that resource only after removing its last consumer.
struct ChannelConsumer {
  uint32_t consumerId = 0;
  uint16_t resourceSlot = 0;
  uint8_t permissions = 0;
  bool approvalEligible = false;
  ConsumeIntent intent(RemoteDelivery delivery, uint32_t channelId) const {
    if (!consumerId) return {};
    return {consumerId, {SupLan::kResourceTypeChannel, channelId},
            permissions, approvalEligible, delivery};
  }
  void assign(const ConsumeIntent &request, uint16_t slot) {
    consumerId = request.consumerId;
    resourceSlot = slot;
    permissions = request.permissions;
    approvalEligible = request.approvalEligible;
  }
};
static_assert(sizeof(ChannelConsumer) == 8,
              "Channel consumer storage must retain its measured saving");

// Shared cache/lifetime state. No peer, session, transport timer or credential.
struct RemoteChannelResource {
  uint32_t channelId = 0;
  uint32_t receivedMs = 0;
  TDS_SuplaDeviceChannel_E snapshot = {};
  uint32_t generation = 0;
  RemoteChannelResource()
      : access(RemoteAccess::PENDING), permissions(0), manualPermissions(0),
        effective(0), approval(0), approvalPermissions(0), hasSnapshot(false),
        ensureAttempted(false), manualAttempted(false),
        continuityPending(false), leaseExpired(false), directStream(false) {}
  // A full enum byte avoids old-GCC narrow-enum warnings and fits in the
  // resource's existing tail padding without enlarging the cache slot.
  RemoteAccess access;
  uint8_t permissions : 3;
  uint8_t manualPermissions : 3;
  uint8_t effective : 3;
  uint8_t approval : 2;
  uint8_t approvalPermissions : 3;
  uint8_t hasSnapshot : 1;
  uint8_t ensureAttempted : 1;
  uint8_t manualAttempted : 1;
  uint8_t continuityPending : 1;
  // Expiry latch and one diagnostic per lease, no second cache.
  mutable uint8_t leaseExpired : 1;
  uint8_t directStream : 1;
  SupLan::ResourceId resource() const {
    return {SupLan::kResourceTypeChannel, channelId};
  }
  bool used() const { return channelId != 0; }
};

// One adapter per transport, never a vtable/allocation per resource.
// Storage belongs to the registered adapter, but all management uses the
// common algorithm below. An absent backend allocates no cache/intent table.
class RemoteChannelBackend {
 public:
  virtual ~RemoteChannelBackend() = default;
  // Fixed D2D slots permit a direct generation guard without a cache lookup.
  // A backend freeing nodes must use the manager guard instead.
  virtual bool stableStorage() const { return true; }
  virtual int capacity() const = 0;
  virtual int consumerCapacity() const { return capacity(); }
  virtual ConsumeIntent intentAt(int index) = 0;
  virtual RemoteChannelResource &resourceAt(int index) = 0;
  virtual void clearResource(int index) = 0;
  virtual bool allocateResource(int index) {
    clearResource(index);
    return true;
  }
  virtual bool storeIntent(int index, const ConsumeIntent &intent,
                           uint16_t resourceSlot) = 0;
  virtual void detached() {}
  virtual void ensureStarted(RemoteChannelResource &) {}
  virtual void ensureCompleted(RemoteChannelResource &,
      const TSD_SuplaEnsureResourceAccessResult &) {}
  virtual void reconcileResource(RemoteChannelResource &resource) = 0;
  virtual void releaseResource(RemoteChannelResource &resource) = 0;
  virtual void cancelControls(uint32_t owner) = 0;
  virtual void refreshResource(RemoteChannelResource &resource,
                               uint32_t nowMs) = 0;
  virtual bool fresh(const RemoteChannelResource &resource,
                      uint32_t nowMs) const = 0;
  virtual bool reachable(const RemoteChannelResource &resource) const = 0;
  virtual bool controlResource(RemoteChannelResource &, const uint8_t *,
                                size_t, uint32_t) { return false; }
  virtual bool actionResource(RemoteChannelResource &, uint32_t,
                               const uint8_t *, size_t, uint32_t) {
    return false;
  }
};

class RemoteChannelManager {
  friend class ServerStreamBackend;
 public:
  static constexpr uint32_t kConsumerFilterBytes =
      SUPLAN_MAX_D2D_CONSUMERS * 4 < 64 ? 8
          : (SUPLAN_MAX_D2D_CONSUMERS * 4 + 7) / 8;
  // Size budgets include class alignment for nonstandard consumer counts.
  static constexpr size_t kAlignedFilterBytes =
      (kConsumerFilterBytes + alignof(void *) - 1) / alignof(void *) *
      alignof(void *);
  explicit RemoteChannelManager(RemoteAccessPort *access)
      : access_(access), admissionExhausted_(false), ensurePending_(false),
        approvalRefreshArmed_(false), ensurePermissions_(0),
        streamRetryArmed_(false) {}
  RemoteChannelManager(const RemoteChannelManager &) = delete;
  RemoteChannelManager &operator=(const RemoteChannelManager &) = delete;
  // Adapters must outlive registration and unregister before destroying slots.
  bool registerBackend(RemoteDelivery delivery, RemoteChannelBackend *backend);
  void unregisterBackend(RemoteDelivery delivery);
  static RemoteChannelManager *current();
  bool supports(RemoteDelivery delivery) const;
  bool consume(const ConsumeIntent &intent, uint16_t *slotHint = nullptr);
  void remove(uint32_t consumerId);
  void streamAllocationFailed();
  bool streamAllocationPending() const { return streamRetryArmed_; }
  void setDirectStream(uint32_t id, bool enabled);
  void iterate(uint32_t nowMs);
  ChannelState state(RemoteChannelKey key, uint32_t nowMs);
  RemoteAccess access(RemoteChannelKey key);
  uint32_t continuity(RemoteChannelKey key);
  uint8_t effectivePermissions(RemoteChannelKey key);
  bool transportAvailable(RemoteChannelKey key);
  uint8_t approvalStatus(RemoteChannelKey key, uint8_t permissions = 0);
  ChannelAccessStatus status(RemoteChannelKey key, uint8_t permissions);
  bool control(RemoteChannelKey key, const uint8_t *value, size_t length,
               uint32_t owner = 0);
  bool action(RemoteChannelKey key, uint32_t actionId, const uint8_t *params,
              size_t length, uint32_t owner = 0);
  void ensureResult(const TSD_SuplaEnsureResourceAccessResult &result);
  void serverReconnected();
  void invalidateServerScope();
  // A readiness transition can unblock admission without freeing a pool slot.
  // Do not reset active demand, cache continuity or the pending ENSURE slot.
  void retryDeferredConsumers() {
    if (nextGeneration_ != UINT32_MAX) ++nextGeneration_;
  }
  // Configuration edits need a dependency pass, without changing admission
  // generations (duplicate identity/sync notifications remain idempotent).
  void dependenciesChanged() { dependencyAdmission_ = 0; }
  bool currentGeneration(uint32_t generation) const;
  int consumerCount() const;
  bool hasConsumer(uint32_t consumer) const;
  int resourceCount() const;
  bool resourceExhausted() const { return admissionExhausted_; }
  uint32_t admissionGeneration() const {
    return nextGeneration_ == UINT32_MAX ? UINT32_MAX : nextGeneration_ + 1;
  }

 protected:
  RemoteChannelResource *findResource(
      RemoteChannelKey key, uint16_t *slot = nullptr) const;
  void invalidate(RemoteChannelResource *resource);
  bool usable(RemoteChannelKey key, const RemoteChannelResource &resource,
               uint32_t nowMs) const;
  // Called only after the backend's authentication/authorization/source check.
  void acceptSnapshot(RemoteDelivery delivery,
                       RemoteChannelResource *resource, const uint8_t *payload,
                       size_t length, uint32_t nowMs);
  uint32_t nextGeneration_ = 0;

 private:
  RemoteChannelBackend *backend(RemoteDelivery delivery) const;
  RemoteChannelBackend *prepare(RemoteDelivery delivery);
  RemoteChannelResource *acquire(RemoteChannelKey key,
                                 RemoteChannelBackend *adapter,
                                 uint16_t *slot);
  void reconcileSlot(RemoteDelivery delivery, int slot);
  void demand(RemoteChannelResource *resource, RemoteDelivery delivery);
  // Local and unset dependencies release their token on every pass. The
  // filter proves most of them absent without scanning every consumer slot:
  // a clear bit means "not stored"; a set bit only means "maybe".
  static uint32_t consumerFilterBit(uint32_t consumerId) {
    return ((consumerId * UINT32_C(2654435761)) >> 12) %
        (kConsumerFilterBytes * 8);
  }
  void noteConsumer(uint32_t consumerId) {
    const uint32_t bit = consumerFilterBit(consumerId);
    consumerFilter_[bit / 8] |= static_cast<uint8_t>(1U << (bit % 8));
  }
  void rebuildConsumerFilter();
  uint8_t consumerFilter_[kConsumerFilterBytes] = {};
  // Slots of the last consumer and resource lookups. Owners walk their
  // entries in a stable order, so the next lookup usually hits a neighbour.
  mutable uint16_t consumerHint_ = 0;
  mutable uint16_t resourceHint_ = 0;
  // Reinstall dependencies only after identity, topology or admission events.
  const ServerIdentity *dependencyIdentity_ = nullptr;
  uint32_t dependencyIdentityRevision_ = 0;
  uint32_t dependencyTopology_ = 0;
  uint32_t dependencyAdmission_ = 0;
  RemoteChannelBackend *backends_[2] = {};
  RemoteAccessPort *access_;
  RemoteChannelKey ensureResource_ = {0, RemoteDelivery::SupLanPeer};
  uint32_t ensureNextMs_ = 0;
  // Approval refresh deadline in 1024 ms ticks; packed into former padding.
  uint16_t approvalRefreshAt_ = 0;
  uint8_t admissionExhausted_ : 1;
  uint8_t ensurePending_ : 1;
  uint8_t approvalRefreshArmed_ : 1;
  uint8_t ensurePermissions_ : 3;
  uint8_t streamRetryArmed_ : 1;
  uint8_t streamFailureTick_ = 0;
};
static_assert(sizeof(RemoteChannelResource) <= 52,
              "Common snapshot state exceeded its extraction baseline");
static_assert(sizeof(RemoteChannelManager) <= (sizeof(void *) == 8 ? 48 : 32) +
                  RemoteChannelManager::kAlignedFilterBytes + 8 +
                  sizeof(void *) + 3 * sizeof(uint32_t),
              "Common coordinator exceeded its filter and lookup metadata");
}  // namespace Device
}  // namespace Supla
#endif
#endif  // SRC_SUPLA_CHANNELS_REMOTE_CHANNEL_MANAGER_H_
