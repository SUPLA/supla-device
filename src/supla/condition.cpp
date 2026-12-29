// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "condition.h"

#include <math.h>
#include <supla/element_with_channel_actions.h>
#include <supla/channels/channel.h>
#include <supla/channels/channel_state.h>

#include "events.h"
#include "local_action.h"

Supla::Condition::Condition(double threshold, bool useAlternativeValue)
  : threshold(threshold),
  useAlternativeValue(useAlternativeValue) {
  }

Supla::Condition::Condition(double threshold, Supla::ConditionGetter *getter)
  : threshold(threshold), getter(getter) {
  }

Supla::Condition::~Condition() {
  delete getter;
  getter = nullptr;
}

void Supla::Condition::setStateSource(ChannelStateProvider *src) {
  stateSource = src;
  source = nullptr;
  alreadyFired = false;
}

// An unavailable source is not an invalid measurement. In particular a
// disconnected peer must not trigger OnInvalid or reset a condition latch.
bool Supla::Condition::readStateValue(double *value, bool *valid) {
  const auto view = stateSource
                        ? stateSource->state()
                        : ChannelState(source ? source->getChannel() : nullptr);
  if (!view.available()) return false;
  if (!getter) {
    if (!view.readNumeric(value, useAlternativeValue)) return false;
    *valid = isfinite(*value);
  } else {
    Element *element = source;
    if (stateSource) {
      auto channel = stateSource->localChannel();
      if (channel) {
        element =
            Element::getElementByChannelNumber(channel->getChannelNumber());
      }
    }
    if (!element) return false;
    *value = getter->getValue(element, valid);
  }
  return true;
}

void Supla::Condition::baseline() {
  double value;
  bool valid = false;
  alreadyFired = readStateValue(&value, &valid) && condition(value, valid);
}

void Supla::Condition::handleAction(int event, int action) {
  if (event != ON_CHANGE && event != ON_SECONDARY_CHANNEL_CHANGE &&
      (event != ON_COUNTDOWN_TIMER ||
       (stateSource && !stateSource->localChannel()))) return;

  double value;
  bool valid = false;
  if (client && readStateValue(&value, &valid) &&
      checkConditionFor(value, valid)) {
    client->handleAction(event, action);
  }
}

// Condition objects will be deleted during ActionHandlerClient list cleanup
bool Supla::Condition::deleteClient() {
  return true;
}

bool Supla::Condition::checkConditionFor(double val, bool isValid) {
  if (!alreadyFired && condition(val, isValid)) {
    alreadyFired = true;
    return true;
  }
  if (alreadyFired) {
    if (!condition(val, isValid)) {
      alreadyFired = false;
    }
  }
  return false;
}

void Supla::Condition::setSource(Supla::ElementWithChannelActions *src) {
  source = src;
  stateSource = nullptr;
}

void Supla::Condition::setClient(Supla::ActionHandler *clientPtr) {
  client = clientPtr;
}

void Supla::Condition::setSource(Supla::ElementWithChannelActions &src) {
  setSource(&src);
}

void Supla::Condition::setClient(Supla::ActionHandler &clientPtr) {
  setClient(&clientPtr);
}

void Supla::Condition::activateAction(int action) {
  if (client) {
    client->activateAction(action);
  }
}

void Supla::Condition::setThreshold(double val) {
  Supla::ActionListLock actionLock;
  threshold = val;
  if (stateSource) {
    double value;
    bool valid = false;
    if (!readStateValue(&value, &valid) || !valid) return;
    for (auto entry = ActionHandlerClient::begin; entry; entry = entry->next) {
      if (entry->client == this && entry->isEnabled() &&
          entry->onEvent == ON_CHANGE) {
        if (client && checkConditionFor(value, valid)) {
          client->handleAction(ON_CHANGE, entry->action);
        }
        break;
      }
    }
    return;
  }
  if (source) {
    auto channel = source->getChannel();
    if (!channel) {
      return;
    }

    auto handler = channel->getHandlerForClient(this, Supla::ON_CHANGE);
    if (handler && handler->isEnabled()) {
      handleAction(Supla::ON_CHANGE, handler->action);
    }
  }
}

Supla::ActionHandler *Supla::Condition::getRealClient() {
  if (client) {
    return client;
  }
  return this;
}
