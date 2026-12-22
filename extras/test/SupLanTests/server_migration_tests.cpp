// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later
#include <gtest/gtest.h>
#include <supla/suplan/suplan_server_migration.h>
#include <simple_time.h>
#include <crypto_test_hooks.h>
#include <supla/channels/channel.h>
#include <supla/crc16.h>
#include <supla/device/register_device.h>
#include <supla/channels/channel_handle.h>
#include <supla/control/action_trigger.h>
#include <supla/control/hvac_config.h>
#include <supla/control/valve_base.h>
#include <supla/sensor/container.h>
#include <supla/storage/key_value.h>
#include <supla/storage/storage.h>
#include <supla/suplan/suplan_server_identity.h>

#include <array>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "peer_store_test_helpers.h"

namespace {
using namespace Supla;  // NOLINT(build/namespaces)
using namespace Supla::Device;  // NOLINT(build/namespaces)
class MigrationConfig : public KeyValue {
 public:
  using KeyValue::getBlobSize;
  bool init() override { return true; }
  ConfigIterationResult forEachKey(const char *filter,
      ConfigKeyCallback callback, void *ctx) override {
    return failEnumeration ? ConfigIterationResult::ERROR
                           : KeyValue::forEachKey(filter, callback, ctx);
  }
  int getBlobSize(const char *key) override {
    if (failIdentitySize && !strcmp(key, "sl-identity")) return -1;
    if (failFenceSize && !strcmp(key, "sl-migration")) return -1;
    int size = KeyValue::getBlobSize(key);
    if (strstr(key, "hvac_cfg2") || strstr(key, "cnt_cfg2") ||
        strstr(key, "valve_cfg2") || !strncmp(key, "sl-peer-", 8) ||
        !strncmp(key, "slb_", 4)) {
      ++recordSizeQueries;
      if (size < 0) ++missingRecordQueries;
    }
    return size;
  }
  bool failEnumeration = false;
  int recordSizeQueries = 0;
  int missingRecordQueries = 0;
  bool commit() override {
    ++commits;
    if (commits == failCommit) return false;
    std::array<uint8_t, 16384> bytes = {};
    const auto size = serializeToMemory(bytes.data(), bytes.size());
    if (size == SIZE_MAX) return false;
    disk.assign(bytes.begin(), bytes.begin() + size);
    return true;
  }
  bool setBlob(const char *key, const char *value, size_t size) override {
    return !failWrite && KeyValue::setBlob(key, value, size);
  }
  bool setString(const char *key, const char *value) override {
    if (!KeyValue::setString(key, value)) return false;
    if (!persistServerImmediately || strcmp(key, "suplaserver")) return true;
    if (!commit()) return false;
    serverWriteSnapshot = disk;
    return true;
  }
  bool getBlob(const char *key, char *value, size_t size) override {
    if (failFeatureRead && !strcmp(key, "1_hvac_cfg2")) return false;
    if (!strcmp(key, "sl-identity") && ++identityReads == failIdentityRead) {
      return false;
    }
    return KeyValue::getBlob(key, value, size);
  }
  bool eraseKey(const char *key) override {
    return !failErase && KeyValue::eraseKey(key);
  }
  void reboot() {
    removeAllMemory();
    ASSERT_TRUE(initFromMemory(disk.data(), disk.size()));
  }
  template <class T> void put(const char *key, const T &value) {
    ASSERT_TRUE(setBlob(key, reinterpret_cast<const char *>(&value),
                        sizeof(value)));
  }
  template <class T> T get(const char *key) {
    T value;
    EXPECT_EQ(getBlobSize(key), sizeof(value));
    EXPECT_TRUE(getBlob(key, reinterpret_cast<char *>(&value), sizeof(value)));
    return value;
  }
  int commits = 0;
  int failCommit = -1;
  int identityReads = 0;
  int failIdentityRead = -1;
  bool failIdentitySize = false;
  bool failFenceSize = false;
  bool failFeatureRead = false;
  bool failWrite = false;
  bool failErase = false;
  bool persistServerImmediately = false;
  std::vector<uint8_t> disk;
  std::vector<uint8_t> serverWriteSnapshot;
};
class ServerMigrationTests : public testing::Test {
 protected:
  void SetUp() override {
    Channel::resetToDefaults();
    for (int n = 0; n < 8; ++n) channels.emplace_back(new Channel(n));
    identity.load(&config);
    initial.DeviceId = 101;
    initial.ChannelCount = 8;
    for (int i = 0; i < 8; ++i) initial.ChannelId[i] = 501 + i;
    ASSERT_EQ(accept(initial), SUPLA_SUPLAN_RESULT_OK);
    identity.syncDone();
    ASSERT_TRUE(identity.serverSyncComplete());
  }
  void TearDown() override {
    identity.load(nullptr);
    RegisterDevice::setServerName("");
    channels.clear();
    Channel::resetToDefaults();
  }
  uint8_t accept(const TSD_SuplaDeviceIdentities &snapshot) {
    EXPECT_TRUE(identity.registrationStarted());
    identity.registrationSucceeded();
    return identity.accept(snapshot).Result;
  }
  TSD_SuplaDeviceIdentities next() {
    auto result = initial;
    result.DeviceId = 202;
    for (int i = 0; i < 8; ++i) result.ChannelId[i] = 701 + i;
    // Former FOREIGN ChannelId collides with a new OWN ChannelId.
    result.ChannelId[7] = 901;
    return result;
  }
  void install() {
    Control::HvacStoredConfigV2 hvac;
    hvac.function = SUPLA_CHANNELFNC_HVAC_THERMOSTAT;
    hvac.referenceNamespace =
        Control::HvacReferenceNamespace::SERVER_CHANNEL_ID;
    hvac.scalars.MinOnTimeS = 123;
    for (int i = 0; i < 6; ++i)
      hvac.references[i].channelId = i % 2 ? 901 : 501 + i;
    hvac.serverNone = {identity.rootEpoch(), 101, 501};
    config.put("1_hvac_cfg2", hvac);
    Sensor::ContainerStoredConfigV2 container;
    container.config.alarmAboveLevel = 98;
    container.config.reserved[31] = 19;
    for (int i = 0; i < 10; ++i) {
      container.config.sensorData[i].fillLevel = i * 10;
      container.config.sensorData[i].source.assign(i % 2
          ? ChannelReference::server(901) : ChannelReference::server(501));
    }
    config.put("2_cnt_cfg2", container);
    Control::ValveStoredConfigV2 valve;
    valve.config.closeValveOnFloodType = 1;
    valve.config.reserved[30] = 17;
    for (int i = 0; i < 20; ++i)
      valve.config.sensorData[i].assign(i % 2
          ? ChannelReference::server(901) : ChannelReference::server(501));
    config.put("3_valve_cfg2", valve);
    ASSERT_TRUE(config.commit());
  }
  void sanitized() {
    const auto hvac = config.get<Control::HvacStoredConfigV2>("1_hvac_cfg2");
    EXPECT_EQ(hvac.referenceNamespace,
              Control::HvacReferenceNamespace::LOCAL_CHANNEL_NUMBER);
    EXPECT_EQ(hvac.function, SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
    EXPECT_EQ(hvac.scalars.MinOnTimeS, 123);
    for (int i = 0; i < 6; ++i) {
      EXPECT_EQ(hvac.references[i].local.isSet, i % 2 ? 0 : 1);
      EXPECT_EQ(hvac.references[i].local.channelNo, i % 2 ? 0 : i);
    }
    EXPECT_EQ(hvac.serverNone.rootEpoch, 0u);
    const auto container =
        config.get<Sensor::ContainerStoredConfigV2>("2_cnt_cfg2");
    EXPECT_EQ(container.config.alarmAboveLevel, 98);
    EXPECT_EQ(container.config.reserved[31], 19);
    for (int i = 0; i < 10; ++i) {
      EXPECT_EQ(container.config.sensorData[i].fillLevel, i * 10);
      EXPECT_EQ(container.config.sensorData[i].source.reference(), i % 2
          ? ChannelReference() : ChannelReference::local(0));
    }
    const auto valve = config.get<Control::ValveStoredConfigV2>("3_valve_cfg2");
    EXPECT_EQ(valve.config.closeValveOnFloodType, 1);
    EXPECT_EQ(valve.config.reserved[30], 17);
    for (int i = 0; i < 20; ++i)
      EXPECT_EQ(valve.config.sensorData[i].reference(), i % 2
          ? ChannelReference() : ChannelReference::local(0));
  }
  SimpleTime time;
  ScopedCryptoTestState crypto{17};
  MigrationConfig config;
  ServerIdentity identity;
  TSD_SuplaDeviceIdentities initial = {};
  std::vector<std::unique_ptr<Channel>> channels;
};
TEST_F(ServerMigrationTests, AllSlotsUseOldMapAndPreserveScalarsAndRoot) {
  install();
  const auto epoch = identity.rootEpoch();
  ASSERT_EQ(accept(next()), SUPLA_SUPLAN_RESULT_OK);
  sanitized();
  EXPECT_EQ(identity.rootEpoch(), epoch);
  EXPECT_TRUE(identity.identityTransition());
  EXPECT_FALSE(identity.serverSyncComplete());
  const auto stored = config.get<Control::HvacStoredConfigV2>("1_hvac_cfg2");
  Control::HvacConfiguration migrated;
  ASSERT_TRUE(Control::restoreHvacConfig(stored, &migrated));
  TChannelConfig_HVAC wire;
  ASSERT_TRUE(migrated.serverWire(&identity, &wire));
  EXPECT_EQ(wire.MainThermometerChannelId, 701u);
  EXPECT_EQ(wire.AuxThermometerChannelId, 0u);
  EXPECT_EQ(wire.PumpSwitchChannelId, 705u);
  EXPECT_EQ(wire.HeatOrColdSourceSwitchChannelId, 0u);
  identity.syncDone();
  EXPECT_TRUE(identity.serverSyncComplete());
  EXPECT_LT(config.getBlobSize("sl-migration"), 0);
  config.reboot();
  identity.load(&config);
  EXPECT_EQ(identity.resolve(701).channelNumber, 0);
  sanitized();
}
TEST_F(ServerMigrationTests, LegacyBootFinishesLocallyAndOnlyOnce) {
  install();
  const auto epoch = identity.rootEpoch();
  ASSERT_TRUE(identity.loadForLegacy(&config));
  sanitized();
  EXPECT_FALSE(identity.scopeFenced());
  EXPECT_EQ(identity.resolve(501).location, ServerChannelLocation::kUnresolved);
  EXPECT_EQ(identity.rootEpoch(), epoch);
  EXPECT_LT(config.getBlobSize("sl-identity"), 0);
  EXPECT_LT(config.getBlobSize("sl-migration"), 0);

  config.reboot();
  const auto commits = config.commits;
  EXPECT_TRUE(identity.loadForLegacy(&config));
  EXPECT_EQ(config.commits, commits);
  sanitized();
}
TEST_F(ServerMigrationTests, LegacyBootPreservesConfigOnIdentityReadFailure) {
  install();
  const auto baseline = config.disk;
  for (int read : {1, 2}) {
    SCOPED_TRACE(read);
    config.failIdentityRead = config.identityReads + read;
    EXPECT_FALSE(identity.loadForLegacy(&config));
    EXPECT_TRUE(identity.scopeFenced());
    EXPECT_EQ(config.disk, baseline);
    EXPECT_GE(config.getBlobSize("sl-identity"), 0);
    EXPECT_LT(config.getBlobSize("sl-migration"), 0);
  }

  config.failIdentityRead = -1;
  config.failIdentitySize = true;
  EXPECT_FALSE(identity.loadForLegacy(&config));
  EXPECT_TRUE(identity.scopeFenced());
  EXPECT_EQ(config.disk, baseline);
  EXPECT_LT(config.getBlobSize("sl-migration"), 0);

  config.failIdentitySize = false;
  identity.load(nullptr);
  config.reboot();
  ASSERT_TRUE(identity.loadForLegacy(&config));
  EXPECT_FALSE(identity.scopeFenced());
  sanitized();
}
TEST_F(ServerMigrationTests, LegacyBootDetectsUnreadableIdentityWithoutRefs) {
  const auto baseline = config.disk;
  config.failIdentitySize = true;
  EXPECT_FALSE(identity.loadForLegacy(&config));
  EXPECT_TRUE(identity.scopeFenced());
  EXPECT_EQ(config.disk, baseline);
}
TEST_F(ServerMigrationTests, LegacyBootPreservesUnreadableMigrationFence) {
  install();
  identity.load(nullptr);
  ASSERT_TRUE(ServerIdentity::configuredServerChanged(&config));
  const auto baseline = config.disk;
  config.failFenceSize = true;
  EXPECT_FALSE(identity.loadForLegacy(&config));
  EXPECT_TRUE(identity.scopeFenced());
  EXPECT_EQ(config.disk, baseline);

  config.failFenceSize = false;
  ASSERT_TRUE(identity.loadForLegacy(&config));
  EXPECT_FALSE(identity.scopeFenced());
  sanitized();
}
TEST_F(ServerMigrationTests, LegacyBootReplaysEveryInterruptedCommit) {
  install();
  const auto baseline = config.disk;
  // Fence, three feature records, phase update, identity and fence removal.
  for (int phase = 1; phase <= 7; ++phase) {
    SCOPED_TRACE(phase);
    identity.load(nullptr);
    config.disk = baseline;
    config.reboot();
    config.failCommit = config.commits + phase;
    EXPECT_FALSE(identity.loadForLegacy(&config));
    EXPECT_TRUE(identity.scopeFenced());
    EXPECT_EQ(identity.resolve(501).location,
              ServerChannelLocation::kUnresolved);

    config.failCommit = -1;
    identity.load(nullptr);
    config.reboot();
    // After the map was removed, retrying cleanup only needs one commit.
    config.failWrite = phase == 7;
    const int beforeRetry = config.commits;
    ASSERT_TRUE(identity.loadForLegacy(&config));
    config.failWrite = false;
    if (phase == 7) {
      EXPECT_EQ(config.commits, beforeRetry + 1);
    }
    EXPECT_FALSE(identity.scopeFenced());
    EXPECT_LT(config.getBlobSize("sl-identity"), 0);
    EXPECT_LT(config.getBlobSize("sl-migration"), 0);
    sanitized();
  }
}
TEST_F(ServerMigrationTests, LegacyBootPreservesDeferredMigrationOnReadError) {
  install();
  identity.load(nullptr);
  ASSERT_TRUE(ServerIdentity::configuredServerChanged(&config));
  const auto baseline = config.disk;
  config.reboot();

  config.failIdentityRead = config.identityReads + 1;
  EXPECT_FALSE(identity.loadForLegacy(&config));
  EXPECT_TRUE(identity.scopeFenced());
  EXPECT_EQ(config.disk, baseline);

  config.failIdentityRead = -1;
  identity.load(nullptr);
  config.reboot();
  ASSERT_TRUE(identity.loadForLegacy(&config));
  sanitized();
}
TEST_F(ServerMigrationTests, LegacyBootFinishesExistingServerChange) {
  install();
  ASSERT_TRUE(ServerIdentity::configuredServerChanged(&config));
  ASSERT_TRUE(identity.scopeFenced());
  config.reboot();
  ASSERT_TRUE(identity.loadForLegacy(&config));
  EXPECT_FALSE(identity.scopeFenced());
  EXPECT_LT(config.getBlobSize("sl-identity"), 0);
  EXPECT_LT(config.getBlobSize("sl-migration"), 0);
  sanitized();
}
TEST_F(ServerMigrationTests, IdenticalAndReorderedMapsDoNotWrite) {
  install();
  const auto disk = config.disk;
  const int commits = config.commits;
  ASSERT_EQ(accept(initial), SUPLA_SUPLAN_RESULT_OK);
  identity.syncDone();
  EXPECT_EQ(config.commits, commits);
  EXPECT_EQ(config.disk, disk);
  // Registration order changes when a physical Channel is renumbered only
  // through its lifecycle. Existing order-permutation tests cover that path.
}
TEST_F(ServerMigrationTests, SameDeviceSelectiveChangeKeepsForeignReferences) {
  install();
  auto replacement = initial;
  replacement.ChannelId[0] = 701;
  ASSERT_EQ(accept(replacement), SUPLA_SUPLAN_RESULT_OK);
  const auto hvac = config.get<Control::HvacStoredConfigV2>("1_hvac_cfg2");
  EXPECT_EQ(hvac.referenceNamespace,
            Control::HvacReferenceNamespace::SERVER_CHANNEL_ID);
  EXPECT_EQ(hvac.references[0].channelId, 0u);
  EXPECT_EQ(hvac.references[1].channelId, 901u);
  EXPECT_EQ(hvac.references[2].channelId, 503u);
}
TEST_F(ServerMigrationTests, ExplicitServerResetIsDurableOfflineWithSameIds) {
  ASSERT_TRUE(config.setSuplaServerFromDiscovery("old.example"));
  install();
  ASSERT_TRUE(config.setSuplaServer("new.example"));
  EXPECT_TRUE(identity.scopeFenced());
  sanitized();
  // Commit the user configuration independently of migration normalization.
  ASSERT_TRUE(config.commit());
  config.reboot();
  identity.load(&config);
  EXPECT_FALSE(identity.identityAvailable());
  ASSERT_EQ(accept(initial), SUPLA_SUPLAN_RESULT_OK);
  sanitized();
  identity.syncDone();
  EXPECT_TRUE(identity.serverSyncComplete());
}
TEST_F(ServerMigrationTests, DiscoveryAndReconnectDoNotResetScope) {
  install();
  ASSERT_TRUE(config.setSuplaServerFromDiscovery("resolved-1.example"));
  ASSERT_TRUE(config.commit());
  identity.disconnected();
  ASSERT_TRUE(config.setSuplaServerFromDiscovery("resolved-2.example"));
  ASSERT_EQ(accept(initial), SUPLA_SUPLAN_RESULT_OK);
  EXPECT_LT(config.getBlobSize("sl-migration"), 0);
  const auto hvac = config.get<Control::HvacStoredConfigV2>("1_hvac_cfg2");
  EXPECT_EQ(hvac.references[1].channelId, 901u);
}
TEST_F(ServerMigrationTests, CommitFailureAtEveryPhaseReplaysAfterReboot) {
  install();
  const auto baseline = config.disk;
  for (int phase = 1; phase <= 8; ++phase) {
    SCOPED_TRACE(phase);
    identity.load(nullptr);
    config.disk = baseline;
    config.reboot();
    identity.load(&config);
    config.failCommit = config.commits + phase;
    const auto result = accept(next());
    if (result == SUPLA_SUPLAN_RESULT_OK) identity.syncDone();
    EXPECT_FALSE(identity.serverSyncComplete());
    config.failCommit = -1;
    identity.load(nullptr);
    config.reboot();
    identity.load(&config);
    ASSERT_EQ(accept(next()), SUPLA_SUPLAN_RESULT_OK);
    sanitized();
    identity.syncDone();
    EXPECT_TRUE(identity.serverSyncComplete());
  }
}
TEST_F(ServerMigrationTests, ImmediateServerWriteAlreadyHasMigrationFence) {
  ASSERT_TRUE(config.setSuplaServerFromDiscovery("old.example"));
  install();
  config.persistServerImmediately = true;
  ASSERT_TRUE(config.setSuplaServer("new.example"));
  ASSERT_FALSE(config.serverWriteSnapshot.empty());

  identity.load(nullptr);
  config.disk = config.serverWriteSnapshot;
  config.reboot();
  char server[SUPLA_SERVER_NAME_MAXSIZE] = {};
  ASSERT_TRUE(config.getSuplaServer(server));
  EXPECT_STREQ(server, "new.example");
  identity.load(&config);
  EXPECT_TRUE(identity.fullScopeFenced());
  ASSERT_EQ(accept(initial), SUPLA_SUPLAN_RESULT_OK);
  sanitized();
}
TEST_F(ServerMigrationTests, FailedFenceKeepsNewServerAndRetriesOffline) {
  ASSERT_TRUE(config.setSuplaServerFromDiscovery("old.example"));
  install();
  identity.load(&config);  // Upgrade from storage without sl-service.
  ASSERT_TRUE(identity.identityAvailable());
  const int commits = config.commits;
  identity.load(&config);
  EXPECT_EQ(config.commits, commits);
  config.failWrite = config.failErase = true;
  config.persistServerImmediately = true;
  EXPECT_TRUE(config.setSuplaServer("new.example"));
  EXPECT_TRUE(identity.fullScopeFenced());
  identity.load(nullptr);
  config.reboot();
  char server[SUPLA_SERVER_NAME_MAXSIZE] = {};
  ASSERT_TRUE(config.getSuplaServer(server));
  EXPECT_STREQ(server, "new.example");
  ASSERT_TRUE(config.getString("sl-service", server, sizeof(server)));
  EXPECT_STREQ(server, "old.example");
  EXPECT_GT(config.getBlobSize("sl-identity"), 0);
  identity.load(&config);
  EXPECT_TRUE(identity.fullScopeFenced());
  EXPECT_FALSE(identity.identityAvailable());
  EXPECT_EQ(accept(initial), SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR);

  config.failWrite = config.failErase = false;
  identity.load(nullptr);
  config.reboot();
  identity.load(&config);
  EXPECT_TRUE(identity.fullScopeFenced());
  sanitized();
  ASSERT_EQ(accept(initial), SUPLA_SUPLAN_RESULT_OK);
  identity.syncDone();
  EXPECT_TRUE(identity.serverSyncComplete());
  config.reboot();
  identity.load(&config);
  EXPECT_TRUE(identity.identityAvailable());
  ASSERT_TRUE(config.getString("sl-service", server, sizeof(server)));
  EXPECT_STREQ(server, "new.example");
}
TEST_F(ServerMigrationTests, ServerChangedBeforeFirstBootAfterUpgrade) {
  ASSERT_TRUE(config.setSuplaServerFromDiscovery("old.example"));
  install();
  identity.load(nullptr);
  ASSERT_LT(config.getStringSize("sl-service"), 0);
  config.failWrite = config.failErase = true;
  config.persistServerImmediately = true;
  ASSERT_TRUE(config.setSuplaServer("new.example"));
  config.reboot();
  identity.load(&config);
  EXPECT_TRUE(identity.fullScopeFenced());
  EXPECT_FALSE(identity.identityAvailable());
  config.failWrite = config.failErase = false;
  ASSERT_EQ(accept(initial), SUPLA_SUPLAN_RESULT_OK);
  identity.syncDone();
  EXPECT_TRUE(identity.serverSyncComplete());
  sanitized();
}

TEST_F(ServerMigrationTests, EmptyServiceWaitsForDiscoveryBeforeRestoring) {
  ASSERT_TRUE(config.setSuplaServerFromDiscovery("old.example"));
  install();
  identity.load(&config);
  ASSERT_TRUE(config.setSuplaServer(""));
  ASSERT_TRUE(config.commit());
  identity.load(nullptr);
  config.reboot();
  identity.load(&config);
  EXPECT_TRUE(identity.fullScopeFenced());
  EXPECT_FALSE(identity.identityAvailable());

  ASSERT_TRUE(config.setSuplaServerFromDiscovery("resolved.example"));
  ASSERT_EQ(accept(initial), SUPLA_SUPLAN_RESULT_OK);
  identity.syncDone();
  ASSERT_TRUE(identity.serverSyncComplete());
  sanitized();
  const auto commits = config.commits;
  config.reboot();
  identity.load(&config);
  EXPECT_TRUE(identity.identityAvailable());
  EXPECT_EQ(config.commits, commits);
}

TEST_F(ServerMigrationTests, OversizedServiceRequiresDurableMigration) {
  install();
  ASSERT_TRUE(config.setSuplaServerFromDiscovery("current.example"));
  const std::string damaged(SUPLA_SERVER_NAME_MAXSIZE, 'x');
  ASSERT_TRUE(config.setString("sl-service", damaged.c_str()));
  ASSERT_TRUE(config.commit());
  config.failWrite = true;
  identity.load(&config);
  EXPECT_TRUE(identity.fullScopeFenced());
  EXPECT_EQ(accept(initial), SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR);
  EXPECT_GT(config.getStringSize("sl-service"), SUPLA_SERVER_NAME_MAXSIZE);

  config.failWrite = false;
  ASSERT_EQ(accept(initial), SUPLA_SUPLAN_RESULT_OK);
  sanitized();
  identity.syncDone();
  EXPECT_TRUE(identity.serverSyncComplete());
  config.reboot();
  const int commits = config.commits;
  identity.load(&config);
  EXPECT_TRUE(identity.identityAvailable());
  EXPECT_EQ(config.commits, commits);
  char service[SUPLA_SERVER_NAME_MAXSIZE] = {};
  ASSERT_TRUE(config.getString("sl-service", service, sizeof(service)));
  EXPECT_STREQ(service, "current.example");
}

TEST_F(ServerMigrationTests, WrongServiceTypeWaitsForSafeReplacement) {
  install();
  ASSERT_TRUE(config.setSuplaServerFromDiscovery("current.example"));
  ASSERT_TRUE(config.setUInt32("sl-service", 42));
  ASSERT_TRUE(config.commit());
  config.failErase = true;
  identity.load(&config);
  EXPECT_TRUE(identity.fullScopeFenced());
  EXPECT_EQ(accept(initial), SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR);
  config.failErase = false;
  ASSERT_EQ(accept(initial), SUPLA_SUPLAN_RESULT_OK);
  identity.syncDone();
  EXPECT_TRUE(identity.serverSyncComplete());
  sanitized();
}

TEST_F(ServerMigrationTests, FailedServiceMigrationDoesNotRejectNewServer) {
  install();
  ASSERT_TRUE(ServerIdentity::configuredService(&config, "old.example"));
  config.failCommit = config.commits + 1;
  EXPECT_TRUE(ServerIdentity::configuredService(&config, "new.example"));
  EXPECT_TRUE(identity.fullScopeFenced());
  char service[SUPLA_SERVER_NAME_MAXSIZE] = {};
  EXPECT_TRUE(config.getString("sl-service", service, sizeof(service)));
  EXPECT_STREQ(service, "old.example");
  EXPECT_GT(config.getBlobSize("sl-identity"), 0);
  ASSERT_TRUE(ServerIdentity::configuredService(&config, "new.example"));
  sanitized();
}
TEST_F(ServerMigrationTests, RemovedAndReusedLocalNumberIsNotRebound) {
  install();
  ASSERT_TRUE(identity.forgetChannel(0));
  channels[0].reset();
  channels[0].reset(new Channel(0));
  ASSERT_EQ(accept(next()), SUPLA_SUPLAN_RESULT_OK);
  const auto hvac = config.get<Control::HvacStoredConfigV2>("1_hvac_cfg2");
  EXPECT_EQ(hvac.references[0].channelId, 0u);
  const auto container =
      config.get<Sensor::ContainerStoredConfigV2>("2_cnt_cfg2");
  EXPECT_EQ(container.config.sensorData[0].source.reference(),
            ChannelReference());
}
TEST_F(ServerMigrationTests,
       CorruptFenceRequiresFreshSnapshotAndClearsUnknownIds) {
  install();
  const uint8_t invalid[] = {1, 2, 3};
  config.put("sl-migration", invalid);
  ASSERT_TRUE(config.commit());
  identity.load(&config);
  EXPECT_FALSE(identity.identityAvailable());
  config.failWrite = true;
  EXPECT_EQ(accept(next()), SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR);
  EXPECT_FALSE(identity.identityAvailable());
  config.failWrite = false;
  ASSERT_EQ(accept(next()), SUPLA_SUPLAN_RESULT_OK);
  identity.syncDone();
  EXPECT_TRUE(identity.serverSyncComplete());
  EXPECT_LT(config.getBlobSize("sl-migration"), 0);
  const auto hvac = config.get<Control::HvacStoredConfigV2>("1_hvac_cfg2");
  EXPECT_EQ(hvac.scalars.MinOnTimeS, 123);
  for (const auto &ref : hvac.references) EXPECT_EQ(ref.local.isSet, 0);
}
TEST_F(ServerMigrationTests, DamagedCacheRebuildsEvenWithIdenticalIds) {
  install();
  ASSERT_TRUE(ServerIdentity::configuredService(&config, "old.example"));
  ASSERT_TRUE(config.setString("sl-migration", "damaged"));
  ASSERT_TRUE(config.setSuplaServerFromDiscovery("new.example"));
  ASSERT_TRUE(config.commit());
  config.reboot();
  identity.load(&config);
  EXPECT_TRUE(identity.fullScopeFenced());
  ASSERT_EQ(accept(initial), SUPLA_SUPLAN_RESULT_OK);
  identity.syncDone();
  ASSERT_TRUE(identity.serverSyncComplete());

  config.reboot();
  identity.load(&config);
  EXPECT_TRUE(identity.identityAvailable());
  const auto hvac = config.get<Control::HvacStoredConfigV2>("1_hvac_cfg2");
  EXPECT_EQ(hvac.scalars.MinOnTimeS, 123);
  for (const auto &ref : hvac.references) EXPECT_EQ(ref.local.isSet, 0);
}

TEST_F(ServerMigrationTests, UnreadableFeatureIsPreservedForRetry) {
  install();
  config.failFeatureRead = true;
  ASSERT_EQ(accept(next()), SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR);
  EXPECT_TRUE(identity.fullScopeFenced());
  config.failFeatureRead = false;
  const auto hvac = config.get<Control::HvacStoredConfigV2>("1_hvac_cfg2");
  EXPECT_EQ(hvac.references[0].channelId, 501u);
  EXPECT_EQ(hvac.references[1].channelId, 901u);
  ASSERT_EQ(accept(next()), SUPLA_SUPLAN_RESULT_OK);
  sanitized();
}

TEST_F(ServerMigrationTests, DamagedNamespacePreservesUnrelatedSettings) {
  install();
  auto damaged = config.get<Control::HvacStoredConfigV2>("1_hvac_cfg2");
  damaged.referenceNamespace =
      static_cast<Control::HvacReferenceNamespace>(19);
  config.put("1_hvac_cfg2", damaged);
  ASSERT_TRUE(config.commit());
  ASSERT_EQ(accept(next()), SUPLA_SUPLAN_RESULT_OK);
  identity.syncDone();
  config.reboot();
  identity.load(&config);
  EXPECT_TRUE(identity.identityAvailable());
  const auto hvac = config.get<Control::HvacStoredConfigV2>("1_hvac_cfg2");
  EXPECT_EQ(hvac.scalars.MinOnTimeS, 123);
  EXPECT_EQ(hvac.function, damaged.function);
  EXPECT_EQ(hvac.referenceNamespace,
            Control::HvacReferenceNamespace::LOCAL_CHANNEL_NUMBER);
  for (const auto &ref : hvac.references) EXPECT_EQ(ref.local.isSet, 0);
}
}  // namespace

TEST_F(ServerMigrationTests, UnreadableFenceBlocksRestoreUntilRetry) {
  install();
  ASSERT_TRUE(ServerIdentity::configuredService(&config, "old.example"));
  identity.load(nullptr);
  ASSERT_TRUE(ServerIdentity::configuredService(&config, "new.example"));
  RegisterDevice::setServerName("new.example");
  config.reboot();
  config.failFenceSize = true;
  identity.load(&config);
  EXPECT_TRUE(identity.fullScopeFenced());
  EXPECT_FALSE(identity.identityAvailable());
  EXPECT_EQ(accept(initial), SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR);

  config.failFenceSize = false;
  ASSERT_EQ(accept(initial), SUPLA_SUPLAN_RESULT_OK);
  sanitized();
  identity.syncDone();
  EXPECT_TRUE(identity.serverSyncComplete());
}

TEST_F(ServerMigrationTests, DeferredServerResetWaitsForDynamicTopology) {
  install();
  ASSERT_TRUE(ServerIdentity::configuredService(&config, "old.example"));
  identity.load(nullptr);
  channels.clear();
  ASSERT_TRUE(ServerIdentity::configuredService(&config, "new.example"));
  RegisterDevice::setServerName("new.example");
  // The user intent is durable, but references have not been guessed against
  // the empty pre-topology Channel directory.
  auto record = config.get<Control::HvacStoredConfigV2>("1_hvac_cfg2");
  EXPECT_EQ(record.references[0].channelId, 501u);
  config.reboot();
  for (int n = 0; n < 8; ++n) channels.emplace_back(new Channel(n));
  identity.load(&config);
  sanitized();
  ASSERT_EQ(accept(initial), SUPLA_SUPLAN_RESULT_OK);
  identity.syncDone();
  EXPECT_TRUE(identity.serverSyncComplete());
}

TEST_F(ServerMigrationTests, MissingOldMapClearsServerRefsWithoutNumericGuess) {
  install();
  auto container = config.get<Sensor::ContainerStoredConfigV2>("2_cnt_cfg2");
  container.config.sensorData[0].source.assign(ChannelReference::local(0));
  config.put("2_cnt_cfg2", container);
  ASSERT_TRUE(config.eraseKey("sl-identity"));
  ASSERT_TRUE(config.commit());
  identity.load(&config);
  ASSERT_EQ(accept(next()), SUPLA_SUPLAN_RESULT_OK);
  auto record = config.get<Control::HvacStoredConfigV2>("1_hvac_cfg2");
  for (const auto &reference : record.references)
    EXPECT_EQ(reference.local.isSet, 0);
  container = config.get<Sensor::ContainerStoredConfigV2>("2_cnt_cfg2");
  EXPECT_EQ(container.config.sensorData[0].source.reference(),
            ChannelReference::local(0));
  EXPECT_EQ(container.config.sensorData[1].source.reference(),
            ChannelReference());
}

TEST_F(ServerMigrationTests,
       LegacyCleanupFailureBlocksLoadUntilSuccessfulRetry) {
  install();
  const uint8_t opaque[] = {1, 1, 2};
  config.put("sl-peer-0", opaque);
  ASSERT_TRUE(config.commit());
  config.reboot();
  config.failErase = true;
  identity.load(&config);
  EXPECT_FALSE(identity.identityAvailable());
  EXPECT_TRUE(identity.registrationStarted());
  EXPECT_NE(identity.accept(initial).Result, SUPLA_SUPLAN_RESULT_OK);
  config.reboot();
  identity.load(&config);
  EXPECT_FALSE(identity.identityAvailable());
  config.failErase = false;
  ASSERT_TRUE(identity.retryLegacyCleanup());
  ASSERT_EQ(accept(next()), SUPLA_SUPLAN_RESULT_OK);
  EXPECT_LT(config.getBlobSize("sl-peer-0"), 0);
  sanitized();
}

TEST_F(ServerMigrationTests, AnotherMapChangeBeforeSyncUsesLatestOwnMap) {
  install();
  auto changed = initial;
  changed.ChannelId[0] = 701;
  ASSERT_EQ(accept(changed), SUPLA_SUPLAN_RESULT_OK);
  auto hvac = config.get<Control::HvacStoredConfigV2>("1_hvac_cfg2");
  hvac.references[0].channelId = 701;  // New authoritative config before sync.
  config.put("1_hvac_cfg2", hvac);
  ASSERT_TRUE(config.commit());
  changed.ChannelId[0] = 801;
  ASSERT_EQ(accept(changed), SUPLA_SUPLAN_RESULT_OK);
  hvac = config.get<Control::HvacStoredConfigV2>("1_hvac_cfg2");
  EXPECT_EQ(hvac.references[0].channelId, 0u);
  EXPECT_EQ(hvac.references[1].channelId, 901u);
  identity.syncDone();
  EXPECT_TRUE(identity.serverSyncComplete());
}

TEST_F(ServerMigrationTests, AnotherDeviceIdBeforeSyncPreservesLatestOwnRefs) {
  install();
  ASSERT_EQ(accept(next()), SUPLA_SUPLAN_RESULT_OK);
  auto hvac = config.get<Control::HvacStoredConfigV2>("1_hvac_cfg2");
  hvac.referenceNamespace =
      Control::HvacReferenceNamespace::SERVER_CHANNEL_ID;
  for (auto &reference : hvac.references) reference.channelId = 0;
  hvac.references[0].channelId = 701;
  hvac.references[1].channelId = 9909;
  config.put("1_hvac_cfg2", hvac);
  ASSERT_TRUE(config.commit());
  auto third = next();
  third.DeviceId = 303;
  for (int i = 0; i < 8; ++i) third.ChannelId[i] = 801 + i;
  ASSERT_EQ(accept(third), SUPLA_SUPLAN_RESULT_OK);
  hvac = config.get<Control::HvacStoredConfigV2>("1_hvac_cfg2");
  EXPECT_EQ(hvac.references[0].local.isSet, 1);
  EXPECT_EQ(hvac.references[0].local.channelNo, 0);
  EXPECT_EQ(hvac.references[1].local.isSet, 0);
}

TEST_F(ServerMigrationTests, ValidCrcButOversizedFenceCountIsRejected) {
  install();
  std::array<uint8_t, 46> damaged = {};
  damaged[0] = 1;
  damaged[1] = 2;
  damaged[2] = 1;
  damaged[3] = 255;
  const auto crc = calculateCrc16(damaged.data(), damaged.size() - 2);
  damaged[44] = crc;
  damaged[45] = crc >> 8;
  config.put("sl-migration", damaged);
  ASSERT_TRUE(config.commit());
  identity.load(&config);
  EXPECT_TRUE(identity.fullScopeFenced());
  EXPECT_FALSE(identity.identityAvailable());
  EXPECT_FALSE(ServerIdentity::configuredServerChanged(&config));
  EXPECT_TRUE(identity.fullScopeFenced());
  ASSERT_EQ(accept(next()), SUPLA_SUPLAN_RESULT_OK);
  const auto hvac = config.get<Control::HvacStoredConfigV2>("1_hvac_cfg2");
  for (const auto &ref : hvac.references) EXPECT_EQ(ref.local.isSet, 0);
  identity.syncDone();
  EXPECT_TRUE(identity.serverSyncComplete());
}

TEST_F(ServerMigrationTests, AnotherExplicitServerBeforeSyncSanitizesAgain) {
  install();
  ASSERT_TRUE(ServerIdentity::configuredServerChanged(&config));
  ASSERT_EQ(accept(initial), SUPLA_SUPLAN_RESULT_OK);
  auto hvac = config.get<Control::HvacStoredConfigV2>("1_hvac_cfg2");
  hvac.referenceNamespace =
      Control::HvacReferenceNamespace::SERVER_CHANNEL_ID;
  for (auto &reference : hvac.references) reference.channelId = 0;
  hvac.references[0].channelId = 501;
  hvac.references[1].channelId = 901;
  config.put("1_hvac_cfg2", hvac);
  ASSERT_TRUE(config.commit());
  ASSERT_TRUE(ServerIdentity::configuredServerChanged(&config));
  hvac = config.get<Control::HvacStoredConfigV2>("1_hvac_cfg2");
  EXPECT_EQ(hvac.references[0].local.isSet, 1);
  EXPECT_EQ(hvac.references[0].local.channelNo, 0);
  EXPECT_EQ(hvac.references[1].local.isSet, 0);
}

TEST_F(ServerMigrationTests, LegacyServiceBaselineDoesNotGuessDiscoveryOrigin) {
  install();
  ASSERT_TRUE(config.setSuplaServerFromDiscovery("resolved-cluster.example"));
  const int before = config.commits;
  ASSERT_TRUE(ServerIdentity::configuredService(&config, "configured.example"));
  EXPECT_EQ(config.commits, before + 1);
  EXPECT_TRUE(identity.serverSyncComplete());
  EXPECT_LT(config.getBlobSize("sl-migration"), 0);
  auto stored = config.get<Control::HvacStoredConfigV2>("1_hvac_cfg2");
  EXPECT_EQ(stored.references[1].channelId, 901u);

  // Once the explicit-service baseline is available, an offline change is
  // detectable even with identical DEVICE_IDENTITIES on the next server.
  ASSERT_TRUE(ServerIdentity::configuredService(&config, "new.example"));
  EXPECT_TRUE(identity.fullScopeFenced());
  stored = config.get<Control::HvacStoredConfigV2>("1_hvac_cfg2");
  EXPECT_EQ(stored.referenceNamespace,
            Control::HvacReferenceNamespace::LOCAL_CHANNEL_NUMBER);
  EXPECT_EQ(stored.references[1].local.isSet, 0);
}

TEST_F(ServerMigrationTests, InventoryDoesNotProbeMissingKeysAndCoversSlot254) {
  config.recordSizeQueries = config.missingRecordQueries = 0;
  EXPECT_FALSE(ServerMigration::hasServerState(&config));
  EXPECT_EQ(config.recordSizeQueries, 0);
  install();
  auto hvac = config.get<Control::HvacStoredConfigV2>("1_hvac_cfg2");
  config.put("254_hvac_cfg2", hvac);
  const char oldPeer[] = {1, 2, 3};
  ASSERT_TRUE(
      PeerStoreTest::write(config, "sl-peer-254", oldPeer, sizeof(oldPeer)));
  ASSERT_TRUE(config.commit());
  config.missingRecordQueries = 0;
  ASSERT_EQ(accept(next()), SUPLA_SUPLAN_RESULT_OK);
  EXPECT_EQ(config.missingRecordQueries, 0);
  auto migrated = config.get<Control::HvacStoredConfigV2>("254_hvac_cfg2");
  EXPECT_EQ(migrated.referenceNamespace,
            Control::HvacReferenceNamespace::LOCAL_CHANNEL_NUMBER);
  EXPECT_EQ(migrated.references[1].local.isSet, 0);
  EXPECT_LT(PeerStoreTest::size(config, "sl-peer-254"), 0);
}

TEST_F(ServerMigrationTests,
       EnumerationFailureBlocksRecoveryUntilDamagedKeyIsReplaced) {
  install();
  config.failEnumeration = true;
  ASSERT_EQ(accept(next()), SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR);
  EXPECT_FALSE(identity.serverSyncComplete());
  config.failEnumeration = false;
  ASSERT_EQ(accept(next()), SUPLA_SUPLAN_RESULT_OK);
  identity.syncDone();
  EXPECT_TRUE(identity.serverSyncComplete());
  ASSERT_TRUE(config.setString("254_hvac_cfg2", "damaged"));
  ASSERT_TRUE(config.commit());
  auto another = next();
  another.DeviceId = 303;
  config.failErase = true;
  EXPECT_EQ(accept(another), SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR);
  EXPECT_FALSE(identity.serverSyncComplete());
  config.failErase = false;
  ASSERT_EQ(accept(another), SUPLA_SUPLAN_RESULT_OK);
  identity.syncDone();
  EXPECT_TRUE(identity.serverSyncComplete());
  EXPECT_EQ(config.getBlobSize("254_hvac_cfg2"),
            sizeof(Control::HvacStoredConfigV2));
}

TEST_F(ServerMigrationTests, TemporaryUnlockReferenceMigratesWithServerScope) {
  Control::ActionTriggerStoredConfig stored;
  stored.duration = 123;
  stored.edge = SUPLA_AT_SENSOR_EDGE_RISING;
  stored.sensor.assign(ChannelReference::server(501));
  config.put("4_at_tmp", stored);
  ASSERT_TRUE(config.commit());
  EXPECT_TRUE(ServerMigration::hasServerState(&config));
  ASSERT_EQ(accept(next()), SUPLA_SUPLAN_RESULT_OK);
  auto after = config.get<Control::ActionTriggerStoredConfig>("4_at_tmp");
  EXPECT_EQ(after.sensor.reference(), ChannelReference::local(0));
  EXPECT_EQ(after.duration, 123u);
  EXPECT_EQ(after.edge, SUPLA_AT_SENSOR_EDGE_RISING);
}

TEST_F(ServerMigrationTests, TemporaryUnlockForeignReferenceIsCleared) {
  Control::ActionTriggerStoredConfig stored;
  stored.sensor.assign(ChannelReference::server(901));
  config.put("4_at_tmp", stored);
  ASSERT_TRUE(config.commit());
  ASSERT_EQ(accept(next()), SUPLA_SUPLAN_RESULT_OK);
  auto after = config.get<Control::ActionTriggerStoredConfig>("4_at_tmp");
  EXPECT_EQ(after.sensor.reference(), ChannelReference());
}
