// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef ARDUINO_ARCH_AVR

#include <supla/protocol/mqtt_handler_registry.h>

namespace Supla {
namespace Protocol {

MqttHandlerRegistry &MqttHandlerRegistry::instance() {
  static MqttHandlerRegistry registry;
  return registry;
}

bool MqttHandlerRegistry::registerHandler(MqttChannelHandler *handler) {
  if (handler == nullptr) {
    return false;
  }

  const int channelType = handler->mqttHandledChannelType();
  for (size_t i = 0; i < handlerCount; i++) {
    const auto registered = handlers[i];
    if (registered == handler ||
        registered->mqttHandlesChannelType(channelType) ||
        handler->mqttHandlesChannelType(registered->mqttHandledChannelType())) {
      return true;
    }
  }

  if (handlerCount >= SUPLA_MQTT_HANDLER_REGISTRY_MAX_HANDLERS) {
    return false;
  }

  handlers[handlerCount++] = handler;
  return true;
}

MqttChannelHandler *MqttHandlerRegistry::findHandler(int channelType) const {
  for (size_t i = 0; i < handlerCount; i++) {
    if (handlers[i]->mqttHandlesChannelType(channelType)) {
      return handlers[i];
    }
  }
  return nullptr;
}

#if SUPLA_TEST
void MqttHandlerRegistry::clearForTests() {
  handlerCount = 0;
}

size_t MqttHandlerRegistry::sizeForTests() const {
  return handlerCount;
}
#endif

}  // namespace Protocol
}  // namespace Supla

#endif  // ARDUINO_ARCH_AVR
