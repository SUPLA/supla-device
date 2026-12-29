// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later
#include <SuplaDevice.h>
#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <network_client_mock.h>
#include <simple_time.h>
#include <srpc_mock.h>
#include <supla/channels/server_stream.h>
#include <supla/channels/server_stream_backend.h>
#include <supla/channels/channel.h>
#include <supla/protocol/supla_srpc.h>
#include <supla/device/register_device.h>
#include <supla/events.h>
#include <supla/element.h>
#include <supla/storage/key_value.h>
#include <supla/suplan/bootstrap.h>
#include <supla/suplan/owned_stack.h>
#include <suplan_bootstrap_port.h>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <utility>
#include <vector>
#include "suplan_crypto_openssl.h"

namespace {
using namespace Supla;  // NOLINT(build/namespaces)
using ::testing::_;
using ::testing::Return;
class StreamConfig : public KeyValue {
 public:
  bool init() override { return true; }
  bool commit() override { return !failCommit; }
  bool failCommit = false;
};
class StreamDevice : public SuplaDeviceClass {
 public:
  void use(Protocol::SuplaSrpc *protocol) { srpcLayer = protocol; }
};
class StreamSrpc : public Protocol::SuplaSrpc {
 public:
  explicit StreamSrpc(SuplaDeviceClass *device)
      : SuplaSrpc(device, SUPLA_SUPLAN_MIN_PROTO_VERSION) {
    setServerPort(2016);  // This fixture injects an established TLS session.
  }
  void connected(void *handle) { srpc = handle; registered = 1; }
  void lost() { deinitializeSrpc(); registered = 0; }
  ~StreamSrpc() override { srpc = nullptr; }
};
using Stack = Device::OwnedSupLanStack<SupLan::OpenSslCryptoPort, BootstrapUdp>;
namespace Direct = Supla::ServerStream;
class ServerStream : public testing::Test {
 protected:
  ServerStream() : protocol(&device) {
    Channel::resetToDefaults();
    RegisterDevice::resetToDefaults();
    local.reset(new Channel(0));
    device.use(&protocol);
    client = new testing::NiceMock<NetworkClientMock>;
    ON_CALL(*client, connected()).WillByDefault(Return(1));
    ON_CALL(*client, isSecure()).WillByDefault(Return(true));
    protocol.setNetworkClient(client);
    protocol.connected(&transport);
    stack.reset(new Stack(&device, SUPLA_SUPLAN_MIN_PROTO_VERSION));
    EXPECT_TRUE(stack->initialize());
    for (auto layer = Protocol::ProtocolLayer::first(); layer;
         layer = layer->next()) {
      if (layer->getSdc() == &device && layer->isSupLan())
        lan = static_cast<Protocol::SupLan *>(layer);
    }
    EXPECT_NE(lan, nullptr);
    if (lan) lan->onInit();
    bootstrap();
    ON_CALL(wire, ensureResourceAccess(&transport, _))
        .WillByDefault([&](void *, TDS_SuplaEnsureResourceAccess *request) {
          requests.push_back(*request);
          return 1;
        });
  }
  ~ServerStream() override {
    Direct::onUpdate(nullptr);
    Direct::unsubscribe(1001);
    stack.reset();
    device.use(nullptr);
  }
  void bootstrap() {
    auto &identity = protocol.serverIdentity();
    identity.load(&storage);
    ASSERT_TRUE(identity.registrationStarted());
    identity.registrationSucceeded();
    TSD_SuplaDeviceIdentities ids = {};
    ids.DeviceId = 202;
    ids.ChannelCount = 1;
    ids.ChannelId[0] = 601;
    ASSERT_EQ(identity.accept(ids).Result, SUPLA_SUPLAN_RESULT_OK);
    identity.syncDone();
  }
  Device::RemoteResourceManager *manager() { return lan->remoteResources(); }
  void tick(uint32_t ms = 0) {
    if (ms) time.advance(ms);
    ChannelHandle::iterateAll();
    manager()->iterate(time.value);
    Direct::detail::dispatch();
  }
  void dispatch(int call, void *data, void *connection = nullptr,
                uint8_t version = SUPLA_SUPLAN_MIN_PROTO_VERSION) {
    if (!connection) connection = &transport;
    EXPECT_CALL(wire, srpc_getdata(connection, _, 0))
        .WillOnce([&](void *, TsrpcReceivedData *rd, unsigned int) {
          *rd = {};
          rd->call_id = call;
          if (call == SUPLA_SD_CALL_REMOTE_CHANNEL_STATE)
            rd->data.sd_remote_channel_state =
                static_cast<TSD_SuplaRemoteChannelState *>(data);
          else
            rd->data.sd_ensure_suplan_resource_access_result =
                static_cast<TSD_SuplaEnsureResourceAccessResult *>(data);
          return SUPLA_RESULT_TRUE;
        });
    Supla::messageReceived(connection, 19, 0, &protocol, version);
  }
  void reply(uint8_t status = SUPLA_SUPLAN_ACCESS_STATUS_GRANTED) {
    ASSERT_FALSE(requests.empty());
    TSD_SuplaEnsureResourceAccessResult result = {};
    result.Result = SUPLA_SUPLAN_RESULT_OK;
    result.AccessStatus = status;
    result.DeliveryMode = requests.back().DeliveryMode;
    dispatch(SUPLA_SD_CALL_ENSURE_SUPLAN_RESOURCE_ACCESS_RESULT, &result);
  }
  TSD_SuplaRemoteChannelState snapshot(int id = 1001, double value = 21) {
    TSD_SuplaRemoteChannelState state = {};
    state.ChannelId = id;
    state.Channel.Number = 0xff;
    state.Channel.Type = SUPLA_CHANNELTYPE_THERMOMETER;
    state.Channel.Default = SUPLA_CHANNELFNC_THERMOMETER;
    state.Channel.ValueValidityTimeSec = 1;
    memcpy(state.Channel.value, &value, sizeof(value));
    return state;
  }
  void publish(TSD_SuplaRemoteChannelState state) {
    dispatch(SUPLA_SD_CALL_REMOTE_CHANNEL_STATE, &state);
  }
  SimpleTime time;
  StreamConfig storage;
  testing::NiceMock<SrpcMock> wire;
  StreamDevice device;
  StreamSrpc protocol;
  int transport = 0;
  testing::NiceMock<NetworkClientMock> *client;
  std::unique_ptr<Channel> local;
  std::unique_ptr<Stack> stack;
  Protocol::SupLan *lan = nullptr;
  std::vector<TDS_SuplaEnsureResourceAccess> requests;
};
TEST_F(ServerStream, DirectDemandRetriesAfterStreamAllocationFailures) {
  // Start close to the byte-sized retry clock wrap.
  time.advance(65000);
  tick();
  Device::failSupLanAllocationAfter(0);
  EXPECT_TRUE(Direct::subscribe(1001));
  Device::failSupLanAllocationAfter(-1);
  tick(1000);
  EXPECT_EQ(protocol.serverStreamAllocatedBytes(), 0U);
  EXPECT_EQ(Direct::accessStatus(1001), ChannelAccessStatus::RESOURCE_LIMIT);
  EXPECT_TRUE(requests.empty());

  // Allow the backend, then fail its slot table.
  Device::failSupLanAllocationAfter(1);
  tick(300);
  Device::failSupLanAllocationAfter(-1);
  EXPECT_GT(protocol.serverStreamAllocatedBytes(), 0U);
  tick(1000);
  EXPECT_TRUE(requests.empty());

  // Allow the table, then fail the first resource.
  Device::failSupLanAllocationAfter(1);
  tick(300);
  Device::failSupLanAllocationAfter(-1);
  tick(1000);
  EXPECT_TRUE(requests.empty());
  tick(300);
  ASSERT_EQ(requests.size(), 1U);
  reply();
  publish(snapshot());
  EXPECT_EQ(Direct::accessStatus(1001), ChannelAccessStatus::AUTHORIZED);
  EXPECT_DOUBLE_EQ(Direct::state(1001).temperature(), 21);
}

TEST_F(ServerStream, HandleRetriesIntentAllocationOnSharedStream) {
  ASSERT_TRUE(Direct::subscribe(1001));
  tick();
  reply();
  publish(snapshot());
  const auto directBytes = protocol.serverStreamAllocatedBytes();

  // Fail the intent table first, then the consumer inside a fresh table.
  for (int budget : {0, 1}) {
    ServerRemoteChannel handle(1001);
    Device::failSupLanAllocationAfter(budget);
    tick();
    Device::failSupLanAllocationAfter(-1);
    EXPECT_EQ(manager()->consumerCount(), 0);
    EXPECT_EQ(protocol.serverStreamAllocatedBytes(), directBytes);
    EXPECT_DOUBLE_EQ(Direct::state(1001).temperature(), 21);

    // Another handle must respect the same cooldown even on a cache hit.
    ServerRemoteChannel other(1001);
    tick(1000);
    EXPECT_EQ(manager()->consumerCount(), 0);
    tick(300);
    tick();  // Handles observe the new admission generation on the next pass.
    EXPECT_EQ(manager()->consumerCount(), 2);
    EXPECT_DOUBLE_EQ(handle.state().temperature(), 21);
    EXPECT_DOUBLE_EQ(other.state().temperature(), 21);
    EXPECT_EQ(requests.size(), 1U);
  }
  EXPECT_EQ(protocol.serverStreamAllocatedBytes(), directBytes);
}

TEST_F(ServerStream, DirectSubscriptionObservesExistingSnapshotOnce) {
  ServerRemoteChannel handle(1001);
  tick();
  reply();
  publish(snapshot());
  static int updates;
  updates = 0;
  Direct::onUpdate([](uint32_t id) {
    EXPECT_DOUBLE_EQ(Direct::state(id).temperature(), 21);
    ++updates;
  });
  ASSERT_TRUE(Direct::subscribe(1001));
  EXPECT_EQ(updates, 0);
  tick();
  EXPECT_EQ(updates, 1);
  ASSERT_TRUE(Direct::subscribe(1001));
  tick();
  EXPECT_EQ(updates, 1);
  EXPECT_EQ(requests.size(), 1U);
}

TEST_F(ServerStream, DirectDemandSurvivesDisconnectWithoutConsumer) {
  protocol.lost();
  EXPECT_FALSE(Direct::subscribe(0));
  EXPECT_FALSE(Direct::subscribe(UINT32_MAX));
  ASSERT_TRUE(Direct::subscribe(1001));
  ASSERT_TRUE(Direct::subscribe(1001));
  EXPECT_TRUE(Direct::isSubscribed(1001));
  EXPECT_EQ(Direct::accessStatus(1001),
            ChannelAccessStatus::IDENTITY_UNRESOLVED);
  tick();
  EXPECT_TRUE(requests.empty());
  EXPECT_FALSE(Direct::state(1001).available());
  protocol.connected(&transport);
  bootstrap();
  manager()->serverReconnected();
  tick();
  ASSERT_EQ(requests.size(), 1U);
  EXPECT_EQ(requests[0].Flags, SUPLA_SUPLAN_ENSURE_ACCESS_FLAG_ALLOW_APPROVAL);
  EXPECT_EQ(manager()->consumerCount(), 0);
  EXPECT_EQ(manager()->resourceCount(), 1);
  static int updates;
  updates = 0;
  Direct::onUpdate([](uint32_t id) {
    EXPECT_EQ(id, 1001U);
    ++updates;
  });
  publish(snapshot());
  tick();
  EXPECT_EQ(updates, 0);
  reply();
  tick();
  EXPECT_EQ(updates, 1);
  EXPECT_EQ(Direct::accessStatus(1001), ChannelAccessStatus::AUTHORIZED);
  EXPECT_DOUBLE_EQ(Direct::state(1001).temperature(), 21);
  publish(snapshot(1001, 23));
  publish(snapshot(1001, 24));
  tick();
  EXPECT_EQ(updates, 2);
  EXPECT_DOUBLE_EQ(Direct::state(1001).temperature(), 24);
  auto offline = snapshot();
  offline.Channel.Offline = 1;
  publish(offline);
  tick();
  EXPECT_EQ(updates, 3);
  EXPECT_FALSE(Direct::state(1001).available());
  publish(snapshot());
  tick();
  EXPECT_EQ(updates, 4);
  protocol.lost();
  tick();
  EXPECT_EQ(updates, 5);
  EXPECT_FALSE(Direct::state(1001).available());
  protocol.connected(&transport);
  bootstrap();
  manager()->serverReconnected();
  tick(1000);
  ASSERT_EQ(requests.size(), 2U);
  reply();
  Direct::onUpdate([](uint32_t id) {
    EXPECT_DOUBLE_EQ(Direct::state(id).temperature(), 25);
    Direct::unsubscribe(id);
  });
  publish(snapshot(1001, 25));
  tick();
  EXPECT_FALSE(Direct::isSubscribed(1001));
  EXPECT_EQ(manager()->resourceCount(), 0);
  publish(snapshot());
  EXPECT_FALSE(Direct::state(1001).available());
}

TEST_F(ServerStream, DirectAndHandleReleaseIndependently) {
  ASSERT_TRUE(Direct::subscribe(1001));
  tick();
  const auto directBytes = protocol.serverStreamAllocatedBytes();
  {
    ServerRemoteChannel handle(1001);
    tick();
    ASSERT_EQ(requests.size(), 1U);
    reply();
    publish(snapshot());
    Direct::unsubscribe(1001);
    EXPECT_FALSE(Direct::state(1001).available());
    EXPECT_DOUBLE_EQ(handle.state().temperature(), 21);
    ASSERT_TRUE(Direct::subscribe(1001));
    EXPECT_GT(protocol.serverStreamAllocatedBytes(), directBytes);
  }
  EXPECT_EQ(protocol.serverStreamAllocatedBytes(), directBytes);
  EXPECT_EQ(manager()->consumerCount(), 0);
  EXPECT_DOUBLE_EQ(Direct::state(1001).temperature(), 21);
  EXPECT_EQ(requests.size(), 1U);
  auto borrowed = Direct::state(1001);
  manager()->invalidateServerScope();
  EXPECT_FALSE(borrowed.available());
  EXPECT_EQ(manager()->resourceCount(), 0);
  tick();
  EXPECT_EQ(requests.size(), 2U);
}

TEST_F(ServerStream, ExplicitReadOnlySharedSnapshotWithoutUdpOrPeer) {
  EXPECT_EQ(protocol.serverStreamAllocatedBytes(), 0U);
  ServerRemoteChannel a(1001), b(1001);
  tick();
  ASSERT_EQ(requests.size(), 1U);
  EXPECT_EQ(requests[0].DeliveryMode, SUPLA_RESOURCE_DELIVERY_SERVER_STREAM);
  EXPECT_EQ(requests[0].Permissions, SUPLA_SUPLAN_PERMISSION_READ);
  EXPECT_EQ(requests[0].Flags, SUPLA_SUPLAN_ENSURE_ACCESS_FLAG_ALLOW_APPROVAL);
  EXPECT_FALSE(a.hasReadPermission());
  reply();
  // STREAM activates effective READ only after the first authenticated state.
  EXPECT_EQ(a.accessStatus(), ChannelAccessStatus::PROVISIONING);
  EXPECT_FALSE(a.state().available());
  publish(snapshot());
  EXPECT_TRUE(a.hasReadPermission());
  EXPECT_DOUBLE_EQ(a.state().temperature(), 21);
  EXPECT_DOUBLE_EQ(b.state().temperature(), 21);
  EXPECT_EQ(manager()->resourceCount(), 1);
  EXPECT_EQ(manager()->consumerCount(), 2);
  EXPECT_FALSE(a.hasControlPermission());
  EXPECT_FALSE(a.hasActionTriggerPermission());
  uint8_t value[8] = {};
  EXPECT_FALSE(a.setValue(value));
  EXPECT_FALSE(a.executeAction(ACTION_TOGGLE));
  EXPECT_FALSE(a.configure(1001, CONTROL));
  tick(60000);
  EXPECT_TRUE(a.state().available());  // Server, not Device, expires the value.
  EXPECT_EQ(requests.size(), 1U);
  auto offline = snapshot();
  offline.Channel.Offline = 1;
  publish(offline);
  EXPECT_FALSE(a.state().available());
  EXPECT_EQ(a.accessStatus(), ChannelAccessStatus::AUTHORIZED);
  publish(snapshot(1001, 23));
  EXPECT_DOUBLE_EQ(a.state().temperature(), 23);
}
TEST_F(ServerStream, NonTlsTransportCannotSendStreamEnsure) {
  ServerRemoteChannel channel(1001);
  ChannelHandle::iterateAll();
  ASSERT_EQ(manager()->consumerCount(), 1);
  ON_CALL(*client, isSecure()).WillByDefault(Return(false));
  tick();
  EXPECT_TRUE(requests.empty());
  EXPECT_FALSE(channel.hasReadPermission());
  EXPECT_FALSE(channel.state().available());
  ON_CALL(*client, isSecure()).WillByDefault(Return(true));
  tick(1000);  // Existing failed-ENSURE backoff, no immediate retry loop.
  EXPECT_EQ(requests.size(), 1u);
}
TEST_F(ServerStream, SnapshotBeforeResultIsHiddenAndPendingActivatesByPush) {
  ServerRemoteChannel a(1001);
  tick();
  publish(snapshot());
  EXPECT_FALSE(a.hasReadPermission());
  EXPECT_FALSE(a.state().available());
  reply(SUPLA_SUPLAN_ACCESS_STATUS_PENDING_APPROVAL);
  EXPECT_EQ(a.accessStatus(), ChannelAccessStatus::PENDING_APPROVAL);
  EXPECT_FALSE(a.state().available());
  publish(snapshot(1001, 22));
  EXPECT_TRUE(a.hasReadPermission());
  EXPECT_DOUBLE_EQ(a.state().temperature(), 22);
  EXPECT_EQ(requests.size(), 1U);
}
TEST_F(ServerStream, InitialSnapshotAdjacentToGrantedResult) {
  ServerRemoteChannel a(1001);
  tick();
  publish(snapshot());
  reply();
  EXPECT_DOUBLE_EQ(a.state().temperature(), 21);
}
TEST_F(ServerStream, RejectedUnsolicitedAndMalformedCannotExposeState) {
  publish(snapshot());
  EXPECT_EQ(protocol.serverStreamAllocatedBytes(), 0U);
  ServerRemoteChannel a(1001);
  tick();
  reply(SUPLA_SUPLAN_ACCESS_STATUS_REJECTED);
  publish(snapshot());
  EXPECT_FALSE(a.hasReadPermission());
  EXPECT_EQ(a.accessStatus(), ChannelAccessStatus::REJECTED);
  EXPECT_FALSE(protocol.onRemoteChannelState(nullptr));
  a.configure(1002, READ);
  tick();
  reply();
  publish(snapshot());  // Old ChannelId.
  auto malformed = snapshot(1002);
  malformed.Channel.Number = 1;
  EXPECT_FALSE(protocol.onRemoteChannelState(&malformed));
  malformed.Channel.Number = 0xff;
  malformed.Channel.Offline = 255;
  EXPECT_FALSE(protocol.onRemoteChannelState(&malformed));
  malformed.Channel.Offline = 0;
  malformed.Channel.Type = 0;
  EXPECT_FALSE(protocol.onRemoteChannelState(&malformed));
  EXPECT_FALSE(a.state().available());
}
TEST_F(ServerStream, DynamicLifetimeFreesCacheAndFencesBorrowedView) {
  size_t emptyBytes = 0;
  for (int i = 0; i < 200; ++i) {
    auto a = new ServerRemoteChannel(1001);
    tick(i ? 1000 : 0);
    reply();
    publish(snapshot());
    const auto borrowed = a->state();
    ASSERT_TRUE(borrowed.available());
    delete a;
    EXPECT_FALSE(borrowed.available());
    EXPECT_EQ(manager()->resourceCount(), 0);
    if (!i) emptyBytes = protocol.serverStreamAllocatedBytes();
    EXPECT_EQ(protocol.serverStreamAllocatedBytes(), emptyBytes);
  }
}
TEST_F(ServerStream, MovedAndCopiedViewsNeverAcceptRecycledStreamNodes) {
  for (int i = 0; i < 64; ++i) {
    std::unique_ptr<ServerRemoteChannel> handle(new ServerRemoteChannel(1001));
    tick(i ? 1000 : 0);
    reply();
    publish(snapshot());
    auto original = handle->state();
    auto moved = std::move(original);
    ChannelState assigned;
    assigned = std::move(moved);
    ASSERT_TRUE(assigned.available());
    handle.reset();
    EXPECT_FALSE(original.available());
    EXPECT_FALSE(moved.available());
    EXPECT_FALSE(assigned.available());
    ServerRemoteChannel replacement(1001);
    tick(1000);
    reply();
    publish(snapshot(1001, 24));
    EXPECT_TRUE(replacement.state().available());
    EXPECT_FALSE(assigned.available());
    EXPECT_EQ(assigned.type(), 0U);
  }
}
TEST_F(ServerStream, ManagerDestructionDetachesBackendAndLiveHandles) {
  ServerRemoteChannel handle(1001);
  tick();
  reply();
  publish(snapshot());
  const auto borrowed = handle.state();
  ASSERT_TRUE(borrowed.available());
  stack.reset();
  EXPECT_FALSE(handle.state().available());
  // Borrowed views require their manager to outlive method calls. Their
  // destruction itself performs no lookup and is safe after manager teardown.
  // SRPC's detached backend and the handle also remain safely destructible.
}
TEST_F(ServerStream, CapabilityVersionAndIdentityAreMandatory) {
  EXPECT_TRUE(protocol.serverStreamReady());
  protocol.setVersion(SUPLA_SUPLAN_MIN_PROTO_VERSION - 1);
  EXPECT_FALSE(protocol.serverStreamReady());
  ServerRemoteChannel a(1001);
  tick();
  EXPECT_TRUE(requests.empty());
  protocol.setVersion(SUPLA_SUPLAN_MIN_PROTO_VERSION);
  bootstrap();
  manager()->serverReconnected();
  tick();
  ASSERT_EQ(requests.size(), 1U);
  reply();
  publish(snapshot());
  EXPECT_TRUE(a.hasReadPermission());
  protocol.serverIdentity().disconnected();
  EXPECT_FALSE(a.state().available());
}
TEST_F(ServerStream, DisconnectFencesSnapshotAndReconstructsAfterSync) {
  ServerRemoteChannel a(1001);
  tick();
  reply();
  publish(snapshot());
  auto borrowed = a.state();
  protocol.lost();
  EXPECT_FALSE(borrowed.available());
  EXPECT_FALSE(a.state().available());
  auto oldState = snapshot();
  EXPECT_FALSE(protocol.onRemoteChannelState(&oldState));
  int old = 1;
  EXPECT_CALL(wire, srpc_getdata(&old, _, _)).Times(0);
  Supla::messageReceived(&old, 19, 0, &protocol,
                         SUPLA_SUPLAN_MIN_PROTO_VERSION);
  protocol.connected(&transport);
  bootstrap();
  manager()->serverReconnected();
  tick(1000);
  ASSERT_EQ(requests.size(), 2U);
  reply();
  EXPECT_FALSE(a.state().available());
  publish(snapshot(1001, 24));
  EXPECT_DOUBLE_EQ(a.state().temperature(), 24);
  EXPECT_FALSE(borrowed.available());
}

TEST_F(ServerStream, BoundedCapacityReleasesAndReadmitsWithoutEviction) {
  const int capacity = SUPLA_SERVER_STREAM_MAX_CHANNELS;
  std::vector<std::unique_ptr<ServerRemoteChannel>> handles;
  for (int i = 0; i < capacity; ++i) {
    handles.emplace_back(new ServerRemoteChannel(1001 + i));
    tick();
    ASSERT_EQ(requests.size(), static_cast<size_t>(i + 1));
    reply();
    publish(snapshot(1001 + i, i + 1));
  }
  EXPECT_EQ(manager()->resourceCount(), capacity);
  ServerRemoteChannel overflow(1001 + capacity);
  tick();
  EXPECT_EQ(overflow.accessStatus(), ChannelAccessStatus::RESOURCE_LIMIT);
  EXPECT_EQ(requests.size(), static_cast<size_t>(capacity));
  for (int i = 0; i < capacity; ++i)
    EXPECT_DOUBLE_EQ(handles[i]->state().temperature(), i + 1);
  auto stale = handles[capacity / 2]->state();
  handles[capacity / 2].reset();
  EXPECT_FALSE(stale.available());
  tick();
  ASSERT_EQ(requests.size(), static_cast<size_t>(capacity + 1));
  reply();
  publish(snapshot(1001 + capacity, 42));
  EXPECT_DOUBLE_EQ(overflow.state().temperature(), 42);
}
TEST_F(ServerStream, SameChannelHasIndependentD2dAndStreamFailureDomains) {
  using namespace Supla::SupLan;  // NOLINT(build/namespaces)
  TSDS_SuplaSetSuplanDestinationAssociation request = {};
  request.PeerContext = {1, 0, 1, 101, 1, 202, 7, 1};
  request.AclRevision = 1;
  request.PeerKeySize = 32;
  memset(request.PeerKey, 0x42, 32);
  request.ResourceCount = 1;
  request.Resources[0] = {1, 1001, 1};
  TDS_SuplaSetSuplanDestinationAssociationResult result = {};
  ASSERT_TRUE(lan->setSuplanDestinationAssociation(request, &result));
  ASSERT_EQ(result.Result, SUPLA_SUPLAN_RESULT_OK);
  ResourceId id = {kResourceTypeChannel, 1001};
  ASSERT_TRUE(manager()->consume({1, id, kPermissionRead}));
  auto state = snapshot(1001, 17);
  manager()->receive(0, id, reinterpret_cast<uint8_t *>(&state.Channel),
                     sizeof(state.Channel), 0);
  ServerRemoteChannel streamed(1001);
  tick();
  reply();
  publish(snapshot(1001, 25));
  EXPECT_DOUBLE_EQ(manager()->state(id, 0).temperature(), 17);
  EXPECT_DOUBLE_EQ(streamed.state().temperature(), 25);
  protocol.lost();
  EXPECT_FALSE(streamed.state().available());
  EXPECT_DOUBLE_EQ(manager()->state(id, 0).temperature(), 17);
}
TEST_F(ServerStream, UdpUnavailableDoesNotBlockOrCreatePeerDemand) {
  ServerRemoteChannel a(1001);
  ChannelHandle::iterateAll();
  lan->iterate(0);  // No network address/UDP socket in this harness.
  ASSERT_EQ(requests.size(), 1U);
  reply();
  publish(snapshot());
  EXPECT_TRUE(a.state().available());
}
TEST_F(ServerStream, UnflaggedDestinationCannotRequestOrAcceptStream) {
  stack.reset();
  lan = nullptr;
  EXPECT_FALSE(protocol.serverStreamReady());
  TDS_SuplaEnsureResourceAccess request = {};
  request.Resource = {SUPLA_SUPLAN_RESOURCE_TYPE_CHANNEL, 1001};
  request.Permissions = SUPLA_SUPLAN_PERMISSION_READ;
  request.DeliveryMode = SUPLA_RESOURCE_DELIVERY_SERVER_STREAM;
  EXPECT_FALSE(protocol.ensureResourceAccess(request));
  auto state = snapshot();
  EXPECT_FALSE(protocol.onRemoteChannelState(&state));
  EXPECT_TRUE(requests.empty());
}
TEST_F(ServerStream, NoFakeEventsOnOfflineReconnectOrFirstSnapshot) {
  class Counter : public ActionHandler {
   public:
    void handleAction(int, int) override { ++count; }
    int count = 0;
  } counter;
  ServerRemoteChannel a(1001);
  a.addAction(1, counter, ON_CHANGE);
  tick();
  reply();
  publish(snapshot());
  ChannelHandle::iterateAll();
  EXPECT_EQ(counter.count, 0);
  publish(snapshot(1001, 22));
  ChannelHandle::iterateAll();
  EXPECT_EQ(counter.count, 1);
  auto unavailable = snapshot(1001, 0);
  unavailable.Channel.Offline = 1;
  publish(unavailable);
  ChannelHandle::iterateAll();
  EXPECT_EQ(counter.count, 1);
  publish(snapshot(1001, 23));
  ChannelHandle::iterateAll();
  EXPECT_EQ(counter.count, 1);
  ON_CALL(*client, connected()).WillByDefault(Return(0));
  auto view = a.state();
  EXPECT_FALSE(view.available());
  ChannelHandle::iterateAll();
  EXPECT_EQ(counter.count, 1);
}
TEST_F(ServerStream, LostConnectionInvalidatesAnAlreadyBorrowedView) {
  ServerRemoteChannel a(1001);
  tick();
  reply();
  publish(snapshot());
  auto view = a.state();
  ASSERT_TRUE(view.available());
  ON_CALL(*client, connected()).WillByDefault(Return(0));
  EXPECT_FALSE(view.available());
  EXPECT_FALSE(a.hasReadPermission());
}

TEST_F(ServerStream, ReconcileOnlyDemandNeverRequestsUserApproval) {
  ASSERT_TRUE(manager()->consume({1, {SupLan::kResourceTypeChannel, 1001},
      SupLan::kPermissionRead, false, RemoteDelivery::ServerStream}));
  manager()->iterate(0);
  ASSERT_EQ(requests.size(), 1U);
  EXPECT_EQ(requests.back().Flags, 0);
  reply(SUPLA_SUPLAN_ACCESS_STATUS_PENDING_APPROVAL);
  auto shared = static_cast<Device::RemoteChannelManager *>(manager());
  EXPECT_FALSE(shared->state(
      {1001, RemoteDelivery::ServerStream}, 0).available());
  manager()->remove(1);
}
TEST_F(ServerStream, CancelledAnonymousReplyCannotApproveAnotherChannel) {
  ServerRemoteChannel a(1001);
  tick();
  ASSERT_EQ(requests.size(), 1U);
  ASSERT_TRUE(a.configure(1002, READ));
  tick(1);
  ASSERT_EQ(requests.size(), 1U);  // Old SRPC reply has not drained.
  reply(SUPLA_SUPLAN_ACCESS_STATUS_REJECTED);
  EXPECT_NE(a.accessStatus(), ChannelAccessStatus::REJECTED);
  publish(snapshot(1001));
  EXPECT_FALSE(a.state().available());
  tick(1000);
  ASSERT_EQ(requests.size(), 2U);
  EXPECT_EQ(requests.back().Resource.ResourceId, 1002);
  reply();
  publish(snapshot(1002));
  EXPECT_TRUE(a.state().available());
}
TEST_F(ServerStream, TimeoutReconnectsBeforeReusingAnonymousWireSlot) {
  ServerRemoteChannel a(1001);
  tick();
  ASSERT_EQ(requests.size(), 1U);
  time.advance(10000);
  EXPECT_CALL(wire, srpc_free(&transport)).Times(1);
  EXPECT_FALSE(protocol.iterate(time.value));
  EXPECT_FALSE(protocol.acceptEnsureResult());
  EXPECT_FALSE(a.state().available());
  EXPECT_FALSE(protocol.onRemoteChannelState(nullptr));
  EXPECT_FALSE(protocol.ensureResourceAccess(requests.back()));
  protocol.connected(&transport);
  bootstrap();
  manager()->serverReconnected();
  tick(1);
  ASSERT_EQ(requests.size(), 2U);
  reply();
  publish(snapshot());
  EXPECT_TRUE(a.state().available());
}
TEST_F(ServerStream, SameLocalChannelIdStillRequiresServerAuthorization) {
  ServerRemoteChannel a(601);
  EXPECT_EQ(a.localChannel(), nullptr);
  tick();
  ASSERT_EQ(requests.size(), 1U);
  EXPECT_FALSE(a.hasReadPermission());
  reply();
  publish(snapshot(601));
  EXPECT_TRUE(a.hasReadPermission());
  EXPECT_EQ(a.localChannel(), nullptr);
}
TEST_F(ServerStream, FunctionNoneAlsoInvalidatesBorrowedValue) {
  ServerRemoteChannel a(1001);
  tick();
  reply();
  publish(snapshot());
  auto old = a.state();
  ASSERT_TRUE(old.available());
  auto none = snapshot();
  none.Channel.Default = SUPLA_CHANNELFNC_NONE;
  publish(none);
  EXPECT_FALSE(old.available());
  EXPECT_FALSE(a.state().available());
}

TEST_F(ServerStream, ManyConsumersShareOneBoundedStreamAndReadmit) {
  const int capacity = SUPLA_SERVER_STREAM_MAX_CONSUMERS;
  for (int i = 1; i <= capacity; ++i)
    ASSERT_TRUE(manager()->consume({static_cast<uint32_t>(i),
        {SupLan::kResourceTypeChannel, 1001}, SupLan::kPermissionRead, false,
        RemoteDelivery::ServerStream}));
  EXPECT_EQ(manager()->resourceCount(), 1);
  EXPECT_EQ(manager()->consumerCount(), capacity);
  EXPECT_FALSE(manager()->consume({static_cast<uint32_t>(capacity + 1),
      {SupLan::kResourceTypeChannel, 1001}, SupLan::kPermissionRead, false,
      RemoteDelivery::ServerStream}));
  manager()->iterate(0);
  ASSERT_EQ(requests.size(), 1U);
  reply();
  publish(snapshot());
  manager()->remove(capacity / 2);
  EXPECT_TRUE(manager()->consume({static_cast<uint32_t>(capacity + 1),
      {SupLan::kResourceTypeChannel, 1001}, SupLan::kPermissionRead, false,
      RemoteDelivery::ServerStream}));
  manager()->iterate(1);
  EXPECT_EQ(requests.size(), 1U);
  RecordProperty("shared_stream_heap_payload_bytes",
                 static_cast<int>(protocol.serverStreamAllocatedBytes()));
  for (int i = 1; i <= capacity + 1; ++i) manager()->remove(i);
  EXPECT_EQ(manager()->resourceCount(), 0);
  EXPECT_EQ(manager()->consumerCount(), 0);
  RecordProperty("empty_stream_backend_bytes",
                 static_cast<int>(protocol.serverStreamAllocatedBytes()));
}
TEST_F(ServerStream, InvalidSnapshotBetweenOnlineStatesResetsBaseline) {
  class Counter : public ActionHandler {
   public:
    void handleAction(int, int) override { ++count; }
    int count = 0;
  } counter;
  ServerRemoteChannel a(1001);
  a.addAction(1, counter, ON_CHANGE);
  tick();
  reply();
  publish(snapshot());
  ChannelHandle::iterateAll();
  auto none = snapshot();
  none.Channel.Default = SUPLA_CHANNELFNC_NONE;
  publish(none);
  // The ordinary loop need not observe the intermediate unavailable state.
  publish(snapshot(1001, 30));
  ChannelHandle::iterateAll();
  EXPECT_EQ(counter.count, 0);
}

TEST_F(ServerStream, Version28StateCannotEnterAnEligibleV29Connection) {
  ServerRemoteChannel a(1001);
  tick();
  reply();
  auto state = snapshot();
  dispatch(SUPLA_SD_CALL_REMOTE_CHANNEL_STATE, &state, nullptr, 28);
  EXPECT_FALSE(a.state().available());
  publish(state);
  EXPECT_TRUE(a.state().available());
}

TEST_F(ServerStream, ReconfigureInCallbackReleasesOldCacheSafely) {
  ServerRemoteChannel a(1001);
  class Switch : public ActionHandler {
   public:
    explicit Switch(ChannelHandle *source) : source(source) {}
    void handleAction(int, int) override {
      EXPECT_TRUE(source->configure(1002, READ));
      ++count;
    }
    ChannelHandle *source;
    int count = 0;
  } change(&a);
  class Counter : public ActionHandler {
   public:
    void handleAction(int, int) override { ++count; }
    int count = 0;
  } counter;
  a.addAction(1, change, ON_CHANGE);
  a.addAction(2, counter, ON_TURN_ON);
  tick();
  reply();
  auto binary = snapshot();
  binary.Channel.Type = SUPLA_CHANNELTYPE_BINARYSENSOR;
  binary.Channel.Default = SUPLA_CHANNELFNC_BINARY_SENSOR;
  memset(binary.Channel.value, 0, sizeof(binary.Channel.value));
  publish(binary);
  ChannelHandle::iterateAll();
  const auto borrowed = a.state();
  binary.Channel.value[0] = 1;
  publish(binary);
  ChannelHandle::iterateAll();
  EXPECT_EQ(change.count, 1);
  EXPECT_EQ(counter.count, 0);
  EXPECT_FALSE(borrowed.available());
  EXPECT_FALSE(a.state().available());
  tick();
  ASSERT_EQ(requests.size(), 2U);
  reply();
  publish(binary);  // Late update for abandoned A cannot populate B.
  EXPECT_FALSE(a.state().available());
  binary.ChannelId = 1002;
  publish(binary);
  ChannelHandle::iterateAll();
  EXPECT_EQ(change.count, 1);
  EXPECT_EQ(counter.count, 0);
}

TEST_F(ServerStream, PersistedIdentityAdmitsAfterProductionSyncOrdering) {
  // The accepted map survives disconnect, so resolution can already be REMOTE
  // while registration and DEFAULT config synchronization are still pending.
  protocol.lost();
  ASSERT_TRUE(protocol.serverIdentity().identityAvailable());
  protocol.connected(&transport);
  ASSERT_TRUE(protocol.serverIdentity().registrationStarted());
  ServerRemoteChannel channel(1001);
  tick();
  EXPECT_EQ(protocol.serverStreamAllocatedBytes(), 0U);
  EXPECT_TRUE(requests.empty());

  TSD_SuplaRegisterDeviceResult registered = {};
  registered.result_code = SUPLA_RESULTCODE_TRUE;
  registered.version = SUPLA_SUPLAN_MIN_PROTO_VERSION;
  registered.version_min = 1;
  registered.activity_timeout = 30;
  protocol.onRegisterResult(&registered);
  tick();  // Defer again after the registration notification, before SYNC.
  TSD_SuplaDeviceIdentities ids = {};
  ids.DeviceId = 202;
  ids.ChannelCount = 1;
  ids.ChannelId[0] = 601;
  protocol.onDeviceIdentities(&ids);
  tick();
  EXPECT_FALSE(protocol.serverIdentity().identityTransition());
  EXPECT_FALSE(protocol.serverStreamReady());
  EXPECT_EQ(manager()->consumerCount(), 0);
  EXPECT_EQ(protocol.serverStreamAllocatedBytes(), 0U);
  EXPECT_TRUE(requests.empty());

  protocol.onDeviceSyncDone();
  ASSERT_TRUE(protocol.serverStreamReady());
  tick();
  ASSERT_EQ(requests.size(), 1U);
  EXPECT_EQ(requests.back().DeliveryMode,
            SUPLA_RESOURCE_DELIVERY_SERVER_STREAM);
  reply();
  publish(snapshot());
  EXPECT_DOUBLE_EQ(channel.state().temperature(), 21);

  const auto admittedGeneration = manager()->admissionGeneration();
  protocol.onDeviceSyncDone();  // Duplicate sync must not reset active demand.
  tick();
  EXPECT_EQ(manager()->admissionGeneration(), admittedGeneration);
  EXPECT_EQ(requests.size(), 1U);
  EXPECT_TRUE(channel.state().available());
}
}  // namespace

TEST_F(ServerStream,
       DeviceIdMigrationInvalidatesBorrowedViewAndReconstructsDemand) {
  ServerRemoteChannel channel(1001);
  tick();
  reply();
  publish(snapshot());
  auto borrowed = channel.state();
  ASSERT_TRUE(borrowed.available());
  const auto epoch = protocol.serverIdentity().rootEpoch();
  auto &identity = protocol.serverIdentity();
  ASSERT_TRUE(identity.registrationStarted());
  identity.registrationSucceeded();
  TSD_SuplaDeviceIdentities changed = {};
  changed.DeviceId = 303;
  changed.ChannelCount = 1;
  changed.ChannelId[0] = 701;
  ASSERT_EQ(identity.accept(changed).Result, SUPLA_SUPLAN_RESULT_OK);
  EXPECT_FALSE(borrowed.available());
  EXPECT_FALSE(channel.state().available());
  EXPECT_EQ(manager()->consumerCount(), 0);
  auto stale = snapshot();
  EXPECT_FALSE(protocol.onRemoteChannelState(&stale));
  identity.syncDone();
  tick(1000);
  ASSERT_EQ(requests.size(), 2U);  // Fresh request, never reuse old approval.
  EXPECT_EQ(requests.back().Resource.ResourceId, 1001U);
  reply(SUPLA_SUPLAN_ACCESS_STATUS_PENDING_APPROVAL);
  EXPECT_FALSE(channel.state().available());
  EXPECT_EQ(identity.rootEpoch(), epoch);
}

TEST_F(ServerStream, ScopeChangeRetainsD2dDemandButWaitsForDurableSync) {
  RemoteChannel thermometer(1001, READ), disabled(1002, READ);
  RemoteChannel relay(1003, READ | CONTROL);
  disabled.deactivate();
  TSDS_SuplaSetSuplanDestinationAssociation association = {};
  association.PeerContext = {1, 0, 1, 101, 1, 202, 7, 1};
  association.AclRevision = 1;
  association.PeerKeySize = 32;
  memset(association.PeerKey, 0x42, sizeof(association.PeerKey));
  association.ResourceCount = 2;
  association.Resources[0] = {1, 1001, READ};
  association.Resources[1] = {1, 1003, CONTROL};
  TDS_SuplaSetSuplanDestinationAssociationResult accepted = {};
  ASSERT_TRUE(lan->setSuplanDestinationAssociation(association, &accepted));
  ASSERT_EQ(accepted.Result, SUPLA_SUPLAN_RESULT_OK);
  tick();
  ASSERT_EQ(requests.size(), 1U);
  reply(SUPLA_SUPLAN_ACCESS_STATUS_PENDING_APPROVAL);
  tick(1000);
  ASSERT_EQ(requests.size(), 2U);
  reply(SUPLA_SUPLAN_ACCESS_STATUS_PENDING_APPROVAL);
  ASSERT_TRUE(relay.hasControlPermission());
  EXPECT_TRUE(relay.hasReadPermission());
  EXPECT_FALSE(relay.hasActionTriggerPermission());
  auto oldSnapshot = snapshot(1001, 20);
  oldSnapshot.Channel.ValueValidityTimeSec = 180;
  manager()->receive(0, {1, 1001},
      reinterpret_cast<const uint8_t *>(&oldSnapshot.Channel),
      sizeof(oldSnapshot.Channel), time.value);
  auto borrowed = thermometer.state();
  ASSERT_TRUE(borrowed.available());
  auto &identity = protocol.serverIdentity();
  ASSERT_TRUE(identity.registrationStarted());
  identity.registrationSucceeded();
  TSD_SuplaDeviceIdentities ids = {};
  ids.DeviceId = 303;
  ids.ChannelCount = 1;
  ids.ChannelId[0] = 701;
  ASSERT_EQ(identity.accept(ids).Result, SUPLA_SUPLAN_RESULT_OK);
  tick(1000);
  EXPECT_EQ(requests.size(), 2U);
  EXPECT_EQ(thermometer.accessStatus(),
            ChannelAccessStatus::IDENTITY_UNRESOLVED);
  EXPECT_EQ(disabled.accessStatus(), ChannelAccessStatus::INVALID);
  EXPECT_FALSE(borrowed.available());
  EXPECT_FALSE(thermometer.state().available());
  EXPECT_FALSE(relay.hasControlPermission());
  uint8_t on[8] = {1};
  EXPECT_FALSE(relay.setValue(on));
  storage.failCommit = true;
  identity.syncDone();
  ASSERT_FALSE(identity.serverSyncComplete());
  tick(1000);
  EXPECT_EQ(requests.size(), 2U);
  storage.failCommit = false;
  // Retry the authoritative identity after the failed durable installation.
  ASSERT_EQ(identity.accept(ids).Result, SUPLA_SUPLAN_RESULT_OK);
  identity.syncDone();
  ASSERT_TRUE(identity.serverSyncComplete());
  tick(1000);
  ASSERT_EQ(requests.size(), 3U);
  EXPECT_EQ(requests.back().DeliveryMode, SUPLA_RESOURCE_DELIVERY_SUPLAN_PEER);
  reply(SUPLA_SUPLAN_ACCESS_STATUS_PENDING_APPROVAL);
  tick(1000);
  ASSERT_EQ(requests.size(), 4U);
  EXPECT_EQ(requests.back().DeliveryMode, SUPLA_RESOURCE_DELIVERY_SUPLAN_PEER);
  EXPECT_NE(requests[2].Resource.ResourceId, requests[3].Resource.ResourceId);
  for (size_t i = 2; i < requests.size(); ++i) {
    EXPECT_TRUE(requests[i].Resource.ResourceId == 1001 ||
                requests[i].Resource.ResourceId == 1003);
    EXPECT_TRUE(requests[i].Flags &
                SUPLA_SUPLAN_ENSURE_ACCESS_FLAG_ALLOW_APPROVAL);
  }
  EXPECT_EQ(thermometer.accessStatus(), ChannelAccessStatus::PENDING_APPROVAL);
  EXPECT_EQ(disabled.accessStatus(), ChannelAccessStatus::INVALID);
  EXPECT_FALSE(thermometer.state().available());
  EXPECT_FALSE(relay.hasControlPermission());
  EXPECT_FALSE(relay.setValue(on));
  manager()->receive(0, {1, 1001},
      reinterpret_cast<const uint8_t *>(&oldSnapshot.Channel),
      sizeof(oldSnapshot.Channel), time.value);
  EXPECT_FALSE(thermometer.state().available());
  association.PeerContext.DestinationNodeId = 303;
  ASSERT_TRUE(lan->setSuplanDestinationAssociation(association, &accepted));
  ASSERT_EQ(accepted.Result, SUPLA_SUPLAN_RESULT_OK);
  tick();
  EXPECT_TRUE(relay.hasControlPermission());
  EXPECT_FALSE(thermometer.state().available());
  auto newSnapshot = snapshot(1001, 30);
  manager()->receive(0, {1, 1001},
      reinterpret_cast<const uint8_t *>(&newSnapshot.Channel),
      sizeof(newSnapshot.Channel), time.value);
  EXPECT_DOUBLE_EQ(thermometer.state().temperature(), 30);
  EXPECT_FALSE(borrowed.available());
}

TEST_F(ServerStream,
       ScopeChangeStreamGetsNewApprovalAndFencesOldBorrowedView) {
  ServerRemoteChannel channel(1001), disabled(1002);
  class Counter : public ActionHandler {
   public:
    void handleAction(int, int) override { ++count; }
    int count = 0;
  } counter;
  channel.addAction(1, counter, ON_CHANGE);
  disabled.deactivate();
  tick();
  reply();
  publish(snapshot(1001, 20));
  tick();
  publish(snapshot(1001, 21));
  tick();
  ASSERT_EQ(counter.count, 1);
  auto borrowed = channel.state();
  ASSERT_TRUE(borrowed.available());
  auto &identity = protocol.serverIdentity();
  ASSERT_TRUE(identity.registrationStarted());
  identity.registrationSucceeded();
  TSD_SuplaDeviceIdentities ids = {};
  ids.DeviceId = 303;
  ids.ChannelCount = 1;
  ids.ChannelId[0] = 701;
  ASSERT_EQ(identity.accept(ids).Result, SUPLA_SUPLAN_RESULT_OK);
  tick(1000);
  EXPECT_EQ(requests.size(), 1U);
  EXPECT_FALSE(borrowed.available());
  EXPECT_FALSE(channel.state().available());
  identity.syncDone();
  ASSERT_TRUE(identity.serverSyncComplete());
  tick(1000);
  ASSERT_EQ(requests.size(), 2U);
  EXPECT_EQ(requests.back().Resource.ResourceId, 1001U);
  EXPECT_EQ(requests.back().DeliveryMode,
            SUPLA_RESOURCE_DELIVERY_SERVER_STREAM);
  EXPECT_FALSE(channel.state().available());
  reply();
  publish(snapshot(1001, 30));
  EXPECT_DOUBLE_EQ(channel.state().temperature(), 30);
  tick();
  EXPECT_EQ(counter.count, 1);  // First new-scope sample establishes baseline.
  publish(snapshot(1001, 31));
  tick();
  EXPECT_EQ(counter.count, 2);
  EXPECT_FALSE(borrowed.available());
  EXPECT_EQ(disabled.accessStatus(), ChannelAccessStatus::INVALID);
}

TEST_F(ServerStream, WithdrawnD2dGrantRequestsApprovalOnce) {
  RemoteChannel thermometer(1001, READ), relay(1003, READ | CONTROL);
  TSDS_SuplaSetSuplanDestinationAssociation association = {};
  association.PeerContext = {1, 0, 1, 101, 1, 202, 7, 1};
  association.AclRevision = 1;
  association.PeerKeySize = 32;
  memset(association.PeerKey, 0x42, sizeof(association.PeerKey));
  TDS_SuplaSetSuplanDestinationAssociationResult accepted = {};
  auto provision = [&](uint32_t revision,
                       std::initializer_list<TSuplaSuplanAclEntry> entries) {
    association.AclRevision = revision;
    association.ResourceCount = 0;
    for (const auto &entry : entries)
      association.Resources[association.ResourceCount++] = entry;
    ASSERT_TRUE(lan->setSuplanDestinationAssociation(association, &accepted));
    ASSERT_EQ(accepted.Result, SUPLA_SUPLAN_RESULT_OK);
  };
  auto expectApprovalRequest = [&](uint32_t id, uint8_t status) {
    tick(1000);
    ASSERT_FALSE(requests.empty());
    EXPECT_EQ(requests.back().Resource.ResourceId, id);
    EXPECT_EQ(requests.back().DeliveryMode,
              SUPLA_RESOURCE_DELIVERY_SUPLAN_PEER);
    EXPECT_EQ(requests.back().Flags,
              SUPLA_SUPLAN_ENSURE_ACCESS_FLAG_ALLOW_APPROVAL);
    reply(status);
  };
  provision(1, {{1, 1001, READ}, {1, 1003, CONTROL}});
  tick();
  reply(SUPLA_SUPLAN_ACCESS_STATUS_PENDING_APPROVAL);
  tick(1000);
  reply(SUPLA_SUPLAN_ACCESS_STATUS_PENDING_APPROVAL);
  ASSERT_EQ(requests.size(), 2U);
  ASSERT_FALSE(manager()->transportAvailable(
      {1001, RemoteDelivery::SupLanPeer}));
  ASSERT_EQ(thermometer.accessStatus(), ChannelAccessStatus::AUTHORIZED);
  ASSERT_TRUE(relay.hasControlPermission());

  // Cloud "Remove" of one decision: the peer stays for the other resource.
  provision(2, {{1, 1003, CONTROL}});
  expectApprovalRequest(1001, SUPLA_SUPLAN_ACCESS_STATUS_PENDING_APPROVAL);
  EXPECT_EQ(thermometer.accessStatus(), ChannelAccessStatus::PENDING_APPROVAL);
  EXPECT_TRUE(relay.hasControlPermission());
  tick(1000);
  tick(1000);
  EXPECT_EQ(requests.size(), 3U);

  // Losing only CONTROL is a withdrawn part of the requested access.
  provision(3, {{1, 1003, READ}});
  expectApprovalRequest(1003, SUPLA_SUPLAN_ACCESS_STATUS_PENDING_APPROVAL);
  EXPECT_EQ(requests.back().Permissions, READ | CONTROL);
  EXPECT_FALSE(relay.hasControlPermission());
  EXPECT_EQ(requests.size(), 4U);

  // Removing the whole association; an explicit rejection stays final.
  provision(4, {});
  expectApprovalRequest(1003, SUPLA_SUPLAN_ACCESS_STATUS_REJECTED);
  EXPECT_EQ(relay.accessStatus(), ChannelAccessStatus::REJECTED);
  tick(1000);
  tick(1000);
  EXPECT_EQ(requests.size(), 5U);
  EXPECT_EQ(thermometer.accessStatus(), ChannelAccessStatus::PENDING_APPROVAL);
}

namespace {
// Advances whole minutes until a new ENSURE is sent; returns elapsed minutes.
template <typename Tick>
int minutesUntilRequest(
    Tick tick, const std::vector<TDS_SuplaEnsureResourceAccess> &requests,
    int limit) {
  const auto before = requests.size();
  for (int minute = 1; minute <= limit; ++minute) {
    tick(60000);
    if (requests.size() != before) return minute;
  }
  return 0;
}
}  // namespace

TEST_F(ServerStream, RejectedD2dRequestIsRarelyRefreshedUntilGranted) {
  RemoteChannel thermometer(1001, READ);
  auto advance = [&](uint32_t ms) { tick(ms); };
  tick();
  ASSERT_EQ(requests.size(), 1U);
  reply(SUPLA_SUPLAN_ACCESS_STATUS_REJECTED);
  EXPECT_EQ(thermometer.accessStatus(), ChannelAccessStatus::REJECTED);
  // Cloud Remove of the rejection is not pushed; the refresh asks again.
  const int elapsed = minutesUntilRequest(advance, requests, 20);
  EXPECT_GE(elapsed, 15);
  EXPECT_LE(elapsed, 17);
  ASSERT_EQ(requests.size(), 2U);
  EXPECT_EQ(requests.back().Resource.ResourceId, 1001U);
  EXPECT_EQ(requests.back().DeliveryMode, SUPLA_RESOURCE_DELIVERY_SUPLAN_PEER);
  EXPECT_EQ(requests.back().Flags,
            SUPLA_SUPLAN_ENSURE_ACCESS_FLAG_ALLOW_APPROVAL);
  reply(SUPLA_SUPLAN_ACCESS_STATUS_PENDING_APPROVAL);
  EXPECT_EQ(thermometer.accessStatus(), ChannelAccessStatus::PENDING_APPROVAL);
  TSDS_SuplaSetSuplanDestinationAssociation association = {};
  association.PeerContext = {1, 0, 1, 101, 1, 202, 7, 1};
  association.AclRevision = 1;
  association.PeerKeySize = 32;
  memset(association.PeerKey, 0x42, sizeof(association.PeerKey));
  association.ResourceCount = 1;
  association.Resources[0] = {1, 1001, READ};
  TDS_SuplaSetSuplanDestinationAssociationResult accepted = {};
  ASSERT_TRUE(lan->setSuplanDestinationAssociation(association, &accepted));
  ASSERT_EQ(accepted.Result, SUPLA_SUPLAN_RESULT_OK);
  // Granted access is not refreshed.
  EXPECT_EQ(minutesUntilRequest(advance, requests, 35), 0);
}

TEST_F(ServerStream, RejectedStreamRequestIsRarelyRefreshed) {
  ServerRemoteChannel channel(1001);
  auto advance = [&](uint32_t ms) { tick(ms); };
  tick();
  ASSERT_EQ(requests.size(), 1U);
  reply(SUPLA_SUPLAN_ACCESS_STATUS_REJECTED);
  for (int round = 0; round < 2; ++round) {
    const int elapsed = minutesUntilRequest(advance, requests, 20);
    EXPECT_GE(elapsed, round ? 14 : 15);
    EXPECT_LE(elapsed, 17);
    EXPECT_EQ(requests.back().DeliveryMode,
              SUPLA_RESOURCE_DELIVERY_SERVER_STREAM);
    EXPECT_EQ(requests.back().Flags,
              SUPLA_SUPLAN_ENSURE_ACCESS_FLAG_ALLOW_APPROVAL);
    reply(SUPLA_SUPLAN_ACCESS_STATUS_REJECTED);
  }
  EXPECT_EQ(requests.size(), 3U);
}
