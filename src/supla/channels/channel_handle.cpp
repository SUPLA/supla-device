// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "channel_handle.h"
#ifndef ARDUINO_ARCH_AVR
#include <string.h>
#include <supla/channels/channel.h>
#include <supla/channels/channel_value.h>
#include <supla/condition.h>
#include <supla/control/action_trigger.h>
#include <supla/element.h>
#include <supla/local_action.h>
#include <supla/events.h>
#include <supla/protocol/protocol_layer.h>
#include <supla/channels/remote_channel_manager.h>
#include <supla/time.h>
#include <suplan/suplan_data.h>

namespace Supla {
namespace {
bool pollLocal = false;
}  // namespace

bool ChannelHandle::observationDirty_ = false;
ChannelHandle *ChannelHandle::first_ = nullptr;
uint32_t ChannelHandle::nextToken_ = 0x80000000U;
uint32_t ChannelHandle::registryRevision_ = 0;
// Keep a linear cursor while the registry is stable. Callback-driven deletion
// invalidates borrowed pointers; resume by token only after such a mutation.
class ChannelHandle::Cursor {
 public:
  Cursor() : next_(first_), limit_(nextToken_), revision_(registryRevision_) {}
  ChannelHandle *next() {
    if (revision_ != registryRevision_) next_ = after(token_, limit_);
    revision_ = registryRevision_;
    auto handle = next_;
    if (!handle || !handle->token_ || handle->token_ > limit_) return nullptr;
    token_ = handle->token_;
    next_ = handle->next_;
    return handle;
  }

 private:
  ChannelHandle *next_;
  uint32_t limit_, revision_, token_ = 0;
};
ChannelHandle::ChannelHandle(uint32_t channelId, uint8_t permissions,
                             RemoteDelivery delivery)
    : location_(static_cast<uint8_t>(ChannelResolutionKind::kUnresolved)),
      active_(true),
      admitted_(false), baselineValid_(false), baselineTimed_(false),
      delivery_(static_cast<uint8_t>(delivery == RemoteDelivery::SupLanPeer ||
                delivery == RemoteDelivery::ServerStream
                    ? delivery : static_cast<RemoteDelivery>(0))) {
  // Never recycle a token, including after storage/address reuse.
  if (nextToken_ != UINT32_MAX) token_ = ++nextToken_;
  configure(channelId, permissions);
  // Token order makes the steady-state cursor linear and preserves callback
  // order. Construction is infrequent; no per-handle reverse link is needed.
  auto link = &first_;
  while (*link) link = &(*link)->next_;
  *link = this;
  ++registryRevision_;
}
ChannelHandle::~ChannelHandle() {
  ++registryRevision_;
  deactivate();
  auto link = &first_;
  while (*link && *link != this) link = &(*link)->next_;
  if (*link) *link = next_;
}
bool ChannelHandle::configure(uint32_t id, uint8_t permissions) {
  if (!token_ || !id || id > INT32_MAX || !permissions || (permissions & ~7) ||
      (delivery() != RemoteDelivery::SupLanPeer &&
       delivery() != RemoteDelivery::ServerStream) ||
      (delivery() == RemoteDelivery::ServerStream && permissions != READ))
    return false;
  if (id_ == id && permissions_ == permissions && active_) return true;
  if (id_ != id) {
    CancelDispatch(this);
    releaseChannelConsumer(token_);
    DeleteActionsHandledBy(this);
    admitted_ = false;
    baselineValid_ = false;
    continuity_ = 0;
    location_ = static_cast<uint8_t>(ChannelResolutionKind::kUnresolved);
  }
  observationsChanged();
  id_ = id;
  permissions_ = permissions;
  active_ = true;
  // Reconciliation happens at the loop boundary, never in a constructor.
  return true;
}
void ChannelHandle::invalidateServerScope() {
  // Keep caller-owned demand, but discard all old-scope runtime and baseline.
  // Reconciliation waits for accepted identity/sync and obtains fresh access.
  Cursor cursor;
  while (auto handle = cursor.next()) {
    const uint32_t token = handle->token_;
    CancelDispatch(handle);
    DeleteActionsHandledBy(handle);
    handle->admitted_ = false;
    handle->baselineValid_ = false;
    handle->baselineTimed_ = false;
    handle->baselineExpires_ = 0;
    handle->continuity_ = 0;
    handle->location_ =
        static_cast<uint8_t>(ChannelResolutionKind::kUnresolved);
    handle->localNumber_ = 0xff;
    // Removal can invoke a callback that destroys/reconfigures live handles.
    // Do not access this handle again; find the next one by its owner token.
    releaseChannelConsumer(token);
  }
}
void ChannelHandle::deactivate() {
  observationsChanged();
  CancelDispatch(this);
  active_ = false;
  admitted_ = false;
  baselineValid_ = false;
  releaseChannelConsumer(token_);
  DeleteActionsHandledBy(this);
}
Device::RemoteChannelManager *ChannelHandle::manager() const {
  for (auto layer = Protocol::ProtocolLayer::first(); layer;
       layer = layer->next()) {
    if (auto resources = layer->remoteChannels()) return resources;
  }
  return nullptr;
}
Channel *ChannelHandle::localChannel() {
  return reconcile();
}
Channel *ChannelHandle::reconcile() {
  Supla::ActionListLock actionLock;
  if (!active_) return nullptr;
  const auto resolved = resolveChannelReference(
      ChannelReference::server(id_), acceptedReferenceIdentity());
  const auto location = delivery() == RemoteDelivery::ServerStream &&
      resolved.kind != ChannelResolutionKind::kUnresolved
          ? ChannelResolutionKind::kRemote
          : remoteOnly_ && resolved.kind == ChannelResolutionKind::kLocal
              ? ChannelResolutionKind::kUnresolved : resolved.kind;
  const uint8_t localNumber = location == ChannelResolutionKind::kLocal
      ? resolved.channel->getChannelNumber() : 0xff;
  if (location != resolutionKind() || localNumber_ != localNumber) {
    releaseChannelConsumer(token_);
    DeleteActionsHandledBy(this);
    baselineValid_ = false;
    admitted_ = false;
    continuity_ = 0;
    location_ = static_cast<uint8_t>(location);
    localNumber_ = localNumber;
  }
  if (location == ChannelResolutionKind::kLocal) {
    admitted_ = true;
    for (auto entry = ActionHandlerClient::begin; entry; entry = entry->next) {
      if (entry->trigger == this && !entry->deletePending &&
          !resolved.channel->getHandlerForClient(this, entry->onEvent))
        resolved.channel->addAction(localNumber_, this, entry->onEvent);
    }
  } else if (location == ChannelResolutionKind::kRemote) {
    auto resources = manager();
    // Deferred demand stays on the intrusive live-handle list. Retry only
    // after a pool/authorization change, rather than polling a full pool.
    if (!admitted_ && resources &&
        continuity_ == resources->admissionGeneration()) return nullptr;
    admitted_ = resources && resources->consume(
        {token_, {SupLan::kResourceTypeChannel, id_}, permissions_, true,
         delivery()}, &consumerSlot_);
    if (!admitted_ && resources)
      continuity_ = resources->admissionGeneration();
  }
  return location == ChannelResolutionKind::kLocal ? resolved.channel : nullptr;
}
bool ChannelHandle::hasPermission(uint8_t permission, Channel **local) {
  auto channel = reconcile();
  if (local) *local = channel;
  const uint8_t requested = permission == SupLan::kPermissionRead
      ? SupLan::kPermissionRead | SupLan::kPermissionControl : permission;
  if (!active_ || !(permissions_ & requested)) return false;
  if (channel) return true;
  auto resources = manager();
  return admitted_ && resources &&
      (resources->effectivePermissions(key()) & permission);
}
bool ChannelHandle::hasReadPermission() {
  return hasPermission(SupLan::kPermissionRead);
}
bool ChannelHandle::hasControlPermission() {
  return hasPermission(SupLan::kPermissionControl);
}
bool ChannelHandle::hasActionTriggerPermission() {
  return hasPermission(SupLan::kPermissionActionTrigger);
}
ChannelState ChannelHandle::state() {
  Channel *channel = nullptr;
  if (!hasPermission(SupLan::kPermissionRead, &channel)) return ChannelState();
  if (channel) return ChannelState(channel);
  auto resources = manager();
  return resources ? resources->state(key(), millis()) : ChannelState();
}
ChannelAccessStatus ChannelHandle::accessStatus() {
  auto channel = reconcile();
  if (!active_ || !id_) return ChannelAccessStatus::INVALID;
  if (channel) return ChannelAccessStatus::LOCAL_CHANNEL;
  if (resolutionKind() == ChannelResolutionKind::kUnresolved) {
    const auto resolved = resolveChannelReference(
        ChannelReference::server(id_), acceptedReferenceIdentity());
    return remoteOnly_ && resolved.kind == ChannelResolutionKind::kLocal
        ? ChannelAccessStatus::INVALID
        : ChannelAccessStatus::IDENTITY_UNRESOLVED;
  }
  auto resources = manager();
  if (resources && !resources->supports(delivery()))
    return ChannelAccessStatus::INVALID;
  if (!admitted_) return ChannelAccessStatus::RESOURCE_LIMIT;
  return resources ? resources->status(key(), permissions_)
                   : ChannelAccessStatus::RESOURCE_LIMIT;
}
bool ChannelHandle::setValue(const uint8_t value[8], uint32_t durationMs) {
  Channel *channel = nullptr;
  if (!value || !hasPermission(SupLan::kPermissionControl, &channel))
    return false;
  TSD_SuplaChannelNewValue command = {};
  command.DurationMS = durationMs;
  memcpy(command.value, value, 8);
  if (channel) {
    command.ChannelNumber = channel->getChannelNumber();
    auto element = Element::getElementByChannelNumber(command.ChannelNumber);
    return element && element->handleRemoteNewValue(&command) > 0;
  }
  uint8_t payload[17] = {};
  payload[4] = SupLan::kChannelNumberUnresolved;
  for (uint8_t i = 0; i < 4; ++i)
    payload[5 + i] = static_cast<uint8_t>(durationMs >> (i * 8));
  memcpy(payload + 9, value, 8);
  return manager()->control(key(), payload,
                             sizeof(payload), token_);
}
bool ChannelHandle::executeAction(uint32_t actionId, const uint8_t *params,
                                   size_t length) {
  Channel *channel = nullptr;
  if (length > SupLan::kControlActionMaxParams || (length && !params) ||
      !hasPermission(SupLan::kPermissionControl, &channel)) return false;
  if (channel) {
    auto element = Element::getElementByChannelNumber(
        channel->getChannelNumber());
    return element && element->handleRemoteAction(actionId, params, length) ==
                          SUPLA_RESULTCODE_TRUE;
  }
  return manager()->action(key(), actionId,
                            params, length, token_);
}
void ChannelHandle::addAction(uint16_t action, ActionHandler &client,
                              uint16_t event, Condition *condition,
                              bool alwaysEnabled) {
  if (!condition) return;
  condition->setClient(client);
  condition->setStateSource(this);
  LocalAction::addAction(action, condition, event, alwaysEnabled);
  if (baselineValid_) condition->baseline();
}
void ChannelHandle::addAction(uint16_t action, ActionHandler *client,
                              uint16_t event, Condition *condition,
                              bool alwaysEnabled) {
  if (client) addAction(action, *client, event, condition, alwaysEnabled);
}
void ChannelHandle::baselineState() {
  // A local channel may deliver its next change before iterateAll().
  if (!localChannel()) return;
  baselineValid_ = false;
  observe();
}
void ChannelHandle::handleAction(int event, int number) {
  auto channel = localChannel();
  if (!channel || number != channel->getChannelNumber() || !active_) return;
  if (channel->getChannelType() == SUPLA_CHANNELTYPE_ACTIONTRIGGER) {
    if (permissions_ & SupLan::kPermissionActionTrigger) runAction(event);
  } else if (baselineValid_ && hasReadPermission()) {
    if (state().available()) runAction(event);
    else baselineValid_ = false;
  }
}
ChannelHandle *ChannelHandle::after(uint32_t token, uint32_t limit) {
  ChannelHandle *result = nullptr;
  for (auto handle = first_; handle; handle = handle->next_) {
    if (handle->token_ > token && handle->token_ <= limit &&
        (!result || handle->token_ < result->token_)) result = handle;
  }
  return result;
}
void ChannelHandle::observe() {
  const auto view = state();
  // Local channels deliver actions synchronously and allow new actions to be
  // attached through LocalAction. Keep their observation at loop boundaries.
  if (resolutionKind() == ChannelResolutionKind::kLocal) pollLocal = true;
  uint8_t bytes[8];
  if (!view.value(bytes)) {
    baselineValid_ = false;
    return;
  }
  const uint32_t now = millis();
  const uint32_t continuity = resolutionKind() == ChannelResolutionKind::kRemote
      ? manager()->continuity(key())
      : Channel::identityGeneration();
  if (!continuity && resolutionKind() == ChannelResolutionKind::kRemote) {
    baselineValid_ = false;
    return;
  }
  const bool continuous = continuity_ == continuity && baselineValid_ &&
      type_ == view.type() &&
      function_ == view.function() && (!baselineTimed_ ||
          static_cast<int32_t>(now - baselineExpires_) < 0);
  uint16_t events[24];
  uint8_t count = 0;
  if (continuous && resolutionKind() == ChannelResolutionKind::kRemote &&
      memcmp(baseline_, bytes, 8)) {
    events[count++] = ON_CHANGE;
    const ChannelValue before(baseline_);
    const ChannelValue after(bytes);
    const auto type = view.type();
    if (before.asBool() != after.asBool() &&
        (view.availableFor(ChannelCapability::BinaryState) ||
         view.availableFor(ChannelCapability::Relay))) {
      events[count++] = after.asBool() ? ON_TURN_ON : ON_TURN_OFF;
    }
    if (type == SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR &&
        before.secondMilli() != after.secondMilli()) {
      events[count++] = ON_SECONDARY_CHANNEL_CHANGE;
    }
    if (type == SUPLA_CHANNELTYPE_DIMMER ||
        type == SUPLA_CHANNELTYPE_RGBLEDCONTROLLER ||
        type == SUPLA_CHANNELTYPE_DIMMERANDRGBLED) {
      events[count++] = ON_SECONDARY_CHANNEL_CHANGE;
      bool turnedOn = false;
      bool turnedOff = false;
      if (before.brightness() != after.brightness()) {
        events[count++] = ON_DIMMER_BRIGHTNESS_CHANGE;
        if (!before.brightness() || !after.brightness()) {
          events[count++] =
              after.brightness() ? ON_DIMMER_TURN_ON : ON_DIMMER_TURN_OFF;
          turnedOn |= after.brightness() != 0;
          turnedOff |= after.brightness() == 0;
        }
      }
      if (before.whiteTemperature() != after.whiteTemperature())
        events[count++] = ON_WHITE_TEMPERATURE_CHANGE;
      if (before.colorBrightness() != after.colorBrightness()) {
        events[count++] = ON_COLOR_BRIGHTNESS_CHANGE;
        if (!before.colorBrightness() || !after.colorBrightness()) {
          events[count++] =
              after.colorBrightness() ? ON_COLOR_TURN_ON : ON_COLOR_TURN_OFF;
          turnedOn |= after.colorBrightness() != 0;
          turnedOff |= after.colorBrightness() == 0;
        }
      }
      const uint16_t on[3] = {ON_BLUE_TURN_ON, ON_GREEN_TURN_ON,
          ON_RED_TURN_ON};
      const uint16_t off[3] = {ON_BLUE_TURN_OFF, ON_GREEN_TURN_OFF,
                               ON_RED_TURN_OFF};
      const uint16_t change[3] = {ON_BLUE_CHANGE, ON_GREEN_CHANGE,
          ON_RED_CHANGE};
      for (uint8_t color = 0; color < 3; ++color) {
        const bool wasOn = before.colorBrightness() && before.color(color);
        const bool isOn = after.colorBrightness() && after.color(color);
        if (wasOn != isOn) events[count++] = isOn ? on[color] : off[color];
        if (before.color(color) != after.color(color))
          events[count++] = change[color];
      }
      if (turnedOn) events[count++] = ON_TURN_ON;
      if (turnedOff) events[count++] = ON_TURN_OFF;
    } else if (type == SUPLA_CHANNELTYPE_HVAC) {
      THVACValue previous, current;
      memcpy(&previous, baseline_, sizeof(previous));
      memcpy(&current, bytes, sizeof(current));
      if (ChannelValue::hvacOn(previous) != ChannelValue::hvacOn(current)) {
        events[count++] =
            ChannelValue::hvacOn(current) ? ON_TURN_ON : ON_TURN_OFF;
      }
      if (previous.Mode != current.Mode) {
        switch (current.Mode) {
          case SUPLA_HVAC_MODE_OFF: events[count++] = ON_HVAC_MODE_OFF; break;
          case SUPLA_HVAC_MODE_HEAT: events[count++] = ON_HVAC_MODE_HEAT; break;
          case SUPLA_HVAC_MODE_COOL: events[count++] = ON_HVAC_MODE_COOL; break;
          case SUPLA_HVAC_MODE_HEAT_COOL:
            events[count++] = ON_HVAC_MODE_HEAT_COOL; break;
        }
      }
      const auto changed = previous.Flags ^ current.Flags;
      if (changed & SUPLA_HVAC_VALUE_FLAG_WEEKLY_SCHEDULE)
        events[count++] = current.Flags & SUPLA_HVAC_VALUE_FLAG_WEEKLY_SCHEDULE
            ? ON_HVAC_WEEKLY_SCHEDULE_ENABLED
            : ON_HVAC_WEEKLY_SCHEDULE_DISABLED;
      if ((changed & SUPLA_HVAC_VALUE_FLAG_HEATING) &&
          (current.Flags & SUPLA_HVAC_VALUE_FLAG_HEATING))
        events[count++] = ON_HVAC_HEATING;
      if ((changed & SUPLA_HVAC_VALUE_FLAG_COOLING) &&
          (current.Flags & SUPLA_HVAC_VALUE_FLAG_COOLING))
        events[count++] = ON_HVAC_COOLING;
      if ((changed & (SUPLA_HVAC_VALUE_FLAG_HEATING |
                      SUPLA_HVAC_VALUE_FLAG_COOLING)) &&
          !(current.Flags & (SUPLA_HVAC_VALUE_FLAG_HEATING |
                             SUPLA_HVAC_VALUE_FLAG_COOLING)))
        events[count++] = ON_HVAC_STANDBY;
    }
  }
  continuity_ = continuity;
  memcpy(baseline_, bytes, 8);
  type_ = view.type();
  function_ = view.function();
  baselineValid_ = true;
  const auto ttl = view.validityTimeSec();
  baselineTimed_ = delivery() == RemoteDelivery::SupLanPeer && ttl &&
      ttl < INT32_MAX / 1000U;
  baselineExpires_ = baselineTimed_ ? view.receivedMs() + ttl * 1000U : 0;
  const uint32_t token = token_;
  const uint32_t sourceId = id_;
  uint32_t registry = registryRevision_;
  ChannelHandle *handle = this;
  if (!continuous) baselineActions();
  for (uint8_t i = 0; i < count; ++i) {
    if (registry != registryRevision_) handle = after(token - 1, token);
    registry = registryRevision_;
    if (!handle || !handle->active_ || handle->id_ != sourceId ||
        handle->continuity_ != continuity ||
        !handle->hasReadPermission()) break;
    handle->runAction(events[i]);
  }
}
void ChannelHandle::iterateAll() {
  if (!first_) return;
  const bool all = observationDirty_;
  if (!all && !pollLocal) return;
  observationDirty_ = false;
  pollLocal = false;
  Cursor cursor;
  while (auto handle = cursor.next()) {
    if (handle->active_ &&
        (all || handle->resolutionKind() == ChannelResolutionKind::kLocal))
      handle->observe();
  }
}
void ChannelHandle::receiveAction(uint32_t channelId, uint32_t capability) {
  const int event = Control::ActionTrigger::actionTriggerCapToButtonEvent(
      capability);
  if (event < 0) return;
  Cursor cursor;
  while (auto handle = cursor.next()) {
    handle->reconcile();
    if (handle->delivery() != RemoteDelivery::SupLanPeer ||
        handle->id_ != channelId || !handle->active_ || !handle->admitted_ ||
        handle->resolutionKind() != ChannelResolutionKind::kRemote ||
        !(handle->permissions_ & SupLan::kPermissionActionTrigger)) continue;
    auto resources = handle->manager();
    if (resources && (resources->effectivePermissions(
        handle->key()) & SupLan::kPermissionActionTrigger))
      handle->runAction(event);
  }
}
}  // namespace Supla
#endif  // !ARDUINO_ARCH_AVR
