// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef SRC_SUPLA_PROTOCOL_MQTT_CHANNEL_HANDLER_H_
#define SRC_SUPLA_PROTOCOL_MQTT_CHANNEL_HANDLER_H_

#include <stdint.h>

namespace Supla {
class Channel;
class Element;
namespace Protocol {

class Mqtt;

class MqttChannelHandler {
 public:
  virtual ~MqttChannelHandler() = default;

  virtual int mqttHandledChannelType() const = 0;
  virtual bool mqttHandlesChannelType(int channelType) const {
    return mqttHandledChannelType() == channelType;
  }

  // The selected channel may be a secondary channel of the element.
  virtual void mqttPublishChannelState(Mqtt *, Element *, Channel *) {}
  virtual void mqttPublishExtendedChannelState(Mqtt *, Channel *) {}
  virtual void mqttSubscribeChannel(Mqtt *, Channel *) {}
  virtual void mqttUnsubscribeChannel(Mqtt *, Channel *) {}
  // The result is forwarded by Mqtt::processData. Some handlers preserve
  // legacy true results for ignored commands, so true is not proof of action.
  virtual bool mqttProcessData(Mqtt *,
                              const char *,
                              const char *,
                              Element *,
                              Channel *) {
    return true;
  }
  virtual void mqttPublishHADiscovery(Mqtt *, Element *, Channel *) = 0;
  virtual void mqttSendActionTrigger(Mqtt *, uint8_t, uint32_t) {}
  virtual bool mqttRefreshOnFunctionChange() const { return true; }
  virtual void mqttClearChannelState(Mqtt *, Supla::Channel *) {}
  virtual void mqttClearHADiscovery(Mqtt *, Supla::Channel *) {}
  virtual void mqttReconcileChannel(Mqtt *, Supla::Channel *) {}
};

}  // namespace Protocol
}  // namespace Supla

#endif  // SRC_SUPLA_PROTOCOL_MQTT_CHANNEL_HANDLER_H_
