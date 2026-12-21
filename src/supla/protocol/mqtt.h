// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef SRC_SUPLA_PROTOCOL_MQTT_H_
#define SRC_SUPLA_PROTOCOL_MQTT_H_

#include <supla/storage/config.h>
#include <supla/storage/storage.h>
#include <supla-common/proto.h>
#include <supla/uptime.h>
#include <supla/protocol/mqtt_topic.h>
#include <supla/protocol/mqtt/discovery_json.h>
#include <supla/protocol/mqtt_channel_handler.h>
#include <supla/element.h>

#include "protocol_layer.h"

// max client id length limit in mqtt 3.1
#define MQTT_CLIENTID_MAX_SIZE 23
#define MQTT_MAX_PAYLOAD_LEN 50

namespace Supla {

namespace Protocol {

class ActionTriggerMqttHandler;
class RelayMqttHandler;

class Mqtt : public ProtocolLayer {
 public:
  explicit Mqtt(SuplaDeviceClass *sdc);
  virtual ~Mqtt();

  void onInit() override;
  bool onLoadConfig() override;
  bool verifyConfig() override;
  bool isEnabled() override;
//  void disconnect() override;
//  void iterate(uint32_t _millis) override;
  bool isNetworkRestartRequested() override;
  uint32_t getConnectionFailTime() override;
  bool isConnectionError() override;
  bool isConnecting() override;
  bool isMqtt() const override;
  void publish(const char *topic,
               const char *payload,
               int qos = -1,
               int retain = -1,
               bool ignorePrefix = false);
  void publishInt(const char *topic,
               int payload,
               int qos = -1,
               int retain = -1);
  void publishBool(const char *topic,
               bool payload,
               int qos = -1,
               int retain = -1);
  void publishOnOff(const char *topic, bool payload, int qos, int retain);
  void publishOpenClosed(const char *topic, bool payload, int qos, int retain);
  void publishDouble(const char *topic,
               double payload,
               int qos = -1,
               int retain = -1,
               int precision = 2);
  void publishColor(const char *topic,
      uint8_t red,
      uint8_t green,
      uint8_t blue,
      int qos = -1,
      int retain = -1);
  void publishChannelState(int channel);
  void publishExtendedChannelState(int channel);
  void subscribeChannel(int channel);
  void unsubscribeChannel(int channel);
  const char *getPrefix() const;
  const char *getHostname() const;
  // Reports whether the transport accepted the request.
  bool subscribe(const char *topic, int qos = -1);
  bool unsubscribe(const char *topic);
  bool isUpdatePending() override;
  bool isRegisteredAndReady() override;
  void notifyConfigChange(int channelNumber) override;
  void notifyChannelFunctionChange(const Supla::Channel &channel) override;

  void sendActionTrigger(uint8_t channelNumber, uint32_t actionId) override;
  void sendChannelValueChanged(uint8_t channelNumber, int8_t *value,
      unsigned char offline, uint32_t validityTimeSec) override;
  void sendExtendedChannelValueChanged(uint8_t channelNumber,
    TSuplaChannelExtendedValue *value) override;

  bool processData(const char *topic, const char *payload);
  void processRelayRequest(const char *topic,
                           const char *payload,
                           Supla::Element *element,
                           Supla::Channel *channel);
  void processRollerShutterRequest(const char *topic,
                                   const char *payload,
                                   Supla::Element *element,
                                   int channelNumber);

 protected:
  void generateClientId(char result[MQTT_CLIENTID_MAX_SIZE]);
  void generateObjectId(char result[30], int channelNumber, int subId);
  MqttTopic getHADiscoveryTopic(const char *sensor, char *objectId);
  void publishDeviceStatus(bool onRegistration = false);
  void publishChannelSetup(int channelNumber);
  bool isChannelAvailableForHa(const Supla::Channel *channel) const;
  void publishChannelAvailability(int channelNumber, bool force = false);
  void resetChannelAvailabilityCache();
  void processConfigChanges();
  void publishHADiscovery(int channel);
  void clearHADiscoveryForChannel(Supla::Channel *channel);
  void clearStateForChannel(Supla::Channel *channel);
  virtual void publishImp(const char *topic,
                          const char *payload,
                          int qos,
                          bool retain) = 0;
  virtual bool subscribeImp(const char *topic, int qos) = 0;
  virtual bool unsubscribeImp(const char *topic) = 0;

  static bool parsePercentage(const char *payload, int *percentage);

  Supla::Channel *getChannel(int number,
                             Supla::Element **owner = nullptr) const;
  MqttChannelHandler *findChannelHandler(int channelType) const;

  friend class DiscoveryJson;
  friend class ActionTriggerMqttHandler;
  friend class RelayMqttHandler;
  friend class LightingMqttHandler;

  char server[SUPLA_SERVER_NAME_MAXSIZE] = {};
  int32_t port = -1;
  char user[MQTT_USERNAME_MAX_SIZE] = {};
  char password[MQTT_PASSWORD_MAX_SIZE] = {};
  char hostname[32] = {};
  uint8_t qosCfg = 0;
  bool useTls = false;
  bool useAuth = true;
  bool retainCfg = false;
  bool enabled = true;
  bool connecting = false;
  bool connected = false;
  bool error = false;
  uint16_t prefixLen = 0;
  uint16_t channelsCount = 0;
  uint16_t buttonNumber = 0;
  char *prefix = nullptr;
  // Button number is incremented on each publishHADiscoveryActionTrigger call
  // and it is reset on publishDeviceStatus. So we publish button numbers
  // starting from 1 and incrementing on each ActionTrigger channel found
  // in current setup.
  // It is important to call publishDeviceStatus first, then to call
  // publishHADiscoveryActionTrigger for each AT channel.
  static constexpr size_t CONFIG_CHANGED_BIT_SIZE =
      (SUPLA_CHANNELMAXCOUNT + 7) / 8;
  static_assert(CONFIG_CHANGED_BIT_SIZE * 8 >= SUPLA_CHANNELMAXCOUNT,
                "MQTT config change bitset is too small");
  uint8_t configChangedBit[CONFIG_CHANGED_BIT_SIZE] = {};
  static constexpr size_t CHANNEL_AVAILABILITY_BIT_SIZE =
      (SUPLA_CHANNELMAXCOUNT + 7) / 8;
  static_assert(CHANNEL_AVAILABILITY_BIT_SIZE * 8 >= SUPLA_CHANNELMAXCOUNT,
                "MQTT channel availability bitset is too small");
  uint8_t channelAvailabilityKnownBit[CHANNEL_AVAILABILITY_BIT_SIZE] = {};
  uint8_t channelAvailabilityValueBit[CHANNEL_AVAILABILITY_BIT_SIZE] = {};
  uint8_t channelOnlineButNotAvailableBit[CHANNEL_AVAILABILITY_BIT_SIZE] = {};
  // Four bits per channel for relay commands accepted by the transport.
  uint8_t relaySubscriptions[(SUPLA_CHANNELMAXCOUNT + 1) / 2] = {};
  Supla::Uptime uptime;
};
}  // namespace Protocol
}  // namespace Supla

#endif  // SRC_SUPLA_PROTOCOL_MQTT_H_
