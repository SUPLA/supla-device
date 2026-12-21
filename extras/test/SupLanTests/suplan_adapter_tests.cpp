// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 AC SOFTWARE SP. Z O.O.

#include <config_simulator.h>
#include <supla/control/virtual_relay.h>
#include <supla/suplan/suplan_server_associations.h>
#include <supla/suplan/suplan_server_identity.h>
#include <supla/protocol/suplan_protocol.h>
#include <suplan/suplan_crypto.h>
#include <SuplaDevice.h>
#include <network_with_mac_mock.h>
#include <simple_time.h>

#include <gtest/gtest.h>
#include <crypto_test_hooks.h>
#include <gmock/gmock.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "suplan_crypto_openssl.h"
#include "protocol_layer_mock.h"

namespace {

using Supla::SupLan::Endpoint;
using Supla::SupLan::NodeAddress;
using Supla::SupLan::ResourceId;

struct FanoutPacket {
  Endpoint source;
  Endpoint destination;
  bool multicast;
  std::array<uint8_t, Supla::SupLan::kMaxDatagramPayload> bytes;
  size_t length;
};

struct FanoutNetwork {
  FanoutPacket packets[128];
  size_t count;
  uint32_t now;

  FanoutNetwork() : packets(), count(0), now(0) {}

  bool send(const Endpoint &source, const Endpoint &destination, bool multicast,
            const uint8_t *data, size_t length) {
    if (data == nullptr || length == 0 ||
        length > Supla::SupLan::kMaxDatagramPayload || count >= 128) {
      return false;
    }
    FanoutPacket &packet = packets[count++];
    packet.source = source;
    packet.destination = destination;
    packet.multicast = multicast;
    packet.length = length;
    std::memcpy(packet.bytes.data(), data, length);
    return true;
  }
};

class FanoutDatagramPort : public Supla::SupLan::DatagramPort {
 public:
  FanoutDatagramPort(FanoutNetwork *network, const Endpoint &self)
      : network_(network), self_(self) {}

  bool sendUnicast(const Endpoint &endpoint, const uint8_t *data,
                  size_t length) override {
    return network_->send(self_, endpoint, false, data, length);
  }

  bool sendLocateMulticast(const uint8_t *data, size_t length) override {
    const Endpoint group = {0x06C9FFEF, 2016};
    return network_->send(self_, group, true, data, length);
  }

  int pollReceive(uint8_t *buffer, size_t capacity,
                  Endpoint *endpoint) override {
    for (size_t i = 0; i < network_->count; ++i) {
      const FanoutPacket &packet = network_->packets[i];
      const bool matches = packet.multicast ||
          (packet.destination.address == self_.address &&
           packet.destination.port == self_.port);
      if (!matches || packet.source.address == self_.address ||
          packet.length > capacity) {
        continue;
      }
      std::memcpy(buffer, packet.bytes.data(), packet.length);
      *endpoint = packet.source;
      const int length = static_cast<int>(packet.length);
      for (size_t j = i + 1; j < network_->count; ++j) {
        network_->packets[j - 1] = network_->packets[j];
      }
      --network_->count;
      return length;
    }
    return 0;
  }

  size_t maxDatagramPayload() const override {
    return Supla::SupLan::kMaxDatagramPayload;
  }

  uint32_t nowMs() const override { return network_->now; }

 private:
  FanoutNetwork *network_;
  Endpoint self_;
};


class FakeTransportLifecycle
    : public Supla::Protocol::SupLanTransportLifecycle {
 public:
  bool networkUp = false;
  bool openAllowed = false;
  bool openState = false;
  uint32_t openCalls = 0;
  uint32_t closeCalls = 0;

  bool networkReady(uint32_t) override { return networkUp; }
  bool isOpen() const override { return openState; }
  bool open() override {
    ++openCalls;
    openState = openAllowed;
    return openState;
  }
  void close() override {
    ++closeCalls;
    openState = false;
  }
};

class NetworkIsolationDevice : public SuplaDeviceClass {
 public:
  void prepare() {
    createSrpcLayerIfNeeded();
    initializationDone = true;
    deviceMode = Supla::DEVICE_MODE_NORMAL;
  }
  bool restartRequested() const { return requestNetworkLayerRestart; }
};

class IndependentProtocol : public ProtocolLayerMock {
 public:
  bool protect = true;
  bool protectsNetworkFromPeerRestart() override { return protect; }
};

TEST(SupLanDeviceLifecycle, ActivePeerPreventsProtocolOnlyNetworkRestart) {
  SimpleTime time;
  testing::NiceMock<NetworkMockWithMac> network;
  ON_CALL(network, isReady()).WillByDefault(testing::Return(true));
  NetworkIsolationDevice device;
  device.prepare();
  testing::NiceMock<ProtocolLayerMock> failing;
  testing::NiceMock<IndependentProtocol> active;
  ON_CALL(failing, isNetworkRestartRequested())
      .WillByDefault(testing::Return(true));
  EXPECT_CALL(active, disconnect()).Times(0);

  device.iterate();
  EXPECT_FALSE(device.restartRequested());

  // Preserve the existing restart behavior without a useful independent peer.
  active.protect = false;
  time.advance(100);
  device.iterate();
  EXPECT_TRUE(device.restartRequested());
}

TEST(SupLanDeviceLifecycle, ActualNetworkLossStillDisconnectsAllProtocols) {
  SimpleTime time;
  testing::NiceMock<NetworkMockWithMac> network;
  ON_CALL(network, isReady()).WillByDefault(testing::Return(true));
  NetworkIsolationDevice device;
  device.prepare();
  testing::NiceMock<IndependentProtocol> active;
  testing::NiceMock<ProtocolLayerMock> other;
  device.iterate();

  EXPECT_CALL(active, disconnect()).Times(1);
  EXPECT_CALL(other, disconnect()).Times(1);
  ON_CALL(network, isReady()).WillByDefault(testing::Return(false));
  time.advance(100);
  device.iterate();
}

class FanoutApplication : public Supla::SupLan::ApplicationPort {
 public:
  FanoutApplication() : stateCalls(0), actionCalls(0) {}

  bool readResource(const ResourceId &, bool *eventOnly, uint8_t *payload,
                    size_t capacity, size_t *payloadLength) override {
    if (eventOnly == nullptr || payload == nullptr ||
        payloadLength == nullptr ||
        capacity < sizeof(TDS_SuplaDeviceChannel_E)) {
      return false;
    }
    *eventOnly = false;
    TDS_SuplaDeviceChannel_E snapshot = {};
    snapshot.Number = Supla::SupLan::kChannelNumberUnresolved;
    snapshot.Type = SUPLA_CHANNELTYPE_RELAY;
    snapshot.Default = SUPLA_CHANNELFNC_POWERSWITCH;
    snapshot.ValueValidityTimeSec = 60;
    std::memcpy(payload, &snapshot, sizeof(snapshot));
    *payloadLength = sizeof(snapshot);
    return true;
  }

  uint8_t dispatchControl(const ResourceId &, uint32_t, const uint8_t *,
                          size_t) override {
    return 0;
  }

  void receiveState(uint8_t, const ResourceId &, uint32_t, const uint8_t *data,
                    size_t size) override {
    lastState.assign(data, data + size);
    ++stateCalls;
  }

  void receiveAction(uint8_t, const ResourceId &, uint32_t, const uint8_t *,
                     size_t) override {
    ++actionCalls;
  }

  void operationAcknowledged(uint8_t, const ResourceId &, uint32_t,
                             uint8_t) override {}

  std::vector<uint8_t> lastState;
  uint32_t stateCalls;
  uint32_t actionCalls;
};

class InMemoryConfig : public ConfigSimulator {
 public:
  bool commit() override { return true; }
};

class SupLanAdapter : public ::testing::Test {
 protected:
  void SetUp() override {
    // Reset registration before any local relay registers its channel.
    Supla::Channel::resetToDefaults();
  }
};

class AdapterFanoutPair {
 public:
  SimpleTime time;
  ScopedCryptoTestState rng{3};
  Supla::SupLan::OpenSslCryptoPort crypto;
  FanoutNetwork network;
  Endpoint endpointA;
  Endpoint endpointB;
  Endpoint endpointC;
  FanoutDatagramPort datagramsA;
  FanoutDatagramPort datagramsB;
  FanoutDatagramPort datagramsC;
  FanoutApplication appB;
  FanoutApplication appC;
  Supla::SupLan::PeerTable peersA;
  Supla::SupLan::PeerTable peersB;
  Supla::SupLan::PeerTable peersC;
  Supla::Control::VirtualRelay relay;
  InMemoryConfig storage;
  Supla::Device::ServerIdentity identity;
  Supla::Protocol::SupLan protocolA;
  Supla::SupLan::Runtime runtimeA;
  Supla::SupLan::Runtime runtimeB;
  Supla::SupLan::Runtime runtimeC;
  Supla::Device::ServerAssociations associations;
  ResourceId resource;
  uint8_t peerAForB;
  uint8_t peerAForC;
  uint8_t peerB;
  uint8_t peerC;
  bool configured;

  AdapterFanoutPair()
      : crypto(), network(),
        endpointA({0x0100007F, 2016}), endpointB({0x0200007F, 2016}),
        endpointC({0x0300007F, 2016}),
        datagramsA(&network, endpointA), datagramsB(&network, endpointB),
        datagramsC(&network, endpointC), appB(), appC(), peersA(), peersB(),
        protocolA(nullptr, &peersA),
        runtimeA(&crypto, &datagramsA, &protocolA, &peersA,
                 nodeAddress(1001), SUPLA_SUPLAN_MIN_PROTO_VERSION),
        runtimeB(&crypto, &datagramsB, &appB, &peersB,
                 nodeAddress(1002), SUPLA_SUPLAN_MIN_PROTO_VERSION),
        runtimeC(&crypto, &datagramsC, &appC, &peersC,
                 nodeAddress(1003), SUPLA_SUPLAN_MIN_PROTO_VERSION),
        associations(&peersA, &runtimeA),
        resource({Supla::SupLan::kResourceTypeChannel, 50001}),
        peerAForB(0), peerAForC(0), peerB(0), peerC(0), configured(false) {
    relay.setDefaultStateOff();
    relay.onInit();
    protocolA.attachRuntime(&runtimeA);
    protocolA.attachServerAssociations(&associations);
    identity.load(&storage);
    if (!identity.registrationStarted()) return;
    identity.registrationSucceeded();

    TSD_SuplaDeviceIdentities ids = {};
    ids.DeviceId = 1001;
    ids.ChannelCount = 1;
    ids.ChannelId[0] = resource.id;
    if (identity.accept(ids).Result != SUPLA_SUPLAN_RESULT_OK) return;
    identity.syncDone();
    associations.load(&storage, &identity);
    configured = addRelation(1002, &peersB, &peerAForB, &peerB) &&
        addRelation(1003, &peersC, &peerAForC, &peerC);
  }

  static NodeAddress nodeAddress(uint32_t nodeId) {
    return {Supla::SupLan::kNodeIdDevice, nodeId};
  }

  bool addRelation(uint32_t destinationId,
                   Supla::SupLan::PeerTable *destinationPeers,
                   uint8_t *sourcePeer, uint8_t *destinationPeer) {
    Supla::SupLan::PeerContext context = {};
    context.authorityType = Supla::SupLan::kAuthorityServer;
    context.source = nodeAddress(1001);
    context.destination = nodeAddress(destinationId);
    context.rootEpoch = identity.rootEpoch();
    context.peerGeneration = 1;
    const auto *rootKey = identity.rootKey();
    Supla::SupLan::PeerMaterial material = {};
    if (!Supla::SupLan::derivePeerMaterial(&context, rootKey,
                                           &material)) {
      return false;
    }
    Supla::SupLan::AclEntry acl = {};
    acl.resource = resource;
    acl.permissions = Supla::SupLan::kPermissionRead |
        Supla::SupLan::kPermissionActionTrigger;
    return peersA.addPeerFromRoot(&context, rootKey, 1, &acl, 1,
                                  sourcePeer) &&
        destinationPeers->addPeer(&context, material.peerKey, 1,
                                  &acl, 1, destinationPeer, true);
  }

  void pump(uint8_t count) {
    for (uint8_t i = 0; i < count; ++i) {
      time.advance(10);
      network.now = time.value;
      runtimeA.iterate();
      runtimeB.iterate();
      runtimeC.iterate();
    }
  }
};

TEST_F(SupLanAdapter, FansOutStateExtendedStateAndActionToAuthorizedPeers) {
  AdapterFanoutPair pair;
  ASSERT_TRUE(pair.configured);
  ASSERT_TRUE(pair.protocolA.verifyConfig());

  ASSERT_TRUE(pair.runtimeB.requestRead(pair.peerB, pair.resource));
  pair.runtimeB.iterate();
  pair.pump(24);
  ASSERT_EQ(pair.runtimeA.poolDiagnostics().interests.used, 1U);
  ASSERT_TRUE(pair.runtimeC.requestRead(pair.peerC, pair.resource));
  pair.runtimeC.iterate();
  pair.pump(24);
  ASSERT_EQ(pair.runtimeA.poolDiagnostics().interests.used, 2U);

  int8_t rawValue[SUPLA_CHANNELVALUE_SIZE] = {};
  rawValue[0] = 1;
  const uint32_t txBeforeState =
      pair.runtimeA.diagnostics().stateNotificationTx;
  const uint32_t bStateBefore = pair.appB.stateCalls;
  const uint32_t cStateBefore = pair.appC.stateCalls;
  pair.protocolA.sendChannelValueChanged(
      static_cast<uint8_t>(pair.relay.getChannelNumber()), rawValue, 0, 60);
  pair.pump(8);
  EXPECT_EQ(pair.runtimeA.diagnostics().stateNotificationTx,
            txBeforeState + 2);
  EXPECT_EQ(pair.appB.stateCalls, bStateBefore + 1);
  EXPECT_EQ(pair.appC.stateCalls, cStateBefore + 1);

  TSuplaChannelExtendedValue extended = {};
  extended.size = 1;
  extended.value[0] = 0x2A;
  const uint32_t bStateBeforeExtended = pair.appB.stateCalls;
  const uint32_t cStateBeforeExtended = pair.appC.stateCalls;
  pair.protocolA.sendExtendedChannelValueChanged(
      static_cast<uint8_t>(pair.relay.getChannelNumber()), &extended);
  pair.pump(8);
  EXPECT_EQ(pair.appB.stateCalls, bStateBeforeExtended + 1);
  EXPECT_EQ(pair.appC.stateCalls, cStateBeforeExtended + 1);

  pair.protocolA.sendActionTrigger(
      static_cast<uint8_t>(pair.relay.getChannelNumber()), 0x1234);
  pair.pump(8);
  EXPECT_EQ(pair.appB.actionCalls, 1U);
  EXPECT_EQ(pair.appC.actionCalls, 1U);
}

TEST_F(SupLanAdapter, DisconnectInvalidatesSessionsButPreservesReadInterest) {
  AdapterFanoutPair pair;
  ASSERT_TRUE(pair.configured);
  ASSERT_TRUE(pair.runtimeB.requestRead(pair.peerB, pair.resource));
  pair.runtimeB.iterate();
  pair.pump(24);
  ASSERT_EQ(pair.runtimeA.poolDiagnostics().sessions.used, 1U);
  ASSERT_EQ(pair.runtimeA.poolDiagnostics().interests.used, 1U);
  const auto before = pair.runtimeA.poolDiagnostics();

  FakeTransportLifecycle transport;
  transport.networkUp = true;
  transport.openState = true;
  transport.openAllowed = true;
  pair.protocolA.attachTransportLifecycle(&transport);
  pair.protocolA.disconnect();
  EXPECT_EQ(transport.closeCalls, 1U);
  EXPECT_FALSE(pair.protocolA.isRegisteredAndReady());
  const auto after = pair.runtimeA.poolDiagnostics();
  EXPECT_EQ(after.sessions.used, 0U);
  EXPECT_EQ(after.pending.used, 0U);
  EXPECT_EQ(after.interests.used, before.interests.used);
  EXPECT_EQ(after.peers.used, before.peers.used);
  EXPECT_EQ(after.aclEntries.used, before.aclEntries.used);
  EXPECT_EQ(pair.peersA.get(pair.peerAForB)->endpointState,
            Supla::SupLan::kPeerEndpointNone);

  EXPECT_TRUE(pair.protocolA.iterate(pair.network.now));
  const uint32_t statesBefore = pair.appB.stateCalls;
  ASSERT_TRUE(pair.runtimeB.requestRead(pair.peerB, pair.resource));
  pair.runtimeB.iterate();
  pair.pump(100);
  EXPECT_GT(pair.appB.stateCalls, statesBefore);
  EXPECT_EQ(pair.runtimeA.poolDiagnostics().sessions.used, 1U);
}

TEST_F(SupLanAdapter, DispatchesControlToInitializedSuplaRelay) {
  AdapterFanoutPair pair;
  ASSERT_TRUE(pair.configured);
  auto &relay = pair.relay;
  auto &protocol = pair.protocolA;
  const auto &resource = pair.resource;
  uint8_t payload[17] = {};
  payload[0] = 1;
  payload[4] = Supla::SupLan::kChannelNumberUnresolved;
  payload[9] = 1;

  ASSERT_FALSE(relay.isOn());
  EXPECT_EQ(protocol.dispatchControl(
                resource, Supla::SupLan::kSuplaCallChannelSetValue, payload,
                sizeof(payload)),
            SUPLA_RESULTCODE_TRUE);
  EXPECT_TRUE(relay.isOn());
}

TEST_F(SupLanAdapter, TransportLifecycleIsIndependentAndRestartable) {
  SimpleTime time;
  Supla::SupLan::OpenSslCryptoPort crypto;
  ScopedCryptoTestState rng(3);
  FanoutNetwork network;
  const Endpoint endpoint = {0x0100007F, 2016};
  FanoutDatagramPort datagrams(&network, endpoint);
  Supla::SupLan::PeerTable peers;
  FakeTransportLifecycle transport;
  Supla::Protocol::SupLan protocol(nullptr, &peers);
  Supla::SupLan::Runtime runtime(
      &crypto, &datagrams, &protocol, &peers,
      {Supla::SupLan::kNodeIdDevice, 1001},
      Supla::SupLan::kMinimumSuplaProtoVersion);
  Supla::Device::ServerAssociations associations(&peers, &runtime);
  protocol.attachServerAssociations(&associations);
  protocol.attachRuntime(&runtime);
  protocol.attachTransportLifecycle(&transport);

  ASSERT_TRUE(protocol.verifyConfig());
  EXPECT_TRUE(protocol.isEnabled());
  EXPECT_FALSE(protocol.isRegisteredAndReady());
  EXPECT_FALSE(protocol.protectsNetworkFromPeerRestart());
  EXPECT_FALSE(protocol.iterate(0));
  EXPECT_EQ(transport.openCalls, 0U);

  transport.networkUp = true;
  EXPECT_FALSE(protocol.iterate(10));
  EXPECT_EQ(transport.openCalls, 1U);
  EXPECT_FALSE(protocol.isNetworkRestartRequested());
  EXPECT_FALSE(protocol.iterate(500));
  EXPECT_EQ(transport.openCalls, 1U);

  transport.openAllowed = true;
  EXPECT_TRUE(protocol.iterate(1010));
  EXPECT_EQ(transport.openCalls, 2U);
  EXPECT_TRUE(protocol.isRegisteredAndReady());
  EXPECT_TRUE(protocol.protectsNetworkFromPeerRestart());

  transport.networkUp = false;
  EXPECT_FALSE(protocol.iterate(1020));
  EXPECT_EQ(transport.closeCalls, 1U);
  EXPECT_FALSE(protocol.isRegisteredAndReady());
  EXPECT_FALSE(protocol.protectsNetworkFromPeerRestart());

  transport.networkUp = true;
  EXPECT_TRUE(protocol.iterate(1030));
  EXPECT_EQ(transport.openCalls, 3U);
  protocol.disconnect();
  EXPECT_EQ(transport.closeCalls, 2U);
  EXPECT_FALSE(protocol.isRegisteredAndReady());
  EXPECT_FALSE(protocol.protectsNetworkFromPeerRestart());
}

TEST_F(SupLanAdapter, LocalChannelUpdateFansOutToBothProtocolLayers) {
  testing::NiceMock<ProtocolLayerMock> srpc;
  testing::NiceMock<ProtocolLayerMock> suplanPeer;
  Supla::Control::VirtualRelay relay;
  relay.setDefaultStateOff();
  relay.onInit();
  relay.turnOn();

  EXPECT_CALL(srpc, sendChannelValueChanged(
                       0, testing::_, testing::_, testing::_)).Times(1);
  EXPECT_CALL(suplanPeer, sendChannelValueChanged(
                              0, testing::_, testing::_, testing::_)).Times(1);
  relay.getChannel()->sendUpdate();
}

}  // namespace

TEST_F(SupLanAdapter, NativeActionUsesFunctionGuardAndRealSourceRelay) {
  AdapterFanoutPair pair;
  ASSERT_TRUE(pair.configured);
  auto &relay = pair.relay;
  auto &protocol = pair.protocolA;
  const auto &resource = pair.resource;
  EXPECT_EQ(protocol.dispatchControlAction(resource, ACTION_TOGGLE,
                                           nullptr, 0), 33);
  EXPECT_FALSE(relay.isOn());
  relay.setDefaultFunction(SUPLA_CHANNELFNC_POWERSWITCH);
  EXPECT_EQ(protocol.dispatchControlAction(resource, ACTION_TOGGLE,
                                           nullptr, 0), 3);
  EXPECT_TRUE(relay.isOn());
  EXPECT_EQ(protocol.dispatchControlAction(resource, ACTION_TOGGLE,
                                           nullptr, 0), 3);
  EXPECT_FALSE(relay.isOn());
  uint8_t malformed = 1;
  EXPECT_EQ(protocol.dispatchControlAction(resource, ACTION_TOGGLE,
                                           &malformed, 1), 35);
  EXPECT_EQ(protocol.dispatchControlAction(resource, ACTION_OPEN,
                                           nullptr, 0), 33);
  const ResourceId foreign = {Supla::SupLan::kResourceTypeChannel, 50002};
  EXPECT_EQ(protocol.dispatchControlAction(foreign, ACTION_TOGGLE,
      nullptr, 0), SUPLA_RESULTCODE_CHANNELNOTFOUND);
  EXPECT_FALSE(relay.isOn());
}

TEST_F(SupLanAdapter,
     D2dValidityReadAndMetadataPublicationAgreeWithoutValueChange) {
  AdapterFanoutPair pair;
  ASSERT_TRUE(pair.configured);
  pair.relay.getChannel()->setValidityTimeSec(999);
  ASSERT_TRUE(pair.runtimeB.requestRead(pair.peerB, pair.resource));
  pair.runtimeB.iterate();  // Deliver the fixture multicast to Source first.
  pair.pump(40);
  auto snapshot = [&pair]() {
    TDS_SuplaDeviceChannel_E state = {};
    EXPECT_EQ(pair.appB.lastState.size(), sizeof(state));
    if (pair.appB.lastState.size() == sizeof(state)) {
      memcpy(&state, pair.appB.lastState.data(), sizeof(state));
    }
    return state;
  };
  EXPECT_EQ(snapshot().ValueValidityTimeSec, 180U);
  const auto count = pair.appB.stateCalls;
  pair.relay.getChannel()->setSupLanValidityTimeSec(30);
  pair.pump(10);
  EXPECT_EQ(pair.appB.stateCalls, count + 1);
  EXPECT_EQ(snapshot().ValueValidityTimeSec, 30U);
  EXPECT_EQ(pair.relay.getChannel()->getValidityTimeSec(), 999U);
  pair.relay.getChannel()->setSupLanValidityTimeSec(30);
  pair.pump(10);
  EXPECT_EQ(pair.appB.stateCalls, count + 1);
  ASSERT_TRUE(pair.runtimeB.requestRead(pair.peerB, pair.resource));
  pair.pump(40);
  EXPECT_EQ(snapshot().ValueValidityTimeSec, 30U);
  pair.relay.getChannel()->setStateOffline();
  pair.relay.getChannel()->sendUpdate();
  pair.pump(10);
  EXPECT_EQ(snapshot().Offline, SUPLA_CHANNEL_OFFLINE_FLAG_OFFLINE);
  EXPECT_EQ(snapshot().ValueValidityTimeSec, 30U);
}

TEST_F(SupLanAdapter, D2dOnlyMetadataDoesNotDirtyOrdinaryProtocolValue) {
  testing::NiceMock<ProtocolLayerMock> srpc;
  Supla::Control::VirtualRelay relay;
  relay.getChannel()->sendUpdate();  // Drain initialization value, if any.
  EXPECT_CALL(srpc, sendChannelValueChanged(
      testing::_, testing::_, testing::_, testing::_)).Times(0);
  relay.getChannel()->setSupLanValidityTimeSec(30);
  relay.getChannel()->sendUpdate();
  relay.getChannel()->setSupLanValidityTimeSec(0);
  relay.getChannel()->sendUpdate();
  EXPECT_FALSE(relay.getChannel()->isSleepingEnabled());
}

extern "C" unsigned int supla_test_log_calls();
extern "C" const char *supla_test_get_last_log();

TEST_F(SupLanAdapter, HealthyReadTraceIsOptionalButFailuresRemainVisible) {
  AdapterFanoutPair pair;
  using E = Supla::SupLan::DiagnosticEvent;
  const int oldLevel = supla_log_get_level();
  supla_log_set_level(LOG_DEBUG);
  const auto calls = supla_test_log_calls();
  for (const auto event : {E::ReadAccepted, E::ReadQueued, E::ReadTransmit,
                           E::AckWithoutState, E::AckWithState,
                           E::ReadReceive, E::StateTransmit})
    pair.protocolA.diagnostic(event, 0, pair.resource, 1);
  EXPECT_EQ(supla_test_log_calls(),
            calls + (SUPLAN_READ_TRACE_ENABLED ? 7 : 0));
  pair.protocolA.diagnostic(E::ReadRetry, 0, pair.resource, (2U << 1) | 1U);
  EXPECT_NE(std::string(supla_test_get_last_log()).find(
      "READ retry attempt=2 result=SENT"), std::string::npos);
  supla_log_set_level(LOG_INFO);
  for (const auto event : {E::ReadTransmit, E::ReadRetry,
                           E::ReadAckTimeout, E::ReadStateTimeout}) {
    pair.network.now += 5000;
    const auto before = supla_test_log_calls();
    pair.protocolA.diagnostic(event, 0, pair.resource, 0);
    EXPECT_EQ(supla_test_log_calls(), before + 1);
    pair.protocolA.diagnostic(event, 0, pair.resource, 0);
    EXPECT_EQ(supla_test_log_calls(), before + 1);
  }
  EXPECT_NE(std::string(supla_test_get_last_log()).find(
      "READ timeout phase=STATE"), std::string::npos);
  supla_log_set_level(oldLevel);
}

TEST_F(SupLanAdapter, DiagnosticRejectFloodIsRateLimitedAndNeverSends) {
  AdapterFanoutPair pair;
  ASSERT_TRUE(pair.configured);
  const auto calls = supla_test_log_calls();
  const auto packets = pair.network.count;
  for (int i = 0; i < 1000; ++i) {
    pair.protocolA.diagnostic(Supla::SupLan::DiagnosticEvent::RejectPacket,
                             0, pair.resource, 0);
  }
  EXPECT_EQ(supla_test_log_calls(), calls + 1);
  EXPECT_EQ(pair.network.count, packets);
  pair.network.now += 5000;
  pair.protocolA.diagnostic(Supla::SupLan::DiagnosticEvent::RejectPacket,
                           0, pair.resource, 0);
  EXPECT_EQ(supla_test_log_calls(), calls + 2);
  EXPECT_EQ(pair.network.count, packets);
  const int oldLevel = supla_log_get_level();
  supla_log_set_level(LOG_INFO);
  pair.network.now += 5000;
  for (int i = 0; i < 1000; ++i)
    pair.protocolA.diagnostic(Supla::SupLan::DiagnosticEvent::RejectPacket,
                             0, pair.resource, 0);
  EXPECT_EQ(supla_test_log_calls(), calls + 2);
  // Disabled DEBUG must not consume the first WARNING opportunity.
  pair.protocolA.diagnostic(Supla::SupLan::DiagnosticEvent::RecoveryFailed,
                           0, pair.resource, 0);
  EXPECT_EQ(supla_test_log_calls(), calls + 3);
  supla_log_set_level(oldLevel);
}

TEST_F(SupLanAdapter, CapacityDetailsAreRateLimitedWithoutInventingContext) {
  AdapterFanoutPair pair;
  using C = Supla::SupLan::CapacityDiagnostic;
  const int oldLevel = supla_log_get_level();
  supla_log_set_level(LOG_INFO);
  C event = {C::Pool::Locates, C::Operation::Locate, C::Outcome::Rejected,
             2, 2, 0xff, {}};
  C deferred = event;
  deferred.outcome = C::Outcome::Deferred;
  const auto packets = pair.network.count;
  const auto calls = supla_test_log_calls();
  // Backpressure is DEBUG and must not spend the WARNING window.
  for (int i = 0; i < 10; ++i) pair.protocolA.capacityLimited(deferred);
  EXPECT_EQ(supla_test_log_calls(), calls);
  pair.protocolA.capacityLimited(event);
  EXPECT_EQ(supla_test_log_calls(), calls + 1);
  const std::string log = supla_test_get_last_log();
  EXPECT_NE(log.find("pool=locates used=2 limit=2"), std::string::npos);
  EXPECT_NE(log.find("outcome=rejected"), std::string::npos);
  EXPECT_NE(log.find("suppressed=0"), std::string::npos);
  EXPECT_EQ(log.find("peer="), std::string::npos);
  EXPECT_EQ(log.find("ChannelId="), std::string::npos);
  for (int i = 0; i < 10; ++i) pair.protocolA.capacityLimited(event);
  pair.network.now += 4999;
  pair.protocolA.capacityLimited(event);
  EXPECT_EQ(supla_test_log_calls(), calls + 1);
  ++pair.network.now;
  pair.protocolA.capacityLimited(event);
  EXPECT_EQ(supla_test_log_calls(), calls + 2);
  EXPECT_NE(std::string(supla_test_get_last_log()).find("suppressed=11"),
            std::string::npos);
  supla_log_set_level(LOG_DEBUG);
  pair.network.now += 5000;
  pair.protocolA.capacityLimited(deferred);
  EXPECT_EQ(supla_test_log_calls(), calls + 3);
  EXPECT_NE(std::string(supla_test_get_last_log()).find("outcome=deferred"),
            std::string::npos);
  EXPECT_EQ(pair.network.count, packets);
  supla_log_set_level(oldLevel);
}

TEST_F(SupLanAdapter, RecoveryReportIsAggregatedAndCompletesOnce) {
  AdapterFanoutPair pair;
  const int oldLevel = supla_log_get_level();
  supla_log_set_level(LOG_INFO);
  ASSERT_TRUE(pair.configured);
  ASSERT_TRUE(pair.protocolA.verifyConfig());
  // Exercise recovery with retained authorization while SRPC is disconnected.
  pair.identity.disconnected();
  ASSERT_TRUE(pair.runtimeB.requestRead(pair.peerB, pair.resource));
  pair.runtimeB.iterate();
  pair.pump(24);
  ASSERT_TRUE(pair.runtimeA.hasSession(pair.peerAForB));
  ASSERT_TRUE(pair.runtimeA.forgetSession(pair.peerAForB));
  pair.network.count = 0;
  const uint32_t start = pair.network.now;
  const uint8_t value[8] = {};
  ASSERT_TRUE(pair.runtimeA.publishState(pair.peerAForB, pair.resource,
      Supla::SupLan::kSuplaCallDeviceChannelValueChangedC,
      value, sizeof(value)));
  const auto calls = supla_test_log_calls();
  pair.protocolA.iterate(start);
  EXPECT_EQ(supla_test_log_calls(), calls + 1);
  EXPECT_NE(std::string(supla_test_get_last_log()).find("recovery progress"),
            std::string::npos);
  for (uint32_t now : {1000, 2000, 4999}) {
    pair.network.now = start + now;
    pair.protocolA.iterate(start + now);
    EXPECT_EQ(supla_test_log_calls(), calls + 1);
  }
  pair.network.now = start + 5000;
  pair.protocolA.iterate(start + 5000);
  EXPECT_EQ(supla_test_log_calls(), calls + 2);
  EXPECT_NE(std::string(supla_test_get_last_log()).find("recovery cycle ended"),
            std::string::npos);
  pair.network.now = start + 10000;
  pair.protocolA.iterate(start + 10000);
#if SUPLAN_READ_PROFILING_ENABLED
  EXPECT_EQ(supla_test_log_calls(), calls + 9);  // Seven aggregate lines.
  EXPECT_NE(std::string(supla_test_get_last_log()).find("SupLAN perf state_ms"),
            std::string::npos);
  pair.protocolA.iterate(start + 10000);
  EXPECT_EQ(supla_test_log_calls(), calls + 9);  // No same-time repeat.
#else
  EXPECT_EQ(supla_test_log_calls(), calls + 2);
#endif
  supla_log_set_level(oldLevel);
}
