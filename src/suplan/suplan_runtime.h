// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef SRC_SUPLAN_SUPLAN_RUNTIME_H_
#define SRC_SUPLAN_SUPLAN_RUNTIME_H_

#ifndef ARDUINO_ARCH_AVR

#include <stddef.h>
#include <stdint.h>

#include "suplan_acl.h"
#include "suplan_data.h"
#include "suplan_fragment.h"
#include "suplan_ports.h"
#include "suplan_session.h"

namespace Supla {
namespace SupLan {

static const uint32_t kSuplaCallDeviceChannelValueChangedC = 103;
static const uint32_t kSuplaCallDeviceChannelExtendedValueChanged = 105;
static const uint32_t kSuplaCallChannelSetValue = 110;
static const uint32_t kSuplaCallActionTrigger = 700;

struct BindingRetry {
    uint64_t sessionId = 0;
    uint32_t sequence = 0;
    uint32_t lastTransmitMs = 0;
    uint16_t length = 0;
    uint8_t peerIndex = 0xff;
    uint8_t attempts = 0;
    uint8_t frame[39 + 12 * SUPLAN_MAX_BINDINGS_PER_PEER] = {};
};

// Synchronous observer only: must not reenter/mutate Runtime, block or retain
// arguments. No logger/platform dependency and no per-resource allocation.
enum class DiagnosticEvent : uint8_t {
  RecoveryBegin, RecoveryFailed, RecoveryComplete, ReadAccepted, ReadQueued,
  ReadTransmit, ReadReceive, StateTransmit, AckWithoutState, AckWithState,
  LocateTx, LocateRx, LocateReplyTx, LocateReplyRx, LocateTimeout,
  HandshakeTx, HandshakeTimeout, SessionEstablished, SessionLost,
  ResetTx, ResetSkipped, ResetSendFailed, ResetRx, ReadRefresh,
  // ReadRetry detail: attempt number shifted left one, low bit = send success.
  ReadRetry, ReadAckTimeout, ReadStateTimeout,
  RejectAuthority, RejectPacket, RejectSession, RejectLocate, RejectReplay
};

// Local diagnostics only; no wire representation and no retained pool state.
struct CapacityDiagnostic {
  enum class Pool : uint8_t {
    Pending, Sessions, Locates, ReadDependencies, Retries, RetryFrame,
    Interests, Deferred
  };
  enum class Operation : uint8_t {
    Handshake, Locate, Read, Action, Send
  };
  enum class Outcome : uint8_t { Deferred, Rejected };
  Pool pool;
  Operation operation;
  Outcome outcome;
  uint32_t used;
  uint32_t limit;
  uint8_t peer;
  ResourceId resource;
};

class ApplicationPort {
 public:
  virtual ~ApplicationPort() {}
  virtual void diagnostic(DiagnosticEvent, uint8_t, const ResourceId &,
                          uint32_t) {}
  virtual void capacityLimited(const CapacityDiagnostic &) {}
  virtual void authorizationReplacing(const PeerContext &, const AclEntry *,
                                      uint16_t) {}
  virtual BindingRetry *bindingRetry() { return nullptr; }
  virtual bool bindingSessionNeeded(uint8_t) { return false; }
  virtual uint8_t receiveBindings(uint8_t, const uint8_t *, size_t) {
    return 24;
  }
  // Advance an opaque cursor over locally supported Channels.
  virtual uint32_t nextDeviceReadChannel(const PeerContext &, uint16_t &) {
    return 0;
  }
  virtual bool allowPresence(uint8_t, uint32_t) { return false; }
  virtual void peerAwake(uint8_t, uint16_t, bool, const uint8_t *) {}
  // On success writes one packed TDS_SuplaDeviceChannel_E (CHANNEL_STATE).
  // Returns false and sets eventOnly for resources without readable state.
  virtual bool readResource(const ResourceId &resource, bool *eventOnly,
                            uint8_t *payload, size_t capacity,
                            size_t *payloadLength) = 0;
  virtual uint8_t dispatchControl(
      const ResourceId &resource, uint32_t messageType,
      const uint8_t *payload, size_t payloadLength) = 0;
  virtual uint8_t dispatchControlAction(const ResourceId &, uint32_t,
                                       const uint8_t *, size_t) { return 33; }
  virtual void receiveState(uint8_t peerIndex, const ResourceId &resource,
                            uint32_t messageType, const uint8_t *payload,
                            size_t payloadLength) = 0;
  virtual void receiveAction(uint8_t peerIndex, const ResourceId &resource,
                             uint32_t messageType, const uint8_t *payload,
                             size_t payloadLength) = 0;
  virtual void operationAcknowledged(uint8_t peerIndex,
                                     const ResourceId &resource,
                                     uint32_t sequence, uint8_t result) = 0;
  virtual void sessionChanged(uint8_t) {}
  virtual void readInterestRefreshed(uint8_t, const ResourceId &, bool) {}
};

#ifdef SUPLAN_TESTING
struct RuntimeTestHooks {
  uint32_t maxDatagramPayload;
  uint8_t dropNextAckTx;
  uint8_t dropNextDataTx;
  uint8_t dropNextFragmentTx;
  uint8_t dropNextSessionAcceptTx;
  uint8_t corruptNextDataTagTx;
  uint8_t corruptNextMacTx;
  uint8_t corruptNextSessionMacTx;
  uint16_t dropFragmentNumber;
  uint8_t dropNextAckRx;
  uint8_t dropNextDataRx;
  uint8_t dropNextFragmentRx;
  uint8_t dropNextSessionAcceptRx;
  uint8_t pauseSessionInitRetries : 1;
  uint8_t failNextDataTx : 1;
  uint8_t failNextSessionAllocation;
};

enum TestFloodKind : uint8_t {
  kFloodInvalidLocate = 1,
  kFloodInvalidSession = 2,
  kFloodInvalidData = 3,
};
#endif  // SUPLAN_TESTING
class Runtime {
 public:
  struct RecoveryStatus {
    bool active;
    bool sleeping;
    uint8_t locateAttempts;
    uint8_t backgroundStage;
    uint32_t deadlineMs;
    uint32_t nextRefreshMs;
  };
  struct RecoverySummary {
    uint16_t peers = 0;
    uint16_t sessions = 0;
    uint16_t active = 0;
    uint16_t scheduled = 0;
    uint16_t waitingSnapshots = 0;
  };
  // Diagnostic snapshot; called only when reporting, never from the hot loop.
  RecoverySummary recoverySummary() const;
  struct ReadRecoverySummary {
    uint16_t waiting = 0;
    uint16_t notQueued = 0;
    uint16_t queued = 0;
    uint16_t awaitingAck = 0;
    uint16_t awaitingState = 0;
    uint32_t cycleRemainingMs = 0;
    uint32_t backoffRemainingMs = 0;
    ResourceId example = {};
    // Example phase: 0=not queued, 1=queued, 2=awaiting ACK, 3=awaiting STATE.
    uint8_t examplePhase = 0;
    uint8_t exampleAttempts = 0;
    // ACK resets the retry timer; this is not request round-trip time.
    uint32_t exampleTimerAgeMs = 0;
  };
  ReadRecoverySummary readRecoverySummary(uint8_t peerIndex) const;
#if SUPLAN_READ_PROFILING_ENABLED
  struct ReadTiming {
    uint64_t total = 0;
    uint32_t count = 0;
    uint32_t maximum = 0;
    uint32_t buckets[6] = {};  // <=10/50/100/250/500/>500 ms.
    void add(uint32_t ms) {
      total += ms;
      ++count;
      if (ms > maximum) maximum = ms;
      const unsigned bin = ms <= 10 ? 0 : ms <= 50 ? 1 : ms <= 100 ? 2 :
          ms <= 250 ? 3 : ms <= 500 ? 4 : 5;
      ++buckets[bin];
    }
    uint32_t average() const { return count ? total / count : 0; }
  };
  struct WorkTiming {
    uint64_t total = 0;
    uint32_t count = 0, maximum = 0;
    void add(uint32_t ms) {
      total += ms;
      ++count;
      if (ms > maximum) maximum = ms;
    }
    uint32_t average() const { return count ? total / count : 0; }
  };
  struct ReadProfile {
    ReadTiming period, outside, run, queue, ack, state, hold, rxDispatch, send;
    uint32_t elapsedMs = 0;
    uint32_t calls = 0, rx = 0, rxBudgetHits = 0, readTx = 0, retryTx = 0;
    uint32_t deviceReadTx = 0, deviceReadAckOk = 0, deviceReadAckDenied = 0;
    uint32_t deviceReadAckTimeout = 0;
    uint32_t queueFull = 0, retryFull = 0, fairnessSkips = 0;
    uint32_t readyFreeTicks = 0, readyFreeMs = 0, slotUsedTicks = 0;
    uint32_t ackTimeout = 0, stateTimeout = 0, sendFailed = 0;
    uint32_t backoff = 0, cycleYield = 0, deadlineReadExpired = 0;
    WorkTiming peerMaterial, sessionKeys, sessionInit, sessionAccept;
    uint32_t handshakeFull = 0, retryPeak = 0;
    uint32_t workspaceBytes = 0;
  };
  bool readProfileDue() const;
  ReadProfile takeReadProfile();
#endif
  Runtime(CryptoPort *crypto, DatagramPort *datagrams,
          ApplicationPort *application, PeerTable *peers,
          const NodeAddress &localAddress, uint8_t suplaProtoVersion);

  bool sendBindings(uint8_t peerIndex, const uint8_t *body, size_t length);
  void authorizationReplacing(const PeerContext &context,
                              const AclEntry *expected, uint16_t count) {
    if (application_)
      application_->authorizationReplacing(context, expected, count);
  }
  bool bindingsInFlight() const {
    const auto retry = application_ ? application_->bindingRetry() : nullptr;
    return retry && retry->length;
  }
  // True accepts a bounded logical READ dependency, not an enqueued frame or
  // delivered subscription. iterate() owns eventual dispatch/recovery. False
  // means invalid/denied demand or dependency capacity exhaustion.
  bool requestRead(uint8_t peerIndex, const ResourceId &resource);
  void removeReadDependency(uint8_t peerIndex, const ResourceId &resource);
  bool sendControl(uint8_t peerIndex, const ResourceId &resource,
                   const uint8_t *suplaPayload, size_t payloadLength,
                   uint32_t owner = 0);
  void cancelOwnedControls(uint32_t owner);
  bool sendControlAction(uint8_t peerIndex, const ResourceId &resource,
                         uint32_t actionId, const uint8_t *params,
                         size_t length, uint32_t owner = 0);
  bool publishState(uint8_t peerIndex, const ResourceId &resource,
                    uint32_t messageType, const uint8_t *suplaPayload,
                    size_t payloadLength);
  bool publishStateParts(uint8_t peerIndex, const ResourceId &resource,
                         uint32_t messageType, const uint8_t *prefix,
                         size_t prefixLength, const uint8_t *payload,
                         size_t payloadLength, bool nativeSnapshot = false);
  bool publishAction(uint8_t peerIndex, const ResourceId &resource,
                     const uint8_t *suplaPayload, size_t payloadLength);
  bool forgetSession(uint8_t peerIndex);
  bool hasSession(uint8_t peerIndex) const;
  void clearEndpoint(uint8_t peerIndex);
  // Must run before releasing/reusing a stable peer slot.
  void clearPeer(uint8_t peerIndex);
  void authorizationChanged(uint8_t peerIndex);
  void setLocalAddress(const NodeAddress &address);
#ifdef SUPLAN_TESTING
  bool startFlood(TestFloodKind kind, uint8_t peerIndex, uint16_t count);
#endif  // SUPLAN_TESTING
  void resetDiagnostics();
  void iterate();
  uint32_t nowMs() const { return datagrams_->nowMs(); }
  bool initialized() const {
    return crypto_ && datagrams_ && application_ && peers_ &&
           suplaProtoVersion_ >= kMinimumSuplaProtoVersion;
  }
  bool readNeedsRefresh(uint8_t peerIndex, const ResourceId &resource) const;
  RecoveryStatus recoveryStatus(uint8_t peerIndex) const;
  void setPeerSleeping(uint8_t peerIndex, bool sleeping);
  bool announcePresence(uint8_t peerIndex, uint16_t awakeWindowMs,
                         bool interestReset);
  bool announceSleep(uint8_t peerIndex, uint32_t durationSec);
  void refreshPeer(uint8_t peerIndex, uint16_t awakeWindowMs, bool reset);
  void publishCurrentInterests(uint8_t peerIndex = 0xff);
  void resumeRetainedInterests();
  void clearInterests();
#ifdef SUPLAN_TESTING
  typedef void (*DataTransmitObserver)(void *, const Endpoint &,
                                       const uint8_t *, size_t);
  void setDataTransmitObserver(DataTransmitObserver observer, void *context);
#endif  // SUPLAN_TESTING

  const Diagnostics &diagnostics() const;
  PoolDiagnostics poolDiagnostics() const;
#ifdef SUPLAN_TESTING
  RuntimeTestHooks *testHooks();
#endif  // SUPLAN_TESTING

 private:
  void iterateBindingRetry(uint32_t now);
  struct PeerRecovery {
    uint32_t deadlineMs;
    uint32_t lastLocateMs;
    uint32_t nextRefreshMs;
    uint8_t locateAttempts;
    uint8_t backgroundStage;
    // Smoothed reply time of an unrepeated ACK_REQUIRED frame, in 16 ms units.
    // It includes this node's loop period, so a slow loop does not retransmit
    // while the reply still waits in the receive queue.
    uint8_t ackRtt;
    bool active : 1;
    bool scheduled : 1;
    bool sleeping : 1;
    bool locateStarved : 1;
    // Local pool waits are not communication attempts/failures.
    bool probeAttempted : 1;
    bool attemptFailed : 1;
    // A READ completed in this cycle: the peer answers, however slowly.
    bool progress : 1;
  };
  uint32_t ackRetryMs(uint8_t peerIndex) const;

  // A DEVICE grant can cover many independent Channel reads. Retain the
  // exact id across ACL compaction, including reads without an SDK cache.
  struct ReadDependency {
    uint8_t peerIndex;
    bool used : 1;
    bool needsRefresh : 1;
    bool pending : 1;
    bool batchAttempted : 1;
    bool batchWaiting : 1;
#if SUPLAN_READ_PROFILING_ENABLED
    bool profileWaiting : 1;
#endif
  };

  static_assert(sizeof(ReadDependency) == 2, "Channel READ flags grew");
  ResourceId dependencyResource(uint16_t slot) const {
    return {kResourceTypeChannel, readChannelIds_[slot]};
  }

  struct SessionEntry {
    uint64_t sessionId;
    DirectionalKeys transmit;
    DirectionalKeys receive;
    ReplayWindow receiveReplay;
    uint32_t nextTransmitSequence;
    uint32_t lastActivityMs;
    // Transport ordering for complete snapshots, independent of other DATA.
    // Both zero and UINT32_MAX are valid, so use an explicit discriminator.
    uint32_t lastBindingSequence;
    uint32_t deviceReadSentMs;
    uint32_t deviceReadSequence;
    uint16_t deviceReadCursor;
    uint16_t peerRxMaxReassembledFrame;
    uint8_t peerIndex;
    bool used;
    bool bindingSeen;
    bool deviceReadWaiting : 1;
    bool deviceReadAckPending : 1;
    bool deviceReadPublishing : 1;
    // ReplayWindow accepts duplicates only inside its 64-packet window. The
    // sequence modulo 64 therefore uniquely selects the cached result while
    // the duplicate remains admissible.
    uint8_t ackResults[64];
  };

  struct PendingHandshake {
    // Keep aligned members together: ownership tokens must fit the existing
    // runtime RAM budget without reducing crypto or queue capacities.
    uint64_t sessionId;
    ReplayWindow receiveReplay;
    SessionKeys keys;
    Endpoint endpoint;
    uint32_t lastTransmitMs;
    uint32_t expiresAtMs;
    uint16_t peerRxMaxReassembledFrame;
    uint8_t initFrame[kSessionInitSize];
    uint8_t acceptFrame[kSessionAcceptSize];
    uint8_t peerIndex;
    uint8_t attempts;
    bool used;
    bool initiator;
  };

  struct OutstandingLocate {
    bool used;
    uint8_t peerIndex;
    uint8_t nonceCount;
    uint8_t nonces[kLocateMaxAttempts][kNonceSize];
    uint32_t expiresAtMs;
    bool hasNonce(const uint8_t *nonce) const;
  };

  // Individual CHANNEL interests can share one DEVICE ACL entry. A zero
  // type is unused. Keep the full id and millisecond clock for each lease.
  struct RuntimeInterest {
    uint8_t peerIndex;
    uint8_t resourceType;
    bool used() const { return resourceType != 0; }
  };
  static_assert(sizeof(RuntimeInterest) == 2, "Interest key grew");
  ResourceId interestResource(uint16_t slot) const {
    return {interests_[slot].resourceType, interestIds_[slot]};
  }

  struct RetryEntry {
    uint8_t peerIndex;
    ResourceId resource;
    uint32_t owner;
    uint64_t sessionId;
    uint32_t sequence;
    uint32_t lastTransmitMs;
    uint32_t controlExpiresAtMs;
    bool controlDelivery : 1;
    bool actionDelivery : 1;
    // Retry frames are non-empty, so frameLength == 0 marks a free slot.
    // Bounded retry state fits one byte: attempts are 0..3, recovery attempts
    // are 0..1, and flags use four bits.
    uint8_t attempts : 2;
    uint8_t sessionRecoveryAttempts : 1;
    uint8_t flags : 4;
    uint8_t awaitingSession : 1;
    uint16_t frameLength;
    uint8_t frame[SUPLAN_MAX_RETRY_FRAME_BYTES];

    bool isUsed() const { return frameLength != 0; }
  };

  struct DeferredApplication {
    bool used;
    bool mayEstablishSession;
    uint8_t peerIndex;
    uint8_t length;
    uint8_t data[32];
    uint32_t controlExpiresAtMs;
    uint32_t owner;
  };
  static_assert(kApplicationHeaderSize + kResourceHeaderSize + 5 +
                    kControlActionMaxParams == 32,
                "Native/9 maximum application size changed");
  static_assert(sizeof(DeferredApplication::data) >= 32,
                "Native/9 must fit the deferred command queue");
  static_assert(SUPLAN_MAX_RETRY_FRAME_BYTES >=
                    kProtectedHeaderSize + 32 + kAeadTagSize,
                "Native/9 must fit the protected retry queue");

#ifdef SUPLAN_TESTING
  struct FloodJob {
    bool active;
    TestFloodKind kind;
    uint8_t peerIndex;
    uint16_t remaining;
    uint8_t invalidSessionFrame[kSessionInitSize];
  };
#endif  // SUPLAN_TESTING

  void clearSessionEntry(SessionEntry *session);
  static void clearPendingHandshake(PendingHandshake *pending);
  void clearRetryEntry(RetryEntry *retry);

  static bool fragmentDatagram(void *context, const uint8_t *data,
                               size_t length);
  static bool knownSession(void *context, uint64_t sessionId);
  bool isLocalSource(const PeerRecord *peer) const;
  bool isLocalDestination(const PeerRecord *peer) const;
  bool sameNode(const NodeAddress &left, const NodeAddress &right) const;
  int findSession(uint64_t sessionId, const Endpoint &endpoint) const;
  int findPending(uint64_t sessionId, const Endpoint &endpoint) const;
  int findPendingForPeer(uint8_t peerIndex, bool initiator) const;
  int allocatePending(uint8_t peerIndex, bool initiator);
  int allocateSession(uint8_t peerIndex, bool initiator);
  int findRetry(uint8_t peerIndex, uint64_t sessionId,
                uint32_t sequence) const;
  int findFreeRetry() const;
  int findFreeInterest() const;
  void pruneInterests(uint32_t now, bool rights = false);
  void synchronizeAuthorization();
  void revalidateAuthorization();
  bool readAdmitted(uint8_t peerIndex, const ResourceId &resource);
  void updatePoolHighWater();
  void startLocate(uint8_t peerIndex);
  void startHandshake(uint8_t peerIndex);
  bool materialFor(uint8_t peerIndex, PeerMaterial *material);
  bool deriveKeys(const PeerMaterial &material, const SessionInit &init,
                  const SessionAccept &accept, PendingHandshake *attempt);
  void recoverSession(uint8_t peerIndex, uint64_t sessionId);
  void cancelPeerRecoveryIfIdle(uint8_t onlyPeer = 0xff);
  void beginRecovery(uint8_t peerIndex);
  void finishRecovery(uint8_t peerIndex);
  void iterateRecovery(uint32_t now);
  void emit(DiagnosticEvent event, uint8_t peer = 0xff,
             const ResourceId &resource = ResourceId(), uint32_t detail = 0) {
    if (application_) application_->diagnostic(event, peer, resource, detail);
  }
  void capacityLimited(CapacityDiagnostic::Pool pool,
      CapacityDiagnostic::Operation operation,
      CapacityDiagnostic::Outcome outcome,
      uint32_t used, uint32_t limit, uint8_t peer = 0xff,
      const ResourceId &resource = ResourceId()) {
    if (application_)
      application_->capacityLimited(
          {pool, operation, outcome, used, limit, peer, resource});
  }
  // Drop READ dependencies that no longer have a valid role or grant.
  void pruneReadDependencies();
  bool readRole(uint8_t peerIndex) const;
  bool readAuthorized(uint8_t peerIndex, const ResourceId &resource) const;
  void noteReachability(uint8_t peerIndex);
  void completeRead(uint8_t peerIndex, const ResourceId &resource);
  void dispatchReads();
  bool startDeviceRead(SessionEntry &session, uint32_t now);
  void finishDeviceRead(SessionEntry &session);
  void publishDeviceReads();
  bool deviceReadScope(uint8_t peerIndex, const ResourceId &scope,
                       PeerContext &context) const;
  bool hasDeviceReadChannel(uint8_t peerIndex, const ResourceId &scope);
  bool rememberInterest(uint8_t peerIndex, const ResourceId &resource);
  bool queueRead(uint8_t peerIndex, const ResourceId &resource);
  int findReadDependency(uint8_t peerIndex, const ResourceId &resource) const;
  bool sendRaw(const Endpoint &endpoint, const uint8_t *data, size_t length,
               uint8_t frameKind);
  bool sendProtected(uint8_t peerIndex, const DirectionalKeys *transmitKeys,
                     uint64_t sessionId, uint32_t *nextTransmitSequence,
                     uint32_t *lastActivityMs,
                     const uint8_t *applicationData, size_t applicationLength,
                     bool ackRequired, const ResourceId &resource,
                     bool actionDelivery = false,
                     uint32_t actionExpiresAtMs = 0);
  bool sendProtectedToEndpoint(
      uint8_t peerIndex, const Endpoint &endpoint,
      const DirectionalKeys *transmitKeys, uint64_t sessionId,
      uint32_t *nextTransmitSequence, uint32_t *lastActivityMs,
      const uint8_t *applicationData, size_t applicationLength,
      bool ackRequired, const ResourceId &resource,
      bool actionDelivery = false, uint32_t actionExpiresAtMs = 0);
  bool enqueueApplication(uint8_t peerIndex, const uint8_t *data,
                          size_t length, bool mayEstablishSession,
                          bool actionDelivery = false, uint32_t owner = 0);
  void drainDeferred();
  void expireControls(uint32_t now);
  void processDatagram(const Endpoint &source, const uint8_t *data,
                       size_t length);
#ifdef SUPLAN_TESTING
  void processFlood();
#endif  // SUPLAN_TESTING
  void processLocate(const Endpoint &source, const uint8_t *data,
                    size_t length);
  void processLocateReply(const Endpoint &source, const uint8_t *data,
                          size_t length);
  void processSessionInit(const Endpoint &source, const uint8_t *data,
                          size_t length);
  void processSessionAccept(const Endpoint &source, const uint8_t *data,
                            size_t length);
  void processProtected(const Endpoint &source, const uint8_t *frame,
                        size_t frameLength);
  void processApplication(SessionEntry *session, uint32_t sequence,
                          const uint8_t *data, size_t length,
                          bool duplicate);
  void sendAck(uint8_t peerIndex, SessionEntry *session, uint32_t sequence,
               uint8_t result);
  void noteReadState(uint8_t peerIndex, const ResourceId &resource);
  bool addInterest(uint8_t peerIndex, const ResourceId &resource,
                    uint8_t permissions);
  bool interested(uint8_t peerIndex, const ResourceId &resource) const;
  bool resourceFromApplication(const ApplicationDataView &application,
                               ResourceId *resource,
                               const uint8_t **payload,
                               size_t *payloadLength) const;
  bool buildResourceApplication(uint8_t messageClass, uint32_t messageType,
                                uint8_t flags,
                                const ResourceId &resource,
                                const uint8_t *payload, size_t payloadLength,
                                size_t *applicationLength);
  void handleNative(uint8_t peerIndex, SessionEntry *session,
                    uint32_t sequence,
                    const ApplicationDataView &application, bool duplicate);
  void handleSuplaCall(uint8_t peerIndex, SessionEntry *session,
                       uint32_t sequence,
                       const ApplicationDataView &application,
                       bool duplicate);

#if SUPLAN_READ_PROFILING_ENABLED
  struct ReadProfileState {
    ReadProfile window;
    uint32_t admittedMs[SUPLAN_MAX_READ_DEPENDENCIES] = {};
    uint32_t firstTxMs[SUPLAN_MAX_RETRY_SLOTS] = {};
    uint32_t lastStartMs = 0, lastEndMs = 0, reportMs = 0;
    bool started = false, readyFree = false;
  } readProfile_;
  void profileIterationEnd(uint32_t start);
#endif
  CryptoPort *crypto_;
  DatagramPort *datagrams_;
  ApplicationPort *application_;
  PeerTable *peers_;
  NodeAddress localAddress_;
  uint32_t nextFrameId_;
  uint32_t presenceBudgetEpochMs_ = 0;
#ifdef SUPLAN_TESTING
  uint16_t fragmentOrdinal_ = 0;
#endif  // SUPLAN_TESTING
  uint16_t presenceAttempts_ = 0;
  uint8_t suplaProtoVersion_;
  bool processing_ : 1;
  bool iterating_ : 1;
  bool retryDeferredForRx_ : 1;
  uint16_t nextReadDependency_ = 0;
  uint8_t nextDeviceReadSession_ = 0xff;  // No state fan-out scheduled.
  SessionEntry sessions_[SUPLAN_MAX_ACTIVE_SESSIONS];
  PendingHandshake pending_[SUPLAN_MAX_PENDING_HANDSHAKES];
  OutstandingLocate locates_[SUPLAN_MAX_OUTSTANDING_LOCATES];
  // Keep the 32-bit columns naturally aligned. Clearing the small slot
  // invalidates its id/timestamp, both overwritten on every admission.
  uint32_t interestIds_[SUPLAN_MAX_RUNTIME_INTERESTS] = {};
  uint32_t interestRefreshMs_[SUPLAN_MAX_RUNTIME_INTERESTS] = {};
  RuntimeInterest interests_[SUPLAN_MAX_RUNTIME_INTERESTS];
  RetryEntry retries_[SUPLAN_MAX_RETRY_SLOTS];
  DeferredApplication deferred_[SUPLAN_MAX_DEFERRED_APP_EVENTS];
  PeerRecovery recovery_[SUPLAN_MAX_PEER_RECOVERY_STATES];
  uint32_t readChannelIds_[SUPLAN_MAX_READ_DEPENDENCIES] = {};
  ReadDependency dependencies_[SUPLAN_MAX_READ_DEPENDENCIES];
#ifdef SUPLAN_TESTING
  FloodJob flood_ = {};
#endif  // SUPLAN_TESTING
  FragmentSender fragmentSender_;
  FragmentReassembler fragmentReassembler_;
  Diagnostics diagnostics_;
  PoolDiagnostics poolHighWater_;
#ifdef SUPLAN_TESTING
  RuntimeTestHooks hooks_ = {};
#endif  // SUPLAN_TESTING
  uint8_t applicationBuffer_[SUPLAN_MAX_APPLICATION_BYTES];
  // Outbound application frames are bounded by MAX_APPLICATION_BYTES. The
  // larger reassembly limit only applies to received frames.
  uint8_t transmitFrame_[SUPLAN_MAX_APPLICATION_BYTES +
                         kProtectedHeaderSize + kAeadTagSize];
  Endpoint fragmentEndpoint_;
#ifdef SUPLAN_TESTING
  DataTransmitObserver dataTransmitObserver_ = nullptr;
  void *dataTransmitContext_ = nullptr;
#endif  // SUPLAN_TESTING
};

}  // namespace SupLan
}  // namespace Supla

#endif  // !ARDUINO_ARCH_AVR

#endif  // SRC_SUPLAN_SUPLAN_RUNTIME_H_
