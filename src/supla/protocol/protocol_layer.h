// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef SRC_SUPLA_PROTOCOL_PROTOCOL_LAYER_H_
#define SRC_SUPLA_PROTOCOL_PROTOCOL_LAYER_H_

#include <supla/network/connection_error.h>
#include <supla/suplan/remote_access_port.h>

#include <stdint.h>
#include <supla-common/proto.h>

class SuplaDeviceClass;

namespace Supla {

class Channel;

namespace Device {
class RemoteResourceManager;
class RemoteChannelManager;
class ResourceBindingManager;
}

namespace Protocol {

class ProtocolLayer : public Device::RemoteAccessPort {
 public:
  explicit ProtocolLayer(SuplaDeviceClass *sdc);
  virtual ~ProtocolLayer();
  static ProtocolLayer *first();
  static ProtocolLayer *last();
  static bool IsAnyUpdatePending();
  ProtocolLayer *next();
  SuplaDeviceClass *getSdc();

  void setVerboseLog(bool value);
  // Called after all startup Channels exist, before Element::onLoadConfig.
  virtual void restoreServerIdentity() {}
  virtual bool setSuplanSourceAssociation(
      const TSDS_SuplaSetSuplanSourceAssociation &,
      TDS_SuplaSetSuplanSourceAssociationResult *) { return false; }
  virtual bool setSuplanDestinationAssociation(
      const TSDS_SuplaSetSuplanDestinationAssociation &,
      TDS_SuplaSetSuplanDestinationAssociationResult *) { return false; }
  virtual void sendChannelMetadataChanged(uint8_t) {}
  virtual void suplanIdentityChanged() {}
  virtual bool isSupLan() const { return false; }
  virtual bool isSupLanServerCapable() const { return false; }
  virtual void onFactoryReset() {}
  virtual Device::ResourceBindingManager *resourceBindings() { return nullptr; }
  virtual bool ensureResourceShare(const TDS_SuplaEnsureResourceShare &) {
    return false;
  }
  virtual void ensureResourceShareResult(
      const TSD_SuplaEnsureResourceShareResult &) {}
  virtual Device::RemoteResourceManager *remoteResources() { return nullptr; }
  virtual Device::RemoteChannelManager *remoteChannels();
  virtual bool ensureResourceAccess(const TDS_SuplaEnsureResourceAccess &) {
    return false;
  }
  virtual void ensureResourceAccessResult(
      const TSD_SuplaEnsureResourceAccessResult &) {}

  virtual void onInit() = 0;
  virtual bool onLoadConfig() = 0;
  virtual bool verifyConfig() = 0;
  virtual bool isEnabled() = 0;
  virtual void disconnect() = 0;
  virtual bool isConfigEmpty();
  // Return value indicates if specific protocol is ready to handle data
  // from other elements and if call to Element::iterateConnected should be
  // done.
  virtual bool iterate(uint32_t _millis) = 0;
  virtual bool isNetworkRestartRequested() = 0;
  // A ready independent transport can remain useful while another protocol
  // reconnects. SuplaDevice uses this to avoid restarting a shared network
  // interface solely for that peer protocol's failure.
  virtual bool protectsNetworkFromPeerRestart() { return false; }
  virtual uint32_t getConnectionFailTime() = 0;
  virtual bool isConnectionError();
  virtual Supla::ConnectionError getConnectionError() const;
  virtual bool isConnecting();
  virtual bool isMqtt() const;
  virtual bool isUpdatePending();
  virtual bool isRegisteredAndReady() = 0;
  virtual void sendActionTrigger(uint8_t channelNumber, uint32_t actionId) = 0;
  virtual bool hasSupLanActionPeer(uint8_t) const { return false; }
  virtual bool usesSupLanActionFanout() const { return false; }
  virtual void publishSupLanAction(uint8_t, uint32_t) {}
  virtual void sendRemainingTimeValue(uint8_t channelNumber,
                                      uint32_t timeMs,
                                      uint8_t state,
                                      int32_t senderId);
  virtual void sendRemainingTimeValue(uint8_t channelNumber,
                                      uint32_t remainingTime,
                                      uint8_t* state,
                                      int32_t senderId,
                                      bool useSecondsInsteadOfMs);
  virtual void getUserLocaltime();
  virtual void sendChannelValueChanged(uint8_t channelNumber, int8_t *value,
      uint8_t offline, uint32_t validityTimeSec) = 0;
  virtual void sendExtendedChannelValueChanged(uint8_t channelNumber,
    TSuplaChannelExtendedValue *value) = 0;

  virtual void getChannelConfig(uint8_t channelNumber,
      uint8_t configType = SUPLA_CONFIG_TYPE_DEFAULT);
  virtual bool setChannelConfig(uint8_t channelNumber,
      _supla_int_t channelFunction, void *channelConfig, int size,
      uint8_t configType = SUPLA_CONFIG_TYPE_DEFAULT);
  virtual void notifyConfigChange(int channelNumber);
  virtual void notifyChannelFunctionChange(const Supla::Channel &) {}

  virtual bool setDeviceConfig(TSDS_SetDeviceConfig *deviceConfig);
  virtual bool setInitialCaption(uint8_t channelNumber, const char *caption);

  virtual void sendRegisterNotification(
      TDS_RegisterPushNotification *notification);
  virtual bool sendNotification(int context,
                              const char *title,
                              const char *message,
                              int soundId);
  virtual void sendSubdeviceDetails(TDS_SubdeviceDetails *subdeviceDetails);
  virtual void sendChannelStateResult(int32_t receiverId, uint8_t channelNo);

 protected:
  static ProtocolLayer *firstPtr;
  ProtocolLayer *nextPtr = nullptr;
  SuplaDeviceClass *sdc = nullptr;
  bool configEmpty = true;
  bool verboseLog = false;
};

}  // namespace Protocol
}  // namespace Supla

#endif  // SRC_SUPLA_PROTOCOL_PROTOCOL_LAYER_H_
