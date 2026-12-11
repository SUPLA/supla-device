// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include <authenticated_client_stub.h>
#include <supla/protocol/supla_srpc.h>

#include <vector>

#include "resource_binding_fixture.h"

namespace BindingTest {
using SupLanRemoteConfig = SupLanBindings;

class CoherenceSrpc : public Protocol::SuplaSrpc {
 public:
  explicit CoherenceSrpc(SuplaDeviceClass *device)
      : SuplaSrpc(device, SUPLA_SUPLAN_MIN_PROTO_VERSION) {}
  void prepare(void *handle) {
    if (!client) setNetworkClient(new AuthenticatedClientStub);
    srpc = handle;
    registered = 1;
  }
  ~CoherenceSrpc() { srpc = nullptr; }
};

TEST(SupLanChannelConfigPersistence,
       ServerStateInspectionDoesNotDiscardWrongTypePeerStore) {
  DurableConfig config;
  ASSERT_TRUE(config.setInt32("ordinary", 1));
  EXPECT_FALSE(ServerMigration::hasServerState(&config));
  ASSERT_TRUE(config.setInt32("sl-peers", 42));
  ASSERT_TRUE(config.commit());
  const int commits = config.commits;
  // Unknown storage must fail closed without repairing it in this query.
  EXPECT_TRUE(ServerMigration::hasServerState(&config));
  int32_t preserved = 0;
  EXPECT_TRUE(config.getInt32("sl-peers", &preserved));
  EXPECT_EQ(preserved, 42);
  EXPECT_EQ(config.commits, commits);
  std::array<uint8_t, ServerMigration::kPrefix + 6> fence = {};
  fence[3] = 1;
  putUint32(fence.data() + ServerMigration::kPrefix + 1, 604);
  ServerMigration migration = {fence.data()};
  ASSERT_TRUE(migration.migrate(&config));
  config.reboot();
  EXPECT_FALSE(ServerMigration::hasServerState(&config));
}

TEST_F(SupLanRemoteConfig,
       HvacAcceptedNoneSurvivesReplayRebootAndKeepsLocalFunction) {
  hvac->getChannel()->addToFuncList(SUPLA_BIT_FUNC_HVAC_THERMOSTAT_HEAT_COOL);
  hvac->changeFunction(SUPLA_CHANNELFNC_HVAC_THERMOSTAT_HEAT_COOL, true);
  const auto internal = hvac->getChannel()->getDefaultFunction();
  TSD_ChannelConfig none = {};
  static_cast<FollowupHvac *>(hvac)->setOutput(100, true);
  ASSERT_EQ(hvac->handleChannelConfig(&none, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac->getChannel()->getDefaultFunction(), internal);
  EXPECT_EQ(output.outputValue, 0);
  EXPECT_EQ(hvac->supLanFunction(), 0);
  EXPECT_EQ(storage.getBlobSize("4_hvac_cfg2"), 124);
  EXPECT_EQ(storedHvac().serverNone.channelId, 605);
  TDS_SuplaDeviceChannel_E snapshot;
  ASSERT_TRUE(buildChannelSnapshot(hvac->getChannel(), &snapshot));
  EXPECT_EQ(snapshot.Default, 0);
  EXPECT_FALSE(ChannelState(&snapshot, true).availableFor(
      ChannelCapability::HvacMaster));
  EXPECT_FALSE(ChannelState(&snapshot, true).availableFor(
      ChannelCapability::HvacDemand));
  EXPECT_TRUE(ChannelState(hvac->getChannel()).availableFor(
      ChannelCapability::HvacMaster));
  hvac->onRegistered(nullptr);
  EXPECT_EQ(hvac->supLanFunction(), 0);
  ASSERT_TRUE(storage.commit());
  storage.reboot();
  hvac->onLoadConfig(nullptr);
  EXPECT_EQ(hvac->supLanFunction(), 0);
  EXPECT_EQ(hvac->getChannel()->getDefaultFunction(), internal);
  const int commits = storage.commits;
  ASSERT_EQ(hvac->handleChannelConfig(&none, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(storage.commits, commits);
  auto active = bindingConfig(0, 0);
  active.Func = internal;
  active.ConfigSize = 0;
  ASSERT_EQ(hvac->handleChannelConfig(&active, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac->supLanFunction(), internal);
  EXPECT_EQ(storedHvac().serverNone.rootEpoch, 0);
  ASSERT_TRUE(storage.commit());
  storage.reboot();
  hvac->onLoadConfig(nullptr);
  EXPECT_EQ(hvac->supLanFunction(), internal);
}

TEST_F(SupLanRemoteConfig, AcceptedNoneRestoresInNewHvacWithoutServer) {
  TSD_ChannelConfig none = {};
  ASSERT_EQ(hvac->handleChannelConfig(&none, false),
            SUPLA_CONFIG_RESULT_TRUE);
  identity.load(nullptr);
  delete hvac;
  ASSERT_TRUE(storage.commit());
  storage.reboot();
  hvac = new FollowupHvac(&output);
  ASSERT_EQ(hvac->getChannelNumber(), 4);
  hvac->onLoadConfig(nullptr);
  hvac->onInit();
  identity.load(&storage);
  associations.load(&storage, &identity);
  EXPECT_TRUE(identity.identityAvailable());
  EXPECT_EQ(hvac->supLanFunction(), 0);
  TDS_SuplaDeviceChannel_E snapshot;
  ASSERT_TRUE(buildChannelSnapshot(hvac->getChannel(), &snapshot));
  EXPECT_EQ(snapshot.Default, 0);
  EXPECT_NE(hvac->getChannel()->getDefaultFunction(), 0);
}

TEST_F(SupLanRemoteConfig, NoneRecordRejectsCorruptVersionAndPartialScope) {
  TSD_ChannelConfig none = {};
  ASSERT_EQ(hvac->handleChannelConfig(&none, false),
            SUPLA_CONFIG_RESULT_TRUE);
  auto record = storedHvac();
  auto broken = record;
  Control::HvacConfiguration restored;
  broken.version = 99;
  EXPECT_FALSE(Control::restoreHvacConfig(broken, &restored));
  broken = record;
  broken.serverNone.channelId = 0;
  EXPECT_FALSE(Control::restoreHvacConfig(broken, &restored));
  ASSERT_TRUE(storage.setBlob("4_hvac_cfg2",
      reinterpret_cast<const char *>(&broken), sizeof(broken)));
  ASSERT_TRUE(storage.commit());
  storage.reboot();
  hvac->onLoadConfig(nullptr);
  EXPECT_NE(hvac->supLanFunction(), 0);
  broken = record;
  broken.serverNone.rootEpoch = 0;
  EXPECT_FALSE(Control::restoreHvacConfig(broken, &restored));
  ASSERT_TRUE(storage.setBlob("4_hvac_cfg2",
      reinterpret_cast<const char *>(&record), sizeof(record)));
  ASSERT_TRUE(storage.commit());
  storage.reboot();
  hvac->onLoadConfig(nullptr);
  EXPECT_EQ(hvac->supLanFunction(), 0);
}

TEST_F(SupLanRemoteConfig, ScalarEditPreservesNoneInOneCompleteRecord) {
  TSD_ChannelConfig none = {};
  ASSERT_EQ(hvac->handleChannelConfig(&none, false),
            SUPLA_CONFIG_RESULT_TRUE);
  ASSERT_TRUE(hvac->setOutputValueOnError(50));
  hvac->saveConfig();
  const auto record = storedHvac();
  EXPECT_EQ(record.serverNone.channelId, 605);
  ASSERT_TRUE(storage.commit());
  storage.reboot();
  hvac->onLoadConfig(nullptr);
  EXPECT_EQ(hvac->supLanFunction(), 0);
  EXPECT_EQ(storedHvac().scalars.OutputValueOnError, 50);
}

TEST_F(SupLanRemoteConfig, OriginalV2PrefixLoadsWithoutEagerRewrite) {
  hvac->saveConfig();
  auto record = storedHvac();
  constexpr size_t prefixSize =
      offsetof(Control::HvacStoredConfigV2, serverNone);
  static_assert(prefixSize == 112, "original V2 size");
  ASSERT_TRUE(storage.setBlob("4_hvac_cfg2",
      reinterpret_cast<const char *>(&record), prefixSize));
  ASSERT_TRUE(storage.commit());
  storage.reboot();
  hvac->onLoadConfig(nullptr);
  EXPECT_NE(hvac->supLanFunction(), 0);
  EXPECT_EQ(storage.getBlobSize("4_hvac_cfg2"), prefixSize);
  storage.failCommit = true;
  TSD_ChannelConfig none = {};
  EXPECT_EQ(hvac->handleChannelConfig(&none, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(storage.getBlobSize("4_hvac_cfg2"), sizeof(record));
  EXPECT_EQ(hvac->supLanFunction(), 0);
  storage.reboot();
  EXPECT_EQ(storage.getBlobSize("4_hvac_cfg2"), prefixSize);
  storage.failCommit = false;
  ASSERT_EQ(hvac->handleChannelConfig(&none, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(storage.getBlobSize("4_hvac_cfg2"), sizeof(record));
  EXPECT_EQ(storedHvac().serverNone.channelId, 605);
}

TEST_F(SupLanRemoteConfig, NoneRecordStagingFailureDoesNotRollBackProjection) {
  TSD_ChannelConfig config = {};
  const auto active = hvac->getChannel()->getDefaultFunction();
  storage.failWrite = true;
  EXPECT_EQ(hvac->handleChannelConfig(&config, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac->supLanFunction(), 0);
  storage.failWrite = false;
  ASSERT_EQ(hvac->handleChannelConfig(&config, false),
            SUPLA_CONFIG_RESULT_TRUE);
  storage.failWrite = true;
  config.Func = active;
  EXPECT_EQ(hvac->handleChannelConfig(&config, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac->supLanFunction(), active);
  storage.failWrite = false;
  config.Func = SUPLA_CHANNELFNC_HVAC_THERMOSTAT_DIFFERENTIAL;
  hvac->enableDifferentialFunctionSupport();
  ASSERT_EQ(hvac->handleChannelConfig(&config, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac->supLanFunction(), config.Func);
  EXPECT_EQ(storedHvac().serverNone.rootEpoch, 0);
}

TEST_F(SupLanRemoteConfig,
       HvacNoneScopeRejectsRemappedIdentityAndRootRotation) {
  TSD_ChannelConfig none = {};
  ASSERT_EQ(hvac->handleChannelConfig(&none, false),
            SUPLA_CONFIG_RESULT_TRUE);
  TSD_SuplaDeviceIdentities ids = {};
  ids.DeviceId = 202;
  ids.ChannelCount = 5;
  for (int i = 0; i < 5; ++i) ids.ChannelId[i] = 701 + i;
  ASSERT_EQ(identity.accept(ids).Result, SUPLA_SUPLAN_RESULT_OK);
  EXPECT_TRUE(identity.identityTransition());
  hvac->onServerIdentityTransition();
  EXPECT_EQ(hvac->supLanFunction(), hvac->getChannel()->getDefaultFunction());
  ASSERT_EQ(hvac->handleChannelConfig(&none, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac->supLanFunction(), 0);
  identity.syncDone();
  ASSERT_TRUE(identity.rotateRoot());
  EXPECT_EQ(hvac->supLanFunction(), hvac->getChannel()->getDefaultFunction());
}

TEST_F(SupLanRemoteConfig, LocalFunctionEditClearsAcceptedNoneWithoutCommit) {
  TSD_ChannelConfig none = {};
  ASSERT_EQ(hvac->handleChannelConfig(&none, false),
            SUPLA_CONFIG_RESULT_TRUE);
  identity.disconnected();
  storage.failCommit = true;
  hvac->changeFunction(hvac->getChannel()->getDefaultFunction(), true);
  EXPECT_EQ(hvac->supLanFunction(), hvac->getChannel()->getDefaultFunction());
  storage.failCommit = false;
  hvac->changeFunction(hvac->getChannel()->getDefaultFunction(), true);
  EXPECT_EQ(hvac->supLanFunction(), hvac->getChannel()->getDefaultFunction());
}

TEST(SupLanChannelConfigPersistence,
       NeverRegisteredZeroMigrationCleanupFailureAndCorruption) {
  Channel::resetToDefaults();
  RegisterDevice::resetToDefaults();
  SimpleTime time;
  DurableConfig storage;
  Storage::SetConfigInstance(&storage);
  Sensor::VirtualBinary binary;
  Sensor::Container container;
  Control::VirtualValve valve;
  Sensor::ContainerConfig legacy;
  legacy.sensorData[0].channelNumber = 0;
  legacy.sensorData[0].fillLevel = 80;
  Control::ValveConfig oldValve;
  oldValve.sensorData[0] = 0;
  oldValve.closeValveOnFloodType = 2;
  ASSERT_TRUE(storage.setBlob("1_container",
      reinterpret_cast<char *>(&legacy), sizeof(legacy)));
  ASSERT_TRUE(storage.setBlob("2_valve_cfg",
      reinterpret_cast<char *>(&oldValve), sizeof(oldValve)));
  ASSERT_TRUE(storage.commit());
  storage.events.clear();
  storage.failErase = true;
  container.onLoadConfig(nullptr);
  valve.onLoadConfig(nullptr);
  EXPECT_EQ(container.sensorReference(0), ChannelReference::local(0));
  EXPECT_EQ(valve.sensorReference(0), ChannelReference::local(0));
  ASSERT_EQ(storage.events[0], "function:1_fnc");
  ASSERT_EQ(storage.events[1], "write:1_cnt_cfg2");
  ASSERT_EQ(storage.events[2], "commit");
  ASSERT_EQ(storage.events[3], "erase:1_container");
  EXPECT_GE(storage.getBlobSize("1_container"), 0);
  storage.reboot();
  legacy.sensorData[0].channelNumber = 7;
  storage.setBlob("1_container", reinterpret_cast<char *>(&legacy),
                   sizeof(legacy));
  container.onLoadConfig(nullptr);
  EXPECT_EQ(container.sensorReference(0), ChannelReference::local(0));
  storage.failErase = false;
  time.advance(60001);
  container.iterateAlways();
  valve.iterateAlways();
  // No timer repairs failed cleanup; normal config loading may try again.
  EXPECT_GE(storage.getBlobSize("1_container"), 0);
  EXPECT_GE(storage.getBlobSize("2_valve_cfg"), 0);
  container.onLoadConfig(nullptr);
  valve.onLoadConfig(nullptr);
  EXPECT_EQ(storage.getBlobSize("1_container"), -1);
  EXPECT_EQ(storage.getBlobSize("2_valve_cfg"), -1);
  Sensor::ContainerStoredConfigV2 record;
  ASSERT_TRUE(storage.getBlob("1_cnt_cfg2",
      reinterpret_cast<char *>(&record), sizeof(record)));
  EXPECT_EQ(sizeof(record), 102);
  EXPECT_EQ(sizeof(Control::ValveStoredConfigV2), 137);
  record.config.sensorData[0].source.kind = 99;
  storage.setBlob("1_cnt_cfg2", reinterpret_cast<char *>(&record),
                   sizeof(record));
  container.onLoadConfig(nullptr);
  EXPECT_EQ(container.sensorReference(0), ChannelReference());
  Storage::SetConfigInstance(nullptr);
}

TEST_F(SupLanRemoteConfig,
       CoherenceMatchingFunctionRestoresAndMismatchRejectsLegacy) {
  for (int family = 0; family < 3; ++family) {
    SCOPED_TRACE(family);
    auto request = familyRequest(family);
    if (family == 2) {
      auto wire = reinterpret_cast<TChannelConfig_HVAC *>(request.Config);
      wire->MainThermometerChannelId = 1001;
    }
    auto element = familyElement(family);
    ASSERT_EQ(element->handleChannelConfig(&request, false),
              SUPLA_CONFIG_RESULT_TRUE);
    const auto reference = familyReference(family);
    ASSERT_EQ(reference, ChannelReference::server(1001));
    ASSERT_TRUE(storage.commit());
  storage.reboot();
    loadFamily(family);
    EXPECT_EQ(familyReference(family), reference);
    // A present mismatched V2 must not revive this superseded local blob.
    if (family == 0) {
      Sensor::ContainerConfig legacy;
      legacy.sensorData[0].channelNumber = 0;
      legacy.sensorData[0].fillLevel = 80;
      ASSERT_TRUE(storage.setBlob("1_container",
          reinterpret_cast<char *>(&legacy), sizeof(legacy)));
    } else if (family == 1) {
      Control::ValveConfig legacy;
      legacy.sensorData[0] = 0;
      ASSERT_TRUE(storage.setBlob("2_valve_cfg",
          reinterpret_cast<char *>(&legacy), sizeof(legacy)));
    } else {
      TChannelConfig_HVAC legacy;
      hvac->copyFullChannelConfigTo(&legacy);
      legacy.PumpSwitchIsSet = 1;
      legacy.PumpSwitchChannelNo = 3;
      ASSERT_TRUE(storage.setBlob("4_hvac_cfg",
          reinterpret_cast<char *>(&legacy), sizeof(legacy)));
    }
    ASSERT_TRUE(storage.setChannelFunction(element->getChannelNumber(), 0));
    ASSERT_TRUE(storage.commit());
    ASSERT_TRUE(storage.commit());
  storage.reboot();
    // HVAC NONE is not a valid internal selection: firmware default stays.
    if (family == 2) {
      hvac->enableDifferentialFunctionSupport();
      hvac->getChannel()->setDefaultFunction(
          SUPLA_CHANNELFNC_HVAC_THERMOSTAT_DIFFERENTIAL);
    }
    loadFamily(family);
    EXPECT_EQ(familyReference(family).kind, ChannelReferenceKind::NONE);
    EXPECT_GE(storage.getBlobSize(familyKey(family)), 0);
    if (family != 2) {
      EXPECT_EQ(element->getChannel()->getDefaultFunction(), 0);
    }
  }
}

TEST_F(SupLanRemoteConfig,
       CoherenceMissingUnsupportedAndZeroMarkerNeverSelectFunction) {
  for (int family = 0; family < 3; ++family) {
    auto element = familyElement(family);
    auto request = familyRequest(family);
    ASSERT_EQ(element->handleChannelConfig(&request, false),
              SUPLA_CONFIG_RESULT_TRUE);
    const auto function = element->getChannel()->getDefaultFunction();
    char key[SUPLA_CONFIG_MAX_KEY_SIZE] = {};
    storage.generateKey(key, element->getChannelNumber(), "fnc");
    ASSERT_TRUE(storage.eraseKey(key));
    ASSERT_TRUE(storage.commit());
    storage.reboot();
    loadFamily(family);
    EXPECT_EQ(element->getChannel()->getDefaultFunction(), function);
    ASSERT_TRUE(storage.setChannelFunction(element->getChannelNumber(), 9999));
    ASSERT_TRUE(storage.commit());
    storage.reboot();
    loadFamily(family);
    EXPECT_EQ(element->getChannel()->getDefaultFunction(), function);
    // No family recognizes zero as an absent-marker wildcard.
    const int size = storage.getBlobSize(familyKey(family));
    std::vector<char> bytes(size);
    ASSERT_TRUE(storage.getBlob(familyKey(family), bytes.data(), size));
    const size_t offset = family == 2 ? 2 : 1;
    std::memset(bytes.data() + offset, 0, 4);
    ASSERT_TRUE(storage.setBlob(familyKey(family), bytes.data(), size));
    ASSERT_TRUE(storage.commit());
    storage.reboot();
    loadFamily(family);
    EXPECT_EQ(element->getChannel()->getDefaultFunction(), function);
    EXPECT_EQ(familyReference(family), ChannelReference());
  }
}

TEST_F(SupLanRemoteConfig, CoherenceFunctionChangeAndReplayDeferMatchingPair) {
  for (int family = 0; family < 3; ++family) {
    auto request = familyRequest(family, true);
    auto element = familyElement(family);
    const int commits = storage.commits;
    ASSERT_EQ(element->handleChannelConfig(&request, false),
              SUPLA_CONFIG_RESULT_TRUE);
    EXPECT_EQ(storage.getChannelFunction(element->getChannelNumber()),
              request.Func);
    EXPECT_EQ(element->getChannel()->getDefaultFunction(), request.Func);
    const auto writes = storage.events.size();
    ASSERT_EQ(element->handleChannelConfig(&request, false),
              SUPLA_CONFIG_RESULT_TRUE);
    EXPECT_EQ(storage.commits, commits);
    EXPECT_EQ(storage.events.size(), writes);
    time.advance(5001);
    storage.saveIfNeeded();
    storage.reboot();
    loadFamily(family);
    EXPECT_EQ(element->getChannel()->getDefaultFunction(), request.Func);
  }
}

TEST_F(SupLanRemoteConfig, CoherenceStorageFailuresDoNotRollBackRuntime) {
  for (int family = 0; family < 3; ++family) {
    for (int failure = 0; failure < 3; ++failure) {
      SCOPED_TRACE(family);
      SCOPED_TRACE(failure);
      auto request = familyRequest(family, true);
      auto element = familyElement(family);
      storage.failFunction = failure == 0;
      storage.failWrite = failure == 1;
      storage.failCommit = failure == 2;
      EXPECT_EQ(element->handleChannelConfig(&request, false),
                SUPLA_CONFIG_RESULT_TRUE);
      EXPECT_EQ(element->getChannel()->getDefaultFunction(), request.Func);
      // No synchronous commit is attempted even on function changes.
      storage.failFunction = storage.failWrite = storage.failCommit = false;
    }
  }
}

TEST_F(SupLanRemoteConfig,
       CoherenceContainerNoneDoesNotRestoreActiveV2AfterRestart) {
  auto request = containerWire();
  ASSERT_EQ(container->handleChannelConfig(&request, false),
            SUPLA_CONFIG_RESULT_TRUE);
  request.Func = 0;
  request.ConfigSize = 0;
  ASSERT_EQ(container->handleChannelConfig(&request, false),
            SUPLA_CONFIG_RESULT_TRUE);
  ASSERT_TRUE(storage.commit());
  storage.reboot();
  container->onLoadConfig(nullptr);
  EXPECT_EQ(container->getChannel()->getDefaultFunction(), 0);
  EXPECT_EQ(container->sensorReference(0).kind, ChannelReferenceKind::NONE);
}

TEST_F(SupLanRemoteConfig,
       CoherenceHvacEmptyFunctionChangeHasNoSynchronousCommit) {
  TSD_ChannelConfig none = {};
  ASSERT_EQ(hvac->handleChannelConfig(&none, false), SUPLA_CONFIG_RESULT_TRUE);
  auto request = familyRequest(2, true);
  const int commits = storage.commits;
  ASSERT_EQ(hvac->handleChannelConfig(&request, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(storage.commits, commits);
  time.advance(5001);
  storage.saveIfNeeded();
  EXPECT_EQ(storage.commits, commits + 1);
}


TEST_F(SupLanRemoteConfig, CoherenceLocalOfflineChangesSurviveRestart) {
  identity.disconnected();
  ASSERT_TRUE(container->setRuntimeFunction(SUPLA_CHANNELFNC_SEPTIC_TANK));
  ASSERT_TRUE(container->setSensorSlot(0, 0, 80));
  container->saveConfig();
  ASSERT_TRUE(valve->addSensor(0));
  valve->saveConfig();
  hvac->enableDifferentialFunctionSupport();
  hvac->changeFunction(SUPLA_CHANNELFNC_HVAC_THERMOSTAT_DIFFERENTIAL, true);
  Sensor::VirtualThermometer thermometer;
  ASSERT_TRUE(hvac->setMainThermometerChannelNo(
      thermometer.getChannelNumber()));
  hvac->saveConfig();
  time.advance(5001);
  storage.saveIfNeeded();
  storage.reboot();
  container->getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_CONTAINER);
  hvac->getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
  container->onLoadConfig(nullptr);
  valve->onLoadConfig(nullptr);
  hvac->onLoadConfig(nullptr);
  EXPECT_EQ(container->getChannel()->getDefaultFunction(),
            SUPLA_CHANNELFNC_SEPTIC_TANK);
  EXPECT_EQ(container->sensorReference(0), ChannelReference::local(0));
  EXPECT_EQ(valve->sensorReference(0), ChannelReference::local(0));
  EXPECT_EQ(hvac->getChannel()->getDefaultFunction(),
            SUPLA_CHANNELFNC_HVAC_THERMOSTAT_DIFFERENTIAL);
}

TEST_F(SupLanRemoteConfig,
       SyncDoneBeforeConfigUploadResultDoesNotWaitForChannelConfig) {
  for (bool empty : {true, false}) {
    SCOPED_TRACE(empty);
    SuplaDeviceClass device;
    CoherenceSrpc srpc(&device);
    int handle = 0;
    srpc.prepare(&handle);
    auto &syncIdentity = srpc.serverIdentity();
    syncIdentity.load(&storage);
    ASSERT_TRUE(syncIdentity.registrationStarted());
    syncIdentity.registrationSucceeded();
    TSD_SuplaDeviceIdentities ids = {};
    ids.DeviceId = 202;
    ids.ChannelCount = 5;
    for (int i = 0; i < 5; ++i) ids.ChannelId[i] = 601 + i;
    ASSERT_EQ(syncIdentity.accept(ids).Result, SUPLA_SUPLAN_RESULT_OK);
    for (int family = 0; family < 3; ++family) {
      auto element = familyElement(family);
      auto request = familyRequest(family);
      ASSERT_EQ(element->handleChannelConfig(&request),
                SUPLA_CONFIG_RESULT_TRUE);
      element->onRegistered(nullptr);
      const auto reference = familyReference(family);
      const auto function = element->getChannel()->getDefaultFunction();
      request.ConfigSize = empty ? 0 : 1;
      EXPECT_EQ(element->handleChannelConfig(&request),
                empty ? SUPLA_CONFIG_RESULT_TRUE
                      : SUPLA_CONFIG_RESULT_DATA_ERROR);
      EXPECT_EQ(familyReference(family), reference);
      EXPECT_EQ(element->getChannel()->getDefaultFunction(), function);
    }
    // The server marker arrives before any reply to device-originated upload.
    // Neither invalid ChannelConfig nor pending persistence blocks the marker.
    storage.failCommit = true;
    srpc.onDeviceSyncDone();
    EXPECT_TRUE(syncIdentity.serverSyncComplete());
    storage.failCommit = false;
    for (int family = 0; family < 3; ++family) {
      TSDS_SetChannelConfigResult result = {};
      result.Result = SUPLA_CONFIG_RESULT_TRUE;
      static_cast<ElementWithChannelActions *>(familyElement(family))
          ->handleSetChannelConfigResult(&result);
    }
    EXPECT_TRUE(syncIdentity.serverSyncComplete());
  }
}


TEST_F(SupLanRemoteConfig,
       CoherenceColdHvacMissingFunctionUsesFirmwareSelection) {
  auto request = bindingConfig(1001, 0);
  ASSERT_EQ(hvac->handleChannelConfig(&request, false),
            SUPLA_CONFIG_RESULT_TRUE);
  ASSERT_TRUE(storage.eraseKey("4_fnc"));
  ASSERT_TRUE(storage.commit());
  delete hvac;
  storage.reboot();
  hvac = new FollowupHvac(&output);
  ASSERT_EQ(hvac->getChannel()->getDefaultFunction(), 0);
  hvac->onLoadConfig(nullptr);
  EXPECT_EQ(hvac->getChannel()->getDefaultFunction(),
            SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
  EXPECT_EQ(hvac->bindingTarget(0), ChannelReference::server(1001));
  hvac->onInit();
  EXPECT_EQ(hvac->bindingTarget(0), ChannelReference::server(1001));
}


TEST_F(SupLanRemoteConfig,
       CoherenceNewMarkerWithOldFunctionFailsClosedAfterCrash) {
  for (int family = 0; family < 3; ++family) {
    auto element = familyElement(family);
    const auto oldFunction = element->getChannel()->getDefaultFunction();
    auto request = familyRequest(family, true);
    ASSERT_EQ(element->handleChannelConfig(&request, false),
              SUPLA_CONFIG_RESULT_TRUE);
    // Emulate a multi-key power cut exposing the new blob but old selector.
    ASSERT_TRUE(storage.setChannelFunction(element->getChannelNumber(),
                                          oldFunction));
    ASSERT_TRUE(storage.commit());
    storage.reboot();
    loadFamily(family);
    EXPECT_EQ(element->getChannel()->getDefaultFunction(), oldFunction);
    EXPECT_EQ(familyReference(family).kind, ChannelReferenceKind::NONE);
  }
}

TEST_F(SupLanRemoteConfig,
       CoherenceFullActiveFunctionReplacementSurvivesReboot) {
  for (int family : {0, 2}) {
    auto request = familyRequest(family);
    auto element = familyElement(family);
    ASSERT_EQ(element->handleChannelConfig(&request, false),
              SUPLA_CONFIG_RESULT_TRUE);
    request.Func = familyRequest(family, true).Func;
    if (family == 0) {
      auto wire = reinterpret_cast<TChannelConfig_Container *>(request.Config);
      wire->WarningAboveLevel = 90;
    } else {
      auto wire = reinterpret_cast<TChannelConfig_HVAC *>(request.Config);
      wire->OutputValueOnError = 50;
    }
    ASSERT_EQ(element->handleChannelConfig(&request, false),
              SUPLA_CONFIG_RESULT_TRUE);
    ASSERT_TRUE(storage.commit());
  storage.reboot();
    loadFamily(family);
    EXPECT_EQ(element->getChannel()->getDefaultFunction(), request.Func);
    EXPECT_EQ(familyReference(family), ChannelReference::server(1001));
    if (family == 2) {
      EXPECT_EQ(storedHvac().scalars.OutputValueOnError, 50);
    }
  }
}


TEST_F(SupLanRemoteConfig,
       CoherenceRestartBeforeSaveRestoresOldPairAndReplayConverges) {
  for (int family = 0; family < 3; ++family) {
    auto element = familyElement(family);
    auto request = familyRequest(family);
    ASSERT_EQ(element->handleChannelConfig(&request, false),
              SUPLA_CONFIG_RESULT_TRUE);
    ASSERT_TRUE(storage.commit());
    const auto previous = element->getChannel()->getDefaultFunction();
    request = familyRequest(family, true);
    ASSERT_EQ(element->handleChannelConfig(&request, false),
              SUPLA_CONFIG_RESULT_TRUE);
    // Power loss drops staged B and restores the coherent durable A.
    storage.reboot();
    loadFamily(family);
    EXPECT_EQ(element->getChannel()->getDefaultFunction(), previous);
    EXPECT_EQ(familyReference(family), ChannelReference::server(1001));
    // An unchanged-identity replay converges immediately without a commit.
    const int commits = storage.commits;
    ASSERT_EQ(element->handleChannelConfig(&request, false),
              SUPLA_CONFIG_RESULT_TRUE);
    EXPECT_EQ(element->getChannel()->getDefaultFunction(), request.Func);
    EXPECT_EQ(storage.commits, commits);
  }
}


TEST_F(SupLanRemoteConfig,
       CoherenceMalformedVersionAndLengthRejectWholeRecord) {
  for (int family = 0; family < 3; ++family) {
    auto element = familyElement(family);
    auto request = familyRequest(family);
    ASSERT_EQ(element->handleChannelConfig(&request, false),
              SUPLA_CONFIG_RESULT_TRUE);
    const auto function = element->getChannel()->getDefaultFunction();
    const int size = storage.getBlobSize(familyKey(family));
    std::vector<char> original(size);
    ASSERT_TRUE(storage.getBlob(familyKey(family), original.data(), size));
    for (bool badVersion : {true, false}) {
      auto bytes = original;
      if (badVersion) bytes[0] = 99;
      ASSERT_TRUE(storage.setBlob(familyKey(family), bytes.data(),
                                   badVersion ? size : size - 1));
      ASSERT_TRUE(storage.commit());
      storage.reboot();
      loadFamily(family);
      EXPECT_EQ(element->getChannel()->getDefaultFunction(), function);
      EXPECT_EQ(familyReference(family).kind, ChannelReferenceKind::NONE);
    }
  }
}

TEST_F(SupLanRemoteConfig,
       DeviceIdMigrationSanitizesLiveFallbackBeforeCloudUpload) {
  auto c = containerWire();
  auto v = valveWire();
  auto h = bindingConfig(1001, 0);
  ASSERT_EQ(container->handleChannelConfig(&c), SUPLA_CONFIG_RESULT_TRUE);
  ASSERT_EQ(valve->handleChannelConfig(&v), SUPLA_CONFIG_RESULT_TRUE);
  ASSERT_EQ(hvac->handleChannelConfig(&h), SUPLA_CONFIG_RESULT_TRUE);
  SuplaDeviceClass device;
  CoherenceSrpc srpc(&device);
  int handle = 0;
  srpc.prepare(&handle);
  auto &current = srpc.serverIdentity();
  current.load(&storage);
  ASSERT_TRUE(current.registrationStarted());
  current.registrationSucceeded();
  TSD_SuplaDeviceIdentities ids = {};
  ids.DeviceId = 303;
  ids.ChannelCount = 5;
  for (int i = 0; i < 5; ++i) ids.ChannelId[i] = 701 + i;
  ASSERT_EQ(current.accept(ids).Result, SUPLA_SUPLAN_RESULT_OK);
  EXPECT_EQ(container->sensorReference(0), ChannelReference());
  EXPECT_EQ(valve->sensorReference(0), ChannelReference());
  EXPECT_EQ(hvac->bindingTarget(0), ChannelReference());
  EXPECT_EQ(adapter.remoteResources()->consumerCount(), 0);
  // Empty Cloud config accepts the durable sanitized fallback for each family.
  for (int family = 0; family < 3; ++family) {
    auto request = familyRequest(family);
    request.ConfigSize = 0;
    ASSERT_EQ(familyElement(family)->handleChannelConfig(&request),
              SUPLA_CONFIG_RESULT_TRUE);
  }
  TChannelConfig_HVAC wire;
  int size = 0;
  hvac->fillChannelConfig(&wire, &size, SUPLA_CONFIG_TYPE_DEFAULT);
  ASSERT_EQ(size, sizeof(wire));
  EXPECT_EQ(wire.PumpSwitchChannelId, 0u);
  EXPECT_EQ(wire.HeatOrColdSourceSwitchChannelId, 0u);
  // SYNC_DONE precedes upload ACK; the sanitized identity is already durable.
  srpc.onDeviceSyncDone();
  EXPECT_TRUE(current.serverSyncComplete());
  // Later authoritative Cloud configuration replaces the sanitized fallback.
  h = bindingConfig(9009, 0);
  ASSERT_EQ(hvac->handleChannelConfig(&h), SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac->bindingTarget(0), ChannelReference::server(9009));
}

}  // namespace BindingTest
