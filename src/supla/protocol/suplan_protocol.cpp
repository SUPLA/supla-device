// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 AC SOFTWARE SP. Z O.O.

#ifndef ARDUINO_ARCH_AVR

#include <supla/protocol/suplan_protocol.h>

#include <string.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <supla/debug/debug_log.h>
#include <supla/log_wrapper.h>
#include <supla/time.h>
#include <supla/crypto.h>
#include <supla/channels/channel_state.h>
#include <supla/channels/channel_handle.h>

#include <SuplaDevice.h>
#include <supla/at_channel.h>
#include <supla/channels/channel.h>
#include <supla/element.h>
#include <supla/control/hvac_base.h>
#include <supla/protocol/supla_srpc.h>
#include <supla/storage/storage.h>
#include <supla/storage/config.h>
#include <supla/suplan/suplan_server_associations.h>
#include <supla/suplan/bootstrap.h>
#include <supla/suplan/suplan_server_identity.h>

#include <new>

namespace Supla {
namespace Protocol {
namespace {
// SupLAN CONTROL_ACTION has a fixed 32-byte deferred application slot.
// 6-byte application header + 5-byte resource + 4-byte ActionId +
// 1-byte ParamSize leave at most 16 bytes of ACTION parameters.
// If an ACTION parameter structure grows past 16 bytes, review the SupLAN
// CONTROL_ACTION wire format, resource/queue budgets and codecs before
// changing the protocol. TCS_Action (Client -> Server) still allows 500 B.
static_assert(sizeof(TAction_ShadingSystem_Parameters) <=
                  Supla::SupLan::kControlActionMaxParams,
              "SupLAN CONTROL_ACTION supports at most 16-byte ACTION params");
static_assert(sizeof(TAction_RGBW_Parameters) <=
                  Supla::SupLan::kControlActionMaxParams,
              "SupLAN CONTROL_ACTION supports at most 16-byte ACTION params");
static_assert(sizeof(TAction_HVAC_Parameters) <=
                  Supla::SupLan::kControlActionMaxParams,
              "SupLAN CONTROL_ACTION supports at most 16-byte ACTION params");
static_assert(sizeof(TAction_AT_Parameters) <=
                  Supla::SupLan::kControlActionMaxParams,
              "SupLAN CONTROL_ACTION supports at most 16-byte ACTION params");
static_assert(sizeof(TAction_Relay_Parameters) <=
                  Supla::SupLan::kControlActionMaxParams,
              "SupLAN CONTROL_ACTION supports at most 16-byte ACTION params");

// Runtime diagnostics must not allocate, including on Arduino where the
// general flash-format logger uses String/heap. Reuse the existing log sinks.
#ifndef SUPLA_DEVICE_ESP32
#ifdef ARDUINO
using DiagnosticFormat = const __FlashStringHelper *;
#else
using DiagnosticFormat = const char *;
#endif
void diagnosticLog(int priority, DiagnosticFormat format, ...) {
#ifdef SUPLA_DISABLE_LOGS
  (void)priority;
  (void)format;
#else
  if (!SUPLA_LOG_IS_ENABLED(priority)) return;
  char message[192];
  va_list args;
  va_start(args, format);
#ifdef ARDUINO
  const int result = vsnprintf_P(message, sizeof(message),
      reinterpret_cast<PGM_P>(format), args);
#else
  const int result = vsnprintf(message, sizeof(message), format, args);
#endif
  va_end(args);
  if (result < 0) return;
  supla_vlog(priority, message);
  supla_debug_log_write(priority, message);
#endif
}
#define SUPLAN_DIAG_DEBUG(format, ...) \
  do { \
    if (SUPLA_LOG_IS_ENABLED(LOG_DEBUG)) \
      diagnosticLog(LOG_DEBUG, F(format), ##__VA_ARGS__); \
  } while (0)
#define SUPLAN_DIAG_INFO(format, ...) \
  do { \
    if (SUPLA_LOG_IS_ENABLED(LOG_INFO)) \
      diagnosticLog(LOG_INFO, F(format), ##__VA_ARGS__); \
  } while (0)
#define SUPLAN_DIAG_WARNING(format, ...) \
  do { \
    if (SUPLA_LOG_IS_ENABLED(LOG_WARNING)) \
      diagnosticLog(LOG_WARNING, F(format), ##__VA_ARGS__); \
  } while (0)
#else
// The IDF SDK adapter already uses a fixed stack buffer.
#define SUPLAN_DIAG_DEBUG SUPLA_LOG_DEBUG
#define SUPLAN_DIAG_INFO SUPLA_LOG_INFO
#define SUPLAN_DIAG_WARNING SUPLA_LOG_WARNING
#endif

// Only the D2D egress boundary substitutes validity. The common builder keeps
// D2S/local semantics. READ observes acquisition state; never calls a sensor.
bool buildD2dSnapshot(Channel *channel, TDS_SuplaDeviceChannel_E *snapshot) {
  if (!buildChannelSnapshot(channel, snapshot)) return false;
  snapshot->ValueValidityTimeSec = channel->getSupLanValidityTimeSec();
  const ChannelState view(snapshot, true);
  if (view.availableFor(ChannelCapability::Temperature) &&
      !isfinite(view.getValueDouble()))
    snapshot->Offline = SUPLA_CHANNEL_OFFLINE_FLAG_ONLINE_BUT_NOT_AVAILABLE;
  return true;
}
bool sourceControlAvailable(Element *element) {
  TDS_SuplaDeviceChannel_E snapshot = {};
  return element && buildChannelSnapshot(element->getChannel(), &snapshot) &&
         snapshot.Default != SUPLA_CHANNELFNC_NONE;
}
}  // namespace

SupLan::SupLan(SuplaDeviceClass *sdc, Supla::SupLan::PeerTable *peers,
               SupLanApplicationEventHandler eventHandler,
               void *eventContext)
    : ProtocolLayer(sdc), peers_(peers), runtime_(nullptr), transport_(nullptr),
      eventHandler_(eventHandler), eventContext_(eventContext), enabled_(true),
      transportWasOpen_(false) {
  configEmpty = false;
}

#ifdef SUPLAN_TESTING
SupLan::SupLan(SuplaDeviceClass *sdc, Supla::SupLan::PeerTable *peers,
               const SupLanResourceMapping *mappings, uint8_t mappingCount,
               SupLanApplicationEventHandler eventHandler, void *eventContext)
    : SupLan(sdc, peers, eventHandler, eventContext) {
  mappings_ = mappings;
  mappingCount_ = mappingCount;
}
#endif  // SUPLAN_TESTING

SupLan::~SupLan() {
  if (resources_) delete resources_->bindings;
  delete resources_;
}

void SupLan::attachRuntime(Supla::SupLan::Runtime *runtime) {
  runtime_ = runtime;
  if (resources_) resources_->attachRuntime(runtime);
  if (resources_ && resources_->bindings)
    resources_->bindings->attachRuntime(runtime);
}

void SupLan::attachTransportLifecycle(
    SupLanTransportLifecycle *transport) {
  if (transport_ != nullptr && transport_ != transport &&
      transport_->isOpen()) {
    transport_->close();
  }
  transport_ = transport;
  if (transport_ != nullptr) {
    transport_->resetOpenRetry();
  }
  transportWasOpen_ = transport_ != nullptr && transport_->isOpen();
}

void SupLan::setEnabled(bool enabled) {
  enabled_ = enabled;
}

void SupLan::onInit() {
  notifyConfigChange(-1);
  if (associations()) {
    resources_->presence().resetPending_ = true;
    resources_->presence().presenceCursor_ = 0;
    uint8_t jitter = 0;
    (void)Supla::Crypto::fillRandom(&jitter, sizeof(jitter));
    resources_->presence().nextPresenceMs_ = millis() + 100 + jitter;
  }
  if (associations() && sdc && sdc->getSrpcLayer()) {
    associations()->load(Supla::Storage::ConfigInstance(),
                         &sdc->getSrpcLayer()->serverIdentity());
  }
  if (associations()) (void)restoreBindings();
}

void SupLan::attachServerAssociations(
    Supla::Device::ServerAssociations *state) {
  serverAssociationRequired_ = state != nullptr;
  if (state && !resources_) {
    resources_ = Device::allocateSupLan<Device::RemoteResourceManager>(
        peers_, runtime_, this);
  }
  bindingConfigDirty_ = true;
  if (resources_) resources_->associations = state;
  if (resources_ && resources_->bindings)
    resources_->bindings->attachAssociations(state);
}

Device::ResourceBindingManager *SupLan::resourceBindings() {
  if (!resources_ || !associations()) return nullptr;
  if (!resources_->bindings) {
    resources_->bindings = Device::allocateSupLan<
        Device::ResourceBindingManager>(peers_, runtime_, resources_, this);
    if (resources_->bindings)
      resources_->bindings->attachAssociations(associations());
  }
  return resources_->bindings;
}

void SupLan::notifyConfigChange(int channelNumber) {
  (void)channelNumber;
  bindingConfigDirty_ = true;
  if (resources_) resources_->dependenciesChanged();
  if (resources_ && resources_->bindings)
    resources_->bindings->configChanged();
}

// Discover the feature only after an event, retaining lazy allocation.
// HVAC construction publishes metadata before configuration is loaded; the
// deferred pass sees the completed Element in the normal protocol cycle.
void SupLan::discoverBindings() {
  const auto identity = associations() ? associations()->identity() : nullptr;
  if (!identity || !identity->serverSyncComplete()) return;
  if (!bindingConfigDirty_) return;
  if (!resources_->bindings) {
    for (auto element = Element::begin(); element; element = element->next()) {
      const auto hvac = element->getHvacBase();
      if (!hvac) continue;
      for (uint8_t field = 0; field < 2; ++field) {
        const auto target =
            resolveChannelReference(hvac->bindingTarget(field), identity);
        if (target.kind != ChannelResolutionKind::kRemote) continue;
        if (!resourceBindings()) return;  // Retry allocation in normal cycle.
        break;
      }
      if (resources_->bindings) break;
    }
  }
  if (resources_->bindings) resources_->bindings->configChanged();
  bindingConfigDirty_ = false;
}

bool SupLan::restoreBindings() {
  if (!resources_ || !associations() || !associations()->storageReady())
    return false;
  return resources_->bindings || !associations()->bindingsStored() ||
      resourceBindings();
}

void SupLan::authorizationReplacing(const Supla::SupLan::PeerContext &context,
    const Supla::SupLan::AclEntry *expected, uint16_t count) {
  // The peer store committed topology and authority together. Only detach
  // already active RAM state; an unused binding owner need not be created.
  if (resources_ && resources_->bindings)
    resources_->bindings->authorizationReplacing(context, expected, count);
}

bool SupLan::setSuplanSourceAssociation(
    const TSDS_SuplaSetSuplanSourceAssociation &request,
    TDS_SuplaSetSuplanSourceAssociationResult *result) {
  if (!associations() || !enabled_) return false;
  *result = associations()->accept(request);
  return true;
}

bool SupLan::setSuplanDestinationAssociation(
    const TSDS_SuplaSetSuplanDestinationAssociation &request,
    TDS_SuplaSetSuplanDestinationAssociationResult *result) {
  if (!associations() || !enabled_) return false;
  *result = associations()->accept(request);
  if (result->Result == SUPLA_SUPLAN_RESULT_OK && resources_) {
    resources_->authorizationChanged();
  }
  return true;
}

void SupLan::suplanIdentityChanged() {
  notifyConfigChange(-1);
  if (!associations()) return;
  associations()->identityChanged();
  const auto identity = associations()->identity();
  if (identity && identity->fullScopeFenced() && resources_) {
    if (resources_->bindings) resources_->bindings->invalidateServerScope();
    resources_->invalidateServerScope();
  } else if (identity && identity->identityTransition() && resources_) {
    // Selective transitions keep demand/credentials, but invalidate borrowed
    // D2D snapshots immediately rather than waiting for a subsequent getter.
    resources_->authorizationChanged();
  }
}

bool SupLan::isSupLanServerCapable() const {
  return enabled_ && peers_ && runtime_ && runtime_->initialized() &&
      associations() && mapIsValid();
}

void SupLan::onFactoryReset() {
  notifyConfigChange(-1);
  disconnect();
  if (!associations() || !sdc || !sdc->getSrpcLayer()) return;
  if (resources_->bindings) resources_->bindings->attachAssociations(nullptr);
  associations()->load(Supla::Storage::ConfigInstance(),
                       &sdc->getSrpcLayer()->serverIdentity());
  if (resources_->bindings)
    resources_->bindings->attachAssociations(associations());
  resources_->authorizationChanged();
}

bool SupLan::onLoadConfig() {
  return true;
}

bool SupLan::verifyConfig() {
  return mapIsValid() && peers_ != nullptr && runtime_ != nullptr &&
         (!serverAssociationRequired_ || (resources_ && associations()));
}

bool SupLan::isEnabled() {
  return enabled_ && runtime_ != nullptr;
}

void SupLan::disconnect() {
  if (transport_ != nullptr && transport_->isOpen()) {
    transport_->close();
  }
  if (transport_ != nullptr) {
    transport_->resetOpenRetry();
  }
  transportWasOpen_ = false;
  clearPeerTransportState();
}

void SupLan::clearPeerTransportState() {
  if (peers_ == nullptr || runtime_ == nullptr) {
    return;
  }
  for (uint8_t i = 0; i < SUPLAN_MAX_PERSISTENT_PEERS; ++i) {
    (void)runtime_->forgetSession(i);
    runtime_->clearEndpoint(i);
  }
}

bool SupLan::isConfigEmpty() {
  return false;
}

#if SUPLAN_ITERATE_TIMING_ENABLED
namespace {
// Application work done while a received STATE is dispatched: the resource
// cache with its consumers, then the optional application event handler.
struct StateCallbackTiming {
  uint32_t count, sumResources, maxResources, sumHandler, maxHandler;
  uint32_t slowestMs, slowestChannelId;
} stateCallbackTiming = {};
}  // namespace
#endif  // SUPLAN_ITERATE_TIMING_ENABLED

bool SupLan::iterate(uint32_t nowMs) {
  // Optional wall-clock diagnostics. All paths, including early returns,
  // contribute to the same 5 s window. No logging inside measured stages.
#if SUPLAN_ITERATE_TIMING_ENABLED
  struct IterateTiming {
    enum Stage {
      kEnabled, kLoad, kIdentity, kRestore, kResources,
      kNetwork, kBindings, kPresence, kOwnership, kRuntime, kStageCount
    };
    uint32_t startMs = millis();
    uint32_t stageStartMs = startMs;
    uint32_t elapsed[kStageCount] = {};
    Stage stage = kEnabled;

    void next(Stage nextStage) {
      const uint32_t now = millis();
      elapsed[stage] += now - stageStartMs;
      stageStartMs = now;
      stage = nextStage;
    }

    ~IterateTiming() {
      static uint32_t windowMs, lastStartMs, lastEndMs;
      static uint32_t calls, periods, sumPeriod, maxPeriod;
      static uint32_t sumOutside, maxOutside, sumRun, maxRun;
      static uint32_t sums[kStageCount] = {};
      static uint32_t maxima[kStageCount] = {};
      static bool havePrevious = false;
      const uint32_t endMs = millis();
      elapsed[stage] += endMs - stageStartMs;
      const uint32_t run = endMs - startMs;
      if (!calls) windowMs = startMs;
      if (havePrevious) {
        const uint32_t period = startMs - lastStartMs;
        const uint32_t outside = startMs - lastEndMs;
        ++periods;
        sumPeriod += period;
        sumOutside += outside;
        if (period > maxPeriod) maxPeriod = period;
        if (outside > maxOutside) maxOutside = outside;
      }
      lastStartMs = startMs;
      havePrevious = true;
      ++calls;
      sumRun += run;
      if (run > maxRun) maxRun = run;
      for (unsigned i = 0; i < kStageCount; ++i) {
        sums[i] += elapsed[i];
        if (elapsed[i] > maxima[i]) maxima[i] = elapsed[i];
      }
      if (endMs - windowMs >= 5000) {
        SUPLA_LOG_INFO(
            "SupLAN timing: calls=%" PRIu32 " avg_period_ms=%" PRIu32
            " max_period_ms=%" PRIu32 " avg_run_ms=%" PRIu32
            " max_run_ms=%" PRIu32 " avg_outside_ms=%" PRIu32
            " max_outside_ms=%" PRIu32,
            calls, periods ? sumPeriod / periods : 0, maxPeriod,
            sumRun / calls, maxRun,
            periods ? sumOutside / periods : 0, maxOutside);
        static const char *const names[kStageCount] = {
            "enabled", "load", "identity", "restore", "resources",
            "network", "bindings", "presence", "ownership", "runtime"};
        // Stage averages include skipped stages as zero; maxima are per call.
        for (unsigned i = 0; i < kStageCount; i += 2) {
          SUPLA_LOG_INFO(
              "SupLAN stages ms avg/max: %s=%" PRIu32 "/%" PRIu32
              " %s=%" PRIu32 "/%" PRIu32,
              names[i], sums[i] / calls, maxima[i],
              names[i + 1], sums[i + 1] / calls, maxima[i + 1]);
        }
        auto &cb = stateCallbackTiming;
        SUPLA_LOG_INFO(
            "SupLAN state callback n=%" PRIu32 " ms avg/max resources=%" PRIu32
            "/%" PRIu32 " handler=%" PRIu32 "/%" PRIu32 " slowest_ms=%" PRIu32
            " ChannelId=%" PRIu32,
            cb.count, cb.count ? cb.sumResources / cb.count : 0,
            cb.maxResources, cb.count ? cb.sumHandler / cb.count : 0,
            cb.maxHandler, cb.slowestMs, cb.slowestChannelId);
        cb = StateCallbackTiming();
        calls = periods = sumPeriod = maxPeriod = 0;
        sumOutside = maxOutside = sumRun = maxRun = 0;
        for (unsigned i = 0; i < kStageCount; ++i) {
          sums[i] = maxima[i] = 0;
        }
      }
      // Exclude reporting from run/stages and the next outside interval.
      // The start-to-start period still includes the reporting overhead.
      lastEndMs = millis();
    }
  } timing;
#endif  // SUPLAN_ITERATE_TIMING_ENABLED
  if (!isEnabled()) {
    return false;
  }

  // Resource orchestration, especially SRPC STREAM, is independent of the
  // UDP transport being open. D2D refresh remains in its own backend.
#if SUPLAN_ITERATE_TIMING_ENABLED
  timing.next(IterateTiming::kLoad);
#endif
  if (associations()) associations()->retryLoad(nowMs);
#if SUPLAN_ITERATE_TIMING_ENABLED
  timing.next(IterateTiming::kIdentity);
#endif
  const auto identity = associations() ? associations()->identity() : nullptr;
  if (associations()) associations()->refreshOwnership();
#if SUPLAN_ITERATE_TIMING_ENABLED
  timing.next(IterateTiming::kRestore);
#endif
  if (associations()) (void)restoreBindings();
#if SUPLAN_ITERATE_TIMING_ENABLED
  timing.next(IterateTiming::kResources);
#endif
  // A Source must also advertise an authoritative empty binding set. Without
  // its owner no sendDesired() would start that first peer session.
  if (resources_ && !resources_->bindings && identity &&
      identity->serverSyncComplete() && peers_ && peers_->aclEntryCount() &&
      peers_->entryCount(false))
    (void)resourceBindings();
  discoverBindings();
  if (resources_) resources_->iterate(nowMs);
#if SUPLAN_ITERATE_TIMING_ENABLED
  timing.next(IterateTiming::kNetwork);
#endif
  if (transport_ != nullptr) {
    if (!transport_->networkReady(nowMs)) {
      if (transport_->isOpen() || transportWasOpen_) {
        SUPLA_LOG_INFO("SupLAN UDP closed: network unavailable");
        transport_->close();
        clearPeerTransportState();
      }
      transportWasOpen_ = false;
      transport_->resetOpenRetry();
      return false;
    }

    if (!transport_->isOpen()) {
      if (transportWasOpen_) {
        clearPeerTransportState();
        transportWasOpen_ = false;
      }
      if (transport_->openIfDue(nowMs)) {
        transportWasOpen_ = transport_->isOpen();
      }
      if (!transport_->isOpen()) {
        return false;
      }
    }
    transportWasOpen_ = true;
  }

#if SUPLAN_ITERATE_TIMING_ENABLED
  timing.next(IterateTiming::kBindings);
#endif
  if (resources_ && resources_->bindings) resources_->bindings->iterate(nowMs);
#if SUPLAN_ITERATE_TIMING_ENABLED
  timing.next(IterateTiming::kPresence);
#endif
  if (resources_ &&
      (resources_->presence().resetPending_ ||
       resources_->presence().awakePending_) &&
      static_cast<int32_t>(nowMs - resources_->presence().nextPresenceMs_) >=
          0) {
    if (resources_->presence().presenceCursor_ < SUPLAN_MAX_PERSISTENT_PEERS) {
      const auto index = resources_->presence().presenceCursor_++;
      if (resources_->presence().resetPending_)
        runtime_->announcePresence(index, 0, true);
      if (resources_->presence().awakePending_) {
        if (runtime_->announcePresence(
                index, resources_->presence().awakeWindowMs_, false)) {
          resources_->presence().awakeUntilMs_ =
              nowMs + resources_->presence().awakeWindowMs_;
        }
        runtime_->publishCurrentInterests(index);
      }
      resources_->presence().nextPresenceMs_ = nowMs + 10;
    } else {
      resources_->presence().resetPending_ =
          resources_->presence().awakePending_ = false;
    }
  }
#if SUPLAN_ITERATE_TIMING_ENABLED
  timing.next(IterateTiming::kOwnership);
#endif
  // Recheck after callbacks in the preceding SDK stages.
  if (associations()) associations()->refreshOwnership();
#if SUPLAN_ITERATE_TIMING_ENABLED
  timing.next(IterateTiming::kRuntime);
#endif
  runtime_->iterate();
  reportRecovery(runtime_->nowMs());
#if SUPLAN_READ_PROFILING_ENABLED
  if (SUPLA_LOG_IS_ENABLED(LOG_INFO) && runtime_->readProfileDue()) {
    const auto p = runtime_->takeReadProfile();
    SUPLAN_DIAG_INFO("SupLAN perf window_ms=%" PRIu32 " calls=%" PRIu32
        " rx=%" PRIu32 " rx_full=%" PRIu32 " read_tx=%" PRIu32
        " retry_tx=%" PRIu32 " bytes=%" PRIu32,
        p.elapsedMs, p.calls, p.rx, p.rxBudgetHits, p.readTx, p.retryTx,
        p.workspaceBytes);
    if (p.deviceReadTx || p.deviceReadAckOk || p.deviceReadAckDenied ||
        p.deviceReadAckTimeout) {
      SUPLAN_DIAG_INFO("SupLAN DEVICE READ tx=%" PRIu32 " ack_ok=%" PRIu32
          " ack_denied=%" PRIu32 " ack_timeout=%" PRIu32,
          p.deviceReadTx, p.deviceReadAckOk, p.deviceReadAckDenied,
          p.deviceReadAckTimeout);
    }
    SUPLAN_DIAG_INFO("SupLAN perf ms avg/max period=%" PRIu32 "/%" PRIu32
        " outside=%" PRIu32 "/%" PRIu32 " run=%" PRIu32 "/%" PRIu32
        " rx_dispatch=%" PRIu32 "/%" PRIu32 " send=%" PRIu32 "/%" PRIu32,
        p.period.average(), p.period.maximum, p.outside.average(),
        p.outside.maximum, p.run.average(), p.run.maximum,
        p.rxDispatch.average(), p.rxDispatch.maximum,
        p.send.average(), p.send.maximum);
    SUPLAN_DIAG_INFO("SupLAN perf ms n/avg/max queue=%" PRIu32 "/%" PRIu32
        "/%" PRIu32 " ack=%" PRIu32 "/%" PRIu32 "/%" PRIu32
        " state=%" PRIu32 "/%" PRIu32 "/%" PRIu32
        " hold=%" PRIu32 "/%" PRIu32 "/%" PRIu32,
        p.queue.count, p.queue.average(), p.queue.maximum,
        p.ack.count, p.ack.average(), p.ack.maximum,
        p.state.count, p.state.average(), p.state.maximum,
        p.hold.count, p.hold.average(), p.hold.maximum);
    SUPLAN_DIAG_INFO("SupLAN crypto ms n/avg/max material=%" PRIu32
        "/%" PRIu32 "/%" PRIu32 " keys=%" PRIu32 "/%" PRIu32 "/%" PRIu32,
        p.peerMaterial.count, p.peerMaterial.average(), p.peerMaterial.maximum,
        p.sessionKeys.count, p.sessionKeys.average(), p.sessionKeys.maximum);
    // Handler wall times include nested material/key derivation and sends.
    SUPLAN_DIAG_INFO("SupLAN handshake ms n/avg/max init=%" PRIu32
        "/%" PRIu32 "/%" PRIu32 " accept=%" PRIu32 "/%" PRIu32 "/%" PRIu32
        " full=%" PRIu32 " retry_peak=%" PRIu32 " retry_capacity=%u",
        p.sessionInit.count, p.sessionInit.average(), p.sessionInit.maximum,
        p.sessionAccept.count, p.sessionAccept.average(),
        p.sessionAccept.maximum,
        p.handshakeFull, p.retryPeak, SUPLAN_MAX_RETRY_SLOTS);
    SUPLAN_DIAG_INFO("SupLAN perf stalls queue=%" PRIu32 " retry=%" PRIu32
        " fairness=%" PRIu32 " ready_free_ticks=%" PRIu32
        " ready_free_ms=%" PRIu32 " slot_used_ticks=%" PRIu32
        " yield=%" PRIu32 " backoff=%" PRIu32 " ack_timeout=%" PRIu32
        " state_timeout=%" PRIu32 " send_fail=%" PRIu32
        " deadline_read_expired=%" PRIu32,
        p.queueFull, p.retryFull, p.fairnessSkips, p.readyFreeTicks,
        p.readyFreeMs, p.slotUsedTicks, p.cycleYield, p.backoff,
        p.ackTimeout, p.stateTimeout, p.sendFailed, p.deadlineReadExpired);
    SUPLAN_DIAG_INFO("SupLAN perf state_ms buckets <=10/50/100/250/500/>500="
        "%" PRIu32 "/%" PRIu32 "/%" PRIu32 "/%" PRIu32 "/%" PRIu32
        "/%" PRIu32, p.state.buckets[0], p.state.buckets[1],
        p.state.buckets[2], p.state.buckets[3], p.state.buckets[4],
        p.state.buckets[5]);
    (void)p;
  }
#endif
  return true;
}

bool SupLan::isNetworkRestartRequested() {
  return false;
}

bool SupLan::protectsNetworkFromPeerRestart() {
  return transport_ != nullptr && isRegisteredAndReady();
}

uint32_t SupLan::getConnectionFailTime() {
  return 0;
}

bool SupLan::isRegisteredAndReady() {
  return isEnabled() && mapIsValid() && isTransportOpen();
}

bool SupLan::isTransportOpen() const {
  return transport_ == nullptr || transport_->isOpen();
}

#ifdef SUPLAN_TESTING
const SupLanResourceMapping *SupLan::findResource(uint32_t resourceId) const {
  for (uint8_t i = 0; i < mappingCount_; ++i) {
    if (mappings_[i].resourceId == resourceId) {
      return &mappings_[i];
    }
  }
  return nullptr;
}
#endif  // SUPLAN_TESTING

bool SupLan::mapIsValid() const {
#ifdef SUPLAN_TESTING
  if (associations() && !mappings_ && !mappingCount_) return true;
  if (mappings_ == nullptr || mappingCount_ == 0 ||
      mappingCount_ > kMaxResourceMappings) {
    return false;
  }
  for (uint8_t i = 0; i < mappingCount_; ++i) {
    if (mappings_[i].resourceId == 0 || mappings_[i].peerIndex >=
            SUPLAN_MAX_PERSISTENT_PEERS) {
      return false;
    }
    for (uint8_t j = 0; j < i; ++j) {
      if (mappings_[i].resourceId == mappings_[j].resourceId &&
          mappings_[i].peerIndex == mappings_[j].peerIndex) {
        return false;
      }
    }
  }
  return true;
#else
  return associations() != nullptr;
#endif
}

Channel *SupLan::localChannel(uint32_t id, bool *eventOnly) const {
  if (associations() && associations()->identity()) {
    auto channel = associations()->identity()->resolve(id).channel;
    if (eventOnly)
      *eventOnly = channel &&
          channel->getChannelType() == SUPLA_CHANNELTYPE_ACTIONTRIGGER;
    return channel;
  }
#ifdef SUPLAN_TESTING
  if (auto mapping = findResource(id)) {
    if (eventOnly) *eventOnly = mapping->eventOnly;
    return Channel::GetByChannelNumber(mapping->channelNumber);
  }
#endif  // SUPLAN_TESTING
  return nullptr;
}

void SupLan::putSuplaUint32(uint8_t output[4], uint32_t value) {
  output[0] = static_cast<uint8_t>(value);
  output[1] = static_cast<uint8_t>(value >> 8);
  output[2] = static_cast<uint8_t>(value >> 16);
  output[3] = static_cast<uint8_t>(value >> 24);
}

uint32_t SupLan::getSuplaUint32(const uint8_t input[4]) {
  return static_cast<uint32_t>(input[0]) |
      (static_cast<uint32_t>(input[1]) << 8) |
      (static_cast<uint32_t>(input[2]) << 16) |
      (static_cast<uint32_t>(input[3]) << 24);
}

uint8_t SupLan::channelOfflineState(const Supla::Channel *channel) {
  if (channel->isStateFirmwareUpdateOngoing()) {
    return SUPLA_CHANNEL_OFFLINE_FLAG_FIRMWARE_UPDATE_ONGOING;
  }
  if (channel->isStateOfflineRemoteWakeupNotSupported()) {
    return SUPLA_CHANNEL_OFFLINE_FLAG_OFFLINE_REMOTE_WAKEUP_NOT_SUPPORTED;
  }
  if (channel->isStateOnlineAndNotAvailable()) {
    return SUPLA_CHANNEL_OFFLINE_FLAG_ONLINE_BUT_NOT_AVAILABLE;
  }
  if (!channel->isStateOnline()) {
    return SUPLA_CHANNEL_OFFLINE_FLAG_OFFLINE;
  }
  return SUPLA_CHANNEL_OFFLINE_FLAG_ONLINE;
}

uint32_t SupLan::nextDeviceReadChannel(
    const Supla::SupLan::PeerContext &context, uint16_t &cursor) {
  using Supla::SupLan::kAuthorityServer;
  auto identity = associations() ? associations()->identity() : nullptr;
  if (context.authorityType == kAuthorityServer && identity) {
    if (!identity->identityAvailable() || identity->identityTransition() ||
        static_cast<uint32_t>(identity->serverDeviceId()) !=
            context.source.nodeId) return 0;
    int number = 255;
    uint32_t id = 0;
    for (auto ch = Channel::Begin(); ch; ch = ch->next()) {
      const int candidate = ch->getChannelNumber();
      if (candidate >= cursor && candidate < number &&
          ch->getServerChannelId()) {
        number = candidate;
        id = ch->getServerChannelId();
      }
    }
    if (id) cursor = number + 1;
    return id;
  }
#ifdef SUPLAN_TESTING
  while (cursor < mappingCount_) {
    const auto &mapping = mappings_[cursor++];
    if (mapping.eventOnly || Channel::GetByChannelNumber(mapping.channelNumber))
      return mapping.resourceId;
  }
#endif
  return 0;
}

bool SupLan::readResource(const Supla::SupLan::ResourceId &resource,
                          bool *eventOnly, uint8_t *payload,
                          size_t capacity, size_t *payloadLength) {
  if (eventOnly == nullptr || payload == nullptr || payloadLength == nullptr ||
      resource.type != Supla::SupLan::kResourceTypeChannel) {
    return false;
  }
  bool onlyEvents = false;
  auto channel = localChannel(resource.id, &onlyEvents);
  if (onlyEvents) {
    *eventOnly = true;
    *payloadLength = 0;
    return false;
  }
  if (channel == nullptr || capacity < 14) {
    return false;
  }
  *eventOnly = false;
  if (fullChannelSnapshots()) {
    TDS_SuplaDeviceChannel_E snapshot;
    if (capacity < sizeof(snapshot) ||
        !buildD2dSnapshot(channel, &snapshot)) return false;
    memcpy(payload, &snapshot, sizeof(snapshot));
    *payloadLength = sizeof(snapshot);
    return true;
  }
#ifdef SUPLAN_TESTING
  payload[0] = Supla::SupLan::kChannelNumberUnresolved;
  TDS_SuplaDeviceChannel_E snapshot;
  if (!buildD2dSnapshot(channel, &snapshot)) return false;
  payload[1] = snapshot.Offline;
  putSuplaUint32(payload + 2, channel->getSupLanValidityTimeSec());
  channel->fillRawValue(payload + 6);
  *payloadLength = 14;
  return true;
#else
  return false;
#endif  // SUPLAN_TESTING
}

uint8_t SupLan::dispatchControlAction(
    const Supla::SupLan::ResourceId &resource, uint32_t actionId,
    const uint8_t *params, size_t length) {
  auto channel = resource.type == Supla::SupLan::kResourceTypeChannel
      ? localChannel(resource.id) : nullptr;
  if (!channel)
    return SUPLA_RESULTCODE_CHANNELNOTFOUND;
  auto element =
      Supla::Element::getElementByChannelNumber(channel->getChannelNumber());
  if (element && !sourceControlAvailable(element))
    return SUPLA_RESULTCODE_ACTION_UNSUPPORTED;
  return element ? element->handleRemoteAction(actionId, params, length)
                 : SUPLA_RESULTCODE_CHANNELNOTFOUND;
}

uint8_t SupLan::dispatchControl(const Supla::SupLan::ResourceId &resource,
                                uint32_t messageType,
                                const uint8_t *payload,
                                size_t payloadLength) {
  if (resource.type != Supla::SupLan::kResourceTypeChannel ||
      messageType != Supla::SupLan::kSuplaCallChannelSetValue ||
      payload == nullptr || payloadLength != 17 ||
      payload[4] != Supla::SupLan::kChannelNumberUnresolved) {
    return SUPLA_RESULTCODE_UNSUPORTED;
  }
  auto channel = localChannel(resource.id);
  if (!channel) {
    return SUPLA_RESULTCODE_CHANNELNOTFOUND;
  }
  const auto number = channel->getChannelNumber();
  Supla::Element *element =
      Supla::Element::getElementByChannelNumber(number);
  if (element == nullptr) {
    return SUPLA_RESULTCODE_CHANNELNOTFOUND;
  }
  TSD_SuplaChannelNewValue newValue = {};
  newValue.SenderID = static_cast<_supla_int_t>(getSuplaUint32(payload));
  newValue.ChannelNumber = number;
  newValue.DurationMS = getSuplaUint32(payload + 5);
  memcpy(newValue.value, payload + 9, SUPLA_CHANNELVALUE_SIZE);
  const int32_t result = element->handleRemoteNewValue(&newValue);
  if (result > 0) {
    return SUPLA_RESULTCODE_TRUE;
  }
  if (result == 0) {
    return SUPLA_RESULTCODE_FALSE;
  }
  return SUPLA_RESULTCODE_UNSUPORTED;
}

void SupLan::receiveState(uint8_t peerIndex,
                          const Supla::SupLan::ResourceId &resource,
                          uint32_t messageType, const uint8_t *payload,
                          size_t payloadLength) {
#if SUPLAN_ITERATE_TIMING_ENABLED
  const uint32_t timingStart = millis();
#endif
  if (resources_ && messageType == 6) {
    resources_->receive(peerIndex, resource, payload, payloadLength,
                         runtime_->nowMs());
  }
#if SUPLAN_ITERATE_TIMING_ENABLED
  const uint32_t timingResources = millis();
#endif
  if (eventHandler_ != nullptr) {
    eventHandler_(eventContext_, kSupLanRemoteState, peerIndex, resource,
                  messageType,
                  payload, payloadLength);
  }
#if SUPLAN_ITERATE_TIMING_ENABLED
  auto &cb = stateCallbackTiming;
  const uint32_t resourcesMs = timingResources - timingStart;
  const uint32_t handlerMs = millis() - timingResources;
  ++cb.count;
  cb.sumResources += resourcesMs;
  cb.sumHandler += handlerMs;
  if (resourcesMs > cb.maxResources) cb.maxResources = resourcesMs;
  if (handlerMs > cb.maxHandler) cb.maxHandler = handlerMs;
  if (resourcesMs + handlerMs > cb.slowestMs) {
    cb.slowestMs = resourcesMs + handlerMs;
    cb.slowestChannelId = resource.id;
  }
#endif
}

void SupLan::receiveAction(uint8_t peerIndex,
                           const Supla::SupLan::ResourceId &resource,
                           uint32_t messageType, const uint8_t *payload,
                           size_t payloadLength) {
  if (messageType == Supla::SupLan::kSuplaCallActionTrigger &&
      payload && payloadLength == 15 &&
      resource.type == Supla::SupLan::kResourceTypeChannel)
    Supla::ChannelHandle::receiveAction(resource.id,
                                       getSuplaUint32(payload + 1));
  if (eventHandler_ != nullptr) {
    eventHandler_(eventContext_, kSupLanRemoteAction, peerIndex, resource,
                  messageType,
                  payload, payloadLength);
  }
}

uint8_t SupLan::receiveBindings(uint8_t peer, const uint8_t *body,
                                size_t length) {
  auto bindings = resourceBindings();
  return bindings ? bindings->accept(peer, body, length)
                  : SUPLA_RESULTCODE_UNKNOWN_ERROR;
}
bool SupLan::bindingSessionNeeded(uint8_t peer) {
  const auto identity = associations() ? associations()->identity() : nullptr;
  const auto owner = peers_ ? peers_->get(peer) : nullptr;
  if (!identity || !identity->serverSyncComplete() || !owner ||
      owner->destination || !peers_->hasActiveGrants(peer)) return false;
  // Source must also send authoritative empty sets to withdraw old bindings.
  const auto bindings = resourceBindings();
  return bindings && bindings->sessionNeeded(peer);
}
bool SupLan::share(const TDS_SuplaEnsureResourceShare &request) {
  return sdc && sdc->getSrpcLayer() &&
         sdc->getSrpcLayer()->ensureResourceShare(request);
}
void SupLan::cancelShare() {
  if (sdc && sdc->getSrpcLayer())
    sdc->getSrpcLayer()->cancelEnsureResourceShare();
}
void SupLan::ensureResourceShareResult(
    const TSD_SuplaEnsureResourceShareResult &result) {
  if (resources_ && resources_->bindings)
    resources_->bindings->ensureShareResult(result);
}

bool SupLan::admitDiagnostic(uint32_t now, uint32_t *suppressed) {
  if (diagnosticSuppressed_ && now - diagnosticLastMs_ < 5000) {
    if (diagnosticSuppressed_ != UINT32_MAX) ++diagnosticSuppressed_;
    return false;
  }
  diagnosticLastMs_ = now;
  *suppressed = diagnosticSuppressed_ ? diagnosticSuppressed_ - 1 : 0;
  diagnosticSuppressed_ = 1;
  return true;
}

void SupLan::diagnosticContext(uint8_t peer,
    const Supla::SupLan::ResourceId &resource, char *text, size_t size) const {
  text[0] = 0;
  if (peer != 0xff && peers_ && peers_->get(peer))
    snprintf(text, size, " peer=%u", peer);
  const size_t used = strlen(text);
  if (resource.type == Supla::SupLan::kResourceTypeChannel && resource.id)
    snprintf(text + used, size - used, " ChannelId=%" PRIu32, resource.id);
}

void SupLan::capacityLimited(const Supla::SupLan::CapacityDiagnostic &event) {
  using C = Supla::SupLan::CapacityDiagnostic;
  // Waiting for a slot is ordinary backpressure: DEBUG only, so it never
  // spends the WARNING rate-limit window while DEBUG is disabled.
  const bool deferred = event.outcome == C::Outcome::Deferred;
  if (!SUPLA_LOG_IS_ENABLED(deferred ? LOG_DEBUG : LOG_WARNING)) return;
  uint32_t suppressed;
  if (!admitDiagnostic(runtime_ ? runtime_->nowMs() : millis(), &suppressed))
    return;
  const char *pool = "unknown";
  switch (event.pool) {
    case C::Pool::Pending: pool = "pending_handshakes"; break;
    case C::Pool::Sessions: pool = "sessions"; break;
    case C::Pool::Locates: pool = "locates"; break;
    case C::Pool::ReadDependencies: pool = "read_dependencies"; break;
    case C::Pool::Retries: pool = "retries"; break;
    case C::Pool::RetryFrame: pool = "retry_frame_bytes"; break;
    case C::Pool::Interests: pool = "runtime_interests"; break;
    case C::Pool::Deferred: pool = "deferred_events"; break;
  }
  const char *operation = "unknown";
  switch (event.operation) {
    case C::Operation::Handshake: operation = "handshake"; break;
    case C::Operation::Locate: operation = "locate"; break;
    case C::Operation::Read: operation = "read"; break;
    case C::Operation::Action: operation = "action"; break;
    case C::Operation::Send: operation = "protected_send"; break;
  }
  char context[64];
  diagnosticContext(event.peer, event.resource, context, sizeof(context));
#define SUPLAN_CAPACITY_FORMAT "SupLAN capacity pool=%s used=%" PRIu32 \
    " limit=%" PRIu32 " operation=%s outcome=%s%s suppressed=%" PRIu32
  if (deferred) {
    SUPLAN_DIAG_DEBUG(SUPLAN_CAPACITY_FORMAT, pool, event.used, event.limit,
        operation, "deferred", context, suppressed);
  } else {
    SUPLAN_DIAG_WARNING(SUPLAN_CAPACITY_FORMAT, pool, event.used, event.limit,
        operation, "rejected", context, suppressed);
  }
#undef SUPLAN_CAPACITY_FORMAT
  (void)pool;
  (void)operation;
}

void SupLan::reportRecovery(uint32_t now) {
  if (!recoveryReportActive_ || !runtime_ ||
      !SUPLA_LOG_IS_ENABLED(LOG_INFO)) return;
  const bool due = static_cast<uint32_t>(now - recoveryReportMs_) >= 5000;
  if (!due && !recoveryReportPending_) return;
  recoveryReportPending_ = false;
  const auto recovery = runtime_->recoverySummary();
  // Peers left in backoff end this report; their next cycle starts a new one.
  const bool complete = !recovery.active && !recovery.waitingSnapshots;
  if (!due && !complete) return;
  recoveryReportMs_ = now;
  if (complete) recoveryReportActive_ = false;
  const auto snapshots = resources_
      ? resources_->snapshotSummary(now)
      : Supla::Device::RemoteResourceManager::SnapshotSummary{};
  SUPLAN_DIAG_INFO("SupLAN recovery %s sessions=%u/%u active=%u backoff=%u"
      " resources=%u consumers=%u resource_sessions=%u awaiting_first=%u"
      " awaiting_snapshot=%u state_received=%u value_available=%u",
      complete ? "cycle ended" : "progress", recovery.sessions, recovery.peers,
      recovery.active, recovery.scheduled, snapshots.resources,
      snapshots.consumers, snapshots.sessionReady, snapshots.awaitingFirst,
      recovery.waitingSnapshots, snapshots.received, snapshots.available);
  (void)snapshots;
#if !SUPLAN_READ_PROFILING_ENABLED
  // Bounded report-time inspection only; no state retained per peer/resource.
  for (uint16_t peer = 0; peer < SUPLAN_MAX_PERSISTENT_PEERS; ++peer) {
    const auto read = runtime_->readRecoverySummary(peer);
    if (!read.waiting) continue;
    const char *phase = "not_queued";
    if (read.examplePhase == 1) phase = "queued";
    if (read.examplePhase == 2) phase = "awaiting_ack";
    if (read.examplePhase == 3) phase = "awaiting_state";
    SUPLAN_DIAG_INFO("SupLAN READ peer=%u pending=%u not_queued=%u queued=%u"
        " awaiting_ack=%u awaiting_state=%u cycle_left_ms=%" PRIu32
        " backoff_ms=%" PRIu32 " example_type=%u example_id=%" PRIu32
        " phase=%s attempts=%u timer_age_ms=%" PRIu32,
        peer, read.waiting, read.notQueued, read.queued, read.awaitingAck,
        read.awaitingState, read.cycleRemainingMs, read.backoffRemainingMs,
        read.example.type, read.example.id, phase, read.exampleAttempts,
        read.exampleTimerAgeMs);
    (void)phase;
  }
#endif
}

void SupLan::diagnostic(Supla::SupLan::DiagnosticEvent event, uint8_t peer,
                        const Supla::SupLan::ResourceId &resource,
                        uint32_t detail) {
  using E = Supla::SupLan::DiagnosticEvent;
  const bool warning = event == E::RecoveryFailed ||
      event == E::ReadAckTimeout || event == E::ReadStateTimeout ||
      (event == E::ReadTransmit && !detail) ||
      (event == E::ReadRetry && !(detail & 1));
  const bool rejection = event >= E::RejectAuthority;
  // Disabled DEBUG rejects must not spend the WARNING rate-limit window.
  if (((rejection && !warning) || event == E::ResetSendFailed) &&
      !SUPLA_LOG_IS_ENABLED(LOG_DEBUG)) return;
  if (event == E::RecoveryFailed || event == E::RecoveryComplete)
    recoveryReportPending_ = true;  // Even when the warning is rate-limited.
  uint32_t count = 0;
  if ((warning || rejection || event == E::ResetSendFailed) &&
      !admitDiagnostic(runtime_ ? runtime_->nowMs() : millis(), &count)) return;
  (void)count;  // Log arguments are compiled out with SUPLA_DISABLE_LOGS.
  if (!SUPLAN_READ_TRACE_ENABLED &&
      (event == E::ReadAccepted || event == E::ReadQueued ||
       (event == E::ReadTransmit && detail) || event == E::ReadReceive ||
       event == E::StateTransmit || event == E::AckWithoutState ||
       event == E::AckWithState)) return;
  // Literal formats use the SDK's flash-string logging on Arduino.
  switch (event) {
    case E::RecoveryBegin:
      if (!recoveryReportActive_) {
        recoveryReportActive_ = true;
        recoveryReportMs_ = (runtime_ ? runtime_->nowMs() : millis()) - 5000;
      }
      break;
    case E::RecoveryFailed: {
      char context[64];
      diagnosticContext(peer, resource, context, sizeof(context));
      SUPLAN_DIAG_WARNING("SupLAN recovery cycle failed%s"
          " next_retry_ms=%" PRIu32 " suppressed=%" PRIu32,
          context, detail, count);
      break;
    }
    case E::RecoveryComplete:
      break;
    case E::ReadAccepted:
      SUPLAN_DIAG_DEBUG(
          "SupLAN SUPLAN_PEER peer=%u ChannelId=%" PRIu32
          " READ logical demand accepted reason=%s awaiting queue/session",
          peer, resource.id,
                      detail == 2 ? "recovery"
                                  : detail ? "periodic" : "initial");
      break;
    case E::ReadQueued:
      SUPLAN_DIAG_DEBUG("SupLAN SUPLAN_PEER peer=%u ChannelId=%" PRIu32
                      " READ queue admission attempt"
                      " detail=%" PRIu32,
                      peer, resource.id, detail);
      break;
    case E::ReadTransmit:
      if (!detail) {
        SUPLAN_DIAG_WARNING("SupLAN peer=%u ChannelId=%" PRIu32
            " READ transmit failed suppressed=%" PRIu32,
            peer, resource.id, count);
        break;
      }
      SUPLAN_DIAG_DEBUG("SupLAN SUPLAN_PEER peer=%u ChannelId=%" PRIu32
                      " READ transmit result=%s awaiting snapshot",
                      peer, resource.id, detail ? "SENT" : "TRANSPORT_FAILED");
      break;
    case E::ReadRetry:
      if (detail & 1) {
        SUPLAN_DIAG_DEBUG("SupLAN peer=%u ChannelId=%" PRIu32
            " READ retry attempt=%" PRIu32 " result=SENT",
            peer, resource.id, detail >> 1);
      } else {
        SUPLAN_DIAG_WARNING("SupLAN peer=%u ChannelId=%" PRIu32
            " READ retry attempt=%" PRIu32
            " result=TRANSPORT_FAILED suppressed=%" PRIu32,
            peer, resource.id, detail >> 1, count);
      }
      break;
    case E::ReadAckTimeout:
    case E::ReadStateTimeout:
      SUPLAN_DIAG_WARNING("SupLAN peer=%u ChannelId=%" PRIu32
          " READ timeout phase=%s suppressed=%" PRIu32,
          peer, resource.id, event == E::ReadAckTimeout ? "ACK" : "STATE",
          count);
      break;
    case E::ReadReceive:
      SUPLAN_DIAG_DEBUG("SupLAN SUPLAN_PEER peer=%u ChannelId=%" PRIu32
                      " Source READ received"
                      " detail=%" PRIu32,
                      peer, resource.id, detail);
      break;
    case E::StateTransmit:
      if (detail) {
        SUPLAN_DIAG_DEBUG("SupLAN SUPLAN_PEER peer=%u ChannelId=%" PRIu32
                         " Source state TX result=SENT", peer, resource.id);
      } else {
        SUPLAN_DIAG_DEBUG("SupLAN SUPLAN_PEER peer=%u ChannelId=%" PRIu32
                         " Source READ snapshot response enqueue attempt",
                         peer, resource.id);
      }
      break;
    case E::AckWithoutState:
      SUPLAN_DIAG_DEBUG("SupLAN SUPLAN_PEER peer=%u ChannelId=%" PRIu32
                      " ACK received awaiting snapshot (no lease renewal)"
                      " detail=%" PRIu32,
                      peer, resource.id, detail);
      break;
    case E::AckWithState:
      SUPLAN_DIAG_DEBUG("SupLAN SUPLAN_PEER peer=%u ChannelId=%" PRIu32
                      " ACK received (not a snapshot)"
                      " detail=%" PRIu32,
                      peer, resource.id, detail);
      break;
    case E::LocateTx:
      SUPLAN_DIAG_DEBUG("SupLAN SUPLAN_PEER peer=%u ChannelId=%" PRIu32
          " LOCATE TX result=%s", peer, resource.id,
          detail ? "SENT" : "TRANSPORT_FAILED");
      break;
    case E::LocateRx:
      SUPLAN_DIAG_DEBUG("SupLAN SUPLAN_PEER peer=%u ChannelId=%" PRIu32
                      " LOCATE RX"
                      " detail=%" PRIu32,
                      peer, resource.id, detail);
      break;
    case E::LocateReplyTx:
      SUPLAN_DIAG_DEBUG("SupLAN SUPLAN_PEER peer=%u ChannelId=%" PRIu32
                      " LOCATE_REPLY TX"
                      " detail=%" PRIu32,
                      peer, resource.id, detail);
      break;
    case E::LocateReplyRx:
      SUPLAN_DIAG_DEBUG("SupLAN SUPLAN_PEER peer=%u ChannelId=%" PRIu32
                      " LOCATE_REPLY RX"
                      " detail=%" PRIu32,
                      peer, resource.id, detail);
      break;
    case E::LocateTimeout:
      SUPLAN_DIAG_DEBUG("SupLAN SUPLAN_PEER peer=%u ChannelId=%" PRIu32
                      " LOCATE timeout"
                      " detail=%" PRIu32,
                      peer, resource.id, detail);
      break;
    case E::HandshakeTx:
      SUPLAN_DIAG_DEBUG("SupLAN SUPLAN_PEER peer=%u ChannelId=%" PRIu32
          " SESSION_INIT TX result=%s", peer, resource.id,
          detail ? "SENT" : "TRANSPORT_FAILED");
      break;
    case E::HandshakeTimeout:
      SUPLAN_DIAG_DEBUG("SupLAN SUPLAN_PEER peer=%u ChannelId=%" PRIu32
                      " handshake timeout"
                      " detail=%" PRIu32,
                      peer, resource.id, detail);
      break;
    case E::SessionEstablished:
      SUPLAN_DIAG_DEBUG("SupLAN peer=%u session ready", peer);
      break;
    case E::SessionLost:
      SUPLAN_DIAG_DEBUG("SupLAN peer=%u session lost", peer);
      break;
    case E::ResetTx:
      SUPLAN_DIAG_INFO("SupLAN SUPLAN_PEER peer=%u ChannelId=%" PRIu32
                     " SOURCE_INTEREST_RESET TX"
                     " detail=%" PRIu32,
                     peer, resource.id, detail);
      break;
    case E::ResetSkipped:
      SUPLAN_DIAG_DEBUG("SupLAN SUPLAN_PEER peer=%u ChannelId=%" PRIu32
                      " SOURCE_INTEREST_RESET skipped: not Source/no grants"
                      " detail=%" PRIu32,
                      peer, resource.id, detail);
      break;
    case E::ResetSendFailed:
      SUPLAN_DIAG_DEBUG("SupLAN SUPLAN_PEER peer=%u ChannelId=%" PRIu32
          " SOURCE_INTEREST_RESET not sent reason=%s", peer, resource.id,
          detail == 1 ? "PEER_MATERIAL" : detail == 2 ? "RANDOM" :
          detail == 3 ? "MAC" : "TRANSPORT");
      break;
    case E::ResetRx:
      SUPLAN_DIAG_INFO("SupLAN SUPLAN_PEER peer=%u ChannelId=%" PRIu32
                     " SOURCE_INTEREST_RESET accepted"
                     " detail=%" PRIu32,
                     peer, resource.id, detail);
      break;
    case E::ReadRefresh:
      SUPLAN_DIAG_DEBUG("SupLAN SUPLAN_PEER peer=%u ChannelId=%" PRIu32
          " READ refresh reason=%s", peer, resource.id,
          detail ? "interest_reset" : "recovery");
      break;
    case E::RejectAuthority:
      SUPLAN_DIAG_DEBUG("SupLAN SUPLAN_PEER peer=%u ChannelId=%" PRIu32
                      " packet/request rejected: live authority"
                      " detail=%" PRIu32,
                      peer, resource.id, detail);
      break;
    case E::RejectPacket:
      SUPLAN_DIAG_DEBUG("SupLAN SUPLAN_PEER peer=%u ChannelId=%" PRIu32
                      " packet rejected: invalid data/shape/authentication"
                      " detail=%" PRIu32,
                      peer, resource.id, detail);
      break;
    case E::RejectSession:
      SUPLAN_DIAG_DEBUG("SupLAN SUPLAN_PEER peer=%u ChannelId=%" PRIu32
                      " packet rejected: session authentication/shape"
                      " detail=%" PRIu32,
                      peer, resource.id, detail);
      break;
    case E::RejectLocate:
      SUPLAN_DIAG_DEBUG("SupLAN SUPLAN_PEER peer=%u ChannelId=%" PRIu32
                      " packet rejected: locate authentication/shape"
                      " detail=%" PRIu32,
                      peer, resource.id, detail);
      break;
    case E::RejectReplay:
      SUPLAN_DIAG_DEBUG("SupLAN SUPLAN_PEER peer=%u ChannelId=%" PRIu32
                      " packet rejected: replay"
                      " detail=%" PRIu32,
                      peer, resource.id, detail);
      break;
  }
}

#undef SUPLAN_DIAG_DEBUG
#undef SUPLAN_DIAG_INFO
#undef SUPLAN_DIAG_WARNING

void SupLan::operationAcknowledged(uint8_t peerIndex,
                                   const Supla::SupLan::ResourceId &resource,
                                   uint32_t sequence, uint8_t result) {
  if (resources_ && resources_->bindings && !resource.id)
    resources_->bindings->acknowledged(peerIndex, result);
  uint8_t payload[5];
  putSuplaUint32(payload, sequence);
  payload[4] = result;
  if (eventHandler_ != nullptr) {
    eventHandler_(eventContext_, kSupLanOperationAck, peerIndex, resource, 1,
                  payload, sizeof(payload));
  }
}

void SupLan::readInterestRefreshed(
    uint8_t peerIndex, const Supla::SupLan::ResourceId &resource,
    bool eventOnly) {
  if (eventHandler_ != nullptr) {
    eventHandler_(eventContext_, kSupLanReadInterest, peerIndex, resource,
                  eventOnly ? 1 : 0, nullptr, 0);
  }
}

bool SupLan::hasSupLanActionPeer(uint8_t number) const {
  auto state = associations();
  uint32_t id = 0;
  if (!state || !state->identity() ||
      !state->identity()->reverse(number, &id)) return false;
  const Supla::SupLan::ResourceId resource = {
      Supla::SupLan::kResourceTypeChannel, id};
  for (uint16_t i = 0; i < SUPLAN_MAX_PERSISTENT_PEERS; ++i) {
    const auto peer = peers_->get(i);
    if (peer && !peer->destination && peers_->runtimeEligible(i) &&
        peers_->authorize(i, resource, Supla::SupLan::kPermissionActionTrigger))
      return true;
  }
  return false;
}

void SupLan::sendActionTrigger(uint8_t channelNumber, uint32_t actionId) {
  if (!isEnabled() || !mapIsValid()) {
    return;
  }
  uint8_t payload[15] = {};
  payload[0] = Supla::SupLan::kChannelNumberUnresolved;
  putSuplaUint32(payload + 1, actionId);
  if (associations() && associations()->identity()) {
    uint32_t id = 0;
    if (!associations()->identity()->reverse(channelNumber, &id)) return;
    const Supla::SupLan::ResourceId resource = {
        Supla::SupLan::kResourceTypeChannel, id};
    for (uint16_t i = 0; i < SUPLAN_MAX_PERSISTENT_PEERS; ++i) {
      (void)runtime_->publishAction(i, resource, payload, sizeof(payload));
    }
    return;
  }
#ifdef SUPLAN_TESTING
  for (uint8_t i = 0; i < mappingCount_; ++i) {
    const SupLanResourceMapping *mapping = &mappings_[i];
    if (mapping->channelNumber != channelNumber) {
      continue;
    }
    const Supla::SupLan::ResourceId resource = {
        Supla::SupLan::kResourceTypeChannel, mapping->resourceId};
    (void)runtime_->publishAction(mapping->peerIndex, resource, payload,
                                  sizeof(payload));
  }
#endif  // SUPLAN_TESTING
}

void SupLan::sendChannelValueChanged(uint8_t channelNumber, int8_t *value,
                                     uint8_t offline,
                                     uint32_t validityTimeSec) {
  // D2S fan-out argument; D2D owns an independent lease.
  (void)validityTimeSec;
  (void)offline;
  if (!isRegisteredAndReady() || value == nullptr) {
    return;
  }
  if (fullChannelSnapshots()) {
    uint32_t id = 0;
    TDS_SuplaDeviceChannel_E snapshot;
    auto *channel = Supla::Channel::GetByChannelNumber(channelNumber);
    if (!associations()->identity() ||
        !associations()->identity()->reverse(channelNumber, &id) ||
        !buildD2dSnapshot(channel, &snapshot)) return;
    const Supla::SupLan::ResourceId resource = {
        Supla::SupLan::kResourceTypeChannel, id};
    for (int i = 0; i < SUPLAN_MAX_PERSISTENT_PEERS; ++i) {
      runtime_->publishStateParts(i, resource, 6, nullptr, 0,
          reinterpret_cast<const uint8_t *>(&snapshot), sizeof(snapshot), true);
    }
    return;
  }
#ifdef SUPLAN_TESTING
  uint8_t payload[14] = {};
  payload[0] = Supla::SupLan::kChannelNumberUnresolved;
  payload[1] = offline;
  auto *channel = Supla::Channel::GetByChannelNumber(channelNumber);
  if (!channel) return;
  TDS_SuplaDeviceChannel_E snapshot;
  if (!buildD2dSnapshot(channel, &snapshot)) return;
  // Preserve the legacy callback's explicit Offline argument. Acquisition
  // failure can additionally withdraw availability, never restore it.
  if (offline == SUPLA_CHANNEL_OFFLINE_FLAG_ONLINE &&
      snapshot.Offline == SUPLA_CHANNEL_OFFLINE_FLAG_ONLINE_BUT_NOT_AVAILABLE)
    payload[1] = snapshot.Offline;
  putSuplaUint32(payload + 2, channel->getSupLanValidityTimeSec());
  memcpy(payload + 6, value, SUPLA_CHANNELVALUE_SIZE);
  if (associations() && associations()->identity()) {
    uint32_t id = 0;
    if (!associations()->identity()->reverse(channelNumber, &id)) return;
    const Supla::SupLan::ResourceId resource = {
        Supla::SupLan::kResourceTypeChannel, id};
    for (uint16_t i = 0; i < SUPLAN_MAX_PERSISTENT_PEERS; ++i) {
      (void)runtime_->publishState(
          i, resource, Supla::SupLan::kSuplaCallDeviceChannelValueChangedC,
          payload, sizeof(payload));
    }
    return;
  }
  for (uint8_t i = 0; i < mappingCount_; ++i) {
    const SupLanResourceMapping *mapping = &mappings_[i];
    if (mapping->channelNumber != channelNumber || mapping->eventOnly) {
      continue;
    }
    const Supla::SupLan::ResourceId resource = {
        Supla::SupLan::kResourceTypeChannel, mapping->resourceId};
    (void)runtime_->publishState(
        mapping->peerIndex, resource,
        Supla::SupLan::kSuplaCallDeviceChannelValueChangedC,
        payload, sizeof(payload));
  }
#endif  // SUPLAN_TESTING
}

void SupLan::sendExtendedChannelValueChanged(
    uint8_t channelNumber, TSuplaChannelExtendedValue *value) {
  if (!isRegisteredAndReady() || value == nullptr) {
    return;
  }
  if (value->size > 750 || value->size > sizeof(value->value)) {
    return;
  }
  uint8_t prefix[6] = {};
  prefix[0] = Supla::SupLan::kChannelNumberUnresolved;
  prefix[1] = static_cast<uint8_t>(value->type);
  putSuplaUint32(prefix + 2, value->size);
  if (associations() && associations()->identity()) {
    uint32_t id = 0;
    if (!associations()->identity()->reverse(channelNumber, &id)) return;
    const Supla::SupLan::ResourceId resource = {
        Supla::SupLan::kResourceTypeChannel, id};
    for (uint16_t i = 0; i < SUPLAN_MAX_PERSISTENT_PEERS; ++i) {
      (void)runtime_->publishStateParts(
          i, resource,
          Supla::SupLan::kSuplaCallDeviceChannelExtendedValueChanged, prefix,
          sizeof(prefix), reinterpret_cast<const uint8_t *>(value->value),
          value->size);
    }
    return;
  }
#ifdef SUPLAN_TESTING
  for (uint8_t i = 0; i < mappingCount_; ++i) {
    const SupLanResourceMapping *mapping = &mappings_[i];
    if (mapping->channelNumber != channelNumber || mapping->eventOnly) {
      continue;
    }
    const Supla::SupLan::ResourceId resource = {
        Supla::SupLan::kResourceTypeChannel, mapping->resourceId};
    (void)runtime_->publishStateParts(
        mapping->peerIndex, resource,
        Supla::SupLan::kSuplaCallDeviceChannelExtendedValueChanged,
        prefix, sizeof(prefix),
        reinterpret_cast<const uint8_t *>(value->value), value->size);
  }
#endif  // SUPLAN_TESTING
}

void SupLan::sendChannelMetadataChanged(uint8_t number) {
  // Function/type changes affect resolution too. This is only invalidation;
  // the manager still requires complete routing and a synchronized identity.
  notifyConfigChange(number);
  auto *channel = Supla::Channel::GetByChannelNumber(number);
  if (!channel) return;
  int8_t value[8];
  channel->fillRawValue(value);
  sendChannelValueChanged(number, value, channelOfflineState(channel), 0);
}

bool SupLan::prepareBackend(uint8_t delivery,
    Device::RemoteChannelManager *manager) {
  return delivery == SUPLA_RESOURCE_DELIVERY_SERVER_STREAM && sdc &&
      sdc->getSrpcLayer() && sdc->getSrpcLayer()->prepareServerStream(manager);
}
bool SupLan::ensure(const TDS_SuplaEnsureResourceAccess &request) {
  return sdc && sdc->getSrpcLayer() &&
         sdc->getSrpcLayer()->ensureResourceAccess(request);
}
void SupLan::cancelEnsure() {
  if (sdc && sdc->getSrpcLayer()) {
    sdc->getSrpcLayer()->cancelEnsureResourceAccess();
  }
}
void SupLan::ensureResourceAccessResult(
    const TSD_SuplaEnsureResourceAccessResult &result) {
  if (resources_) resources_->ensureResult(result);
}

bool SupLan::allowPresence(uint8_t index, uint32_t nowMs) {
  return resources_ && resources_->allowPresence(index, nowMs);
}
void SupLan::peerAwake(uint8_t index, uint16_t window, bool reset,
                       const uint8_t *nonce) {
  if (resources_) {
    resources_->peerAwake(index, window, reset, nonce, runtime_->nowMs());
  }
}
void SupLan::beginWake(uint16_t window, bool retainedInterests) {
  if (!runtime_ || !resources_ || !window) return;
  resources_->presence().awakeWindowMs_ = window;
  if (sdc) {
    // Fixed fan-out plus the advertised window; peer traffic cannot extend it.
    sdc->deferSleep(window + SUPLAN_MAX_PERSISTENT_PEERS * 10);
  }
  resources_->presence().awakeUntilMs_ = runtime_->nowMs() + window;
  resources_->presence().presenceCursor_ = 0;
  resources_->presence().nextPresenceMs_ = runtime_->nowMs();
  resources_->presence().awakePending_ = true;
  if (!retainedInterests) {
    runtime_->clearInterests();
    resources_->presence().resetPending_ = true;
  } else {
    runtime_->resumeRetainedInterests();
  }
}
bool SupLan::wakeWindowComplete() const {
  return !runtime_ || !resources_ ||
         !resources_->presence().awakeWindowMs_ ||
         (!resources_->presence().awakePending_ &&
          static_cast<int32_t>(runtime_->nowMs() -
                               resources_->presence().awakeUntilMs_) >= 0);
}
void SupLan::announceSleep(uint32_t duration) {
  if (!runtime_) return;
  for (int i = 0; i < SUPLAN_MAX_PERSISTENT_PEERS; ++i) {
    runtime_->announceSleep(i, duration);
  }
}

}  // namespace Protocol
}  // namespace Supla

#endif  // !ARDUINO_ARCH_AVR
