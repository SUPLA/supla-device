// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "local_action.h"

#include <supla/action_handler.h>
#include <supla/actions.h>
#include <supla/mutex.h>
#include <supla/timer.h>

#ifdef ARDUINO_ARCH_AVR
#include <avr/interrupt.h>
#endif

namespace Supla {
ActionListLock::ActionListLock() {
#if !defined(ARDUINO_ARCH_AVR) && !defined(ARDUINO_ARCH_ESP8266)
  mutex_ = Timer::accessMutex;
  if (mutex_) mutex_->lock();
#endif
}

ActionListLock::~ActionListLock() {
#if !defined(ARDUINO_ARCH_AVR) && !defined(ARDUINO_ARCH_ESP8266)
  if (mutex_) mutex_->unlock();
#endif
}

namespace {
#ifdef ARDUINO_ARCH_AVR
// Timer interrupts can only nest synchronously on AVR. Protect registry
// updates, but restore the caller's interrupt state before invoking user code.
struct RegistryLock {
  RegistryLock() : savedStatus(SREG) { cli(); }
  ~RegistryLock() { SREG = savedStatus; }
  struct Callback {
    explicit Callback(uint8_t status) { SREG = status; }
    ~Callback() { cli(); }
  };
  uint8_t savedStatus;
};
#else
using RegistryLock = ActionListLock;
#endif

struct DispatchFrame;
DispatchFrame *activeDispatch = nullptr;
bool pendingCleanup = false;
void retire(ActionHandlerClient *entry) {
  if (activeDispatch) {
    pendingCleanup = true;
    entry->deletePending = true;
    entry->disable();
  } else {
    delete entry;
  }
}
void collectRetired() {
  auto entry = ActionHandlerClient::begin;
  while (entry) {
    if (entry->deletePending) {
      delete entry;
      entry = ActionHandlerClient::begin;
    } else {
      entry = entry->next;
    }
  }
}
struct DispatchFrame : RegistryLock {
  explicit DispatchFrame(const LocalAction *source) : trigger(source) {
    previous = activeDispatch;
    activeDispatch = this;
  }
  ~DispatchFrame() {
    activeDispatch = previous;
    if (!activeDispatch && pendingCleanup) {
      pendingCleanup = false;
      collectRetired();
    }
  }
  const LocalAction *trigger;
  DispatchFrame *previous;
  bool canceled = false;
};
}  // namespace


ActionHandlerClient::ActionHandlerClient() {
  RegistryLock lock;
  if (begin == nullptr) {
    begin = this;
  } else {
    auto ptr = begin;
    while (ptr->next) {
      ptr = ptr->next;
    }
    ptr->next = this;
  }
}

ActionHandlerClient::~ActionHandlerClient() {
  RegistryLock lock;
  if (client && client->deleteClient()) {
    delete client;
    client = nullptr;
  }

  if (begin == this) {
    begin = next;
    return;
  }

  auto ptr = begin;
  while (ptr->next != this) {
    ptr = ptr->next;
  }

  ptr->next = ptr->next->next;
}

bool ActionHandlerClient::isEnabled() {
  RegistryLock lock;
  return enabled && !deletePending;
}

void ActionHandlerClient::enable() {
  RegistryLock lock;
  enabled = true;
  disabledForConfigMode = false;
}

void ActionHandlerClient::disable() {
  RegistryLock lock;
  if (!alwaysEnabled) {
    enabled = false;
    disabledForConfigMode = false;
  }
}

void ActionHandlerClient::disableForConfigMode() {
  RegistryLock lock;
  if (!alwaysEnabled && enabled) {
    enabled = false;
    disabledForConfigMode = true;
  }
}

void ActionHandlerClient::restoreAfterConfigMode() {
  RegistryLock lock;
  if (disabledForConfigMode) {
    enabled = true;
    disabledForConfigMode = false;
  }
}

void ActionHandlerClient::setAlwaysEnabled() {
  RegistryLock lock;
  alwaysEnabled = true;
  enabled = true;
}

bool ActionHandlerClient::isAlwaysEnabled() {
  RegistryLock lock;
  return alwaysEnabled;
}

ActionHandlerClient *ActionHandlerClient::begin = nullptr;

LocalAction::~LocalAction() {
  DeleteActionsTriggeredBy(this);
}

void LocalAction::addAction(uint16_t action,
                            ActionHandler &client,
                            uint16_t event,
                            bool alwaysEnabled) {
  RegistryLock lock;
  auto ptr = new ActionHandlerClient;
  ptr->trigger = this;
  ptr->client = &client;
  ptr->onEvent = event;
  ptr->action = action;
  if (alwaysEnabled) {
    ptr->setAlwaysEnabled();
  }
#ifdef ARDUINO_ARCH_AVR
  RegistryLock::Callback callback(lock.savedStatus);
#endif
  client.activateAction(action);
}

void LocalAction::addAction(uint16_t action,
                            ActionHandler *client,
                            uint16_t event,
                            bool alwaysEnabled) {
  LocalAction::addAction(action, *client, event, alwaysEnabled);
}

void LocalAction::baselineActions() const {
  DispatchFrame dispatch(this);
  for (auto entry = ActionHandlerClient::begin; entry && !dispatch.canceled;
       entry = entry->next) {
    if (entry->trigger == this && entry->client && entry->isEnabled()) {
      auto client = entry->client;
#ifdef ARDUINO_ARCH_AVR
      RegistryLock::Callback callback(dispatch.savedStatus);
#endif
      client->baselineState();
    }
  }
}

void LocalAction::runAction(uint16_t event) const {
  runActionInternal(event, nullptr);
}

void LocalAction::runAction(
    uint16_t event, const ActionAllowList &allowOnlyActions) const {
  runActionInternal(event, &allowOnlyActions);
}

void LocalAction::runActionInternal(
    uint16_t event, const ActionAllowList *allowOnlyActions) const {
  DispatchFrame dispatch(this);
  auto ptr = ActionHandlerClient::begin;
  while (ptr && !dispatch.canceled) {
    bool actionAllowed = allowOnlyActions == nullptr ||
                         allowOnlyActions->contains(ptr->action);
    bool duplicateLockAction = false;
    if (allowOnlyActions != nullptr && actionAllowed && ptr->client &&
        (ptr->action == Supla::LOCK || ptr->action == Supla::UNLOCK ||
         ptr->action == Supla::TOGGLE_LOCK)) {
      auto previous = ActionHandlerClient::begin;
      while (previous != ptr) {
        if (previous->client == ptr->client &&
            previous->trigger == this && previous->onEvent == event &&
            previous->action == ptr->action && previous->isEnabled()) {
          duplicateLockAction = true;
          break;
        }
        previous = previous->next;
      }
    }
    if (ptr->client && ptr->trigger == this && ptr->onEvent == event &&
        ptr->isEnabled() && actionAllowed && !duplicateLockAction) {
      auto client = ptr->client;
      auto action = ptr->action;
#ifdef ARDUINO_ARCH_AVR
      RegistryLock::Callback callback(dispatch.savedStatus);
#endif
      client->handleAction(event, action);
    }
    ptr = ptr->next;
  }
}

bool LocalAction::hasEnabledAction(uint16_t event, uint16_t action) const {
  RegistryLock lock;
  auto ptr = ActionHandlerClient::begin;
  while (ptr) {
    if (ptr->client && ptr->trigger == this && ptr->onEvent == event &&
        ptr->action == action && ptr->isEnabled()) {
      return true;
    }
    ptr = ptr->next;
  }
  return false;
}

ActionHandlerClient *LocalAction::getClientListPtr() {
  return ActionHandlerClient::begin;
}

bool LocalAction::isEventAlreadyUsed(uint16_t event, bool ignoreAlwaysEnabled) {
  RegistryLock lock;
  auto ptr = ActionHandlerClient::begin;
  while (ptr) {
    if (!ptr->deletePending && ptr->trigger == this && ptr->onEvent == event &&
        (!ignoreAlwaysEnabled || !ptr->isAlwaysEnabled())) {
      return true;
    }
    ptr = ptr->next;
  }
  return false;
}

void LocalAction::disableOtherClients(const ActionHandler &client,
                                      uint16_t event) {
  disableOtherClients(&client, event);
}

void LocalAction::enableOtherClients(const ActionHandler &client,
                                     uint16_t event) {
  enableOtherClients(&client, event);
}

void LocalAction::disableOtherClients(const ActionHandler *client,
                                      uint16_t event) {
  RegistryLock lock;
  auto ptr = ActionHandlerClient::begin;
  while (ptr) {
    if (ptr->trigger == this && ptr->onEvent == event &&
        ptr->client != client) {
      ptr->disable();
    }
    ptr = ptr->next;
  }
}

void LocalAction::enableOtherClients(const ActionHandler *client,
                                     uint16_t event) {
  RegistryLock lock;
  auto ptr = ActionHandlerClient::begin;
  while (ptr) {
    if (ptr->trigger == this && ptr->onEvent == event &&
        ptr->client != client) {
      ptr->enable();
    }
    ptr = ptr->next;
  }
}

ActionHandlerClient *LocalAction::getHandlerForFirstClient(uint16_t event) {
  RegistryLock lock;
  auto ptr = ActionHandlerClient::begin;
  while (ptr) {
    if (!ptr->deletePending && ptr->trigger == this && ptr->onEvent == event) {
      return ptr;
    }
    ptr = ptr->next;
  }
  return nullptr;
}

ActionHandlerClient *LocalAction::getHandlerForClient(ActionHandler *client,
                                                   uint16_t event) {
  RegistryLock lock;
  auto ptr = ActionHandlerClient::begin;
  while (ptr) {
    if (!ptr->deletePending && ptr->trigger == this &&
        ptr->client == client && ptr->onEvent == event) {
      return ptr;
    }
    ptr = ptr->next;
  }
  return nullptr;
}

bool LocalAction::disableActionsInConfigMode() {
  return false;
}

void LocalAction::disableAction(int32_t action,
                                ActionHandler *client,
                                int32_t event) {
  RegistryLock lock;
  auto ptr = ActionHandlerClient::begin;
  bool allEvents = (event == -1);
  bool allActions = (action == -1);
  uint16_t eventToCheck = 0;
  uint16_t actionToCheck = 0;
  if (action >= 0 && action <= 65535) {
    actionToCheck = static_cast<uint16_t>(action);
  }
  if (event >= 0 && event <= 65535) {
    eventToCheck = static_cast<uint16_t>(event);
  }

  while (ptr) {
    if (ptr->trigger == this && (ptr->onEvent == eventToCheck || allEvents) &&
        ptr->client == client && (ptr->action == actionToCheck || allActions)) {
      ptr->disable();
    }
    ptr = ptr->next;
  }
}

void LocalAction::enableAction(int32_t action,
                               ActionHandler *client,
                               int32_t event) {
  RegistryLock lock;
  auto ptr = ActionHandlerClient::begin;
  bool allEvents = (event == -1);
  bool allActions = (action == -1);
  uint16_t eventToCheck = 0;
  uint16_t actionToCheck = 0;
  if (action >= 0 && action <= 65535) {
    actionToCheck = static_cast<uint16_t>(action);
  }
  if (event >= 0 && event <= 65535) {
    eventToCheck = static_cast<uint16_t>(event);
  }
  while (ptr) {
    if (ptr->trigger == this && (ptr->onEvent == eventToCheck || allEvents) &&
        ptr->client == client && (ptr->action == actionToCheck || allActions)) {
      ptr->enable();
    }
    ptr = ptr->next;
  }
}

void LocalAction::DeleteActionsHandledBy(const ActionHandler *client) {
  DeleteActionsHandledByExcept(client, {});
}

void LocalAction::DeleteActionsHandledByExcept(
    const ActionHandler *client,
    const ActionAllowList &preservedActions) {
  RegistryLock lock;
  auto ptr = ActionHandlerClient::begin;
  while (ptr) {
    auto next = ptr->next;
    bool preserve = false;
    preserve = preservedActions.contains(ptr->action);
    if (!ptr->deletePending && !preserve && ptr->client &&
        ptr->client->getRealClient() == client) {
      retire(ptr);
      next = ActionHandlerClient::begin;
    }
    ptr = next;
  }
}

void LocalAction::CancelDispatch(const LocalAction *trigger) {
  RegistryLock lock;
  for (auto frame = activeDispatch; frame; frame = frame->previous) {
    if (frame->trigger == trigger) frame->canceled = true;
  }
}
void LocalAction::DeleteActionsTriggeredBy(const LocalAction *trigger) {
  RegistryLock lock;
  CancelDispatch(trigger);
  auto ptr = ActionHandlerClient::begin;
  while (ptr) {
    auto next = ptr->next;
    if (!ptr->deletePending && ptr->trigger == trigger) {
      retire(ptr);
      next = ActionHandlerClient::begin;
    }
    ptr = next;
  }
}

void LocalAction::DeleteActionsBetween(const LocalAction *trigger,
                                       const ActionHandler *client) {
  RegistryLock lock;
  auto ptr = ActionHandlerClient::begin;
  while (ptr) {
    auto next = ptr->next;
    if (!ptr->deletePending && ptr->trigger == trigger && ptr->client &&
        ptr->client->getRealClient() == client) {
      retire(ptr);
      next = ActionHandlerClient::begin;
    }
    ptr = next;
  }
}

void LocalAction::DeleteAction(const LocalAction *trigger,
                               const ActionHandler *client,
                               uint16_t event,
                               uint16_t action) {
  RegistryLock lock;
  auto ptr = ActionHandlerClient::begin;
  while (ptr) {
    auto next = ptr->next;
    if (!ptr->deletePending && ptr->trigger == trigger &&
        ptr->client == client &&
        ptr->onEvent == event && ptr->action == action) {
      retire(ptr);
      next = ActionHandlerClient::begin;
    }
    ptr = next;
  }
}

void LocalAction::NullifyActionsHandledBy(const ActionHandler *client) {
  RegistryLock lock;
  auto ptr = ActionHandlerClient::begin;
  while (ptr) {
    auto next = ptr->next;
    if (ptr->client && ptr->client->getRealClient() == client) {
      if (ptr->deletePending) {
        // The entry still owns a wrapper such as Condition until dispatch ends.
        if (ptr->client == client) ptr->client = nullptr;
      } else if (ptr->client != client && ptr->client->deleteClient()) {
        retire(ptr);
        next = ActionHandlerClient::begin;
      } else {
        ptr->client = nullptr;
      }
    }
    ptr = next;
  }
}
}  // namespace Supla
