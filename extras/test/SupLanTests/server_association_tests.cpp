// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include <supla/network/async_client.h>
#include <SuplaDevice.h>
#include <output_mock.h>
#include <arduino_mock.h>
#include <supla/control/hvac_base.h>
#include <supla/control/relay.h>
#include <supla/control/virtual_relay.h>
#include <supla/control/relay_hvac_aggregator.h>
#include <supla/sensor/virtual_thermometer.h>
#include <supla/storage/storage.h>
#include <supla/suplan/owned_stack.h>
#include <network_with_mac_mock.h>
#include <timer_mock.h>
#include <supla/suplan/resource_binding_manager.h>
#include <fcntl.h>
#include <gtest/gtest.h>
#include <authenticated_client_stub.h>
#include <simple_time.h>
#include <srpc_mock.h>
#include <supla/channels/channel.h>
#include <supla/device/register_device.h>
#include <supla/protocol/supla_srpc.h>
#include <supla/protocol/suplan_protocol.h>
#include <supla/storage/key_value.h>
#include <supla/suplan/suplan_server_associations.h>
#include <supla/suplan/suplan_server_identity.h>
#include <suplan/suplan_crypto.h>
#include <suplan/suplan_wire.h>
#include <suplan_crypto_openssl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

#include "peer_store_test_helpers.h"

namespace {
using namespace Supla::SupLan;  // NOLINT(build/namespaces)
using Supla::Device::ServerAssociations;
using Supla::Device::ServerIdentity;

class AssociationConfig : public Supla::KeyValue {
 public:
  using Supla::KeyValue::getBlobSize;
  int getBlobSize(const char *key) override {
    if (failBlobSize) return -1;
    return KeyValue::getBlobSize(key);
  }
  bool getBlob(const char *key, char *value, size_t size) override {
    if (!strcmp(key, "sl-peers")) ++peerReads;
    return KeyValue::getBlob(key, value, size);
  }
  bool failServiceRead = false;
  bool getString(const char *key, char *value, size_t size) override {
    if (failServiceRead && !strcmp(key, "sl-service")) return false;
    return KeyValue::getString(key, value, size);
  }
  int peerReads = 0;
  bool init() override { return true; }
  bool setBlob(const char *key, const char *value, size_t size) override {
    if (failWrite) return false;
    return KeyValue::setBlob(key, value, size);
  }
  bool eraseKey(const char *key) override {
    ++erases;
    return !failErase && KeyValue::eraseKey(key);
  }
  bool commit() override {
    ++writes;
    if (failCommit || writes == failAtWrite) return false;
    std::array<uint8_t, 16384> bytes = {};
    size_t size = serializeToMemory(bytes.data(), bytes.size());
    if (size == SIZE_MAX) return false;
    disk.assign(bytes.begin(), bytes.begin() + size);
    return true;
  }
  void reboot() {
    removeAllMemory();
    if (!disk.empty()) {
      EXPECT_TRUE(initFromMemory(disk.data(), disk.size()));
    }
  }
  std::vector<uint8_t> blob(const char *key) {
    if (!strncmp(key, "sl-peer-", 8)) return PeerStoreTest::record(*this, key);
    int size = getBlobSize(key);
    if (size < 0) return {};
    std::vector<uint8_t> value(size);
    EXPECT_TRUE(getBlob(key, reinterpret_cast<char *>(value.data()), size));
    return value;
  }
  int writes = 0;
  bool failWrite = false;
  bool failErase = false;
  bool failBlobSize = false;
  int erases = 0;
  bool failCommit = false;
  int failAtWrite = -1;
  std::vector<uint8_t> disk;
};
class IdleDatagrams : public DatagramPort {
 public:
  bool sendUnicast(const Endpoint &, const uint8_t *, size_t) override {
    return true;
  }
  bool sendLocateMulticast(const uint8_t *, size_t) override { return true; }
  int pollReceive(uint8_t *, size_t, Endpoint *) override { return 0; }
  size_t maxDatagramPayload() const override { return 250; }
  uint32_t nowMs() const override { return now; }
  uint32_t now = 0;
};

class IdleApplication : public ApplicationPort {
 public:
  bool readResource(const ResourceId &, bool *, uint8_t *, size_t,
                    size_t *) override { return false; }
  uint8_t dispatchControl(const ResourceId &, uint32_t, const uint8_t *,
                          size_t) override { return 24; }
  void receiveState(uint8_t, const ResourceId &, uint32_t, const uint8_t *,
                     size_t) override {}
  void receiveAction(uint8_t, const ResourceId &, uint32_t, const uint8_t *,
                      size_t) override {}
  void operationAcknowledged(uint8_t, const ResourceId &, uint32_t,
                              uint8_t) override {}
};

class ServerAssociationTests : public ::testing::Test {
 protected:
  void SetUp() override {
    Supla::Channel::resetToDefaults();
    Supla::RegisterDevice::resetToDefaults();
    channel = new Supla::Channel(7);
    channel->setType(SUPLA_CHANNELTYPE_RELAY);
    identity.load(&config);
    ASSERT_TRUE(identity.registrationStarted());
    identity.registrationSucceeded();
    TSD_SuplaDeviceIdentities snapshot = {};
    snapshot.DeviceId = 101;
    snapshot.ChannelCount = 1;
    snapshot.ChannelId[0] = 501;
    ASSERT_EQ(identity.accept(snapshot).Result, SUPLA_SUPLAN_RESULT_OK);
    identity.syncDone();
    associations.load(&config, &identity);
    source.PeerContext = {1, 0, 1, 101, 1, 202, identity.rootEpoch(), 1};
    source.AclRevision = 1;
    source.AclEntryCount = 1;
    source.Acl[0] = {1, 501, 1};
    destination.PeerContext = {1, 0, 1, 202, 1, 101, 345, 1};
    destination.AclRevision = 1;
    destination.PeerKeySize = 32;
    std::memset(destination.PeerKey, 0x42, 32);
    destination.ResourceCount = 1;
    destination.Resources[0] = {1, 601, 1};
  }
  void TearDown() override {
    associations.load(nullptr, nullptr);
    identity.load(nullptr);
    delete channel;
    Supla::Channel::resetToDefaults();
    Supla::RegisterDevice::resetToDefaults();
  }
  uint8_t src() { return associations.accept(source).Result; }
  uint8_t dst() { return associations.accept(destination).Result; }
  void reboot() {
    associations.load(nullptr, nullptr);
    identity.load(nullptr);
    config.reboot();
    identity.load(&config);
    associations.load(&config, &identity);
  }
  AssociationConfig config;
  ServerIdentity identity;
  PeerTable peers;
  IdleDatagrams datagrams;
  OpenSslCryptoPort crypto;
  IdleApplication application;
  Runtime runtime{&crypto, &datagrams,           &application,
                  &peers, {kNodeIdDevice, 101},
                  SUPLA_SUPLAN_MIN_PROTO_VERSION};
  ServerAssociations associations{&peers, &runtime};
  Supla::Channel *channel = nullptr;
  TSDS_SuplaSetSuplanSourceAssociation source = {};
  TSDS_SuplaSetSuplanDestinationAssociation destination = {};
};

TEST_F(ServerAssociationTests, DeviceReadEnumeratesCurrentServerChannels) {
  Supla::Protocol::SupLan adapter(nullptr, &peers);
  adapter.attachServerAssociations(&associations);
  PeerContext context = {1, 0, {1, 101}, {1, 202}, identity.rootEpoch(), 1};
  uint16_t cursor = 0;
  EXPECT_EQ(adapter.nextDeviceReadChannel(context, cursor), 501U);
  EXPECT_EQ(adapter.nextDeviceReadChannel(context, cursor), 0U);
  cursor = 0;
  context.source.nodeId = 102;
  EXPECT_EQ(adapter.nextDeviceReadChannel(context, cursor), 0U);
}

TEST_F(ServerAssociationTests, SourceInitialReplayAndDerivedKeyNotPersisted) {
  source.Flags = SUPLA_SUPLAN_SOURCE_FLAG_RETURN_PEER_KEY;
  auto result = associations.accept(source);
  ASSERT_EQ(result.Result, SUPLA_SUPLAN_RESULT_OK);
  ASSERT_EQ(result.PeerKeySize, 32);
  PeerContext context = {1, 0, {1, 101}, {1, 202}, identity.rootEpoch(), 1};
  PeerMaterial expected = {};
  ASSERT_TRUE(derivePeerMaterial(&context, identity.rootKey(), &expected));
  EXPECT_EQ(std::memcmp(result.PeerKey, expected.peerKey, 32), 0);
  auto blob = config.blob("sl-peer-0");
  ASSERT_EQ(blob.size(), 42u);
  EXPECT_EQ(blob[0], 1);
  EXPECT_EQ(blob[1], 1);
  int writes = config.writes;
  auto replay = associations.accept(source);
  EXPECT_EQ(replay.Result, 0);
  EXPECT_EQ(std::memcmp(result.PeerKey, replay.PeerKey, 32), 0);
  EXPECT_EQ(config.writes, writes);
  source.Flags = 0;
  replay = associations.accept(source);
  EXPECT_EQ(replay.PeerKeySize, 0);
  for (auto byte : replay.PeerKey) EXPECT_EQ(byte, 0);
}
TEST_F(ServerAssociationTests, SourceRevisionAndGenerationNamespaces) {
  ASSERT_EQ(src(), 0);
  source.AclRevision = 2;
  source.Acl[0].Permissions = 2;
  ASSERT_EQ(src(), 0);
  EXPECT_TRUE(peers.authorize(0, {1, 501}, kPermissionControl));
  int writes = config.writes;
  source.AclRevision = 1;
  EXPECT_EQ(src(), SUPLA_SUPLAN_RESULT_STALE_REVISION);
  source.AclRevision = 2;
  source.Acl[0].Permissions = 4;
  EXPECT_EQ(src(), SUPLA_SUPLAN_RESULT_REVISION_CONFLICT);
  EXPECT_EQ(config.writes, writes);
  source.PeerContext.PeerGeneration = 2;
  source.AclRevision = 1;
  EXPECT_EQ(src(), 0);
  source.PeerContext.PeerGeneration = 1;
  source.AclRevision = 100;
  EXPECT_EQ(src(), SUPLA_SUPLAN_RESULT_STALE_GENERATION);
}
TEST_F(ServerAssociationTests, SourceRootEpochMismatchDoesNotWrite) {
  ASSERT_EQ(src(), 0);
  int writes = config.writes;
  ++source.PeerContext.RootEpoch;
  EXPECT_EQ(src(), SUPLA_SUPLAN_RESULT_ROOT_EPOCH_MISMATCH);
  EXPECT_EQ(config.writes, writes);
}
TEST_F(ServerAssociationTests, SourceFlagsAndCanonicalValidation) {
  source.Flags = 2;
  EXPECT_EQ(src(), SUPLA_SUPLAN_RESULT_INVALID_ARGUMENT);
  source.Flags = 1;
  source.AclEntryCount = 0;
  EXPECT_EQ(src(), SUPLA_SUPLAN_RESULT_INVALID_ARGUMENT);
  source.Flags = 0;
  source.AclEntryCount = 1;
  source.Acl[0].Permissions = 3;
  EXPECT_EQ(src(), SUPLA_SUPLAN_RESULT_INVALID_ARGUMENT);
  source.Acl[0].Permissions = 8;
  EXPECT_EQ(src(), SUPLA_SUPLAN_RESULT_INVALID_ARGUMENT);
  source.Acl[0] = {3, 501, 1};
  EXPECT_EQ(src(), SUPLA_SUPLAN_RESULT_UNSUPPORTED);
}
TEST_F(ServerAssociationTests, SourceOwnershipAndHierarchicalUnion) {
  source.Acl[0] = {1, 601, 1};
  EXPECT_EQ(src(), SUPLA_SUPLAN_RESULT_NOT_AUTHORIZED);
  source.Acl[0] = {2, 202, 1};
  EXPECT_EQ(src(), SUPLA_SUPLAN_RESULT_NOT_AUTHORIZED);
  source.AclEntryCount = 2;
  source.Acl[0] = {1, 501, 4};
  source.Acl[1] = {2, 101, 2};
  ASSERT_EQ(src(), 0);
  EXPECT_EQ(peers.effectivePermissions(0, {1, 501}), 7);
  EXPECT_TRUE(peers.authorize(0, {2, 101}, 1));
  EXPECT_FALSE(peers.authorize(0, {1, 601}, 1));
  EXPECT_FALSE(peers.authorize(0, {2, 202}, 1));
}
TEST_F(ServerAssociationTests, SourceRebootRestoresRootDerivedMaterial) {
  ASSERT_EQ(src(), 0);
  PeerMaterial before = {};
  ASSERT_TRUE(peers.materialFor(0, &before));
  int writes = config.writes;
  reboot();
  ASSERT_EQ(peers.size(), 1);
  PeerMaterial after = {};
  ASSERT_TRUE(peers.materialFor(0, &after));
  EXPECT_EQ(std::memcmp(before.peerKey, after.peerKey, 32), 0);
  EXPECT_TRUE(peers.authorize(0, {1, 501}, 1));
  EXPECT_EQ(config.writes, writes);
  EXPECT_EQ(src(), 0);
  EXPECT_EQ(config.writes, writes);
}
TEST_F(ServerAssociationTests, UnreadableServiceRevokesOldPeers) {
  ASSERT_TRUE(config.setSuplaServerFromDiscovery("old.example"));
  ASSERT_EQ(src(), SUPLA_SUPLAN_RESULT_OK);
  reboot();
  ASSERT_TRUE(peers.authorize(0, {1, 501}, 1));

  config.failServiceRead = true;
  reboot();
  EXPECT_TRUE(identity.fullScopeFenced());
  EXPECT_FALSE(peers.authorize(0, {1, 501}, 1));
  config.failServiceRead = false;
  ASSERT_TRUE(identity.registrationStarted());
  identity.registrationSucceeded();
  TSD_SuplaDeviceIdentities snapshot = {};
  snapshot.DeviceId = 101;
  snapshot.ChannelCount = 1;
  snapshot.ChannelId[0] = 501;
  ASSERT_EQ(identity.accept(snapshot).Result, SUPLA_SUPLAN_RESULT_OK);
  identity.syncDone();
  ASSERT_TRUE(identity.serverSyncComplete());
  reboot();
  EXPECT_TRUE(identity.identityAvailable());
  EXPECT_EQ(peers.size(), 0);
}

TEST_F(ServerAssociationTests, FailedServerChangeCannotRestorePeerAfterReboot) {
  ASSERT_TRUE(config.setSuplaServerFromDiscovery("old.example"));
  ASSERT_EQ(src(), SUPLA_SUPLAN_RESULT_OK);
  reboot();
  ASSERT_TRUE(peers.authorize(0, {1, 501}, 1));

  config.failWrite = config.failErase = true;
  ASSERT_TRUE(config.setSuplaServer("new.example"));
  ASSERT_TRUE(config.commit());
  reboot();
  EXPECT_TRUE(identity.fullScopeFenced());
  EXPECT_EQ(peers.size(), 0);
  EXPECT_FALSE(peers.authorize(0, {1, 501}, 1));

  config.failWrite = config.failErase = false;
  ASSERT_TRUE(identity.registrationStarted());
  identity.registrationSucceeded();
  TSD_SuplaDeviceIdentities snapshot = {};
  snapshot.DeviceId = 101;
  snapshot.ChannelCount = 1;
  snapshot.ChannelId[0] = 501;
  ASSERT_EQ(identity.accept(snapshot).Result, SUPLA_SUPLAN_RESULT_OK);
  identity.syncDone();
  ASSERT_TRUE(identity.serverSyncComplete());
  reboot();
  EXPECT_TRUE(identity.identityAvailable());
  EXPECT_EQ(peers.size(), 0);
  EXPECT_FALSE(peers.authorize(0, {1, 501}, 1));
}

TEST_F(ServerAssociationTests, DestinationInitialAuthorizationOnlyReplay) {
  ASSERT_EQ(dst(), 0);
  auto blob = config.blob("sl-peer-0");
  ASSERT_EQ(blob.size(), 74u);
  EXPECT_EQ(std::memcmp(blob.data() + 34, destination.PeerKey, 32), 0);
  int writes = config.writes;
  EXPECT_EQ(dst(), 0);
  destination.PeerKeySize = 0;
  EXPECT_EQ(dst(), 0);
  EXPECT_EQ(config.writes, writes);
  destination.AclRevision = 2;
  destination.Resources[0].Permissions = 2;
  ASSERT_EQ(dst(), 0);
  EXPECT_EQ(std::memcmp(peers.get(0)->peerKey, destination.PeerKey, 32), 0);
  EXPECT_TRUE(peers.authorize(0, {1, 601}, 2));
}
TEST_F(ServerAssociationTests, DestinationExactCredentialRequired) {
  destination.PeerKeySize = 0;
  EXPECT_EQ(dst(), SUPLA_SUPLAN_RESULT_PEER_KEY_REQUIRED);
  EXPECT_EQ(peers.size(), 0);
  destination.PeerKeySize = 32;
  ASSERT_EQ(dst(), 0);
  destination.PeerKeySize = 0;
  ++destination.PeerContext.PeerGeneration;
  EXPECT_EQ(dst(), SUPLA_SUPLAN_RESULT_PEER_KEY_REQUIRED);
  ++destination.PeerContext.RootEpoch;
  EXPECT_EQ(dst(), SUPLA_SUPLAN_RESULT_PEER_KEY_REQUIRED);
  EXPECT_EQ(peers.size(), 1);
}
TEST_F(ServerAssociationTests, DestinationRevisionConflictAndStale) {
  ASSERT_EQ(dst(), 0);
  destination.AclRevision = 2;
  ASSERT_EQ(dst(), 0);
  int writes = config.writes;
  destination.AclRevision = 1;
  EXPECT_EQ(dst(), SUPLA_SUPLAN_RESULT_STALE_REVISION);
  destination.AclRevision = 2;
  destination.Resources[0].Permissions = 4;
  EXPECT_EQ(dst(), SUPLA_SUPLAN_RESULT_REVISION_CONFLICT);
  destination.Resources[0].Permissions = 1;
  destination.PeerKey[0] ^= 1;
  EXPECT_EQ(dst(), SUPLA_SUPLAN_RESULT_REVISION_CONFLICT);
  destination.AclRevision = 3;
  EXPECT_EQ(dst(), SUPLA_SUPLAN_RESULT_REVISION_CONFLICT);
  EXPECT_EQ(config.writes, writes);
}
TEST_F(ServerAssociationTests, DestinationGenerationAndRootReplacement) {
  destination.AclRevision = 50;
  ASSERT_EQ(dst(), 0);
  ++destination.PeerContext.PeerGeneration;
  destination.AclRevision = 1;
  destination.PeerKey[0] ^= 1;
  ASSERT_EQ(dst(), 0);
  EXPECT_EQ(peers.get(0)->aclRevision, 1u);
  --destination.PeerContext.PeerGeneration;
  EXPECT_EQ(dst(), SUPLA_SUPLAN_RESULT_STALE_GENERATION);
  ++destination.PeerContext.RootEpoch;
  EXPECT_EQ(dst(), 0);  // No generation ordering across root epochs.
}
TEST_F(ServerAssociationTests, DestinationRebootRestoresCredentialAndExpected) {
  ASSERT_EQ(dst(), 0);
  reboot();
  ASSERT_EQ(peers.size(), 1);
  EXPECT_EQ(std::memcmp(peers.get(0)->peerKey, destination.PeerKey, 32), 0);
  EXPECT_TRUE(peers.authorize(0, {1, 601}, 1));
  EXPECT_FALSE(peers.authorize(0, {1, 602}, 1));
  destination.PeerKeySize = 0;
  EXPECT_EQ(dst(), 0);
}
TEST_F(ServerAssociationTests,
       CommitFailurePreservesRuntimeButLaterCommitCanSaveCandidate) {
  ASSERT_EQ(dst(), 0);
  auto before = config.blob("sl-peer-0");
  destination.AclRevision = 2;
  destination.Resources[0].Permissions = 4;
  config.failCommit = true;
  EXPECT_EQ(dst(), SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR);
  EXPECT_EQ(peers.get(0)->aclRevision, 1u);
  EXPECT_TRUE(peers.authorize(0, {1, 601}, 1));
  EXPECT_FALSE(peers.authorize(0, {1, 601}, 4));
  EXPECT_NE(config.blob("sl-peer-0"), before);
  config.failCommit = false;
  ASSERT_TRUE(config.commit());
  reboot();
  EXPECT_EQ(peers.get(0)->aclRevision, 2u);
  EXPECT_TRUE(peers.authorize(0, {1, 601}, 4));
}
TEST_F(ServerAssociationTests, FirstWriteFailureDoesNotActivateAssociation) {
  config.failWrite = true;
  EXPECT_EQ(src(), SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR);
  EXPECT_EQ(peers.size(), 0);
  EXPECT_EQ(PeerStoreTest::size(config, "sl-peer-0"), -1);
  config.failWrite = false;
  EXPECT_EQ(src(), 0);
}
TEST_F(ServerAssociationTests, FailedCommitRetriesThroughNormalWritePath) {
  ASSERT_EQ(src(), 0);
  source.AclRevision = 2;
  config.failCommit = true;
  EXPECT_EQ(src(), SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR);
  EXPECT_EQ(peers.get(0)->aclRevision, 1u);
  const int writes = config.writes;
  config.failCommit = false;
  ASSERT_EQ(src(), 0);
  EXPECT_EQ(config.writes, writes + 1);
  EXPECT_EQ(peers.get(0)->aclRevision, 2u);
  EXPECT_EQ(src(), 0);
  EXPECT_EQ(config.writes, writes + 1);
  reboot();
  EXPECT_EQ(peers.get(0)->aclRevision, 2u);
}

TEST_F(ServerAssociationTests, RevokeAfterFailedFirstCommitSurvivesReboot) {
  config.failCommit = true;
  ASSERT_EQ(dst(), SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR);
  ASSERT_EQ(peers.size(), 0);
  config.failCommit = false;
  ASSERT_TRUE(config.commit());  // An unrelated save persists the grant.

  ++destination.AclRevision;
  destination.PeerKeySize = 0;
  destination.ResourceCount = 0;
  config.failCommit = true;
  EXPECT_EQ(dst(), SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR);
  config.failCommit = false;
  ASSERT_EQ(dst(), SUPLA_SUPLAN_RESULT_OK);
  reboot();
  EXPECT_EQ(peers.size(), 0);
}

TEST_F(ServerAssociationTests, StoredGrantRejectsStaleRevocationWithoutPeer) {
  destination.PeerContext.PeerGeneration = 2;
  destination.AclRevision = 5;
  config.failCommit = true;
  ASSERT_EQ(dst(), SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR);
  ASSERT_EQ(peers.size(), 0);
  config.failCommit = false;
  ASSERT_TRUE(config.commit());
  const int writes = config.writes;

  destination.PeerKeySize = 0;
  destination.ResourceCount = 0;
  destination.PeerContext.PeerGeneration = 1;
  destination.AclRevision = 6;
  EXPECT_EQ(dst(), SUPLA_SUPLAN_RESULT_STALE_GENERATION);
  destination.PeerContext.PeerGeneration = 2;
  destination.AclRevision = 4;
  EXPECT_EQ(dst(), SUPLA_SUPLAN_RESULT_STALE_REVISION);
  destination.AclRevision = 5;
  EXPECT_EQ(dst(), SUPLA_SUPLAN_RESULT_REVISION_CONFLICT);
  EXPECT_EQ(config.writes, writes);

  destination.AclRevision = 6;
  ASSERT_EQ(dst(), SUPLA_SUPLAN_RESULT_OK);
  reboot();
  EXPECT_EQ(peers.size(), 0);
}

TEST_F(ServerAssociationTests, RevokeCannotIgnoreUnreadableWholeStore) {
  ASSERT_EQ(src(), SUPLA_SUPLAN_RESULT_OK);
  source.AclRevision = 2;
  source.AclEntryCount = 0;
  config.failBlobSize = true;
  config.failErase = true;
  const int commits = config.writes;
  const int erases = config.erases;
  EXPECT_EQ(src(), SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR);
  EXPECT_EQ(config.erases, erases);
  EXPECT_EQ(config.writes, commits);
  ASSERT_EQ(peers.size(), 1);
  EXPECT_TRUE(peers.authorize(0, {1, 501}, kPermissionRead));
  config.failBlobSize = false;
  reboot();
  ASSERT_EQ(peers.size(), 1);
  // Retry works even while the size query still fails; removal owns its result.
  config.failBlobSize = true;
  config.failErase = false;
  EXPECT_EQ(src(), SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR);
  config.failBlobSize = false;
  ASSERT_EQ(src(), SUPLA_SUPLAN_RESULT_OK);
  EXPECT_EQ(peers.size(), 0);
  config.failBlobSize = false;
  reboot();
  EXPECT_EQ(peers.size(), 0);
}

TEST_F(ServerAssociationTests,
       FailedReplacementWriteRetainsRightsAndRetryRemovesRecord) {
  ASSERT_EQ(dst(), 0);
  destination.AclRevision = 2;
  destination.ResourceCount = 0;
  config.failWrite = true;
  EXPECT_EQ(dst(), SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR);
  ASSERT_EQ(peers.size(), 1);
  EXPECT_EQ(peers.get(0)->aclRevision, 1u);
  config.failWrite = false;
  config.failCommit = true;
  EXPECT_EQ(dst(), SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR);
  ASSERT_EQ(peers.size(), 1);
  config.failCommit = false;
  EXPECT_EQ(dst(), SUPLA_SUPLAN_RESULT_OK);
  EXPECT_EQ(peers.size(), 0);
  reboot();
  EXPECT_EQ(peers.size(), 0);
}

TEST_F(ServerAssociationTests,
       SourceEmptyCleanupReclaimsAndReplayDoesNotAllocate) {
  ASSERT_EQ(src(), 0);
  source.AclRevision = 2;
  source.AclEntryCount = 0;
  EXPECT_EQ(src(), 0);
  EXPECT_EQ(peers.size(), 0);
  EXPECT_EQ(PeerStoreTest::size(config, "sl-peer-0"), -1);
  int writes = config.writes;
  EXPECT_EQ(src(), 0);
  EXPECT_EQ(config.writes, writes);
  source.PeerContext.PeerGeneration = 2;
  source.AclRevision = 1;
  source.AclEntryCount = 1;
  EXPECT_EQ(src(), 0);
  EXPECT_EQ(peers.size(), 1);
  EXPECT_EQ(config.blob("sl-peer-0").size(), 42u);
}
TEST_F(ServerAssociationTests, DestinationEmptyCleanupWithoutCredential) {
  ASSERT_EQ(dst(), 0);
  ++destination.PeerContext.PeerGeneration;
  destination.AclRevision = 1;
  destination.PeerKeySize = 0;
  destination.ResourceCount = 0;
  EXPECT_EQ(dst(), 0);
  EXPECT_EQ(peers.size(), 0);
  EXPECT_EQ(PeerStoreTest::size(config, "sl-peer-0"), -1);
  int writes = config.writes;
  EXPECT_EQ(dst(), 0);
  EXPECT_EQ(config.writes, writes);
  reboot();
  EXPECT_EQ(peers.size(), 0);
}
TEST_F(ServerAssociationTests, EmptyCleanupOfNeverInstalledPeerDoesNotWrite) {
  source.AclEntryCount = 0;
  destination.PeerKeySize = 0;
  destination.ResourceCount = 0;
  int writes = config.writes;
  EXPECT_EQ(src(), 0);
  EXPECT_EQ(dst(), 0);
  EXPECT_EQ(peers.size(), 0);
  EXPECT_EQ(config.writes, writes);
}
TEST_F(ServerAssociationTests,
       RemovalOfMiddlePeerPreservesIndexesAndRecoversSlot) {
  for (uint32_t peer = 202; peer <= 204; ++peer) {
    source.PeerContext.DestinationNodeId = peer;
    ASSERT_EQ(src(), 0);
  }
  auto last = *peers.get(2);
  source.PeerContext.DestinationNodeId = 203;
  source.AclRevision = 2;
  source.AclEntryCount = 0;
  ASSERT_EQ(src(), 0);
  EXPECT_EQ(peers.size(), 2);
  EXPECT_EQ(peers.get(1), nullptr);
  ASSERT_NE(peers.get(2), nullptr);
  EXPECT_EQ(std::memcmp(peers.get(2)->contextBytes, last.contextBytes, 27), 0);
  EXPECT_TRUE(peers.authorize(0, {1, 501}, 1));
  EXPECT_TRUE(peers.authorize(2, {1, 501}, 1));
  source.PeerContext.DestinationNodeId = 205;
  source.AclRevision = 1;
  source.AclEntryCount = 1;
  ASSERT_EQ(src(), 0);
  PeerContext context = {};
  ASSERT_TRUE(decodePeerContext(peers.get(1)->contextBytes, &context));
  EXPECT_EQ(context.destination.nodeId, 205u);
  reboot();
  EXPECT_EQ(peers.size(), 3);
}
TEST_F(ServerAssociationTests,
       RemovedPeerHasNoLocateHandshakeRetryOrRecoveryState) {
  ASSERT_EQ(dst(), 0);
  ASSERT_TRUE(runtime.requestRead(0, {1, 601}));
  runtime.iterate();
  EXPECT_GT(runtime.poolDiagnostics().locates.used, 0);
  destination.AclRevision = 2;
  destination.ResourceCount = 0;
  destination.PeerKeySize = 0;
  ASSERT_EQ(dst(), 0);
  auto pools = runtime.poolDiagnostics();
  EXPECT_EQ(pools.sessions.used, 0);
  EXPECT_EQ(pools.pending.used, 0);
  EXPECT_EQ(pools.locates.used, 0);
  EXPECT_EQ(pools.interests.used, 0);
  EXPECT_EQ(pools.retries.used, 0);
  EXPECT_EQ(pools.deferredEvents.used, 0);
  EXPECT_FALSE(runtime.recoveryStatus(0).active);
  runtime.iterate();
  EXPECT_FALSE(runtime.requestRead(0, {1, 601}));
}
TEST_F(ServerAssociationTests,
       PeerCapacityAtomicAndEmptyCleanupAtFullCapacity) {
  for (unsigned i = 0; i < SUPLAN_MAX_PERSISTENT_PEERS; ++i) {
    source.PeerContext.DestinationNodeId = 202 + i;
    ASSERT_EQ(src(), 0);
  }
  int writes = config.writes;
  source.PeerContext.DestinationNodeId = 999;
  EXPECT_EQ(src(), SUPLA_SUPLAN_RESULT_CAPACITY_EXCEEDED);
  EXPECT_EQ(peers.size(), SUPLAN_MAX_PERSISTENT_PEERS);
  EXPECT_EQ(config.writes, writes);
  source.AclEntryCount = 0;
  EXPECT_EQ(src(), 0);
  EXPECT_EQ(config.writes, writes);
  source.PeerContext.DestinationNodeId = 203;
  source.AclRevision = 2;
  EXPECT_EQ(src(), 0);
  source.PeerContext.DestinationNodeId = 999;
  source.AclRevision = 1;
  source.AclEntryCount = 1;
  EXPECT_EQ(src(), 0);
}
TEST_F(ServerAssociationTests, ExpectedCapacityRejectsWholeReplacement) {
  unsigned remaining = SUPLAN_MAX_TOTAL_EXPECTED_ENTRIES;
  unsigned peer = 202;
  while (remaining) {
    unsigned count = remaining > 89 ? 89 : remaining;
    destination.PeerContext.SourceNodeId = peer++;
    destination.ResourceCount = count;
    for (unsigned i = 0; i < count; ++i) {
      destination.Resources[i] = {1, 601 + i, 1};
    }
    ASSERT_EQ(dst(), 0);
    remaining -= count;
  }
  int writes = config.writes;
  ++destination.AclRevision;
  ++destination.ResourceCount;
  destination.Resources[destination.ResourceCount - 1] = {1, 900, 1};
  EXPECT_EQ(dst(), SUPLA_SUPLAN_RESULT_CAPACITY_EXCEEDED);
  EXPECT_EQ(peers.entryCount(true), SUPLAN_MAX_TOTAL_EXPECTED_ENTRIES);
  EXPECT_EQ(config.writes, writes);
}
TEST_F(ServerAssociationTests, AclAndExpectedUseIndependentCapacityPools) {
  source.AclEntryCount = 2;
  source.Acl[1] = {2, 101, 1};
  for (unsigned i = 0; i < SUPLAN_MAX_PERSISTENT_PEERS / 2; ++i) {
    source.PeerContext.DestinationNodeId = 300 + i;
    ASSERT_EQ(src(), 0);
  }
  unsigned remaining = SUPLAN_MAX_TOTAL_EXPECTED_ENTRIES;
  unsigned peer = 202;
  while (remaining) {
    unsigned count = remaining > 89 ? 89 : remaining;
    destination.PeerContext.SourceNodeId = peer++;
    destination.ResourceCount = count;
    for (unsigned i = 0; i < count; ++i) {
      destination.Resources[i] = {1, 601 + i, 1};
    }
    ASSERT_EQ(dst(), 0);
    remaining -= count;
  }
  EXPECT_EQ(peers.entryCount(true), SUPLAN_MAX_TOTAL_EXPECTED_ENTRIES);
  EXPECT_EQ(peers.entryCount(false), SUPLAN_MAX_PERSISTENT_PEERS);
  reboot();
  EXPECT_EQ(peers.entryCount(true), SUPLAN_MAX_TOTAL_EXPECTED_ENTRIES);
}
TEST_F(ServerAssociationTests, SourceAclCapacityRejectsWholeReplacement) {
  auto extra = new Supla::Channel(8);
  ASSERT_TRUE(identity.registrationStarted());
  identity.registrationSucceeded();
  TSD_SuplaDeviceIdentities snapshot = {};
  snapshot.DeviceId = 101;
  snapshot.ChannelCount = 2;
  snapshot.ChannelId[0] = 501;
  snapshot.ChannelId[1] = 502;
  ASSERT_EQ(identity.accept(snapshot).Result, 0);
  identity.syncDone();
  source.AclEntryCount = 2;
  source.Acl[1] = {2, 101, 1};
  for (unsigned i = 0; i < SUPLAN_MAX_PERSISTENT_PEERS; ++i) {
    source.PeerContext.DestinationNodeId = 300 + i;
    ASSERT_EQ(src(), 0);
  }
  EXPECT_EQ(peers.entryCount(false), SUPLAN_MAX_TOTAL_ACL_ENTRIES);
  int writes = config.writes;
  source.AclEntryCount = 3;
  source.Acl[1] = {1, 502, 1};
  source.Acl[2] = {2, 101, 1};
  source.AclRevision = 2;
  EXPECT_EQ(src(), SUPLA_SUPLAN_RESULT_CAPACITY_EXCEEDED);
  EXPECT_EQ(peers.entryCount(false), SUPLAN_MAX_TOTAL_ACL_ENTRIES);
  EXPECT_EQ(config.writes, writes);
  associations.load(nullptr, nullptr);
  identity.load(nullptr);
  delete extra;
}
TEST_F(ServerAssociationTests, CorruptOrUnknownRecordDoesNotRestore) {
  ASSERT_EQ(dst(), 0);
  auto blob = config.blob("sl-peer-0");
  blob[0] = 99;
  ASSERT_TRUE(PeerStoreTest::write(config,
                                   "sl-peer-0",
                                   reinterpret_cast<const char *>(blob.data()),
                                   blob.size()));
  ASSERT_TRUE(config.commit());
  reboot();
  EXPECT_EQ(peers.size(), 0);
  destination.PeerKeySize = 0;
  EXPECT_EQ(dst(), SUPLA_SUPLAN_RESULT_PEER_KEY_REQUIRED);
}
TEST_F(ServerAssociationTests, RootRotationMakesSourceRuntimeIneligible) {
  ASSERT_EQ(src(), 0);
  auto record = config.blob("sl-peer-0");
  ASSERT_TRUE(identity.rotateRoot());
  EXPECT_FALSE(peers.authorize(0, {1, 501}, 1));
  PeerMaterial material = {};
  EXPECT_FALSE(peers.materialFor(0, &material));
  associations.identityChanged();
  EXPECT_EQ(peers.size(), 0);
  EXPECT_EQ(config.blob("sl-peer-0"), record);  // No unnecessary flash erase.
  reboot();
  EXPECT_EQ(peers.size(), 0);
}
TEST_F(ServerAssociationTests, RootRotationRegrantsFullPoolInReverseOrder) {
  source.AclEntryCount = 2;
  source.Acl[1] = {2, 101, 1};
  for (int peer = 0; peer < SUPLAN_MAX_PERSISTENT_PEERS; ++peer) {
    source.PeerContext.DestinationNodeId = 202 + peer;
    ASSERT_EQ(src(), SUPLA_SUPLAN_RESULT_OK);
  }
  ASSERT_TRUE(identity.rotateRoot());
  associations.identityChanged();
  EXPECT_EQ(peers.size(), 0);
  reboot();  // Old records are valid storage but ineligible for the new root.
  source.PeerContext.RootEpoch = identity.rootEpoch();
  source.PeerContext.PeerGeneration++;
  for (int peer = SUPLAN_MAX_PERSISTENT_PEERS - 1; peer >= 0; --peer) {
    source.PeerContext.DestinationNodeId = 202 + peer;
    ASSERT_EQ(src(), SUPLA_SUPLAN_RESULT_OK) << peer;
  }
  EXPECT_EQ(peers.size(), SUPLAN_MAX_PERSISTENT_PEERS);
  reboot();
  EXPECT_EQ(peers.size(), SUPLAN_MAX_PERSISTENT_PEERS);
}

TEST_F(ServerAssociationTests, ReloadSourceRightsReadsWholeStoreOnce) {
  ASSERT_EQ(src(), SUPLA_SUPLAN_RESULT_OK);
  source.PeerContext.DestinationNodeId++;
  ASSERT_EQ(src(), SUPLA_SUPLAN_RESULT_OK);
  ASSERT_EQ(dst(), SUPLA_SUPLAN_RESULT_OK);
  config.peerReads = 0;
  ASSERT_TRUE(ServerAssociations::reloadSourceRights(&identity));
  EXPECT_EQ(config.peerReads, 1);
}

TEST_F(ServerAssociationTests,
       TransitionBlocksDataButAllowsNewMapProvisioning) {
  ASSERT_EQ(src(), 0);
  ASSERT_TRUE(identity.forgetChannel(7));
  associations.identityChanged();
  EXPECT_FALSE(peers.authorize(0, {1, 501}, 1));
  source.Acl[0] = {2, 101, 1};
  source.AclRevision = 2;
  EXPECT_EQ(src(), 0);
  EXPECT_FALSE(peers.authorize(0, {2, 101}, 1));
}

class AssociationSrpc : public Supla::Protocol::SuplaSrpc {
 public:
  explicit AssociationSrpc(SuplaDeviceClass *device,
                           int protocol = SUPLA_SUPLAN_MIN_PROTO_VERSION)
      : SuplaSrpc(device, protocol) {
    setServerPort(2016);  // This fixture injects an established TLS session.
  }
  void prepare(void *handle, bool ready = true) {
    if (!client) setNetworkClient(new AuthenticatedClientStub);
    srpc = handle;
    registered = ready ? 1 : 0;
  }
  ~AssociationSrpc() { srpc = nullptr; }
};
TEST_F(ServerAssociationTests, SrpcDispatchesProductionSourceAndDestination) {
  SimpleTime time;
  testing::NiceMock<SrpcMock> wire;
  SuplaDeviceClass device;
  AssociationSrpc srpc(&device);
  srpc.serverIdentity().load(&config);
  Supla::Protocol::SupLan adapter(&device, &peers);
  adapter.attachRuntime(&runtime);
  adapter.attachServerAssociations(&associations);
  int handle = 0;
  srpc.prepare(&handle);
  source.Flags = 1;
  EXPECT_CALL(wire, srpc_getdata(&handle, testing::_, testing::_))
      .WillOnce([this](void *, TsrpcReceivedData *received, unsigned int) {
        received->call_id = SUPLA_SD_CALL_SET_SUPLAN_SOURCE_ASSOCIATION;
        received->data.sd_set_suplan_source_association = &source;
        return SUPLA_RESULT_TRUE;
      });
  EXPECT_CALL(wire, sourceAssociationResult(&handle, testing::_))
      .WillOnce(
          [this](void *, TDS_SuplaSetSuplanSourceAssociationResult *result) {
            EXPECT_EQ(result->Result, 0);
            EXPECT_EQ(result->PeerKeySize, 32);
            EXPECT_EQ(result->AclRevision, 1u);
            EXPECT_EQ(config.blob("sl-peer-0").size(), 42u);
            return 1;
          });
  Supla::messageReceived(
      &handle, 1, SUPLA_SD_CALL_SET_SUPLAN_SOURCE_ASSOCIATION, &srpc,
      SUPLA_SUPLAN_MIN_PROTO_VERSION);
  EXPECT_CALL(wire, srpc_getdata(&handle, testing::_, testing::_))
      .WillOnce([this](void *, TsrpcReceivedData *received, unsigned int) {
        received->call_id = SUPLA_SD_CALL_SET_SUPLAN_DESTINATION_ASSOCIATION;
        received->data.sd_set_suplan_destination_association = &destination;
        return SUPLA_RESULT_TRUE;
      });
  EXPECT_CALL(wire, destinationAssociationResult(&handle, testing::_))
      .WillOnce([this](void *,
                       TDS_SuplaSetSuplanDestinationAssociationResult *result) {
        EXPECT_EQ(result->Result, 0);
        EXPECT_EQ(result->PeerContext.SourceNodeId, 202u);
        EXPECT_EQ(config.blob("sl-peer-1").size(), 74u);
        return 1;
      });
  Supla::messageReceived(
      &handle, 1, SUPLA_SD_CALL_SET_SUPLAN_DESTINATION_ASSOCIATION, &srpc,
      SUPLA_SUPLAN_MIN_PROTO_VERSION);
}
TEST_F(ServerAssociationTests, SrpcVersionAndRegistrationGates) {
  SimpleTime time;
  testing::NiceMock<SrpcMock> wire;
  SuplaDeviceClass device;
  AssociationSrpc oldSrpc(&device, 28);
  AssociationSrpc current(&device);
  oldSrpc.serverIdentity().load(&config);
  current.serverIdentity().load(&config);
  int handle = 0;
  oldSrpc.prepare(&handle);
  current.prepare(&handle, false);
  EXPECT_CALL(wire, sourceAssociationResult(&handle, testing::_))
      .WillOnce([](void *, TDS_SuplaSetSuplanSourceAssociationResult *result) {
        EXPECT_EQ(result->Result, SUPLA_SUPLAN_RESULT_UNSUPPORTED);
        EXPECT_EQ(result->PeerKeySize, 0);
        return 1;
      })
      .WillOnce([](void *, TDS_SuplaSetSuplanSourceAssociationResult *result) {
        EXPECT_EQ(result->Result, SUPLA_SUPLAN_RESULT_INVALID_ARGUMENT);
        return 1;
      });
  oldSrpc.onSetSuplanSourceAssociation(&source);
  current.onSetSuplanSourceAssociation(&source);
  EXPECT_EQ(peers.size(), 0);
}

// Separate address spaces preserve the real SDK's singleton Channel topology.
// Both children use the production manager and adapter, with an in-memory UDP
// transport and no live Server.
class ProcessDatagrams : public DatagramPort {
 public:
  explicit ProcessDatagrams(int socket) : socket_(socket) {}
  bool sendUnicast(const Endpoint &, const uint8_t *data,
                   size_t size) override {
    return send(socket_, data, size, MSG_NOSIGNAL) ==
           static_cast<ssize_t>(size);
  }
  bool sendLocateMulticast(const uint8_t *data, size_t size) override {
    return sendUnicast({}, data, size);
  }
  int pollReceive(uint8_t *buffer, size_t capacity,
                  Endpoint *endpoint) override {
    *endpoint = {0x0100007f, 2017};
    int result = recv(socket_, buffer, capacity, MSG_DONTWAIT);
    if (result == 1 && buffer[0] == 0xfb) {
      metadataRequested = true;
      return 0;
    }
    if (result == 1 && buffer[0] == 0xfa) {
      metadataRestoreRequested = true;
      return 0;
    }
    // Harness barrier: finish READ delivery before testing credential cleanup.
    if (result == 1 && buffer[0] == 0xfc) {
      wakeRequested = true;
      return 0;
    }
    if (result == 1 && buffer[0] == 0xfd) {
      notificationRequested = true;
      return 0;
    }
    if (result == 1 && buffer[0] == 0xfe) {
      readReceived = true;
      return 0;
    }
    return result < 0 ? 0 : result;
  }
  size_t maxDatagramPayload() const override { return 250; }
  uint32_t nowMs() const override { return now; }
  uint32_t now = 0;
  bool readReceived = false;
  bool notificationRequested = false;
  bool wakeRequested = false;
  bool metadataRequested = false;
  bool metadataRestoreRequested = false;

 private:
  int socket_;
};
void countState(void *context, Supla::Protocol::SupLanApplicationEvent event,
                uint8_t, const ResourceId &resource, uint32_t,
                const uint8_t *payload, size_t size) {
  if (event == Supla::Protocol::kSupLanRemoteState && resource.id == 501 &&
      size == sizeof(TDS_SuplaDeviceChannel_E)) {
    TDS_SuplaDeviceChannel_E snapshot;
    std::memcpy(&snapshot, payload, sizeof(snapshot));
    double temperature = 0;
    std::memcpy(&temperature, snapshot.value, sizeof(temperature));
    if (snapshot.Number == 0xff &&
        ((snapshot.Type == SUPLA_CHANNELTYPE_RELAY && snapshot.value[0] == 1) ||
         (snapshot.Type == SUPLA_CHANNELTYPE_THERMOMETER &&
          temperature == 21.75))) ++*static_cast<int *>(context);
  }
}
using ProvisionedDeadline = std::chrono::steady_clock::time_point;
ProvisionedDeadline provisionedDeadline() {
  return std::chrono::steady_clock::now() + std::chrono::seconds(5);
}

// Preserve packet boundaries and keep queued packets readable after peer exit,
// even if the other endpoint attempts a send before receiving them.
constexpr int kProvisionedSocketType = SOCK_SEQPACKET;

int runProvisionedEndpoint(int socket, bool isSource, bool rebootEndpoint,
                           ProvisionedDeadline deadline,
                           bool hvacConsumer = false,
                           bool delayCompletionPastDeadline = false) {
  Supla::Channel::resetToDefaults();
  Supla::RegisterDevice::resetToDefaults();
  SimpleTime clock;
  OutputSimulator output;
  std::unique_ptr<Supla::Channel> channel;
  std::unique_ptr<Supla::Control::HvacBase> hvac;
  if (hvacConsumer && !isSource) {
    hvac.reset(new Supla::Control::HvacBase(&output));
    hvac->getChannel()->setDefault(SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
    hvac->onInit();
  } else {
    channel.reset(new Supla::Channel(7));
    channel->setType(hvacConsumer ? SUPLA_CHANNELTYPE_THERMOMETER
                                  : SUPLA_CHANNELTYPE_RELAY);
    if (hvacConsumer) {
      channel->setDefault(SUPLA_CHANNELFNC_THERMOMETER);
      channel->setNewValue(21.75);
    }
    else channel->setNewValue(true);
  }
  AssociationConfig config;
  if (hvac) {
    hvac->onLoadConfig(nullptr);
    hvac->setWeeklyScheduleStartupDelay(false);
  }
  ServerIdentity identity;
  identity.load(&config);
  if (!identity.registrationStarted()) return 1;
  identity.registrationSucceeded();
  TSD_SuplaDeviceIdentities snapshot = {};
  snapshot.DeviceId = isSource ? 101 : 202;
  snapshot.ChannelCount = 1;
  snapshot.ChannelId[0] = isSource ? 501 : 601;
  if (identity.accept(snapshot).Result) return 2;
  identity.syncDone();
  PeerTable peers;
  OpenSslCryptoPort crypto;
  ProcessDatagrams datagrams(socket);
  int states = 0;
  Supla::Protocol::SupLan adapter(nullptr, &peers, countState,
                                  &states);
  Runtime runtime(&crypto, &datagrams, &adapter, &peers,
                  {kNodeIdDevice, static_cast<uint32_t>(snapshot.DeviceId)},
                  SUPLA_SUPLAN_MIN_PROTO_VERSION);
  ServerAssociations associations(&peers, &runtime);
  adapter.attachRuntime(&runtime);
  adapter.attachServerAssociations(&associations);
  associations.load(&config, &identity);
  TDS_SuplaSetSuplanSourceAssociationResult key = {};
  TSDS_SuplaSetSuplanSourceAssociation source = {};
  source.PeerContext = {1, 0, 1, 101, 1, 202, identity.rootEpoch(), 1};
  source.AclRevision = 1;
  source.Flags = 1;
  source.AclEntryCount = 1;
  source.Acl[0] = {1, 501, 1};
  if (isSource) {
    key = associations.accept(source);
    if (key.Result || key.PeerKeySize != 32) return 3;
    if (send(socket, &key, sizeof(key), 0) != sizeof(key)) return 4;
  } else {
    if (recv(socket, &key, sizeof(key), 0) != sizeof(key)) return 5;
    TSDS_SuplaSetSuplanDestinationAssociation request = {};
    request.PeerContext = key.PeerContext;
    request.AclRevision = 1;
    request.PeerKeySize = 32;
    std::memcpy(request.PeerKey, key.PeerKey, 32);
    request.ResourceCount = 1;
    request.Resources[0] = {1, 501, 1};
    if (associations.accept(request).Result) return 6;
  }
  if (hvac) {
    TChannelConfig_HVAC wire;
    hvac->copyFullChannelConfigTo(&wire);
    wire.MainThermometerChannelId = 501;
    wire.AuxThermometerChannelId = 0;
    wire.BinarySensorChannelId = 0;
    wire.MasterThermostatChannelId = 0;
    wire.PumpSwitchChannelId = 0;
    wire.HeatOrColdSourceSwitchChannelId = 0;
    TSD_ChannelConfig request = {};
    request.Func = SUPLA_CHANNELFNC_HVAC_THERMOSTAT;
    request.ConfigSize = sizeof(wire);
    std::memcpy(request.Config, &wire, sizeof(wire));
    if (hvac->handleChannelConfig(&request, false) != SUPLA_CONFIG_RESULT_TRUE)
      return 15;
    hvac->iterateAlways();
    hvac->setTemperatureSetpointHeat(2500);
    hvac->setTargetMode(SUPLA_HVAC_MODE_HEAT);
  }
  if (rebootEndpoint) {
    if (!config.commit()) return 36;
    associations.load(nullptr, nullptr);
    identity.load(nullptr);
    if (hvac) {
      hvac.reset();
      if (adapter.remoteResources()->consumerCount() ||
          adapter.remoteResources()->resourceCount()) return 23;
      Supla::Channel::resetToDefaults();
      Supla::RegisterDevice::resetToDefaults();
      hvac.reset(new Supla::Control::HvacBase(&output));
    }
    config.reboot();
    identity.load(&config);
    associations.load(&config, &identity);
    if (hvac) {
      hvac->onLoadConfig(nullptr);
      hvac->onInit();
      hvac->setWeeklyScheduleStartupDelay(false);
      hvac->iterateAlways();
      hvac->setTemperatureSetpointHeat(2500);
      hvac->setTargetMode(SUPLA_HVAC_MODE_HEAT);
    }
  }
  if (!isSource && !hvac && !runtime.requestRead(0, {1, 501})) return 7;
  bool requestedNotification = false;
  bool publishedNotification = false;
  bool requestedWake = false;
  bool publishedWake = false;
  bool requestedMetadata = false;
  bool requestedMetadataRestore = false;
  bool publishedMetadata = false;
  bool publishedMetadataRestore = false;
  const auto completionDeadline = deadline + std::chrono::seconds(2);
  auto stopAt = deadline;
  // Keep the shared deadline for the exchange. Once the Source has answered
  // the final request, give Destination time to send its completion marker.
  while (std::chrono::steady_clock::now() < stopAt) {
    usleep(1000);
    datagrams.now += 5;
    clock.advance(5);
    if (hvac) hvac->iterateAlways();
    adapter.iterate(datagrams.now);
    if (isSource && hvacConsumer && datagrams.notificationRequested &&
        !publishedNotification) {
      channel->setNewValue(22.5);
      const bool pending = channel->isUpdateReady();
      uint8_t raw[8];
      channel->fillRawValue(raw);
      adapter.sendChannelValueChanged(7, reinterpret_cast<int8_t *>(raw), 0, 0);
      if (channel->isUpdateReady() != pending) return 16;
      publishedNotification = true;
    }
    if (isSource && hvacConsumer && datagrams.wakeRequested && !publishedWake) {
      channel->setNewValue(24.0);
      adapter.beginWake(200);
      publishedWake = true;
    }
    if (isSource && hvacConsumer && datagrams.metadataRequested &&
        !publishedMetadata) {
      channel->setDefaultFunction(SUPLA_CHANNELFNC_BINARY_SENSOR);
      publishedMetadata = true;
    }
    if (isSource && hvacConsumer && datagrams.metadataRestoreRequested &&
        !publishedMetadataRestore) {
      channel->setDefaultFunction(SUPLA_CHANNELFNC_THERMOMETER);
      publishedMetadataRestore = true;
    }
    if (isSource && (hvacConsumer ? publishedMetadataRestore :
                                    runtime.diagnostics().readDispatched)) {
      stopAt = completionDeadline;
    }
    if (!isSource && states && runtime.poolDiagnostics().sessions.used) {
      if (hvac) {
        if (!requestedNotification) {
          if (hvac->getPrimaryTemp() != 2175 ||
              !hvac->getChannel()->isHvacFlagHeating()) continue;
          if (!adapter.remoteResources()->consume({1000, {1, 501}, 1}))
            return 17;
          uint8_t publish = 0xfd;
          if (send(socket, &publish, sizeof(publish), MSG_NOSIGNAL) !=
              sizeof(publish))
            return 18;
          requestedNotification = true;
          continue;
        }
        if (!requestedWake) {
          if (hvac->getPrimaryTemp() != 2250) continue;
          uint8_t wake = 0xfc;
          if (send(socket, &wake, sizeof(wake), MSG_NOSIGNAL) != sizeof(wake))
            return 24;
          requestedWake = true;
          continue;
        }
        if (!requestedMetadata) {
          if (hvac->getPrimaryTemp() != 2400) continue;
          uint8_t metadata = 0xfb;
          if (send(socket, &metadata, 1, MSG_NOSIGNAL) != 1) return 25;
          requestedMetadata = true;
          continue;
        }
        if (!requestedMetadataRestore) {
          if (hvac->getPrimaryTemp() != INT16_MIN) continue;
          uint8_t metadata = 0xfa;
          if (send(socket, &metadata, 1, MSG_NOSIGNAL) != 1) return 26;
          requestedMetadataRestore = true;
          continue;
        }
        if (hvac->getPrimaryTemp() != 2400) continue;
        adapter.remoteResources()->remove(1000);
        TChannelConfig_HVAC wire;
        int wireSize = 0;
        hvac->fillChannelConfig(&wire, &wireSize, SUPLA_CONFIG_TYPE_DEFAULT);
        if (wireSize != sizeof(wire)) return 19;
        wire.MainThermometerChannelId = 502;
        TSD_ChannelConfig update = {};
        update.Func = SUPLA_CHANNELFNC_HVAC_THERMOSTAT;
        update.ConfigSize = sizeof(wire);
        std::memcpy(update.Config, &wire, sizeof(wire));
        if (hvac->handleChannelConfig(&update, false) !=
                SUPLA_CONFIG_RESULT_TRUE ||
            hvac->getPrimaryTemp() != INT16_MIN ||
            adapter.remoteResources()->resourceCount() != 1 ||
            adapter.remoteResources()->access({1, 502}) !=
                Supla::Device::RemoteAccess::PENDING)
          return 20;
        wire.MainThermometerChannelId = 0;
        std::memcpy(update.Config, &wire, sizeof(wire));
        if (hvac->handleChannelConfig(&update, false) !=
                SUPLA_CONFIG_RESULT_TRUE ||
            hvac->getPrimaryTemp() != INT16_MIN ||
            adapter.remoteResources()->consumerCount() != 0)
          return 21;
      }
      uint8_t complete = 0xfe;
      if (delayCompletionPastDeadline) {
        std::this_thread::sleep_until(deadline +
                                      std::chrono::milliseconds(100));
      }
      if (send(socket, &complete, sizeof(complete), MSG_NOSIGNAL) !=
          sizeof(complete))
        return 14;
      return 0;
    }
    if (isSource && datagrams.readReceived &&
        runtime.diagnostics().readDispatched) {
      if (!runtime.poolDiagnostics().sessions.used ||
          !runtime.poolDiagnostics().interests.used)
        return 8;
      if (hvacConsumer && runtime.diagnostics().readDispatched != 1)
        return 22;
      source.Flags = 0;
      source.AclRevision = 2;
      source.Acl[0].Permissions = 2;
      if (associations.accept(source).Result ||
          runtime.poolDiagnostics().sessions.used != 1 ||
          runtime.poolDiagnostics().interests.used != 1)
        return 12;
      source.PeerContext.PeerGeneration = 2;
      source.AclRevision = 1;
      source.Acl[0].Permissions = 1;
      if (associations.accept(source).Result ||
          runtime.poolDiagnostics().sessions.used ||
          runtime.poolDiagnostics().interests.used)
        return 13;
      // Reclaim the new generation after clearing REAL session and interest.
      source.Flags = 0;
      source.AclRevision = 2;
      source.AclEntryCount = 0;
      if (associations.accept(source).Result) return 9;
      auto pools = runtime.poolDiagnostics();
      if (pools.peers.used || pools.sessions.used || pools.interests.used ||
          pools.pending.used || pools.retries.used)
        return 10;
      return 0;
    }
  }
  std::fprintf(stderr,
      "Provisioned endpoint timeout: source=%d reboot=%d hvac=%d "
      "clock=%u states=%d reads=%u complete=%d "
      "notification=%d/%d wake=%d/%d metadata=%d/%d restore=%d/%d\n",
      isSource, rebootEndpoint, hvacConsumer, datagrams.now, states,
      runtime.diagnostics().readDispatched, datagrams.readReceived,
      datagrams.notificationRequested, requestedNotification,
      datagrams.wakeRequested, requestedWake,
      datagrams.metadataRequested, requestedMetadata,
      datagrams.metadataRestoreRequested, requestedMetadataRestore);
  return 11;
}
TEST(SupLanProvisionedRead,
     ProductionAssociationFeedsSessionAndRealChannelRead) {
  for (int rebootMode = 0; rebootMode < 3; ++rebootMode) {
    int sockets[2];
    ASSERT_EQ(socketpair(AF_UNIX, kProvisionedSocketType, 0, sockets), 0);
    timeval timeout = {2, 0};
    for (int socket : sockets) {
      ASSERT_EQ(setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, &timeout,
                           sizeof(timeout)),
                0);
    }
    const auto deadline = provisionedDeadline();
    pid_t source = fork();
    ASSERT_GE(source, 0);
    if (source == 0) {
      close(sockets[1]);
      _exit(runProvisionedEndpoint(sockets[0], true, rebootMode == 1,
                                    deadline));
    }
    pid_t destination = fork();
    ASSERT_GE(destination, 0);
    if (destination == 0) {
      close(sockets[0]);
      _exit(runProvisionedEndpoint(sockets[1], false, rebootMode == 2,
                                    deadline));
    }
    close(sockets[0]);
    close(sockets[1]);
    int sourceStatus = 0;
    int destinationStatus = 0;
    ASSERT_EQ(waitpid(source, &sourceStatus, 0), source);
    ASSERT_EQ(waitpid(destination, &destinationStatus, 0), destination);
    ASSERT_TRUE(WIFEXITED(sourceStatus));
    ASSERT_TRUE(WIFEXITED(destinationStatus));
    EXPECT_EQ(WEXITSTATUS(sourceStatus), 0) << "reboot mode " << rebootMode;
    EXPECT_EQ(WEXITSTATUS(destinationStatus), 0)
        << "reboot mode " << rebootMode;
  }
}
TEST(SupLanProvisionedRead,
     RemoteMainThermometerFeedsHvacAndReconstructsAfterRestart) {
  for (int rebootMode = 0; rebootMode < 3; ++rebootMode) {
    int sockets[2];
    ASSERT_EQ(socketpair(AF_UNIX, kProvisionedSocketType, 0, sockets), 0);
    timeval timeout = {2, 0};
    for (int socket : sockets) {
      ASSERT_EQ(setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, &timeout,
                           sizeof(timeout)),
                0);
    }
    const auto deadline = provisionedDeadline();
    pid_t source = fork();
    ASSERT_GE(source, 0);
    if (source == 0) {
      close(sockets[1]);
      _exit(runProvisionedEndpoint(sockets[0], true, rebootMode == 1,
                                    deadline, true));
    }
    pid_t destination = fork();
    ASSERT_GE(destination, 0);
    if (destination == 0) {
      close(sockets[0]);
      _exit(runProvisionedEndpoint(sockets[1], false, rebootMode == 2,
                                    deadline, true));
    }
    close(sockets[0]);
    close(sockets[1]);
    int sourceStatus = 0;
    int destinationStatus = 0;
    ASSERT_EQ(waitpid(source, &sourceStatus, 0), source);
    ASSERT_EQ(waitpid(destination, &destinationStatus, 0), destination);
    ASSERT_TRUE(WIFEXITED(sourceStatus));
    ASSERT_TRUE(WIFEXITED(destinationStatus));
    EXPECT_EQ(WEXITSTATUS(sourceStatus), 0) << "reboot mode " << rebootMode;
    EXPECT_EQ(WEXITSTATUS(destinationStatus), 0)
        << "reboot mode " << rebootMode;
  }
}

TEST(SupLanProvisionedRead, DelayedCompletionAfterSuccessfulHvacChecks) {
  int sockets[2];
  ASSERT_EQ(socketpair(AF_UNIX, kProvisionedSocketType, 0, sockets), 0);
  timeval timeout = {2, 0};
  for (int socket : sockets) {
    ASSERT_EQ(setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, &timeout,
                         sizeof(timeout)), 0);
  }
  const auto deadline = std::chrono::steady_clock::now() +
                        std::chrono::seconds(2);
  const auto source = fork();
  ASSERT_GE(source, 0);
  if (source == 0) {
    close(sockets[1]);
    _exit(runProvisionedEndpoint(sockets[0], true, false, deadline, true));
  }
  const auto destination = fork();
  ASSERT_GE(destination, 0);
  if (destination == 0) {
    close(sockets[0]);
    // Emulate descheduling after the real HVAC assertions, not packet loss
    // or fabricated state. The Source must still receive the final barrier.
    _exit(runProvisionedEndpoint(sockets[1], false, true, deadline,
                                  true, true));
  }
  close(sockets[0]);
  close(sockets[1]);
  int a = 0, b = 0;
  ASSERT_EQ(waitpid(source, &a, 0), source);
  ASSERT_EQ(waitpid(destination, &b, 0), destination);
  ASSERT_TRUE(WIFEXITED(a));
  ASSERT_TRUE(WIFEXITED(b));
  EXPECT_EQ(WEXITSTATUS(a), 0);
  EXPECT_EQ(WEXITSTATUS(b), 0);
}

TEST(SupLanProvisionedRead, CompletionSurvivesSendAfterDestinationCloses) {
  int sockets[2];
  ASSERT_EQ(socketpair(AF_UNIX, kProvisionedSocketType, 0, sockets), 0);
  ProcessDatagrams source(sockets[0]);
  const uint8_t complete = 0xfe;
  EXPECT_EQ(send(sockets[1], &complete, sizeof(complete), MSG_NOSIGNAL), 1);
  close(sockets[1]);

  const uint8_t retry = 0;
  EXPECT_FALSE(source.sendUnicast({}, &retry, sizeof(retry)));
  Endpoint ignored = {};
  uint8_t buffer[8] = {};
  source.pollReceive(buffer, sizeof(buffer), &ignored);
  EXPECT_TRUE(source.readReceived);
  close(sockets[0]);
}

// Automatic SDK bootstrap uses the same isolated process transport; all
// identity/credential records are provisioned through production acceptance.
int bootstrapSocket;
class BootstrapProcessUdp : public ProcessDatagrams,
                            public Supla::Protocol::SupLanTransportLifecycle {
 public:
  BootstrapProcessUdp() : ProcessDatagrams(bootstrapSocket) { latest = this; }
  bool networkReady(uint32_t) override { return true; }
  bool isOpen() const override { return opened; }
  bool open() override { opened = true; return true; }
  void close() override { opened = false; }
  static BootstrapProcessUdp *latest;
  bool opened = false;
};
BootstrapProcessUdp *BootstrapProcessUdp::latest = nullptr;
Supla::Device::SupLanStack *makeProcessBootstrap(SuplaDeviceClass *device,
                                                uint8_t version) {
  using Stack = Supla::Device::OwnedSupLanStack<OpenSslCryptoPort,
                                               BootstrapProcessUdp>;
  auto stack = Supla::Device::allocateSupLan<Stack>(device, version);
  if (stack && !stack->initialize()) {
    delete stack;
    return nullptr;
  }
  return stack;
}
class PendingBootstrapClient : public Supla::AsyncClient {
 public:
  ~PendingBootstrapClient() override { stop(); }
  int available() override { return 0; }
  int starts = 0;

 protected:
  ConnectResult startTransport(const char *, uint16_t) override {
    ++starts;
    return ConnectResult::Pending;
  }
  ConnectResult pollTransport() override { return ConnectResult::Pending; }
  void closeTransport() override {}
  bool transportConnected() override { return false; }
  int transmit(const uint8_t *, size_t) override { return -1; }
  int readImp(uint8_t *, size_t) override { return -1; }
};
int runAutomaticEndpoint(int socket, bool source, bool reboot,
                          bool pendingSrpc = false, bool controlMode = false) {
  Supla::Channel::resetToDefaults();
  Supla::RegisterDevice::resetToDefaults();
  SimpleTime time;
  testing::NiceMock<TimerMock> timer;
  testing::NiceMock<NetworkMockWithMac> network;
  EXPECT_CALL(network, isReady()).WillRepeatedly(testing::Return(true));
  AssociationConfig config;
  char guid[SUPLA_GUID_SIZE] = {1};
  char auth[SUPLA_AUTHKEY_SIZE] = {2};
  config.setGUID(guid);
  config.setAuthKey(auth);
  config.setSuplaServer("supla.example");
  config.setEmail("user@example.com");
  config.setSuplaCommProtocolEnabled(pendingSrpc);
  std::unique_ptr<Supla::Element> element;
  if (source && controlMode) {
    auto relay = new Supla::Control::VirtualRelay;
    relay->getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_POWERSWITCH);
    element.reset(relay);
  } else if (source) {
    auto thermometer = new Supla::Sensor::VirtualThermometer;
    thermometer->setValue(21.75);
    element.reset(thermometer);
  } else {
    element.reset(new Supla::Control::VirtualRelay);
  }
  bootstrapSocket = socket;
  Supla::Device::setSupLanFactoryForTest(makeProcessBootstrap);
  std::unique_ptr<SuplaDeviceClass> device;
  auto boot = [&]() {
    device.reset(new SuplaDeviceClass);
    return device->enableSupLan() &&
           device->begin(SUPLA_SUPLAN_MIN_PROTO_VERSION);
  };
  if (!boot()) return 30;
  auto identity = &device->getSrpcLayer()->serverIdentity();
  if (!identity->registrationStarted()) return 31;
  identity->registrationSucceeded();
  TSD_SuplaDeviceIdentities ids = {};
  ids.DeviceId = source ? 101 : 202;
  ids.ChannelCount = 1;
  ids.ChannelId[0] = source ? 501 : 601;
  if (identity->accept(ids).Result) return 32;
  identity->syncDone();
  auto adapter = [&]() -> Supla::Protocol::SupLan * {
    for (auto proto = Supla::Protocol::ProtocolLayer::first(); proto;
         proto = proto->next())
      if (proto->getSdc() == device.get() && proto->isSupLan())
        return static_cast<Supla::Protocol::SupLan *>(proto);
    return nullptr;
  };
  TDS_SuplaSetSuplanSourceAssociationResult key = {};
  if (source) {
    TSDS_SuplaSetSuplanSourceAssociation request = {};
    request.PeerContext = {1, 0, 1, 101, 1, 202, identity->rootEpoch(), 1};
    request.AclRevision = 1;
    request.Flags = SUPLA_SUPLAN_SOURCE_FLAG_RETURN_PEER_KEY;
    request.AclEntryCount = 1;
    request.Acl[0] = {1, 501, static_cast<uint8_t>(controlMode ? 2 : 1)};
    if (!adapter()->setSuplanSourceAssociation(request, &key) || key.Result)
      return 33;
    if (send(socket, &key, sizeof(key), 0) != sizeof(key)) return 34;
  } else {
    if (recv(socket, &key, sizeof(key), 0) != sizeof(key)) return 35;
    TSDS_SuplaSetSuplanDestinationAssociation request = {};
    request.PeerContext = key.PeerContext;
    request.AclRevision = 1;
    request.PeerKeySize = 32;
    std::memcpy(request.PeerKey, key.PeerKey, 32);
    request.ResourceCount = 1;
    request.Resources[0] = {1, 501,
                            static_cast<uint8_t>(controlMode ? 2 : 1)};
    TDS_SuplaSetSuplanDestinationAssociationResult result = {};
    if (!adapter()->setSuplanDestinationAssociation(request, &result) ||
        result.Result) return 36;
  }
  if (reboot) {
    device.reset();  // Fully tear down owned stack, retaining durable records.
    config.reboot();
    if (!boot()) return 37;
    identity = &device->getSrpcLayer()->serverIdentity();
    if (!identity->identityAvailable() || identity->serverDeviceId() !=
        ids.DeviceId) return 38;
  }
  PendingBootstrapClient *pendingClient = nullptr;
  if (pendingSrpc) {
    pendingClient = new PendingBootstrapClient;
    pendingClient->setTimeoutMs(60000);
    device->getSrpcLayer()->setNetworkClient(pendingClient);
  }
  Supla::RemoteChannel thermometer(501, controlMode
      ? Supla::CONTROL : Supla::READ);
  bool commanded = false;
  for (int step = 0; step < 1000; ++step) {
    usleep(1000);
    time.advance(5);
    BootstrapProcessUdp::latest->now = time.value;
    device->iterate();  // No second SupLAN runtime loop.
    if (pendingClient && pendingClient->starts > 1) return 41;
    if (source && BootstrapProcessUdp::latest->readReceived) {
      if (controlMode &&
          !static_cast<Supla::Control::VirtualRelay *>(element.get())->isOn())
        return 42;
      return pendingClient && pendingClient->starts != 1 ? 41 : 0;
    }
    bool on = false;
    const bool receivedControl = controlMode &&
        thermometer.state().getValueBool(&on) && on;
    if (!source && controlMode && !commanded &&
        thermometer.state().available()) {
      uint8_t value[8] = {1};
      commanded = thermometer.setValue(value);
    }
    if (!source && (controlMode ? receivedControl
                               : thermometer.state().temperature() == 21.75)) {
      if (pendingClient && pendingClient->starts != 1) return 41;
      uint8_t complete = 0xfe;
      if (send(socket, &complete, 1, 0) != 1) return 39;
      return 0;
    }
  }
  return 40;
}
TEST(SupLanProvisionedRead, AutomaticBootstrapReadsAndRestartsWithoutServer) {
  for (int mode = 0; mode < 3; ++mode) {
    int sockets[2];
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_DGRAM, 0, sockets), 0);
    timeval timeout = {2, 0};
    for (int socket : sockets)
      ASSERT_EQ(setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, &timeout,
                           sizeof(timeout)), 0);
    auto source = fork();
    ASSERT_GE(source, 0);
    if (!source) {
      close(sockets[1]);
      _exit(runAutomaticEndpoint(sockets[0], true, mode == 1));
    }
    auto destination = fork();
    ASSERT_GE(destination, 0);
    if (!destination) {
      close(sockets[0]);
      _exit(runAutomaticEndpoint(sockets[1], false, mode == 2));
    }
    close(sockets[0]);
    close(sockets[1]);
    int sourceStatus = 0;
    int destinationStatus = 0;
    ASSERT_EQ(waitpid(source, &sourceStatus, 0), source);
    ASSERT_EQ(waitpid(destination, &destinationStatus, 0), destination);
    ASSERT_TRUE(WIFEXITED(sourceStatus));
    ASSERT_TRUE(WIFEXITED(destinationStatus));
    EXPECT_EQ(WEXITSTATUS(sourceStatus), 0) << "mode " << mode;
    EXPECT_EQ(WEXITSTATUS(destinationStatus), 0) << "mode " << mode;
  }
}

void checkPendingSrpcDeviceLoop(bool controlMode) {
  int sockets[2];
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_DGRAM, 0, sockets), 0);
  timeval timeout = {2, 0};
  for (int socket : sockets)
    ASSERT_EQ(setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, &timeout,
                         sizeof(timeout)), 0);
  const auto source = fork();
  ASSERT_GE(source, 0);
  if (!source) {
    close(sockets[1]);
    _exit(runAutomaticEndpoint(sockets[0], true, false, true, controlMode));
  }
  const auto destination = fork();
  ASSERT_GE(destination, 0);
  if (!destination) {
    close(sockets[0]);
    _exit(runAutomaticEndpoint(sockets[1], false, false, true, controlMode));
  }
  close(sockets[0]);
  close(sockets[1]);
  int sourceStatus = 0, destinationStatus = 0;
  ASSERT_EQ(waitpid(source, &sourceStatus, 0), source);
  ASSERT_EQ(waitpid(destination, &destinationStatus, 0), destination);
  ASSERT_TRUE(WIFEXITED(sourceStatus));
  ASSERT_TRUE(WIFEXITED(destinationStatus));
  EXPECT_EQ(WEXITSTATUS(sourceStatus), 0);
  EXPECT_EQ(WEXITSTATUS(destinationStatus), 0);
}

TEST(SupLanProvisionedRead, AutomaticDeviceLoopReadsWhileSrpcIsPending) {
  checkPendingSrpcDeviceLoop(false);
}
TEST(SupLanProvisionedRead, AutomaticDeviceLoopControlsWhileSrpcIsPending) {
  checkPendingSrpcDeviceLoop(true);
}

// Simulate Server provisioning. Runtime, persistence and relay run in
// separate Device processes, including a Destination restart offline.
int runBindingEndpoint(int socket, bool source, bool restartDestination) {
  ::testing::NiceMock<DigitalInterfaceMock> io;
  Supla::Channel::resetToDefaults();
  Supla::RegisterDevice::resetToDefaults();
  SimpleTime clock;
  AssociationConfig config;
  Supla::Storage::SetConfigInstance(&config);
  OutputSimulator output;
  std::unique_ptr<Supla::Control::HvacBase> hvac;
  std::unique_ptr<Supla::Sensor::VirtualThermometer> thermometer;
  std::unique_ptr<Supla::Control::Relay> relay;
  if (source) {
    hvac.reset(new Supla::Control::HvacBase(&output));
    thermometer.reset(new Supla::Sensor::VirtualThermometer);
    hvac->getChannel()->setDefault(SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
    hvac->onLoadConfig(nullptr);
    hvac->onInit();
    hvac->setWeeklyScheduleStartupDelay(false);
    thermometer->setValue(21.75);
  } else {
    relay.reset(new Supla::Control::Relay(1));
    relay->getChannel()->setDefault(SUPLA_CHANNELFNC_PUMPSWITCH);
    relay->onLoadConfig(nullptr);
    relay->onInit();
  }
  ServerIdentity identity;
  identity.load(&config);
  if (!identity.registrationStarted()) return 1;
  identity.registrationSucceeded();
  TSD_SuplaDeviceIdentities ids = {};
  ids.DeviceId = source ? 101 : 202;
  ids.ChannelCount = source ? 2 : 1;
  ids.ChannelId[0] = source ? 501 : 601;
  ids.ChannelId[1] = 502;
  if (identity.accept(ids).Result) return 2;
  identity.syncDone();
  PeerTable peers;
  OpenSslCryptoPort crypto;
  ProcessDatagrams datagrams(socket);
  Supla::Protocol::SupLan adapter(nullptr, &peers);
  Runtime runtime(&crypto, &datagrams, &adapter, &peers,
                  {kNodeIdDevice, static_cast<uint32_t>(ids.DeviceId)},
                  SUPLA_SUPLAN_MIN_PROTO_VERSION);
  ServerAssociations associations(&peers, &runtime);
  adapter.attachRuntime(&runtime);
  adapter.attachServerAssociations(&associations);
  associations.load(&config, &identity);
  TDS_SuplaSetSuplanSourceAssociationResult key = {};
  if (source) {
    TSDS_SuplaSetSuplanSourceAssociation request = {};
    request.PeerContext = {1, 0, 1, 101, 1, 202, identity.rootEpoch(), 1};
    request.AclRevision = request.Flags = request.AclEntryCount = 1;
    request.Acl[0] = {1, 501, 1};
    key = associations.accept(request);
    if (key.Result || key.PeerKeySize != 32) return 3;
    if (send(socket, &key, sizeof(key), 0) != sizeof(key)) return 4;
    TChannelConfig_HVAC wire;
    hvac->copyFullChannelConfigTo(&wire);
    wire.MainThermometerChannelId = 502;
    wire.AuxThermometerChannelId = wire.BinarySensorChannelId = 0;
    wire.MasterThermostatChannelId = wire.HeatOrColdSourceSwitchChannelId = 0;
    wire.PumpSwitchChannelId = 601;
    TSD_ChannelConfig requestConfig = {};
    requestConfig.Func = SUPLA_CHANNELFNC_HVAC_THERMOSTAT;
    requestConfig.ConfigSize = sizeof(wire);
    std::memcpy(requestConfig.Config, &wire, sizeof(wire));
    if (hvac->handleChannelConfig(&requestConfig, false) !=
        SUPLA_CONFIG_RESULT_TRUE) return 5;
    hvac->iterateAlways();
    hvac->setTemperatureSetpointHeat(2500);
    hvac->setTargetMode(SUPLA_HVAC_MODE_HEAT);
  } else {
    if (recv(socket, &key, sizeof(key), 0) != sizeof(key)) return 6;
    TSDS_SuplaSetSuplanDestinationAssociation request = {};
    request.PeerContext = key.PeerContext;
    request.AclRevision = request.ResourceCount = 1;
    request.PeerKeySize = 32;
    std::memcpy(request.PeerKey, key.PeerKey, 32);
    request.Resources[0] = {1, 501, 1};
    if (associations.accept(request).Result) return 7;
    TSD_SuplaSetSuplanResourceBindings q = {};
    q.PeerContext = key.PeerContext;
    q.AclRevision = q.ChangeRevision = q.BindingCount = 1;
    q.Bindings[0] = {501, 601};
    TDS_SuplaSetSuplanResourceBindingsResult result = {};
    if (!adapter.setSuplanResourceBindings(
            Supla::Device::ResourceBindingSnapshot(q), &result) ||
        result.Result)
      return 11;
  }
  bool restarted = false;
  for (int step = 0; step < 2400; ++step) {
    usleep(1000);
    datagrams.now += 25;
    clock.advance(25);
    if (hvac) hvac->iterateAlways();
    adapter.iterate(datagrams.now);
    if (relay) {
      Supla::Control::RelayHvacAggregator::GetInstance(0)->iterateAlways();
      relay->iterateAlways();
      if (relay->getChannel()->getValueBool()) {
        if (!adapter.resourceBindings()->bindingCount() ||
            !runtime.poolDiagnostics().sessions.used ||
            !adapter.remoteResources()->consumerCount()) return 8;
        if (restartDestination && !restarted) {
          // No ENSURE or Server on restart: reconstruct identity, association
          // and durable binding, then rebuild SESSION/READ and the real relay.
          associations.load(nullptr, nullptr);
          identity.load(nullptr);
          delete adapter.remoteResources()->bindings;
          adapter.remoteResources()->bindings = nullptr;
          relay.reset();
          Supla::Channel::resetToDefaults();
          Supla::RegisterDevice::resetToDefaults();
          config.reboot();
          relay.reset(new Supla::Control::Relay(1));
          relay->getChannel()->setDefault(SUPLA_CHANNELFNC_PUMPSWITCH);
          relay->onLoadConfig(nullptr);
          relay->onInit();
          identity.load(&config);
          associations.load(&config, &identity);
          adapter.attachServerAssociations(&associations);
          restarted = true;
          continue;
        }
        uint8_t complete = 0xfe;
        if (send(socket, &complete, 1, 0) != 1) return 9;
        return 0;
      }
    }
    if (source && datagrams.readReceived) {
      if (!runtime.diagnostics().readDispatched ||
          !runtime.poolDiagnostics().interests.used) return 10;
      return 0;
    }
  }
  fprintf(stderr, "binding endpoint source=%d restarted=%d bindings=%d "
      "sessions=%u reads=%u sync=%d demand=%d\n", source, restarted,
      adapter.resourceBindings()->bindingCount(),
      runtime.poolDiagnostics().sessions.used,
      runtime.diagnostics().readDispatched, identity.serverSyncComplete(),
      hvac ? hvac->getChannel()->isHvacFlagHeating() : relay->isOn());
  return 11;
}
TEST(SupLanProvisionedRead, ServerBindingFeedsRealRelayAndOfflineRestart) {
  for (bool restart : {false, true}) {
    int sockets[2];
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_DGRAM, 0, sockets), 0);
    timeval timeout = {2, 0};
    for (int socket : sockets)
      ASSERT_EQ(setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, &timeout,
                           sizeof(timeout)), 0);
    const auto source = fork();
    ASSERT_GE(source, 0);
    if (!source) {
      close(sockets[1]);
      _exit(runBindingEndpoint(sockets[0], true, restart));
    }
    const auto destination = fork();
    ASSERT_GE(destination, 0);
    if (!destination) {
      close(sockets[0]);
      _exit(runBindingEndpoint(sockets[1], false, restart));
    }
    close(sockets[0]);
    close(sockets[1]);
    int a = 0, b = 0;
    ASSERT_EQ(waitpid(source, &a, 0), source);
    ASSERT_EQ(waitpid(destination, &b, 0), destination);
    ASSERT_TRUE(WIFEXITED(a));
    ASSERT_TRUE(WIFEXITED(b));
    EXPECT_EQ(WEXITSTATUS(a), 0) << "restart " << restart;
    EXPECT_EQ(WEXITSTATUS(b), 0) << "restart " << restart;
  }
}
}  // namespace

TEST_F(ServerAssociationTests, DeviceIdMigrationCannotReloadOldPeers) {
  ASSERT_EQ(src(), SUPLA_SUPLAN_RESULT_OK);
  ASSERT_EQ(dst(), SUPLA_SUPLAN_RESULT_OK);
  const auto epoch = identity.rootEpoch();
  ASSERT_TRUE(identity.registrationStarted());
  identity.registrationSucceeded();
  TSD_SuplaDeviceIdentities changed = {};
  changed.DeviceId = 303;
  changed.ChannelCount = 1;
  changed.ChannelId[0] = 701;
  ASSERT_EQ(identity.accept(changed).Result, SUPLA_SUPLAN_RESULT_OK);
  associations.identityChanged();
  EXPECT_LT(PeerStoreTest::size(config, "sl-peer-0"), 0);
  EXPECT_LT(PeerStoreTest::size(config, "sl-peer-1"), 0);
  identity.syncDone();
  reboot();
  EXPECT_EQ(identity.rootEpoch(), epoch);
  for (int i = 0; i < SUPLAN_MAX_PERSISTENT_PEERS; ++i)
    EXPECT_EQ(peers.get(i), nullptr);
}

TEST_F(ServerAssociationTests, ExplicitServerResetRejectsCollidingOldPeerIds) {
  ASSERT_EQ(src(), SUPLA_SUPLAN_RESULT_OK);
  ASSERT_EQ(dst(), SUPLA_SUPLAN_RESULT_OK);
  ASSERT_TRUE(ServerIdentity::configuredServerChanged(&config));
  for (int i = 0; i < SUPLAN_MAX_PERSISTENT_PEERS; ++i)
    EXPECT_EQ(peers.get(i), nullptr);
  reboot();
  ASSERT_TRUE(identity.registrationStarted());
  identity.registrationSucceeded();
  TSD_SuplaDeviceIdentities same = {};
  same.DeviceId = 101;
  same.ChannelCount = 1;
  same.ChannelId[0] = 501;
  ASSERT_EQ(identity.accept(same).Result, SUPLA_SUPLAN_RESULT_OK);
  identity.syncDone();
  reboot();
  for (int i = 0; i < SUPLAN_MAX_PERSISTENT_PEERS; ++i)
    EXPECT_EQ(peers.get(i), nullptr);
}

TEST_F(ServerAssociationTests, ServerAddressChangePreservesLocalReadDemand) {
  PeerContext context = {kAuthorityLocal, 0x1234,
      {kNodeIdLocal, 1}, {kNodeIdLocal, 2}, 123, 1};
  uint8_t key[32];
  memset(key, 0x61, sizeof(key));
  AclEntry expected = {{kResourceTypeChannel, (1u << 16) | 7},
                       kPermissionRead};
  uint8_t index = 0xff;
  ASSERT_TRUE(peers.addPeer(&context, key, 1, &expected, 1, &index, true));
  ASSERT_TRUE(runtime.requestRead(index, expected.resource));
  runtime.setLocalAddress({kNodeIdDevice, 303});
  EXPECT_TRUE(runtime.readNeedsRefresh(index, expected.resource));
  EXPECT_TRUE(peers.authorize(index, expected.resource, kPermissionRead));
  ASSERT_TRUE(ServerIdentity::configuredServerChanged(&config));
  EXPECT_TRUE(runtime.readNeedsRefresh(index, expected.resource));
  EXPECT_TRUE(peers.authorize(index, expected.resource, kPermissionRead));
  EXPECT_TRUE(runtime.requestRead(index, expected.resource));
}

namespace {
void replaceChannel(Supla::Channel **channel) {
  delete *channel;
  *channel = new Supla::Channel(7);
  (*channel)->setType(SUPLA_CHANNELTYPE_RELAY);
}
void registerReplacement(ServerIdentity *identity) {
  ASSERT_TRUE(identity->registrationStarted());
  identity->registrationSucceeded();
  TSD_SuplaDeviceIdentities ids = {};
  ids.DeviceId = 101;
  ids.ChannelCount = 1;
  ids.ChannelId[0] = 501;
  ASSERT_EQ(identity->accept(ids).Result, SUPLA_SUPLAN_RESULT_OK);
  identity->syncDone();
  ASSERT_TRUE(identity->serverSyncComplete());
}
}  // namespace

TEST_F(ServerAssociationTests, RemovalPrunesReadControlActionBeforeIdReuse) {
  source.Acl[0].Permissions = kPermissionControl | kPermissionActionTrigger;
  ASSERT_EQ(src(), SUPLA_SUPLAN_RESULT_OK);
  ASSERT_TRUE(channel->prepareForRemoval());
  ASSERT_NE(peers.get(0), nullptr);
  EXPECT_EQ(peers.get(0)->aclCount, 0);
  EXPECT_EQ(config.blob("sl-peer-0").size(), 36U);
  replaceChannel(&channel);
  ASSERT_NE(peers.get(0), nullptr);
  registerReplacement(&identity);
  ASSERT_NE(peers.get(0), nullptr);
  EXPECT_EQ(peers.get(0)->aclCount, 0);
  for (auto permission : {kPermissionRead, kPermissionControl,
                          kPermissionActionTrigger})
    EXPECT_FALSE(peers.authorize(0, {1, 501}, permission));
  EXPECT_EQ(src(), SUPLA_SUPLAN_RESULT_REVISION_CONFLICT);
  reboot();
  EXPECT_FALSE(peers.authorize(0, {1, 501}, kPermissionControl));
  EXPECT_EQ(src(), SUPLA_SUPLAN_RESULT_REVISION_CONFLICT);
  ++source.AclRevision;
  ASSERT_EQ(src(), SUPLA_SUPLAN_RESULT_OK);
  EXPECT_TRUE(peers.authorize(0, {1, 501}, kPermissionControl));
}

TEST_F(ServerAssociationTests, RemovalSurvivesRebootBeforeRegistration) {
  ASSERT_EQ(src(), SUPLA_SUPLAN_RESULT_OK);
  ASSERT_TRUE(channel->prepareForRemoval());
  replaceChannel(&channel);
  reboot();
  EXPECT_EQ(channel->getServerChannelId(), 0U);
  registerReplacement(&identity);
  EXPECT_FALSE(peers.authorize(0, {1, 501}, kPermissionRead));
  EXPECT_EQ(src(), SUPLA_SUPLAN_RESULT_REVISION_CONFLICT);
}

TEST_F(ServerAssociationTests, RemovalWriteFailureRetainsDeviceAndRights) {
  ASSERT_EQ(src(), SUPLA_SUPLAN_RESULT_OK);
  config.failCommit = true;
  EXPECT_FALSE(channel->prepareForRemoval());
  EXPECT_EQ(channel->getServerChannelId(), 501U);
  EXPECT_TRUE(peers.authorize(0, {1, 501}, kPermissionRead));
  config.failCommit = false;
  ASSERT_TRUE(channel->prepareForRemoval());
  replaceChannel(&channel);
  registerReplacement(&identity);
  EXPECT_FALSE(peers.authorize(0, {1, 501}, kPermissionRead));
}

TEST_F(ServerAssociationTests, RemovalPreservesOtherChannelGrants) {
  auto other = std::make_unique<Supla::Channel>(8);
  other->setType(SUPLA_CHANNELTYPE_RELAY);
  ASSERT_TRUE(identity.registrationStarted());
  identity.registrationSucceeded();
  TSD_SuplaDeviceIdentities ids = {};
  ids.DeviceId = 101;
  ids.ChannelCount = 2;
  ids.ChannelId[0] = 501;
  ids.ChannelId[1] = 701;
  ASSERT_EQ(identity.accept(ids).Result, SUPLA_SUPLAN_RESULT_OK);
  identity.syncDone();
  source.AclEntryCount = 2;
  source.Acl[0] = {1, 501, kPermissionControl};
  source.Acl[1] = {1, 701, kPermissionControl};
  ASSERT_EQ(src(), SUPLA_SUPLAN_RESULT_OK);
  ASSERT_TRUE(channel->prepareForRemoval());
  replaceChannel(&channel);
  ASSERT_TRUE(identity.registrationStarted());
  identity.registrationSucceeded();
  ids.ChannelId[0] = 701;
  ids.ChannelId[1] = 501;
  ASSERT_EQ(identity.accept(ids).Result, SUPLA_SUPLAN_RESULT_OK);
  identity.syncDone();
  EXPECT_FALSE(peers.authorize(0, {1, 501}, kPermissionControl));
  EXPECT_TRUE(peers.authorize(0, {1, 701}, kPermissionControl));
  EXPECT_EQ(src(), SUPLA_SUPLAN_RESULT_REVISION_CONFLICT);
  reboot();
  EXPECT_FALSE(peers.authorize(0, {1, 501}, kPermissionControl));
  EXPECT_TRUE(peers.authorize(0, {1, 701}, kPermissionControl));
}

TEST_F(ServerAssociationTests, RemovalRetainsDeviceWildcardForFutureChannels) {
  source.Acl[0] = {2, 101, kPermissionControl};
  ASSERT_EQ(src(), SUPLA_SUPLAN_RESULT_OK);
  ASSERT_TRUE(channel->prepareForRemoval());
  replaceChannel(&channel);
  registerReplacement(&identity);
  EXPECT_TRUE(peers.authorize(0, {1, 501}, kPermissionControl));
  EXPECT_EQ(src(), SUPLA_SUPLAN_RESULT_OK);
  reboot();
  EXPECT_TRUE(peers.authorize(0, {1, 501}, kPermissionControl));
}

TEST_F(ServerAssociationTests,
       RemovalInterruptedAfterFenceCannotRestoreRights) {
  ASSERT_EQ(src(), SUPLA_SUPLAN_RESULT_OK);
  config.failAtWrite = config.writes + 2;
  EXPECT_FALSE(channel->prepareForRemoval());
  EXPECT_EQ(channel->getServerChannelId(), 501U);
  EXPECT_FALSE(peers.authorize(0, {1, 501}, kPermissionRead));
  config.failAtWrite = -1;
  reboot();
  EXPECT_FALSE(peers.authorize(0, {1, 501}, kPermissionRead));
  ASSERT_TRUE(channel->prepareForRemoval());
  replaceChannel(&channel);
  registerReplacement(&identity);
  EXPECT_FALSE(peers.authorize(0, {1, 501}, kPermissionRead));
  EXPECT_EQ(src(), SUPLA_SUPLAN_RESULT_REVISION_CONFLICT);
}

TEST_F(ServerAssociationTests, RemovedWildcardKeepsExistingOtherChannelRights) {
  auto other = std::make_unique<Supla::Channel>(8);
  other->setType(SUPLA_CHANNELTYPE_RELAY);
  ASSERT_TRUE(identity.registrationStarted());
  identity.registrationSucceeded();
  TSD_SuplaDeviceIdentities ids = {};
  ids.DeviceId = 101;
  ids.ChannelCount = 2;
  ids.ChannelId[0] = 501;
  ids.ChannelId[1] = 701;
  ASSERT_EQ(identity.accept(ids).Result, SUPLA_SUPLAN_RESULT_OK);
  identity.syncDone();
  source.Acl[0] = {2, 101, kPermissionControl};
  ASSERT_EQ(src(), SUPLA_SUPLAN_RESULT_OK);
  ASSERT_TRUE(channel->prepareForRemoval());
  replaceChannel(&channel);
  ASSERT_TRUE(identity.registrationStarted());
  identity.registrationSucceeded();
  ids.ChannelId[0] = 701;
  ids.ChannelId[1] = 501;
  ASSERT_EQ(identity.accept(ids).Result, SUPLA_SUPLAN_RESULT_OK);
  identity.syncDone();
  EXPECT_TRUE(peers.authorize(0, {1, 701}, kPermissionControl));
  EXPECT_TRUE(peers.authorize(0, {1, 501}, kPermissionControl));
  EXPECT_EQ(src(), SUPLA_SUPLAN_RESULT_OK);
  reboot();
  EXPECT_TRUE(peers.authorize(0, {1, 701}, kPermissionControl));
  EXPECT_TRUE(peers.authorize(0, {1, 501}, kPermissionControl));
}

TEST_F(ServerAssociationTests, LocalAclRestrictionCannotAddAuthority) {
  ASSERT_EQ(src(), SUPLA_SUPLAN_RESULT_OK);
  AclEntry control = {{1, 501}, kPermissionControl};
  EXPECT_FALSE(peers.restrictAcl(0, &control, 1));
  AclEntry foreign = {{1, 701}, kPermissionRead};
  EXPECT_FALSE(peers.restrictAcl(0, &foreign, 1));
  EXPECT_TRUE(peers.authorize(0, {1, 501}, kPermissionRead));
  EXPECT_FALSE(peers.authorize(0, {1, 501}, kPermissionControl));
  const auto revision = peers.get(0)->aclRevision;
  EXPECT_TRUE(peers.restrictAcl(0, nullptr, 0));
  ASSERT_NE(peers.get(0), nullptr);
  EXPECT_EQ(peers.get(0)->aclRevision, revision);
  AclEntry read = {{1, 501}, kPermissionRead};
  EXPECT_FALSE(peers.restrictAcl(0, &read, 1));
  EXPECT_FALSE(peers.replaceAcl(0, revision, &read, 1));
  EXPECT_FALSE(peers.authorize(0, {1, 501}, kPermissionRead));
  EXPECT_TRUE(peers.replaceAcl(0, revision + 1, &read, 1));
  EXPECT_TRUE(peers.authorize(0, {1, 501}, kPermissionRead));
}

TEST_F(ServerAssociationTests, OwnershipCallbackRemovalFailsClosed) {
  ASSERT_EQ(src(), SUPLA_SUPLAN_RESULT_OK);
  peers.setOwnershipCheck([](void *context, const PeerContext &,
                              const ResourceId &) {
    static_cast<PeerTable *>(context)->removePeer(0);
    return true;
  }, &peers);
  EXPECT_FALSE(peers.authorize(0, {1, 501}, kPermissionRead));
}

TEST_F(ServerAssociationTests, MutableRoleDoesNotBypassSourceRightsRemoval) {
  source.Acl[0].Permissions = kPermissionControl;
  ASSERT_EQ(src(), SUPLA_SUPLAN_RESULT_OK);
  peers.get(0)->destination = true;
  ASSERT_TRUE(channel->prepareForRemoval());
  replaceChannel(&channel);
  registerReplacement(&identity);
  EXPECT_FALSE(peers.authorize(0, {1, 501}, kPermissionControl));
  EXPECT_EQ(src(), SUPLA_SUPLAN_RESULT_REVISION_CONFLICT);
}

TEST_F(ServerAssociationTests, RemovalWildcardDoesNotExpandOrExhaustAclPool) {
  std::vector<std::unique_ptr<Supla::Channel>> others;
  for (int i = 0; i <= ServerAssociations::kMaxEntries; ++i)
    others.emplace_back(new Supla::Channel(8 + i));
  ASSERT_TRUE(identity.registrationStarted());
  identity.registrationSucceeded();
  TSD_SuplaDeviceIdentities ids = {};
  ids.DeviceId = 101;
  ids.ChannelCount = others.size() + 1;
  for (int i = 0; i < ids.ChannelCount; ++i) ids.ChannelId[i] = 501 + i;
  ASSERT_EQ(identity.accept(ids).Result, SUPLA_SUPLAN_RESULT_OK);
  identity.syncDone();
  source.Acl[0] = {2, 101, kPermissionControl};
  ASSERT_EQ(src(), SUPLA_SUPLAN_RESULT_OK);
  const auto before = config.blob("sl-peer-0");
  ASSERT_TRUE(channel->prepareForRemoval());
  EXPECT_EQ(config.blob("sl-peer-0"), before);
  ASSERT_NE(peers.get(0), nullptr);
  EXPECT_EQ(peers.get(0)->aclCount, 1);
}

TEST_F(ServerAssociationTests, RemovalPrunesExplicitEntryAlongsideWildcard) {
  source.AclEntryCount = 2;
  source.Acl[0] = {1, 501, kPermissionActionTrigger};
  source.Acl[1] = {2, 101, kPermissionControl};
  ASSERT_EQ(src(), SUPLA_SUPLAN_RESULT_OK);
  ASSERT_TRUE(channel->prepareForRemoval());
  replaceChannel(&channel);
  registerReplacement(&identity);
  EXPECT_TRUE(peers.authorize(0, {1, 501}, kPermissionControl));
  EXPECT_FALSE(peers.authorize(0, {1, 501}, kPermissionActionTrigger));
  EXPECT_EQ(src(), SUPLA_SUPLAN_RESULT_REVISION_CONFLICT);
  reboot();
  EXPECT_TRUE(peers.authorize(0, {1, 501}, kPermissionControl));
  EXPECT_FALSE(peers.authorize(0, {1, 501}, kPermissionActionTrigger));
}
