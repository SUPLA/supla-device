// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <memory>
#include <vector>

#include "resource_binding_fixture.h"

namespace BindingTest {
TEST_F(SupLanBindings, SharedContainerValveMetadataTtlAndRecovery) {
  auto c = containerWire();
  auto v = valveWire();
  ASSERT_EQ(container->applyChannelConfig(&c), ApplyConfigResult::Success);
  ASSERT_EQ(valve->applyChannelConfig(&v), ApplyConfigResult::Success);
  EXPECT_EQ(adapter.remoteResources()->resourceCount(), 1);
  EXPECT_EQ(adapter.remoteResources()->consumerCount(), 2);
  binary(true);
  time.advance(1000);
  // TTL boundary is unavailable; no invented DRY or empty container level.
  EXPECT_FALSE(valve->isFloodDetected());
  binary(true);
  EXPECT_TRUE(valve->isFloodDetected());
  EXPECT_FALSE(valve->isFloodDetected());
  binary(true, SUPLA_CHANNELFNC_POWERSWITCH);
  EXPECT_FALSE(valve->isFloodDetected());
  binary(true);
  EXPECT_TRUE(valve->isFloodDetected());
  time.advance(100);
  container->iterateAlways();
  EXPECT_EQ(container->getChannel()->getContainerFillValue(), 80);
  peers.replaceAcl(0, 2, nullptr, 0);
  container->iterateAlways();
  time.advance(10000);
  container->iterateAlways();
  EXPECT_EQ(container->getChannel()->getContainerFillValue(), -1);
}

TEST_F(SupLanBindings, FullSlotsAndUnavailableInputsAreRetained) {
  auto c = containerWire();
  auto wire = reinterpret_cast<TChannelConfig_Container *>(c.Config);
  for (int i = 0; i < 10; ++i) {
    wire->SensorInfo[i].ChannelId = i % 2 ? 601 : 1001;
    wire->SensorInfo[i].FillLevel = i * 10;
  }
  wire->AlarmAboveLevel = 90;
  wire->Reserved[3] = 42;
  ASSERT_EQ(container->applyChannelConfig(&c), ApplyConfigResult::Success);
  TChannelConfig_Container outgoing;
  int size;
  container->fillChannelConfig(&outgoing, &size, 0);
  ASSERT_EQ(size, sizeof(outgoing));
  EXPECT_EQ(std::memcmp(&outgoing, wire, size), 0);
  auto v = valveWire();
  auto valves = reinterpret_cast<TChannelConfig_Valve *>(v.Config);
  for (int i = 0; i < 20; ++i) valves->SensorInfo[i].ChannelId = 1001 + i;
  ASSERT_EQ(valve->applyChannelConfig(&v), ApplyConfigResult::Success);
  TChannelConfig_Valve valveOut;
  valve->fillChannelConfig(&valveOut, &size, 0);
  ASSERT_EQ(size, sizeof(valveOut));
  EXPECT_EQ(std::memcmp(&valveOut, valves, size), 0);
  EXPECT_EQ(adapter.remoteResources()->resourceExhausted(),
            RemoteResourceManager::kCapacity < 20);
  EXPECT_EQ(valve->sensorReference(19), ChannelReference::server(1020));
  EXPECT_FALSE(valve->isFloodDetected());
  // No preemption; removing admitted Container interests releases slots.
  wire->SensorInfo[0].ChannelId = 0;
  for (int i = 1; i < 10; ++i) wire->SensorInfo[i].ChannelId = 0;
  ASSERT_EQ(container->applyChannelConfig(&c), ApplyConfigResult::Success);
  adapter.remoteResources()->iterate(time.value);
  EXPECT_GT(adapter.remoteResources()->consumerCount(), 0);
}

TEST_F(SupLanBindings, AcceptedRuntimeDoesNotRequireConfigBackend) {
  for (int family = 0; family < 3; ++family) {
    auto request = familyRequest(family);
    auto element = familyElement(family);
    Storage::SetConfigInstance(nullptr);
    const auto result = element->handleChannelConfig(&request, false);
    Storage::SetConfigInstance(&storage);
    ASSERT_EQ(result, SUPLA_CONFIG_RESULT_TRUE);
    EXPECT_EQ(familyReference(family), ChannelReference::server(1001));
  }
  TSD_ChannelConfig none = {};
  Storage::SetConfigInstance(nullptr);
  const auto result = hvac->handleChannelConfig(&none, false);
  Storage::SetConfigInstance(&storage);
  ASSERT_EQ(result, SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac->supLanFunction(), 0);
}

TEST_F(SupLanBindings, DeferredCommitFailureKeepsRuntimeAndRetriesLatestState) {
  auto c = containerWire();
  const int commits = storage.commits;
  storage.failCommit = true;
  ASSERT_EQ(container->handleChannelConfig(&c, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(container->sensorReference(0), ChannelReference::server(1001));
  EXPECT_EQ(storage.commits, commits);
  time.advance(5001);
  storage.saveIfNeeded();
  EXPECT_EQ(storage.commits, commits + 1);
  for (int i = 0; i < 100; ++i) storage.saveIfNeeded();
  EXPECT_EQ(storage.commits, commits + 1);
  auto wire = reinterpret_cast<TChannelConfig_Container *>(c.Config);
  wire->SensorInfo[0].ChannelId = 1002;
  ASSERT_EQ(container->handleChannelConfig(&c, false),
            SUPLA_CONFIG_RESULT_TRUE);
  storage.failCommit = false;
  time.advance(5001);
  storage.saveIfNeeded();
  EXPECT_EQ(storage.commits, commits + 2);
  storage.reboot();
  container->onLoadConfig(nullptr);
  EXPECT_EQ(container->sensorReference(0), ChannelReference::server(1002));
  // Setter failure is diagnostic, not a rejected runtime configuration.
  auto v = valveWire();
  storage.failWrite = true;
  ASSERT_EQ(valve->handleChannelConfig(&v, false), SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(valve->sensorReference(0), ChannelReference::server(1001));
}

TEST_F(SupLanBindings, LocalUpdatePreservesRemoteReferenceAndNoFallback) {
  auto c = containerWire();
  ASSERT_EQ(container->applyChannelConfig(&c), ApplyConfigResult::Success);
  EXPECT_FALSE(container->setSensorSlot(0, 0, 50));
  auto wire = reinterpret_cast<TChannelConfig_Container *>(c.Config);
  wire->SensorInfo[0].IsSet = 1;
  wire->SensorInfo[0].ChannelNo = 0;
  ASSERT_EQ(container->applyChannelConfig(&c, true),
            ApplyConfigResult::Success);
  EXPECT_EQ(container->sensorReference(0), ChannelReference::server(1001));
  auto v = valveWire();
  ASSERT_EQ(valve->applyChannelConfig(&v), ApplyConfigResult::Success);
  std::memset(v.Config, 0, v.ConfigSize);
  ASSERT_EQ(valve->applyChannelConfig(&v, true), ApplyConfigResult::Success);
  EXPECT_EQ(valve->sensorReference(0), ChannelReference::server(1001));
}

TEST_F(SupLanBindings, OrdinaryReadDoesNotAllocateBindingOwner) {
  EXPECT_EQ(adapter.remoteResources()->bindings, nullptr);
  ASSERT_TRUE(adapter.remoteResources()->consume(
      {77, {kResourceTypeChannel, 1001}, kPermissionRead}));
  for (int i = 0; i < 3; ++i) {
    adapter.iterate(time.value);
    time.advance(10);
  }
  EXPECT_EQ(adapter.remoteResources()->bindings, nullptr);
  adapter.remoteResources()->remove(77);
}

TEST_F(SupLanBindings, FirstRemoteDemandCanRetryAfterAllocationFailure) {
  auto resources = adapter.remoteResources();
  const ConsumeIntent demand = {77, {kResourceTypeChannel, 1001},
                                kPermissionRead};
  failSupLanAllocationAfter(0);
  EXPECT_FALSE(resources->consume(demand));
  failSupLanAllocationAfter(-1);
  EXPECT_EQ(resources->consumerCount(), 0);
  EXPECT_EQ(resources->resourceCount(), 0);
  EXPECT_FALSE(resources->allowPresence(0, time.value));
  ASSERT_TRUE(resources->consume(demand));
  binary(true);
  const auto old = resources->state(demand.resource, time.value);
  ASSERT_TRUE(old.available());
  resources->remove(77);
  EXPECT_FALSE(old.available());
  failSupLanAllocationAfter(0);
  EXPECT_TRUE(resources->consume(demand));
  failSupLanAllocationAfter(-1);
  EXPECT_FALSE(old.available());
}

TEST_F(SupLanBindings, AssociationWorkspaceFailurePreservesStoredRights) {
  auto changed = request;
  changed.AclRevision++;
  changed.Resources[0].ResourceId++;
  failSupLanAllocationAfter(0);
  EXPECT_EQ(associations.accept(changed).Result,
            SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR);
  EXPECT_TRUE(peers.authorize(0, {kResourceTypeChannel, 1001},
                              kPermissionRead));
  associations.load(&storage, &identity);
  failSupLanAllocationAfter(-1);
  EXPECT_FALSE(associations.storageReady());
  EXPECT_EQ(peers.size(), 0);
  time.advance(1000);
  associations.retryLoad(time.value);
  ASSERT_TRUE(associations.storageReady());
  EXPECT_TRUE(peers.authorize(0, {kResourceTypeChannel, 1001},
                              kPermissionRead));
  EXPECT_FALSE(peers.authorize(0, {kResourceTypeChannel, 1002},
                               kPermissionRead));
  EXPECT_EQ(associations.accept(changed).Result, SUPLA_SUPLAN_RESULT_OK);
}

TEST_F(SupLanBindings, IdentityMigrationDoesNotAllocateUnusedBindingOwner) {
  ASSERT_EQ(adapter.remoteResources()->bindings, nullptr);
  TSD_SuplaDeviceIdentities ids = {};
  ids.DeviceId = 203;
  ids.ChannelCount = 5;
  for (int i = 0; i < 5; ++i) ids.ChannelId[i] = 701 + i;
  ASSERT_EQ(identity.accept(ids).Result, SUPLA_SUPLAN_RESULT_OK);
  EXPECT_EQ(adapter.remoteResources()->bindings, nullptr);
  identity.syncDone();
  adapter.iterate(time.value);
  EXPECT_EQ(adapter.remoteResources()->bindings, nullptr);
}

TEST_F(SupLanBindings, FirstBindingCreatesOwnerAndOomRejectsInstallation) {
  ASSERT_EQ(adapter.remoteResources()->bindings, nullptr);
  auto body = binding();
  failSupLanAllocationAfter(0);
  const auto result = adapter.receiveBindings(0, body.data(), body.size());
  failSupLanAllocationAfter(-1);
  EXPECT_EQ(result, SUPLA_RESULTCODE_UNKNOWN_ERROR);
  EXPECT_EQ(adapter.remoteResources()->bindings, nullptr);
  EXPECT_LT(PeerStoreTest::size(storage, "slb_0"), 0);
  ASSERT_EQ(adapter.receiveBindings(0, body.data(), body.size()), 3);
  ASSERT_NE(adapter.remoteResources()->bindings, nullptr);
  EXPECT_EQ(adapter.remoteResources()->bindings->bindingCount(), 1);
}

TEST_F(SupLanBindings, EmptySetNeedsNoDestinationAndFailedInstallIsRetryable) {
  auto manager = adapter.resourceBindings();
  ASSERT_NE(manager, nullptr);
  const uint8_t empty = 0;
  const auto body = binding();
  failSupLanAllocationAfter(0);
  EXPECT_EQ(manager->accept(0, &empty, 1), 3);
  EXPECT_EQ(manager->accept(0, body.data(), body.size()), 26);
  failSupLanAllocationAfter(-1);
  EXPECT_EQ(manager->bindingCount(), 0);
  EXPECT_LT(PeerStoreTest::size(storage, "slb_0"), 0);
  ASSERT_EQ(manager->accept(0, body.data(), body.size()), 3);
  EXPECT_EQ(manager->bindingCount(), 1);
}

TEST_F(SupLanBindings, RetainedBindingRestoresWithoutServerOrExplicitGetter) {
  auto body = binding();
  uint8_t record[41] = {1};
  memcpy(record + 1, peers.get(0)->contextBytes, 27);
  memcpy(record + 28, body.data(), body.size());
  ASSERT_TRUE(PeerStoreTest::write(
      storage, "slb_0", reinterpret_cast<char *>(record), sizeof(record)));
  ASSERT_TRUE(storage.commit());
  storage.reboot();
  associations.load(&storage, &identity);
  adapter.attachServerAssociations(&associations);
  EXPECT_EQ(adapter.remoteResources()->bindings, nullptr);
  adapter.iterate(time.value);
  ASSERT_NE(adapter.remoteResources()->bindings, nullptr);
  EXPECT_EQ(adapter.remoteResources()->bindings->bindingCount(), 1);
  EXPECT_EQ(adapter.remoteResources()->bindings->relayBindingStatus(3),
            RelayBindingStatus::Configured);
}

TEST_F(SupLanBindings, LazyInventoryFailureBlocksRevokeWithoutAllocating) {
  adapter.attachServerAssociations(&associations);
  storage.failEnumeration = true;
  auto revoke = request;
  revoke.AclRevision = 2;
  revoke.ResourceCount = 0;
  EXPECT_EQ(associations.accept(revoke).Result,
            SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR);
  ASSERT_NE(peers.get(0), nullptr);
  EXPECT_TRUE(peers.authorize(0, {kResourceTypeChannel, 1001},
                              kPermissionRead));
  EXPECT_EQ(adapter.remoteResources()->bindings, nullptr);
  storage.failEnumeration = false;
  EXPECT_EQ(associations.accept(revoke).Result, SUPLA_SUPLAN_RESULT_OK);
  EXPECT_EQ(adapter.remoteResources()->bindings, nullptr);
}

TEST_F(SupLanBindings, RevokeDoesNotNeedToAllocateRetainedBindingOwner) {
  const auto body = binding();
  uint8_t record[41] = {1};
  memcpy(record + 1, peers.get(0)->contextBytes, 27);
  memcpy(record + 28, body.data(), body.size());
  ASSERT_TRUE(PeerStoreTest::write(storage, "slb_0",
      reinterpret_cast<char *>(record), sizeof(record)));
  ASSERT_TRUE(storage.commit());
  associations.load(&storage, &identity);
  adapter.attachServerAssociations(&associations);
  auto revoke = request;
  revoke.AclRevision = 2;
  revoke.ResourceCount = 0;
  failSupLanAllocationAfter(0);
  const auto result = associations.accept(revoke).Result;
  failSupLanAllocationAfter(-1);
  EXPECT_EQ(result, SUPLA_SUPLAN_RESULT_OK);
  EXPECT_EQ(peers.get(0), nullptr);
  EXPECT_EQ(adapter.remoteResources()->bindings, nullptr);
  EXPECT_LT(PeerStoreTest::size(storage, "slb_0"), 0);
  adapter.iterate(time.value);
  EXPECT_EQ(adapter.remoteResources()->bindings, nullptr);
}

TEST_F(SupLanBindings, LateHvacTargetCreatesBindingOwner) {
  ASSERT_EQ(adapter.remoteResources()->bindings, nullptr);
  auto candidate = bindingConfig(9001, 0);
  ASSERT_EQ(hvac->handleChannelConfig(&candidate, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(adapter.remoteResources()->bindings, nullptr);
  adapter.iterate(time.value);
  EXPECT_NE(adapter.remoteResources()->bindings, nullptr);
}

TEST_F(SupLanBindings, DynamicallyAddedHvacStartsBindingFeature) {
  ASSERT_EQ(adapter.remoteResources()->bindings, nullptr);
  auto candidate = bindingConfig(9001, 0);
  FollowupHvac added(&output);
  added.getChannel()->setDefault(SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
  added.onLoadConfig(nullptr);
  added.onInit();
  ASSERT_EQ(added.handleChannelConfig(&candidate, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(adapter.remoteResources()->bindings, nullptr);
  adapter.iterate(time.value);
  EXPECT_NE(adapter.remoteResources()->bindings, nullptr);
}

TEST_F(SupLanBindings, BindingConfigReconciliationIsEventDriven) {
  auto counted = static_cast<FollowupHvac *>(hvac);
  auto config = bindingConfig(9001, 0);
  ASSERT_EQ(hvac->handleChannelConfig(&config, false),
            SUPLA_CONFIG_RESULT_TRUE);
  adapter.iterate(time.value);
  auto manager = adapter.remoteResources()->bindings;
  ASSERT_NE(manager, nullptr);
  const int initial = counted->discoveryChecks;
  ASSERT_GT(initial, 0);
  for (int i = 0; i < 100; ++i) manager->iterate(++time.value);
  EXPECT_EQ(counted->discoveryChecks, initial);

  // Config changes coalesce; callback does no discovery or provisioning.
  const int shares = adapter.shares;
  adapter.notifyConfigChange(hvac->getChannelNumber());
  adapter.notifyConfigChange(hvac->getChannelNumber());
  EXPECT_EQ(counted->discoveryChecks, initial);
  EXPECT_EQ(adapter.shares, shares);
  manager->iterate(++time.value);
  EXPECT_EQ(counted->discoveryChecks, initial + 1);

  manager->serverReconnected();
  for (int i = 0; i < 100; ++i) manager->iterate(++time.value);
  EXPECT_EQ(counted->discoveryChecks, initial + 1);

  // Persistence failure never blocks a newly accepted runtime dependency.
  storage.failCommit = true;
  config = bindingConfig(9002, 0);
  ASSERT_EQ(hvac->handleChannelConfig(&config, false),
            SUPLA_CONFIG_RESULT_TRUE);
  manager->iterate(++time.value);
  const int changed = counted->discoveryChecks;
  for (int i = 0; i < 100; ++i) manager->iterate(++time.value);
  EXPECT_EQ(counted->discoveryChecks, changed);
  storage.failCommit = false;
  time.advance(5001);
  storage.saveIfNeeded();
  manager->iterate(++time.value);
  EXPECT_EQ(counted->discoveryChecks, changed);

  // Mapping revision is checked even when callers drive the manager directly.
  ASSERT_TRUE(identity.registrationStarted());
  identity.registrationSucceeded();
  TSD_SuplaDeviceIdentities ids = {};
  ids.DeviceId = 202;
  ids.ChannelCount = 5;
  for (int i = 0; i < 5; ++i) ids.ChannelId[i] = 601 + i;
  ASSERT_EQ(identity.accept(ids).Result, SUPLA_SUPLAN_RESULT_OK);
  identity.syncDone();
  manager->iterate(++time.value);
  EXPECT_GT(counted->discoveryChecks, changed);
}

TEST_F(SupLanBindings, BindingBootDiscoveryRetriesLazyAllocation) {
  auto config = bindingConfig(9001, 0);
  ASSERT_EQ(hvac->handleChannelConfig(&config, false),
            SUPLA_CONFIG_RESULT_TRUE);
  hvac->onLoadConfig(nullptr);
  ASSERT_EQ(hvac->bindingTarget(0), ChannelReference::server(9001));
  adapter.onInit();
  failSupLanAllocationAfter(0);
  adapter.iterate(++time.value);
  EXPECT_EQ(adapter.remoteResources()->bindings, nullptr);
  failSupLanAllocationAfter(-1);
  adapter.iterate(++time.value);
  ASSERT_NE(adapter.remoteResources()->bindings, nullptr);
  EXPECT_EQ(adapter.shares, 1);
  EXPECT_EQ(adapter.lastShare.DestinationResource.ResourceId, 9001);
}

TEST_F(SupLanBindings, OutgoingAllocationFailureRetriesDiscovery) {
  auto manager = adapter.resourceBindings();
  ASSERT_NE(manager, nullptr);
  auto config = bindingConfig(9001, 0);
  ASSERT_EQ(hvac->handleChannelConfig(&config, false),
            SUPLA_CONFIG_RESULT_TRUE);
  failSupLanAllocationAfter(0);
  manager->iterate(++time.value);
  failSupLanAllocationAfter(-1);
  EXPECT_EQ(adapter.shares, 0);
  manager->iterate(++time.value);
  EXPECT_EQ(adapter.shares, 1);
  EXPECT_EQ(adapter.lastShare.DestinationResource.ResourceId, 9001);
}

TEST_F(SupLanBindings, SupersededPendingBindingsReleaseIntentSlots) {
  auto config = bindingConfig(9001, 0);
  ASSERT_EQ(hvac->handleChannelConfig(&config, false),
            SUPLA_CONFIG_RESULT_TRUE);
  auto manager = adapter.resourceBindings();
  manager->iterate(++time.value);
  for (int i = 0; i < SUPLAN_MAX_BINDING_INTENTS + 2; ++i) {
    const uint32_t target = 9002 + i;
    config = bindingConfig(target, 0);
    ASSERT_EQ(hvac->handleChannelConfig(&config, false),
              SUPLA_CONFIG_RESULT_TRUE);
    manager->iterate(++time.value);
    // Completion concerns the superseded request, never the new target.
    TSD_SuplaEnsureResourceShareResult result = {};
    result.Result = SUPLA_SUPLAN_RESULT_OK;
    result.DestinationDeviceId = 303;
    manager->ensureShareResult(result);
    manager->iterate(++time.value);
    EXPECT_EQ(adapter.shares, i + 2);
    EXPECT_EQ(adapter.lastShare.DestinationResource.ResourceId, target);
  }
}

TEST_F(SupLanBindings, BindingDiscoveryWithoutRemoteTargetsDoesNotAllocate) {
  for (int i = 0; i < 100; ++i) adapter.iterate(++time.value);
  EXPECT_EQ(adapter.remoteResources()->bindings, nullptr);
  adapter.notifyConfigChange(hvac->getChannelNumber());
  adapter.iterate(++time.value);
  EXPECT_EQ(adapter.remoteResources()->bindings, nullptr);
}

TEST_F(SupLanBindings, SourceGrantStillRequestsSessionForEmptyBindingSet) {
  ASSERT_EQ(adapter.remoteResources()->bindings, nullptr);
  TSDS_SuplaSetSuplanSourceAssociation source = {};
  source.PeerContext = {1, 0, 1, 202, 1, 303, identity.rootEpoch(), 1};
  source.AclRevision = 1;
  source.AclEntryCount = 1;
  source.Acl[0] = {1, 605, 1};
  ASSERT_EQ(associations.accept(source).Result, SUPLA_SUPLAN_RESULT_OK);
  Supla::Device::failSupLanAllocationAfter(0);
  adapter.iterate(time.value);
  EXPECT_EQ(adapter.remoteResources()->bindings, nullptr);
  Supla::Device::failSupLanAllocationAfter(-1);
  adapter.iterate(++time.value);
  ASSERT_NE(adapter.remoteResources()->bindings, nullptr);
  EXPECT_TRUE(adapter.bindingSessionNeeded(1));
}

TEST_F(SupLanBindings, RelayBindingStatusDistinguishesUnknownAndConfigured) {
  auto manager = adapter.resourceBindings();
  manager->attachAssociations(&associations);
  EXPECT_EQ(manager->relayBindingStatus(3), RelayBindingStatus::Unknown);
  manager->iterate(time.value);
  EXPECT_EQ(manager->relayBindingStatus(3), RelayBindingStatus::None);
  auto body = binding();
  ASSERT_EQ(manager->accept(0, body.data(), body.size()), 3);
  // Configuration remains visible with no session and no received value.
  EXPECT_EQ(manager->relayBindingStatus(3), RelayBindingStatus::Configured);
  EXPECT_EQ(manager->relayBindingStatus(4), RelayBindingStatus::None);
  const uint8_t empty = 0;
  ASSERT_EQ(manager->accept(0, &empty, 1), 3);
  EXPECT_EQ(manager->relayBindingStatus(3), RelayBindingStatus::None);
  manager->attachAssociations(nullptr);
  EXPECT_EQ(manager->relayBindingStatus(3), RelayBindingStatus::Unknown);
  manager->attachAssociations(&associations);
}

TEST_F(SupLanBindings,
       BindingWriteFailuresRejectWithoutChangingRuntimeAndRetry) {
  auto manager = adapter.resourceBindings();
  manager->attachAssociations(&associations);
  manager->iterate(time.value);
  auto body = binding();
  storage.failWrite = true;
  EXPECT_EQ(manager->accept(0, body.data(), body.size()), 0);
  EXPECT_EQ(manager->bindingCount(), 0);
  storage.failWrite = false;
  storage.failCommit = true;
  EXPECT_EQ(manager->accept(0, body.data(), body.size()), 0);
  EXPECT_EQ(manager->bindingCount(), 0);
  storage.failCommit = false;
  const int commits = storage.commits;
  ASSERT_EQ(manager->accept(0, body.data(), body.size()), 3);
  EXPECT_EQ(storage.commits, commits + 1);
  EXPECT_EQ(manager->bindingCount(), 1);
  storage.reboot();
  manager->attachAssociations(&associations);
  manager->iterate(time.value);
  EXPECT_EQ(manager->bindingCount(), 1);

  const uint8_t empty = 0;
  storage.failWrite = true;
  EXPECT_EQ(manager->accept(0, &empty, 1), 0);
  EXPECT_EQ(manager->bindingCount(), 1);
  storage.failWrite = false;
  storage.failCommit = true;
  EXPECT_EQ(manager->accept(0, &empty, 1), 0);
  EXPECT_EQ(manager->bindingCount(), 1);
  storage.failCommit = false;
  ASSERT_EQ(manager->accept(0, &empty, 1), 3);
  EXPECT_EQ(manager->bindingCount(), 0);
  storage.failedBlobSizeKey.clear();
  storage.reboot();
  manager->attachAssociations(&associations);
  manager->iterate(time.value);
  EXPECT_EQ(manager->bindingCount(), 0);
  manager->attachAssociations(nullptr);
}

TEST_F(SupLanBindings, BindingStatusWithoutFirstServerIdentityIsNone) {
  ASSERT_TRUE(storage.eraseKey("sl-identity"));
  ASSERT_TRUE(storage.commit());
  identity.load(&storage);
  ASSERT_FALSE(identity.identityAvailable());
  auto manager = adapter.resourceBindings();
  manager->attachAssociations(&associations);
  EXPECT_EQ(manager->relayBindingStatus(3), RelayBindingStatus::Unknown);
  manager->iterate(time.value);
  EXPECT_EQ(manager->relayBindingStatus(3), RelayBindingStatus::None);
}

TEST_F(SupLanBindings, BindingStatusRestoresBeforeSessionAndDuringTransition) {
  auto manager = adapter.resourceBindings();
  auto body = binding();
  ASSERT_EQ(manager->accept(0, body.data(), body.size()), 3);
  // Remove an unrelated channel: the relay's old map remains trustworthy.
  ASSERT_TRUE(sensor->getChannel()->prepareForRemoval());
  ASSERT_TRUE(identity.identityTransition());
  storage.reboot();
  identity.load(&storage);
  manager->attachAssociations(&associations);
  manager->iterate(time.value);
  EXPECT_EQ(manager->relayBindingStatus(3), RelayBindingStatus::Configured);
  EXPECT_GT(PeerStoreTest::size(storage, "slb_0"), 0);
  bool configured = true;
  EXPECT_FALSE(manager->relayDemand(3, &configured));
  EXPECT_FALSE(configured);
}

TEST_F(SupLanBindings,
       BindingStatusRestoresWithoutSessionAndUnknownMapIsConservative) {
  auto manager = adapter.resourceBindings();
  auto body = binding();
  ASSERT_EQ(manager->accept(0, body.data(), body.size()), 3);
  storage.reboot();
  identity.load(&storage);
  manager->attachAssociations(&associations);
  manager->iterate(time.value);
  EXPECT_EQ(manager->relayBindingStatus(3), RelayBindingStatus::Configured);
  Control::VirtualRelay added;
  added.getChannel()->setDefault(SUPLA_CHANNELFNC_PUMPSWITCH);
  EXPECT_EQ(manager->relayBindingStatus(added.getChannelNumber()),
            RelayBindingStatus::Unknown);
}

TEST_F(SupLanBindings, BindingStatusSurvivesTemporaryAuthorityLoss) {
  auto manager = adapter.resourceBindings();
  auto body = binding();
  ASSERT_EQ(manager->accept(0, body.data(), body.size()), 3);
  manager->iterate(time.value);
  hvacSample(true);
  manager->iterate(time.value);
  bool configured = false;
  ASSERT_TRUE(manager->relayDemand(3, &configured));
  ASSERT_TRUE(configured);
  const auto revision = peers.revision();
  peers.get(0)->destination = false;
  ASSERT_EQ(peers.revision(), revision);  // Mutable role bypasses revision.
  EXPECT_FALSE(manager->relayDemand(3, &configured));
  EXPECT_FALSE(configured);
  time.advance(2000);
  manager->iterate(time.value);
  EXPECT_EQ(manager->relayBindingStatus(3), RelayBindingStatus::Configured);
  EXPECT_GT(PeerStoreTest::size(storage, "slb_0"), 0);
  configured = true;
  EXPECT_FALSE(manager->relayDemand(3, &configured));
  EXPECT_FALSE(configured);
  storage.reboot();
  manager->attachAssociations(&associations);
  manager->iterate(time.value);
  EXPECT_EQ(manager->relayBindingStatus(3), RelayBindingStatus::Configured);
  peers.get(0)->destination = true;
}

TEST_F(SupLanBindings, BindingReadFailureStaysUnknownAndRetriesAfterOneSecond) {
  auto manager = adapter.resourceBindings();
  auto body = binding();
  ASSERT_EQ(manager->accept(0, body.data(), body.size()), 3);
  manager->attachAssociations(&associations);
  storage.failedBlobKey = "sl-peers";
  const auto events = storage.events.size();
  manager->iterate(time.value);
  EXPECT_EQ(manager->relayBindingStatus(3), RelayBindingStatus::Unknown);
  EXPECT_EQ(storage.events.size(), events);
  storage.failedBlobKey.clear();
  time.advance(999);
  manager->iterate(time.value);
  EXPECT_EQ(manager->relayBindingStatus(3), RelayBindingStatus::Unknown);
  time.advance(1);
  manager->iterate(time.value);
  EXPECT_EQ(manager->relayBindingStatus(3), RelayBindingStatus::Configured);
  EXPECT_EQ(manager->bindingCount(), 1);
  request.AclRevision++;
  request.ResourceCount = 0;
  EXPECT_EQ(associations.accept(request).Result, SUPLA_SUPLAN_RESULT_OK);
  EXPECT_EQ(manager->bindingCount(), 0);
}

TEST_F(SupLanBindings, BindingInvalidStoreIsRemovedAndLoadsEmpty) {
  auto manager = adapter.resourceBindings();
  auto body = binding();
  ASSERT_EQ(manager->accept(0, body.data(), body.size()), 3);
  auto record = PeerStoreTest::record(storage, "slb_0");
  record[0] = 42;
  ASSERT_TRUE(PeerStoreTest::write(storage, "slb_0",
      reinterpret_cast<char *>(record.data()), record.size()));
  ASSERT_TRUE(storage.commit());
  manager->attachAssociations(&associations);
  manager->iterate(time.value);
  EXPECT_EQ(manager->relayBindingStatus(3), RelayBindingStatus::None);
  EXPECT_EQ(manager->bindingCount(), 0);
  EXPECT_LT(storage.getBlobSize("sl-peers"), 0);
  storage.reboot();
  associations.load(&storage, &identity);
  EXPECT_EQ(peers.size(), 0);
}

TEST_F(SupLanBindings, BindingStatusMissingIdentityWithRetainedMapIsUnknown) {
  auto manager = adapter.resourceBindings();
  auto body = binding();
  ASSERT_EQ(manager->accept(0, body.data(), body.size()), 3);
  ASSERT_TRUE(storage.eraseKey("sl-identity"));
  ASSERT_TRUE(storage.commit());
  identity.load(&storage);
  ASSERT_FALSE(identity.identityAvailable());
  class RetainedMapChannel : public Channel {
   public:
    explicit RetainedMapChannel(uint32_t id) {
      serverChannelId = id;
      setType(SUPLA_CHANNELTYPE_RELAY);
      setDefault(SUPLA_CHANNELFNC_PUMPSWITCH);
    }
  } retainedMap(604), unrelatedMap(999);
  manager->attachAssociations(&associations);
  manager->iterate(time.value);
  EXPECT_EQ(manager->relayBindingStatus(retainedMap.getChannelNumber()),
            RelayBindingStatus::Unknown);
  EXPECT_EQ(manager->relayBindingStatus(unrelatedMap.getChannelNumber()),
            RelayBindingStatus::None);
  EXPECT_GT(PeerStoreTest::size(storage, "slb_0"), 0);
}

TEST_F(SupLanBindings, BindingStatusMissingPeerDoesNotDeleteStoredAssignment) {
  auto manager = adapter.resourceBindings();
  auto body = binding();
  ASSERT_EQ(manager->accept(0, body.data(), body.size()), 3);
  runtime.clearPeer(0);
  peers.removePeer(0);
  ASSERT_TRUE(PeerStoreTest::erase(storage, "sl-peer-0"));
  ASSERT_TRUE(storage.commit());
  const auto events = storage.events.size();
  storage.failEnumeration = true;
  time.advance(2000);
  manager->iterate(time.value);
  EXPECT_EQ(manager->bindingCount(), 1);
  EXPECT_EQ(manager->relayBindingStatus(3), RelayBindingStatus::Configured);
  EXPECT_EQ(storage.events.size(), events);
  EXPECT_GT(PeerStoreTest::size(storage, "slb_0"), 0);
  bool configured = true;
  EXPECT_FALSE(manager->relayDemand(3, &configured));
  EXPECT_FALSE(configured);
}

TEST_F(SupLanBindings, BindingFunctionChangeKeepsInactiveAssignment) {
  auto manager = adapter.resourceBindings();
  auto body = binding();
  ASSERT_EQ(manager->accept(0, body.data(), body.size()), 3);
  manager->iterate(time.value);
  hvacSample(true);
  manager->iterate(time.value);
  bool configured = false;
  ASSERT_TRUE(manager->relayDemand(3, &configured));
  relay->getChannel()->setDefault(SUPLA_CHANNELFNC_POWERSWITCH);
  time.advance(2000);
  manager->iterate(time.value);
  EXPECT_EQ(manager->relayBindingStatus(3), RelayBindingStatus::None);
  EXPECT_FALSE(manager->relayDemand(3, &configured));
  EXPECT_EQ(manager->bindingCount(), 1);
  relay->getChannel()->setDefault(SUPLA_CHANNELFNC_PUMPSWITCH);
  manager->iterate(time.value);
  EXPECT_EQ(manager->relayBindingStatus(3), RelayBindingStatus::Configured);
  // No Source response means no new demand after the function change.
  EXPECT_FALSE(manager->relayDemand(3, &configured));
  hvacSample(true);
  manager->iterate(time.value);
  EXPECT_TRUE(manager->relayDemand(3, &configured));
}

TEST_F(SupLanBindings, BindingStatusKeepsLocalAuthoritySetWithoutPeer) {
  PeerContext context = {kAuthorityLocal, 0x1234,
      {kNodeIdLocal, 1}, {kNodeIdLocal, 2}, 123, 1};
  uint8_t key[32];
  std::memset(key, 0x61, sizeof(key));
  AclEntry expected = {{kResourceTypeChannel, (1u << 16) | 7},
                       kPermissionRead};
  uint8_t peer = 0xff;
  ASSERT_TRUE(peers.addPeer(&context, key, 1, &expected, 1, &peer, true));
  auto body = binding();
  putUint32(body.data() + 3, expected.resource.id);
  auto manager = adapter.resourceBindings();
  ASSERT_EQ(manager->accept(peer, body.data(), body.size()), 3);
  EXPECT_EQ(manager->relayBindingStatus(3), RelayBindingStatus::Configured);
  runtime.clearPeer(peer);
  peers.removePeer(peer);
  time.advance(2000);
  manager->iterate(time.value);
  // A missing LOCAL peer is not a durable unlink; keep the stored set.
  EXPECT_EQ(manager->relayBindingStatus(3), RelayBindingStatus::Configured);
  EXPECT_EQ(manager->bindingCount(), 1);
  EXPECT_GT(PeerStoreTest::size(storage, "slb_0"), 0);
}

TEST_F(SupLanBindings, BindingReloadDropsPreviousConsumer) {
  PeerContext context = {kAuthorityLocal, 0x1234,
      {kNodeIdLocal, 1}, {kNodeIdLocal, 2}, 123, 1};
  uint8_t key[32];
  std::memset(key, 0x61, sizeof(key));
  AclEntry expected = {{kResourceTypeChannel, (1u << 16) | 7},
                       kPermissionRead};
  uint8_t peer = 0xff;
  ASSERT_TRUE(peers.addPeer(&context, key, 1, &expected, 1, &peer, true));
  auto body = binding();
  putUint32(body.data() + 3, expected.resource.id);
  auto manager = adapter.resourceBindings();
  ASSERT_EQ(manager->accept(peer, body.data(), body.size()), 3);
  manager->iterate(time.value);
  const uint32_t consumer = 0x40000 + SUPLAN_MAX_RESOURCE_BINDINGS - 1;
  ASSERT_TRUE(adapter.remoteResources()->hasConsumer(consumer));
  manager->invalidateServerScope();  // LOCAL sets survive, but must reload.
  std::vector<uint8_t> record(PeerStoreTest::size(storage, "slb_0"));
  ASSERT_TRUE(PeerStoreTest::read(storage, "slb_0",
      reinterpret_cast<char *>(record.data()), record.size()));
  ASSERT_TRUE(encodePeerContext(&context, record.data() + 1));
  ASSERT_TRUE(PeerStoreTest::write(storage, "slb_0",
      reinterpret_cast<const char *>(record.data()), record.size()));
  ASSERT_TRUE(storage.commit());
  manager->authorizationReplacing(context, &expected, 1);
  EXPECT_TRUE(adapter.remoteResources()->hasConsumer(consumer));
  manager->attachAssociations(&associations);
  EXPECT_FALSE(adapter.remoteResources()->hasConsumer(consumer));
  manager->iterate(time.value);
  EXPECT_EQ(manager->bindingCount(), 1);
  EXPECT_EQ(manager->relayBindingStatus(3), RelayBindingStatus::Configured);
}

TEST_F(SupLanBindings,
       BindingMigrationRejectsIoFailureAndPreservesLocalRecord) {
  auto body = binding();
  std::array<uint8_t, 41> record = {};
  record[0] = 1;
  PeerContext context = {kAuthorityLocal, 0x1234,
      {kNodeIdLocal, 1}, {kNodeIdLocal, 2}, 123, 1};
  ASSERT_TRUE(encodePeerContext(&context, record.data() + 1));
  std::memcpy(record.data() + 28, body.data(), body.size());
  ASSERT_TRUE(validBindingRecord(record.data(), record.size()));
  ASSERT_TRUE(PeerStoreTest::write(storage, "slb_0",
      reinterpret_cast<const char *>(record.data()), record.size()));
  ASSERT_TRUE(storage.commit());
  std::array<uint8_t, ServerMigration::kPrefix> fence = {};
  fence[2] = 1;  // Full SERVER-scope change, LOCAL binding must survive.
  ServerMigration migration = {fence.data()};
  storage.failedBlobKey = "sl-peers";
  EXPECT_FALSE(migration.migrate(&storage));
  storage.failedBlobKey.clear();
  EXPECT_EQ(PeerStoreTest::size(storage, "slb_0"),
            static_cast<int>(record.size()));
  ASSERT_TRUE(migration.migrate(&storage));
  storage.reboot();
  std::array<uint8_t, 41> restored = {};
  ASSERT_TRUE(PeerStoreTest::read(storage, "slb_0",
      reinterpret_cast<char *>(restored.data()), restored.size()));
  EXPECT_EQ(restored, record);
}

TEST_F(SupLanBindings, MigrationRemovesStoreExceedingProfileBounds) {
  const int count = SUPLAN_MAX_BINDINGS_PER_PEER + 1;
  ASSERT_LE(count, UINT8_MAX);
  std::vector<uint8_t> record(29 + 12 * count);
  record[0] = 1;
  record[28] = count;
  PeerContext context = {kAuthorityLocal, 0x1234,
      {kNodeIdLocal, 1}, {kNodeIdLocal, 2}, 123, 1};
  ASSERT_TRUE(encodePeerContext(&context, record.data() + 1));
  for (int i = 0; i < count; ++i) {
    auto entry = record.data() + 29 + 12 * i;
    entry[0] = entry[1] = entry[6] = 1;
    putUint32(entry + 2, 1001 + i);
    putUint32(entry + 7, 604);
  }
  ASSERT_TRUE(validBindingRecord(record.data(), record.size()));
  ASSERT_TRUE(PeerStoreTest::write(storage, "slb_0",
      reinterpret_cast<const char *>(record.data()), record.size()));
  ASSERT_TRUE(storage.commit());
  std::array<uint8_t, ServerMigration::kPrefix + 6> fence = {};
  fence[3] = 1;
  putUint32(fence.data() + ServerMigration::kPrefix + 1, 604);
  for (uint8_t full : {0, 1}) {
    fence[2] = full;
    ServerMigration migration = {fence.data()};
    EXPECT_TRUE(migration.migrate(&storage));
    EXPECT_LT(PeerStoreTest::size(storage, "slb_0"), 0);
  }
}

TEST_F(SupLanBindings, BindingMigrationCleansMalformedAndWrongTypeRecords) {
  const char invalid = 42;
  ASSERT_TRUE(PeerStoreTest::write(storage, "slb_0", &invalid, 1));
  ASSERT_TRUE(storage.commit());
  std::array<uint8_t, ServerMigration::kPrefix + 6> fence = {};
  fence[3] = 1;  // Selective removal, with a departed own target.
  putUint32(fence.data() + ServerMigration::kPrefix + 1, 604);
  ServerMigration migration = {fence.data()};
  storage.failErase = true;
  EXPECT_FALSE(migration.migrate(&storage));
  storage.failErase = false;
  storage.failCommit = true;
  EXPECT_FALSE(migration.migrate(&storage));
  storage.failCommit = false;
  ASSERT_TRUE(migration.migrate(&storage));
  ASSERT_TRUE(storage.commit());
  storage.reboot();
  EXPECT_LT(PeerStoreTest::size(storage, "slb_0"), 0);
  int32_t value;
  EXPECT_FALSE(storage.getInt32("sl-peers", &value));
}

TEST_F(SupLanBindings,
       BindingStatusEmptySurvivesRestartAndScopeFenceIsUnknown) {
  auto manager = adapter.resourceBindings();
  auto body = binding();
  ASSERT_EQ(manager->accept(0, body.data(), body.size()), 3);
  std::vector<char> oldRecord(PeerStoreTest::size(storage, "slb_0"));
  ASSERT_TRUE(PeerStoreTest::read(
      storage, "slb_0", oldRecord.data(), oldRecord.size()));
  const uint8_t empty = 0;
  ASSERT_EQ(manager->accept(0, &empty, 1), 3);
  storage.reboot();
  manager->attachAssociations(&associations);
  manager->iterate(time.value);
  EXPECT_EQ(manager->relayBindingStatus(3), RelayBindingStatus::None);
  ASSERT_TRUE(ServerIdentity::configuredServerChanged(&storage));
  // Physical leftovers must not resurrect a binding from the old scope.
  ASSERT_TRUE(PeerStoreTest::write(
      storage, "slb_0", oldRecord.data(), oldRecord.size()));
  ASSERT_TRUE(storage.commit());
  manager->iterate(time.value);
  EXPECT_EQ(manager->relayBindingStatus(3), RelayBindingStatus::Unknown);
  EXPECT_EQ(manager->bindingCount(), 0);
  bool configured = true;
  EXPECT_FALSE(manager->relayDemand(3, &configured));
  EXPECT_FALSE(configured);
}

TEST_F(SupLanBindings,
       AssociationAndBindingRevokeShareOneCommitAndFailureBoundary) {
  auto manager = adapter.resourceBindings();
  const auto body = binding();
  ASSERT_EQ(manager->accept(0, body.data(), body.size()), 3);
  auto revoke = request;
  revoke.AclRevision = 2;
  revoke.ResourceCount = 0;
  for (int failure : {0, 1}) {
    storage.failWrite = failure == 0;
    storage.failCommit = failure == 1;
    EXPECT_EQ(associations.accept(revoke).Result,
              SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR);
    ASSERT_NE(peers.get(0), nullptr);
    EXPECT_EQ(peers.get(0)->aclRevision, 1u);
    EXPECT_TRUE(peers.authorize(0, {1, 1001}, kPermissionRead));
    EXPECT_EQ(manager->bindingCount(), 1);
  }
  storage.failWrite = storage.failCommit = false;
  storage.reboot();  // This fake backend writes only inside successful commit.
  associations.load(&storage, &identity);
  manager->attachAssociations(&associations);
  manager->iterate(time.value);
  ASSERT_NE(peers.get(0), nullptr);
  EXPECT_EQ(manager->bindingCount(), 1);
  const int commits = storage.commits;
  ASSERT_EQ(associations.accept(revoke).Result, SUPLA_SUPLAN_RESULT_OK);
  EXPECT_EQ(storage.commits, commits + 1);
  EXPECT_EQ(peers.get(0), nullptr);
  EXPECT_EQ(manager->bindingCount(), 0);
  storage.reboot();
  associations.load(&storage, &identity);
  manager->attachAssociations(&associations);
  manager->iterate(time.value);
  EXPECT_EQ(peers.get(0), nullptr);
  EXPECT_EQ(manager->bindingCount(), 0);
}

TEST_F(SupLanBindings, RevokeDoesNotReadAfterCommitOrWaitForBindingLoadRetry) {
  auto manager = adapter.resourceBindings();
  auto body = binding();
  ASSERT_EQ(manager->accept(0, body.data(), body.size()), 3);
  manager->attachAssociations(&associations);
  storage.failedBlobKey = "sl-peers";
  manager->iterate(time.value);  // Failed load arms the one-second limiter.
  storage.failedBlobKey.clear();
  storage.failPeerReadAfterCommit = true;
  auto revoke = request;
  revoke.AclRevision++;
  revoke.ResourceCount = 0;
  ASSERT_EQ(associations.accept(revoke).Result, SUPLA_SUPLAN_RESULT_OK);
  EXPECT_EQ(peers.get(0), nullptr);
  EXPECT_EQ(manager->bindingCount(), 0);
  EXPECT_FALSE(associations.bindingsStored());
  storage.failPeerReadAfterCommit = false;
  storage.failedBlobKey.clear();
  time.advance(1000);
  manager->iterate(time.value);
  EXPECT_EQ(manager->bindingCount(), 0);
}

TEST_F(SupLanBindings, BindingPresenceMetadataFollowsSuccessfulWrites) {
  auto manager = adapter.resourceBindings();
  auto body = binding();
  EXPECT_FALSE(associations.bindingsStored());
  ASSERT_EQ(manager->accept(0, body.data(), body.size()), 3);
  EXPECT_TRUE(associations.bindingsStored());
  const uint8_t empty = 0;
  storage.failCommit = true;
  EXPECT_NE(manager->accept(0, &empty, 1), 3);
  EXPECT_TRUE(associations.bindingsStored());
  storage.failCommit = false;
  ASSERT_EQ(manager->accept(0, &empty, 1), 3);
  EXPECT_FALSE(associations.bindingsStored());
}

TEST_F(SupLanBindings, LocalBindingMigrationMatchesRamAndStorage) {
  PeerContext context = {kAuthorityLocal, 0x1234,
      {kNodeIdLocal, 1}, {kNodeIdLocal, 2}, 123, 1};
  uint8_t key[32];
  std::memset(key, 0x61, sizeof(key));
  AclEntry expected = {{kResourceTypeChannel, (1u << 16) | 7}, kPermissionRead};
  uint8_t peer = 0xff;
  ASSERT_TRUE(peers.addPeer(&context, key, 1, &expected, 1, &peer, true));
  auto body = binding();
  putUint32(body.data() + 3, expected.resource.id);
  auto manager = adapter.resourceBindings();
  ASSERT_EQ(manager->accept(peer, body.data(), body.size()), 3);
  std::array<uint8_t, ServerMigration::kPrefix + 6> fence = {};
  fence[2] = 1;
  fence[3] = 1;
  fence[ServerMigration::kPrefix + 1] = 0x5c;  // 604 in the fence encoding.
  fence[ServerMigration::kPrefix + 2] = 0x02;
  ServerMigration migration = {fence.data()};
  ASSERT_TRUE(migration.migrate(&storage));
  manager->migrate(&identity, migration);
  EXPECT_EQ(manager->bindingCount(), 1);  // Full SERVER fence preserves LOCAL.
  EXPECT_TRUE(associations.bindingsStored());
  manager->attachAssociations(&associations);
  manager->iterate(time.value);
  EXPECT_EQ(manager->bindingCount(), 1);
  fence[2] = 0;  // Selective deletion prunes the target in every authority.
  ASSERT_TRUE(migration.migrate(&storage));
  manager->migrate(&identity, migration);
  EXPECT_EQ(manager->bindingCount(), 0);
  EXPECT_FALSE(associations.bindingsStored());
  storage.reboot();
  manager->attachAssociations(&associations);
  manager->iterate(time.value);
  EXPECT_EQ(manager->bindingCount(), 0);
}

TEST_F(SupLanBindings, BindingDurabilityRebootRevocationAndEmpty) {
  auto body = binding();
  auto manager = adapter.resourceBindings();
  storage.failCommit = true;
  EXPECT_NE(manager->accept(0, body.data(), body.size()), 3);
  EXPECT_EQ(manager->bindingCount(), 0);
  storage.failCommit = false;
  ASSERT_EQ(manager->accept(0, body.data(), body.size()), 3);
  EXPECT_EQ(manager->bindingCount(), 1);
  // A repeated identical set is already durable: acknowledged, not rewritten.
  const auto events = storage.events.size();
  EXPECT_EQ(manager->accept(0, body.data(), body.size()), 3);
  EXPECT_EQ(storage.events.size(), events);
  manager->iterate(time.value);
  hvacSample(true);
  manager->iterate(time.value);
  bool configured;
  EXPECT_TRUE(manager->relayDemand(3, &configured));
  EXPECT_TRUE(configured);
  storage.reboot();
  manager->attachAssociations(&associations);
  manager->iterate(time.value);
  EXPECT_EQ(manager->bindingCount(), 1);
  request.AclRevision = 2;
  request.ResourceCount = 0;
  storage.failCommit = true;
  EXPECT_EQ(associations.accept(request).Result,
            SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR);
  EXPECT_EQ(manager->bindingCount(), 1);
  storage.failCommit = false;
  EXPECT_EQ(associations.accept(request).Result, SUPLA_SUPLAN_RESULT_OK);
  EXPECT_EQ(manager->bindingCount(), 0);
  EXPECT_FALSE(manager->relayDemand(3, &configured));
  EXPECT_EQ(PeerStoreTest::size(storage, "slb_0"), -1);
}

TEST_F(SupLanBindings, BindingCapacityIsAtomicAndIndependentOfRemoteCache) {
  auto manager = adapter.resourceBindings();
  const int perPeer = SUPLAN_MAX_BINDINGS_PER_PEER;
  int remaining = SUPLAN_MAX_RESOURCE_BINDINGS;
  int peer = 0;
  while (remaining) {
    const int count = remaining < perPeer ? remaining : perPeer;
    request.PeerContext.SourceNodeId = 101 + peer;
    request.AclRevision = 2;
    request.ResourceCount = 1;
    request.Resources[0] = {2, static_cast<uint32_t>(101 + peer),
                            SUPLA_SUPLAN_PERMISSION_READ};
    ASSERT_EQ(associations.accept(request).Result, SUPLA_SUPLAN_RESULT_OK);
    std::vector<uint8_t> body(1 + 12 * count, 0);
    body[0] = count;
    for (int i = 0; i < count; ++i) {
      auto entry = body.data() + 1 + 12 * i;
      entry[0] = entry[1] = entry[6] = 1;
      putUint32(entry + 2, 1001 + peer * perPeer + i);
      putUint32(entry + 7, 604);
    }
    ASSERT_EQ(manager->accept(peer, body.data(), body.size()), 3);
    remaining -= count;
    ++peer;
  }
  EXPECT_EQ(manager->bindingCount(), SUPLAN_MAX_RESOURCE_BINDINGS);
  EXPECT_EQ(adapter.remoteResources()->resourceCount(), 0);
  const auto writes = storage.events.size();
  auto overflow = binding();
  request.PeerContext.SourceNodeId = 101 + peer;
  request.Resources[0].ResourceId = 101 + peer;
  ASSERT_EQ(associations.accept(request).Result, SUPLA_SUPLAN_RESULT_OK);
  const auto before = storage.events.size();
  EXPECT_EQ(manager->accept(peer, overflow.data(), overflow.size()), 26);
  EXPECT_EQ(storage.events.size(), before);
  EXPECT_EQ(manager->bindingCount(), SUPLAN_MAX_RESOURCE_BINDINGS);
  uint8_t empty = 0;
  EXPECT_EQ(manager->accept(0, &empty, 1), 3);
  EXPECT_EQ(manager->accept(peer, overflow.data(), overflow.size()), 3);
  EXPECT_GT(storage.events.size(), writes);
}

TEST_F(SupLanBindings,
       ReorderedDurableBindingSetSkipsStorageEvenWhenWritesFail) {
  request.AclRevision++;
  request.ResourceCount = 2;
  request.Resources[1] = {1, 1002, 1};
  ASSERT_EQ(associations.accept(request).Result, SUPLA_SUPLAN_RESULT_OK);
  const auto first = binding();
  std::vector<uint8_t> body(25, 0);
  body[0] = 2;
  std::memcpy(body.data() + 1, first.data() + 1, 12);
  std::memcpy(body.data() + 13, first.data() + 1, 12);
  putUint32(body.data() + 15, 1002);
  auto manager = adapter.resourceBindings();
  ASSERT_EQ(manager->accept(0, body.data(), body.size()), 3);
  storage.reboot();
  manager->attachAssociations(&associations);
  manager->iterate(time.value);
  std::swap_ranges(body.begin() + 1, body.begin() + 13, body.begin() + 13);
  const auto events = storage.events.size();
  storage.failWrite = storage.failCommit = true;
  EXPECT_EQ(manager->accept(0, body.data(), body.size()), 3);
  EXPECT_EQ(storage.events.size(), events);
  // A different set still needs a successful durable transaction.
  EXPECT_NE(manager->accept(0, first.data(), first.size()), 3);
  EXPECT_EQ(manager->bindingCount(), 2);
}

TEST_F(SupLanBindings, BindingEventsTrackTargetChangesAndSameTickSnapshots) {
  auto manager = adapter.resourceBindings();
  const auto body = binding();
  ASSERT_EQ(manager->accept(0, body.data(), body.size()), 3);
  manager->iterate(time.value);
  hvacSample(true);
  manager->iterate(time.value);
  bool configured = false;
  ASSERT_TRUE(manager->relayDemand(3, &configured));
  hvacSample(false);  // A new sample need not advance millis().
  manager->iterate(time.value);
  EXPECT_FALSE(manager->relayDemand(3, &configured));
  EXPECT_TRUE(configured);
  relay->getChannel()->setDefault(SUPLA_CHANNELFNC_POWERSWITCH);
  manager->iterate(time.value);
  EXPECT_FALSE(manager->relayDemand(3, &configured));
  EXPECT_FALSE(configured);
  EXPECT_EQ(adapter.remoteResources()->consumerCount(), 0);
  relay->getChannel()->setDefault(SUPLA_CHANNELFNC_PUMPSWITCH);
  manager->iterate(time.value);
  EXPECT_EQ(adapter.remoteResources()->consumerCount(), 1);
  ASSERT_TRUE(Control::RelayHvacAggregator::Remove(3));
  manager->iterate(time.value);
  EXPECT_EQ(adapter.remoteResources()->consumerCount(), 0);
  ASSERT_NE(Control::RelayHvacAggregator::Add(3, relay), nullptr);
  manager->iterate(time.value);
  EXPECT_EQ(adapter.remoteResources()->consumerCount(), 1);
  hvacSample(true);
  EXPECT_TRUE(manager->relayDemand(3, &configured));
}

TEST_F(SupLanBindings,
       ComposedProfileSaturationReclaimAndIndependentLocalOutput) {
  auto bindings = adapter.resourceBindings();
  auto resources = adapter.remoteResources();
  const int resourceCapacity = RemoteResourceManager::kCapacity;
  int remaining = SUPLAN_MAX_RESOURCE_BINDINGS;
  int destinationCount = 0;
  while (remaining) {
    const int count = std::min(remaining, SUPLAN_MAX_BINDINGS_PER_PEER);
    request.PeerContext.SourceNodeId = 101 + destinationCount;
    request.AclRevision = 2;
    request.ResourceCount = count;
    std::vector<uint8_t> body(1 + 12 * count);
    body[0] = count;
    for (int i = 0; i < count; ++i) {
      const uint32_t id = 1001 + destinationCount * 100 + i;
      request.Resources[i] = {1, id, 1};
      auto entry = body.data() + 1 + 12 * i;
      entry[0] = entry[1] = entry[6] = 1;
      putUint32(entry + 2, id);
      putUint32(entry + 7, 604);
    }
    ASSERT_EQ(associations.accept(request).Result, SUPLA_SUPLAN_RESULT_OK);
    ASSERT_EQ(bindings->accept(destinationCount, body.data(), body.size()), 3);
    remaining -= count;
    ++destinationCount;
  }
  const int additional = RemoteResourceManager::kCapacity -
                         SUPLAN_MAX_RESOURCE_BINDINGS;
  if (additional) {
    request.PeerContext.SourceNodeId = 101 + destinationCount;
    request.ResourceCount = additional;
    for (int i = 0; i < additional; ++i)
      request.Resources[i] = {1, 5001U + i, 1};
    ASSERT_EQ(associations.accept(request).Result, SUPLA_SUPLAN_RESULT_OK);
    ++destinationCount;
    for (int i = 0; i < additional; ++i)
      ASSERT_TRUE(resources->consume({5001U + i, {1, 5001U + i}, 1}));
  }
  const int sourceCount = SUPLAN_MAX_PERSISTENT_PEERS - destinationCount;
  ASSERT_GT(sourceCount, 0);
  TSDS_SuplaSetSuplanSourceAssociation source = {};
  source.PeerContext = {1, 0, 1, 202, 1, 303, identity.rootEpoch(), 1};
  source.AclRevision = 1;
  source.Acl[0] = {1, 604, 1};
  source.Acl[1] = {1, 605, 1};
  source.Acl[2] = {2, 202, 1};
  for (int i = 0; i < sourceCount; ++i) {
    source.PeerContext.DestinationNodeId = 303 + i;
    source.AclEntryCount = SUPLAN_MAX_TOTAL_ACL_ENTRIES / sourceCount +
        (i < SUPLAN_MAX_TOTAL_ACL_ENTRIES % sourceCount);
    ASSERT_LE(source.AclEntryCount, 3);
    ASSERT_EQ(associations.accept(source).Result, SUPLA_SUPLAN_RESULT_OK);
  }
  bindings->iterate(time.value);
  resources->iterate(time.value);
  runtime.iterate();
  ASSERT_EQ(peers.size(), SUPLAN_MAX_PERSISTENT_PEERS);
  EXPECT_EQ(peers.entryCount(false), SUPLAN_MAX_TOTAL_ACL_ENTRIES);
  EXPECT_EQ(peers.entryCount(true), SUPLAN_MAX_TOTAL_EXPECTED_ENTRIES);
  EXPECT_EQ(bindings->bindingCount(), SUPLAN_MAX_RESOURCE_BINDINGS);
  EXPECT_EQ(resources->resourceCount(), resourceCapacity);
  EXPECT_LE(runtime.poolDiagnostics().locates.used,
            SUPLAN_MAX_OUTSTANDING_LOCATES);
  EXPECT_LE(runtime.poolDiagnostics().pending.used,
            SUPLAN_MAX_PENDING_HANDSHAKES);
  const auto events = storage.events.size();
  ++source.AclEntryCount;
  ++source.AclRevision;
  EXPECT_EQ(associations.accept(source).Result,
            SUPLA_SUPLAN_RESULT_CAPACITY_EXCEEDED);
  EXPECT_EQ(storage.events.size(), events);
  EXPECT_FALSE(resources->consume({99999, {1, 99999}, 1}));
  EXPECT_TRUE(resources->resourceExhausted());
  EXPECT_EQ(resources->resourceCount(), resourceCapacity);

  request.PeerContext.SourceNodeId = 101;
  request.ResourceCount = 0;
  ++request.AclRevision;
  ASSERT_EQ(associations.accept(request).Result, SUPLA_SUPLAN_RESULT_OK);
  bindings->iterate(time.value);
  EXPECT_EQ(bindings->bindingCount(),
            SUPLAN_MAX_RESOURCE_BINDINGS - SUPLAN_MAX_BINDINGS_PER_PEER);
  request.ResourceCount = 1;
  request.Resources[0] = {1, 70001, 1};
  ++request.AclRevision;
  ASSERT_EQ(associations.accept(request).Result, SUPLA_SUPLAN_RESULT_OK);
  auto body = binding();
  putUint32(body.data() + 3, 70001);
  ASSERT_EQ(bindings->accept(0, body.data(), body.size()), 3);
  bindings->iterate(time.value);
  EXPECT_EQ(bindings->bindingCount(),
            SUPLAN_MAX_RESOURCE_BINDINGS - SUPLAN_MAX_BINDINGS_PER_PEER + 1);
  EXPECT_EQ(resources->access({1, 1001}), RemoteAccess::PENDING);
  EXPECT_FALSE(resources->state({1, 1001}, time.value).available());
  EXPECT_EQ(resources->effectivePermissions({1, 70001}), kPermissionRead);
  EXPECT_TRUE(resources->consume({99999, {1, 99999}, 1}));
  Control::VirtualRelay local;
  local.turnOn();
  EXPECT_TRUE(local.isOn());
  local.turnOff();
  EXPECT_FALSE(local.isOn());
}

TEST_F(SupLanBindings, BindingGraceUsesFreshArrivalNotCachedPollAndLiveTtl) {
  auto body = binding();
  auto manager = adapter.resourceBindings();
  ASSERT_EQ(manager->accept(0, body.data(), body.size()), 3);
  manager->iterate(time.value);
  time.advance(1000);
  hvacSample(true, 1000);
  manager->iterate(time.value);
  time.advance(900001);
  manager->iterate(time.value);
  bool configured;
  // Still-live TTL permits live demand even after the grace deadline.
  EXPECT_TRUE(manager->relayDemand(3, &configured));
  time.advance(100000);
  manager->iterate(time.value);
  EXPECT_FALSE(manager->relayDemand(3, &configured));
  hvacSample(true, 1);
  manager->iterate(time.value);
  time.advance(1000);
  manager->iterate(time.value);
  EXPECT_TRUE(manager->relayDemand(3, &configured));
  time.advance(899001);
  manager->iterate(time.value);
  EXPECT_FALSE(manager->relayDemand(3, &configured));
  hvacSample(true, 1);
  manager->iterate(time.value);
  time.advance(100);
  hvacSample(true, 1);
  manager->iterate(time.value);
  time.advance(899999);
  manager->iterate(time.value);
  EXPECT_TRUE(manager->relayDemand(3, &configured));
  const uint8_t empty = 0;
  ASSERT_EQ(manager->accept(0, &empty, 1), 3);
  EXPECT_FALSE(manager->relayDemand(3, &configured));
}

TEST_F(SupLanBindings, BindingWithNoConsumerSlotCannotBorrowAnotherCache) {
  auto resources = adapter.remoteResources();
  for (int i = 0; i < RemoteResourceManager::kCapacity; ++i)
    ASSERT_TRUE(resources->consume({static_cast<uint32_t>(10000 + i),
                                   {1, 1001}, 1}));
  hvacSample(true, 0);
  auto manager = adapter.resourceBindings();
  auto body = binding();
  ASSERT_EQ(manager->accept(0, body.data(), body.size()), 3);
  manager->iterate(time.value);
  bool configured = false;
  EXPECT_FALSE(manager->relayDemand(3, &configured));
  EXPECT_TRUE(configured);
  EXPECT_TRUE(resources->resourceExhausted());
  resources->remove(10000);
  manager->iterate(time.value);
  EXPECT_TRUE(manager->relayDemand(3, &configured));
  EXPECT_EQ(resources->resourceCount(), 1);
}

TEST_F(SupLanBindings,
       IndependentContributorsUseOrAndReplacementDropsOldDemand) {
  request.AclRevision++;
  request.ResourceCount = 2;
  request.Resources[1] = {1, 1002, 1};
  ASSERT_EQ(associations.accept(request).Result, SUPLA_SUPLAN_RESULT_OK);
  auto first = binding();
  std::vector<uint8_t> body(25, 0);
  body[0] = 2;
  std::memcpy(body.data() + 1, first.data() + 1, 12);
  std::memcpy(body.data() + 13, first.data() + 1, 12);
  putUint32(body.data() + 15, 1002);
  auto manager = adapter.resourceBindings();
  ASSERT_EQ(manager->accept(0, body.data(), body.size()), 3);
  manager->iterate(time.value);
  hvacSample(true, 0);
  TDS_SuplaDeviceChannel_E state = {};
  state.Number = 0xff;
  state.Type = SUPLA_CHANNELTYPE_HVAC;
  state.Default = SUPLA_CHANNELFNC_HVAC_THERMOSTAT;
  adapter.remoteResources()->receive(0, {1, 1002},
      reinterpret_cast<uint8_t *>(&state), sizeof(state), time.value);
  manager->iterate(time.value);
  bool configured;
  EXPECT_TRUE(manager->relayDemand(3, &configured));
  // Complete replacement keeps only the inactive second contributor.
  putUint32(first.data() + 3, 1002);
  ASSERT_EQ(manager->accept(0, first.data(), first.size()), 3);
  EXPECT_FALSE(manager->relayDemand(3, &configured));
  EXPECT_EQ(manager->bindingCount(), 1);
}

#if SUPLAN_PROFILE == SUPLAN_PROFILE_LARGE
TEST_F(SupLanBindings, LargeProfileRetainsInactiveRelayDemand) {
  const int sources = 12, channels = 15;
  auto manager = adapter.resourceBindings();
  for (int source = 0; source < sources; ++source) {
    request.PeerContext.SourceNodeId = 301 + source;
    request.AclRevision = 1;
    request.ResourceCount = channels;
    std::vector<uint8_t> body(1 + 12 * channels, 0);
    body[0] = channels;
    for (int channel = 0; channel < channels; ++channel) {
      const uint32_t id = 2000 + source * 100 + channel;
      request.Resources[channel] = {1, id, 1};
      auto entry = body.data() + 1 + 12 * channel;
      entry[0] = entry[1] = entry[6] = 1;
      putUint32(entry + 2, id);
      putUint32(entry + 7, 604);
    }
    std::vector<bool> known(SUPLAN_MAX_PERSISTENT_PEERS);
    for (uint8_t i = 0; i < SUPLAN_MAX_PERSISTENT_PEERS; ++i)
      known[i] = peers.get(i) != nullptr;
    ASSERT_EQ(associations.accept(request).Result, SUPLA_SUPLAN_RESULT_OK);
    uint8_t peer = 0xff;
    for (uint8_t i = 0; i < SUPLAN_MAX_PERSISTENT_PEERS; ++i)
      if (peers.get(i) && !known[i]) peer = i;
    ASSERT_NE(peer, 0xff);
    ASSERT_EQ(manager->accept(peer, body.data(), body.size()), 3);
  }
  ASSERT_EQ(manager->bindingCount(), sources * channels);
  manager->iterate(time.value);
  bool configured = false;
  EXPECT_FALSE(manager->relayDemand(3, &configured));
  EXPECT_TRUE(configured);
}
#endif  // SUPLAN_PROFILE == SUPLAN_PROFILE_LARGE

TEST_F(SupLanBindings, BindingRejectsUnknownRoleTargetAndGenerationReplaces) {
  auto manager = adapter.resourceBindings();
  auto body = binding();
  body[1] = 2;
  EXPECT_NE(manager->accept(0, body.data(), body.size()), 3);
  body[1] = 1;
  putUint32(body.data() + 8, 601);
  EXPECT_NE(manager->accept(0, body.data(), body.size()), 3);
  body = binding();
  EXPECT_EQ(manager->accept(0, body.data(), body.size()), 3);
  request.PeerContext.PeerGeneration++;
  request.PeerKey[0]++;
  EXPECT_EQ(associations.accept(request).Result, SUPLA_SUPLAN_RESULT_OK);
  EXPECT_EQ(manager->bindingCount(), 0);
}

TEST_F(SupLanBindings, HvacAuxBinaryMasterShareCacheAndNeverInventFalse) {
  request.AclRevision++;
  request.ResourceCount = 3;
  request.Resources[1] = {1, 1002, 1};
  request.Resources[2] = {1, 1003, 1};
  ASSERT_EQ(associations.accept(request).Result, SUPLA_SUPLAN_RESULT_OK);
  TChannelConfig_HVAC wire;
  hvac->copyFullChannelConfigTo(&wire);
  wire.MainThermometerChannelId = 1001;
  wire.AuxThermometerChannelId = 1001;
  wire.AuxThermometerType = SUPLA_HVAC_AUX_THERMOMETER_TYPE_FLOOR;
  wire.BinarySensorChannelId = 1002;
  wire.MasterThermostatChannelId = 1003;
  wire.PumpSwitchChannelId = wire.HeatOrColdSourceSwitchChannelId = 0;
  TSD_ChannelConfig config = {};
  config.Func = SUPLA_CHANNELFNC_HVAC_THERMOSTAT;
  config.ConfigSize = sizeof(wire);
  std::memcpy(config.Config, &wire, sizeof(wire));
  ASSERT_EQ(hvac->handleChannelConfig(&config, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(adapter.remoteResources()->resourceCount(), 3);
  EXPECT_EQ(adapter.remoteResources()->consumerCount(), 4);
  TDS_SuplaDeviceChannel_E temperature = {};
  temperature.Number = 0xff;
  temperature.Type = SUPLA_CHANNELTYPE_THERMOMETER;
  temperature.Default = SUPLA_CHANNELFNC_THERMOMETER;
  temperature.ValueValidityTimeSec = 2;
  double degrees = 21.25;
  std::memcpy(temperature.value, &degrees, sizeof(degrees));
  adapter.remoteResources()->receive(0, {1, 1001},
                                     reinterpret_cast<uint8_t *>(&temperature),
                                     sizeof(temperature), time.value);
  EXPECT_EQ(hvac->getPrimaryTemp(), 2125);
  EXPECT_EQ(hvac->getSecondaryTemp(), 2125);
  peers.get(0)->endpointState = kPeerEndpointNone;
  EXPECT_EQ(hvac->getSecondaryTemp(), 2125);
  time.advance(2000);
  EXPECT_EQ(hvac->getSecondaryTemp(), INT16_MIN);
  // Let normal HVAC startup/config reaction gates settle, then provide valid
  // thermometers so their protections do not mask the binary interlock.
  time.advance(40000);
  temperature.ValueValidityTimeSec = 3600;
  adapter.remoteResources()->receive(0, {1, 1001},
                                     reinterpret_cast<uint8_t *>(&temperature),
                                     sizeof(temperature), time.value);
  // A valid master applies its setpoint, then unavailable preserves that state.
  TDS_SuplaDeviceChannel_E master = {};
  master.Number = 0xff;
  master.Type = SUPLA_CHANNELTYPE_HVAC;
  master.Default = SUPLA_CHANNELFNC_HVAC_THERMOSTAT;
  master.ValueValidityTimeSec = 1;
  THVACValue value = {};
  value.Mode = SUPLA_HVAC_MODE_HEAT;
  value.Flags = SUPLA_HVAC_VALUE_FLAG_SETPOINT_TEMP_HEAT_SET;
  value.SetpointTemperatureHeat = 2250;
  std::memcpy(master.value, &value, sizeof(value));
  adapter.remoteResources()->receive(0, {1, 1003},
      reinterpret_cast<uint8_t *>(&master), sizeof(master), time.value);
  hvac->iterateAlways();
  EXPECT_EQ(hvac->getChannel()->getHvacSetpointTemperatureHeat(), 2250);
  time.advance(2000);
  hvac->iterateAlways();
  EXPECT_EQ(hvac->getChannel()->getHvacSetpointTemperatureHeat(), 2250);
  // Missing binary does not force OFF. Valid false does.
  EXPECT_FALSE(hvac->getChannel()->isHvacFlagForcedOffBySensor());
  TDS_SuplaDeviceChannel_E interlock = {};
  interlock.Number = 0xff;
  interlock.Type = SUPLA_CHANNELTYPE_BINARYSENSOR;
  interlock.Default = SUPLA_CHANNELFNC_BINARY_SENSOR;
  adapter.remoteResources()->receive(0, {1, 1002},
      reinterpret_cast<uint8_t *>(&interlock), sizeof(interlock), time.value);
  time.advance(6000);
  hvac->iterateAlways();
  EXPECT_TRUE(hvac->getChannel()->isHvacFlagForcedOffBySensor());
  interlock.Default = SUPLA_CHANNELFNC_POWERSWITCH;
  adapter.remoteResources()->receive(0, {1, 1002},
      reinterpret_cast<uint8_t *>(&interlock), sizeof(interlock), time.value);
  time.advance(2000);
  hvac->iterateAlways();
  EXPECT_FALSE(hvac->getChannel()->isHvacFlagForcedOffBySensor());
}

TEST_F(SupLanBindings, FunctionMetadataReachesPeerWithUnchangedValue) {
  ScopedCryptoTestState rng{5};
  TSDS_SuplaSetSuplanSourceAssociation source = {};
  source.PeerContext = {1, 0, 1, 202, 1, 303, identity.rootEpoch(), 1};
  source.AclRevision = 1;
  source.Flags = SUPLA_SUPLAN_SOURCE_FLAG_RETURN_PEER_KEY;
  source.AclEntryCount = 2;
  source.Acl[0] = {1, 601, 1};
  source.Acl[1] = {1, 605, 1};
  const auto provisioned = associations.accept(source);
  ASSERT_EQ(provisioned.Result, SUPLA_SUPLAN_RESULT_OK);
  PeerContext context;
  ASSERT_TRUE(decodePeerContext(peers.get(1)->contextBytes, &context));
  PeerTable destinationPeers;
  const AclEntry expected[] = {{{1, 601}, 1}, {{1, 605}, 1}};
  uint8_t peer;
  ASSERT_TRUE(destinationPeers.addPeer(&context, provisioned.PeerKey, 1,
                                      expected, 2, &peer, true));
  IdlePort port;
  port.time = &time;
  port.address = {0x0200007f, 2016};
  datagrams.linked = &port;
  port.linked = &datagrams;
  BindingReceiver receiver;
  Runtime destination(&crypto, &port, &receiver, &destinationPeers,
                      {1, 303}, 29);
  auto pump = [&]() {
    for (int i = 0; i < 200; ++i) {
      time.advance(10);
      runtime.iterate();
      destination.iterate();
    }
  };
  ASSERT_TRUE(destination.requestRead(peer, {1, 601}));
  pump();
  ASSERT_GT(receiver.states, 0);
  std::array<int8_t, 8> original;
  std::memcpy(original.data(), receiver.state.value, 8);
  TSD_ChannelConfig selected = {};
  selected.Func = SUPLA_CHANNELFNC_FLOOD_SENSOR;
  sensor->handleChannelConfig(&selected, false);
  pump();
  EXPECT_EQ(receiver.state.Default, selected.Func);
  EXPECT_EQ(std::memcmp(original.data(), receiver.state.value, 8), 0);
  EXPECT_TRUE(ChannelState(&receiver.state, true).availableFor(
      ChannelCapability::BinaryState));
  selected.Func = 0;
  ASSERT_EQ(sensor->handleChannelConfig(&selected, false),
            SUPLA_CONFIG_RESULT_TRUE);
  pump();
  EXPECT_EQ(receiver.state.Default, 0);
  EXPECT_FALSE(ChannelState(&receiver.state, true).availableFor(
      ChannelCapability::BinaryState));
  identity.disconnected();
  ASSERT_TRUE(sensor->setRuntimeFunction(
      SUPLA_CHANNELFNC_OPENINGSENSOR_WINDOW));
  pump();
  EXPECT_EQ(receiver.state.Default, SUPLA_CHANNELFNC_OPENINGSENSOR_WINDOW);
  EXPECT_EQ(std::memcmp(original.data(), receiver.state.value, 8), 0);

  ASSERT_TRUE(destination.requestRead(peer, {1, 605}));
  pump();
  selected.Func = 0;
  ASSERT_EQ(hvac->handleChannelConfig(&selected, false),
            SUPLA_CONFIG_RESULT_TRUE);
  pump();
  EXPECT_EQ(receiver.state.Default, 0);
  std::memcpy(original.data(), receiver.state.value, 8);
  const int before = receiver.states;
  selected.Func = hvac->getChannel()->getDefaultFunction();
  ASSERT_EQ(hvac->handleChannelConfig(&selected, false),
            SUPLA_CONFIG_RESULT_TRUE);
  pump();
  EXPECT_GT(receiver.states, before);
  EXPECT_EQ(receiver.state.Default, selected.Func);
  EXPECT_EQ(std::memcmp(original.data(), receiver.state.value, 8), 0);
}

TEST_F(SupLanBindings,
       HvacInvalidFunctionPreservesRuntimeAndCommitFailureDoesNotBlockNone) {
  const auto internal = hvac->getChannel()->getDefaultFunction();
  TSD_ChannelConfig request = {};
  request.Func = SUPLA_CHANNELFNC_POWERSWITCH;
  EXPECT_EQ(hvac->handleChannelConfig(&request, false),
            SUPLA_CONFIG_RESULT_FUNCTION_NOT_SUPPORTED);
  EXPECT_EQ(hvac->supLanFunction(), internal);
  request.Func = 0;
  request.ConfigType = SUPLA_CONFIG_TYPE_WEEKLY_SCHEDULE;
  EXPECT_EQ(hvac->handleChannelConfig(&request, false),
            SUPLA_CONFIG_RESULT_DATA_ERROR);
  EXPECT_EQ(hvac->supLanFunction(), internal);
  request.ConfigType = SUPLA_CONFIG_TYPE_DEFAULT;
  storage.failCommit = true;
  ASSERT_EQ(hvac->handleChannelConfig(&request, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac->supLanFunction(), 0);
  auto active = bindingConfig(0, 0);
  ASSERT_EQ(hvac->handleChannelConfig(&active, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(hvac->supLanFunction(), internal);
}

TEST_F(SupLanBindings,
       SourceFirstEnsureUsesRealHvacDesiredConfigAndSyncBarrier) {
  TChannelConfig_HVAC wire;
  hvac->copyFullChannelConfigTo(&wire);
  wire.MainThermometerChannelId = wire.AuxThermometerChannelId = 0;
  wire.BinarySensorChannelId = wire.MasterThermostatChannelId = 0;
  wire.PumpSwitchChannelId = 9001;
  wire.HeatOrColdSourceSwitchChannelId = 0;
  TSD_ChannelConfig config = {};
  config.Func = SUPLA_CHANNELFNC_HVAC_THERMOSTAT;
  config.ConfigSize = sizeof(wire);
  std::memcpy(config.Config, &wire, sizeof(wire));
  ASSERT_EQ(hvac->handleChannelConfig(&config, false),
            SUPLA_CONFIG_RESULT_TRUE);
  auto manager = adapter.resourceBindings();
  identity.disconnected();
  manager->iterate(time.value);
  EXPECT_EQ(adapter.shares, 0);
  ASSERT_TRUE(identity.registrationStarted());
  identity.registrationSucceeded();
  TSD_SuplaDeviceIdentities ids = {};
  ids.DeviceId = 202;
  ids.ChannelCount = 5;
  for (int i = 0; i < 5; ++i) ids.ChannelId[i] = 601 + i;
  ASSERT_EQ(identity.accept(ids).Result, SUPLA_SUPLAN_RESULT_OK);
  identity.syncDone();
  manager->iterate(time.value);
  ASSERT_EQ(adapter.shares, 1);
  EXPECT_EQ(adapter.lastShare.SourceResource.ResourceId, 605);
  EXPECT_EQ(adapter.lastShare.DestinationResource.ResourceId, 9001);
  EXPECT_EQ(adapter.lastShare.Permissions, SUPLA_SUPLAN_PERMISSION_READ);
  TSD_SuplaEnsureResourceShareResult result = {};
  result.Result = SUPLA_SUPLAN_RESULT_OK;
  result.DestinationDeviceId = 303;
  manager->ensureShareResult(result);
  manager->iterate(time.value);
  EXPECT_EQ(adapter.shares, 1);
}

TEST_F(SupLanBindings, BlockedShareDoesNotStarveProvisionedBinding) {
  TSDS_SuplaSetSuplanSourceAssociation source = {};
  source.PeerContext = {1, 0, 1, 202, 1, 303, identity.rootEpoch(), 1};
  source.AclRevision = 1;
  source.AclEntryCount = 1;
  source.Acl[0] = {1, 605, 1};
  ASSERT_EQ(associations.accept(source).Result, SUPLA_SUPLAN_RESULT_OK);
  auto config = bindingConfig(9001, 9002);
  ASSERT_EQ(hvac->handleChannelConfig(&config, false),
            SUPLA_CONFIG_RESULT_TRUE);
  auto manager = adapter.resourceBindings();
  time.advance(1000);
  manager->iterate(time.value);
  ASSERT_EQ(adapter.shares, 1);
  TSD_SuplaEnsureResourceShareResult result = {};
  result.Result = SUPLA_SUPLAN_RESULT_OK;
  result.DestinationDeviceId = 303;
  manager->ensureShareResult(result);
  manager->iterate(time.value);
  ASSERT_EQ(adapter.shares, 2);
  // A genuinely unresolved route still prevents a partial complete snapshot.
  EXPECT_EQ(datagrams.locates, 0);
  result.Result = SUPLA_SUPLAN_RESULT_NOT_AUTHORIZED;
  manager->ensureShareResult(result);
  manager->iterate(time.value);
  EXPECT_GT(datagrams.locates, 0);
  const int shares = adapter.shares;
  manager->iterate(time.value);
  EXPECT_EQ(adapter.shares, shares);
  manager->serverReconnected();
  manager->iterate(time.value);
  EXPECT_EQ(adapter.shares, shares + 1);
}

TEST_F(SupLanBindings, OverflowingBindingIntentsDoNotStarveIndependentPeer) {
  if (SUPLAN_MAX_BINDING_INTENTS < 2) {
    GTEST_SKIP() << "Independent peer progress and reclamation require "
                   "at least two intent slots";
  }
  const int extraHvacCount = (SUPLAN_MAX_BINDING_INTENTS + 2) / 2;
  if (extraHvacCount + 5 > SUPLA_CHANNELMAXCOUNT) {
    GTEST_SKIP() << "The default Large intent pool exceeds this topology's "
                   "two references per HVAC within the 128-channel limit";
  }
  std::vector<std::unique_ptr<FollowupHvac>> extra;
  for (int i = 0; i < extraHvacCount; ++i) {
    extra.emplace_back(new FollowupHvac(&output));
    extra.back()->onLoadConfig(nullptr);
    extra.back()->onInit();
  }
  ASSERT_TRUE(identity.registrationStarted());
  identity.registrationSucceeded();
  TSD_SuplaDeviceIdentities ids = {};
  ids.DeviceId = 202;
  ids.ChannelCount = 5 + extra.size();
  for (int i = 0; i < ids.ChannelCount; ++i) ids.ChannelId[i] = 601 + i;
  ASSERT_EQ(identity.accept(ids).Result, SUPLA_SUPLAN_RESULT_OK);
  identity.syncDone();

  TSDS_SuplaSetSuplanSourceAssociation source = {};
  source.PeerContext = {1, 0, 1, 202, 1, 303, identity.rootEpoch(), 1};
  source.AclRevision = 1;
  source.AclEntryCount = 1;
  source.Acl[0] = {2, 202, 1};
  ASSERT_EQ(associations.accept(source).Result, SUPLA_SUPLAN_RESULT_OK);
  source.PeerContext.DestinationNodeId = 404;
  source.Acl[0] = {1, 605, 1};
  source.Flags = SUPLA_SUPLAN_SOURCE_FLAG_RETURN_PEER_KEY;
  const auto accepted = associations.accept(source);
  ASSERT_EQ(accepted.Result, SUPLA_SUPLAN_RESULT_OK);

  PeerContext context;
  ASSERT_TRUE(decodePeerContext(peers.get(2)->contextBytes, &context));
  PeerTable destinationPeers;
  uint8_t destinationPeer;
  const AclEntry expected = {{1, 605}, 1};
  ASSERT_TRUE(destinationPeers.addPeer(&context, accepted.PeerKey, 1,
      &expected, 1, &destinationPeer, true));
  IdlePort destinationPort;
  destinationPort.time = &time;
  destinationPort.address = {0x0200007f, 2016};
  datagrams.linked = &destinationPort;
  destinationPort.linked = &datagrams;
  BindingReceiver receiver;
  Runtime destination(&crypto, &destinationPort, &receiver, &destinationPeers,
                      {1, 404}, 29);
  auto config = bindingConfig(9001, 0);
  ASSERT_EQ(hvac->handleChannelConfig(&config, false),
            SUPLA_CONFIG_RESULT_TRUE);
  int requestedIntents = 1;
  for (size_t i = 0; i < extra.size(); ++i) {
    const bool singleTarget = i + 1 == extra.size() &&
        SUPLAN_MAX_BINDING_INTENTS % 2 == 0;
    config = bindingConfig(9002 + 2 * i, singleTarget ? 0 : 9003 + 2 * i);
    requestedIntents += singleTarget ? 1 : 2;
    ASSERT_EQ(extra[i]->handleChannelConfig(&config, false),
              SUPLA_CONFIG_RESULT_TRUE);
  }
  auto manager = adapter.resourceBindings();
  ASSERT_GT(requestedIntents, SUPLAN_MAX_BINDING_INTENTS);
  int completed = 0;
  for (int i = 0; i < 300; ++i) {
    time.advance(10);
    manager->iterate(time.value);
    if (adapter.shares != completed) {
      ++completed;
      TSD_SuplaEnsureResourceShareResult result = {};
      result.Result = SUPLA_SUPLAN_RESULT_OK;
      result.DestinationDeviceId =
          adapter.lastShare.DestinationResource.ResourceId == 9001 ? 404 : 303;
      manager->ensureShareResult(result);
    }
    runtime.iterate();
    destination.iterate();
  }
  EXPECT_EQ(completed, SUPLAN_MAX_BINDING_INTENTS);
  ASSERT_EQ(receiver.snapshots.size(), 1U);
  ASSERT_EQ(receiver.snapshots.front().size(), 13U);
  EXPECT_EQ(getUint32(receiver.snapshots.front().data() + 3), 605U);
  EXPECT_EQ(getUint32(receiver.snapshots.front().data() + 8), 9001U);

  const auto locates = datagrams.locates;
  config = bindingConfig(0, 0);
  const int released = std::max(1,
      (SUPLAN_MAX_BINDING_INTENTS - SUPLAN_MAX_BINDINGS_PER_PEER + 2) / 2);
  ASSERT_LE(static_cast<size_t>(released), extra.size());
  for (int i = 0; i < released; ++i)
    ASSERT_EQ(extra[i]->handleChannelConfig(&config, false),
              SUPLA_CONFIG_RESULT_TRUE);
  for (int i = 0; i < 150; ++i) {
    time.advance(10);
    manager->iterate(time.value);
    if (adapter.shares != completed) {
      ++completed;
      TSD_SuplaEnsureResourceShareResult result = {};
      result.Result = SUPLA_SUPLAN_RESULT_OK;
      result.DestinationDeviceId = 303;
      manager->ensureShareResult(result);
    }
    runtime.iterate();
    destination.iterate();
  }
  EXPECT_GT(completed, SUPLAN_MAX_BINDING_INTENTS);
  EXPECT_GT(datagrams.locates, locates);
  EXPECT_EQ(receiver.snapshots.size(), 1U);
  datagrams.linked = nullptr;
}

TEST_F(SupLanBindings, MissingPeerAuthorizationDoesNotStarveOtherPeer) {
  TSDS_SuplaSetSuplanSourceAssociation source = {};
  source.PeerContext = {1, 0, 1, 202, 1, 303, identity.rootEpoch(), 1};
  source.AclRevision = 1;
  source.AclEntryCount = 1;
  source.Acl[0] = {1, 604, 1};  // Unrelated grant keeps this peer installed.
  ASSERT_EQ(associations.accept(source).Result, SUPLA_SUPLAN_RESULT_OK);
  source.PeerContext.DestinationNodeId = 404;
  source.Acl[0].ResourceId = 605;
  ASSERT_EQ(associations.accept(source).Result, SUPLA_SUPLAN_RESULT_OK);
  auto config = bindingConfig(9001, 9002);
  ASSERT_EQ(hvac->handleChannelConfig(&config, false),
            SUPLA_CONFIG_RESULT_TRUE);
  auto manager = adapter.resourceBindings();
  time.advance(1000);
  manager->iterate(time.value);
  for (int i = 0; i < 2; ++i) {
    ASSERT_EQ(adapter.shares, i + 1);
    TSD_SuplaEnsureResourceShareResult result = {};
    result.Result = SUPLA_SUPLAN_RESULT_OK;
    result.DestinationDeviceId =
        adapter.lastShare.DestinationResource.ResourceId == 9001 ? 303 : 404;
    manager->ensureShareResult(result);
    manager->iterate(time.value);
  }
  EXPECT_GT(datagrams.locates, 0);
}

TEST_F(SupLanBindings, TransientShareFailureRetriesWithoutDeclaringEmpty) {
  TSDS_SuplaSetSuplanSourceAssociation source = {};
  source.PeerContext = {1, 0, 1, 202, 1, 303, identity.rootEpoch(), 1};
  source.AclRevision = 1;
  source.AclEntryCount = 1;
  source.Acl[0] = {1, 605, 1};
  ASSERT_EQ(associations.accept(source).Result, SUPLA_SUPLAN_RESULT_OK);
  auto config = bindingConfig(9001, 0);
  ASSERT_EQ(hvac->handleChannelConfig(&config, false),
            SUPLA_CONFIG_RESULT_TRUE);
  auto manager = adapter.resourceBindings();
  time.advance(1000);
  manager->iterate(time.value);
  ASSERT_EQ(adapter.shares, 1);
  TSD_SuplaEnsureResourceShareResult result = {};
  result.Result = SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR;
  manager->ensureShareResult(result);
  time.advance(999);
  manager->iterate(time.value);
  EXPECT_EQ(adapter.shares, 1);
  EXPECT_EQ(datagrams.locates, 0);
  time.advance(1);
  manager->iterate(time.value);
  EXPECT_EQ(adapter.shares, 2);
  result.Result = SUPLA_SUPLAN_RESULT_OK;
  result.DestinationDeviceId = 303;
  manager->ensureShareResult(result);
  manager->iterate(time.value);
  EXPECT_GT(datagrams.locates, 0);
}

TEST_F(SupLanBindings,
       AcceptedRemovalPublishesEmptyBindingsDespitePersistenceFailure) {
  ScopedCryptoTestState rng{5};
  TSDS_SuplaSetSuplanSourceAssociation source = {};
  source.PeerContext = {1, 0, 1, 202, 1, 303, identity.rootEpoch(), 1};
  source.AclRevision = 1;
  source.Flags = SUPLA_SUPLAN_SOURCE_FLAG_RETURN_PEER_KEY;
  source.AclEntryCount = 1;
  source.Acl[0] = {1, 605, 1};
  const auto provisioned = associations.accept(source);
  ASSERT_EQ(provisioned.Result, SUPLA_SUPLAN_RESULT_OK);
  ASSERT_EQ(provisioned.PeerKeySize, 32);
  PeerContext context;
  ASSERT_TRUE(decodePeerContext(peers.get(1)->contextBytes, &context));
  PeerTable destinationPeers;
  const AclEntry expected = {{kResourceTypeChannel, 605}, kPermissionRead};
  uint8_t destinationPeer;
  ASSERT_TRUE(destinationPeers.addPeer(&context, provisioned.PeerKey, 1,
                                      &expected, 1, &destinationPeer, true));
  IdlePort destinationPort;
  destinationPort.time = &time;
  destinationPort.address = {0x0200007f, 2016};
  datagrams.linked = &destinationPort;
  destinationPort.linked = &datagrams;
  BindingReceiver receiver;
  Runtime destination(&crypto, &destinationPort, &receiver, &destinationPeers,
                      {1, 303}, 29);
  auto manager = adapter.resourceBindings();
  auto pump = [&]() {
    for (int i = 0; i < 200; ++i) {
      time.advance(10);
      manager->iterate(time.value);
      runtime.iterate();
      destination.iterate();
    }
  };
  auto config = bindingConfig(9001, 0);
  ASSERT_EQ(hvac->handleChannelConfig(&config, false),
            SUPLA_CONFIG_RESULT_TRUE);
  ASSERT_TRUE(storage.commit());  // Durable old Source fallback.
  manager->iterate(time.value);
  ASSERT_EQ(adapter.shares, 1);
  TSD_SuplaEnsureResourceShareResult result = {};
  result.Result = SUPLA_SUPLAN_RESULT_OK;
  result.DestinationDeviceId = 303;
  manager->ensureShareResult(result);
  pump();
  EXPECT_GT(datagrams.locates, 0);
  EXPECT_GT(destination.diagnostics().locateRx, 0);
  EXPECT_EQ(destination.diagnostics().invalidLocateDrop, 0);
  EXPECT_GT(runtime.diagnostics().locateReplyRx, 0);
  EXPECT_GT(runtime.diagnostics().sessionEstablished, 0);
  EXPECT_GT(destination.diagnostics().sessionEstablished, 0);
  ASSERT_EQ(receiver.snapshots.size(), 1);
  ASSERT_EQ(receiver.snapshots[0].size(), 13);
  EXPECT_EQ(receiver.snapshots[0][0], 1);
  EXPECT_EQ(getUint32(receiver.snapshots[0].data() + 8), 9001);
  ASSERT_FALSE(runtime.bindingsInFlight());

  // Invalid input never changes the active configuration or topology.
  auto invalid = bindingConfig(0, 0);
  invalid.ConfigSize = 1;
  ASSERT_EQ(hvac->handleChannelConfig(&invalid, false),
            SUPLA_CONFIG_RESULT_DATA_ERROR);
  pump();
  EXPECT_EQ(receiver.snapshots.size(), 1U);
  EXPECT_EQ(hvac->bindingTarget(0), ChannelReference::server(9001));

  // Accepted removal is authoritative even while persistence keeps failing.
  auto unset = bindingConfig(0, 0);
  storage.failCommit = true;
  ASSERT_EQ(hvac->handleChannelConfig(&unset, false), SUPLA_CONFIG_RESULT_TRUE);
  pump();
  ASSERT_EQ(receiver.snapshots.size(), 2U);
  ASSERT_EQ(receiver.snapshots[1].size(), 1U);
  EXPECT_EQ(receiver.snapshots[1][0], 0);
  time.advance(5001);
  storage.saveIfNeeded();
  EXPECT_FALSE(runtime.bindingsInFlight());
  // Source loses its newer RAM config, while Destination keeps Count=0.
  storage.reboot();
  hvac->onLoadConfig(nullptr);
  ASSERT_EQ(hvac->bindingTarget(0), ChannelReference::server(9001));
  ASSERT_TRUE(identity.registrationStarted());
  identity.registrationSucceeded();
  delete manager;
  adapter.remoteResources()->bindings = nullptr;
  manager = adapter.resourceBindings();
  ASSERT_NE(manager, nullptr);
  pump();
  EXPECT_EQ(receiver.snapshots.size(), 2U);
  TSD_SuplaDeviceIdentities ids = {};
  ids.DeviceId = 202;
  ids.ChannelCount = 5;
  for (int i = 0; i < 5; ++i) ids.ChannelId[i] = 601 + i;
  ASSERT_EQ(identity.accept(ids).Result, SUPLA_SUPLAN_RESULT_OK);
  // Identity alone is insufficient: the latest Server config must arrive.
  pump();
  EXPECT_EQ(receiver.snapshots.size(), 2U);
  ASSERT_EQ(hvac->handleChannelConfig(&unset, false), SUPLA_CONFIG_RESULT_TRUE);
  identity.syncDone();
  pump();
  ASSERT_EQ(receiver.snapshots.size(), 3U);
  EXPECT_EQ(receiver.snapshots.back(), std::vector<uint8_t>({0}));
  storage.failCommit = false;
  time.advance(5001);
  storage.saveIfNeeded();
  pump();
  EXPECT_EQ(receiver.snapshots.size(), 3U);
  datagrams.linked = nullptr;
}

TEST_F(SupLanBindings, FailedLegacyCleanupDoesNotScheduleBackgroundCommits) {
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
  storage.failCommitNumber = storage.commits + 2;
  container->onLoadConfig(nullptr);
  const int commits = storage.commits;
  time.advance(60000);
  container->iterateAlways();
  EXPECT_EQ(storage.commits, commits);
  storage.reboot();
  // V2 is durable. Failed cleanup may leave the harmless legacy record.
  ASSERT_GE(storage.getBlobSize("1_cnt_cfg2"), 0);
  ASSERT_GE(storage.getBlobSize("1_container"), 0);
  storage.failCommitNumber = storage.commits + 2;
  valve->onLoadConfig(nullptr);
  const int valveCommits = storage.commits;
  time.advance(60000);
  valve->iterateAlways();
  EXPECT_EQ(storage.commits, valveCommits);
  storage.reboot();
  ASSERT_GE(storage.getBlobSize("2_valve_cfg2"), 0);
  ASSERT_GE(storage.getBlobSize("2_valve_cfg"), 0);
}

#ifdef SUPLAN_R2_PRODUCT_TESTS
// Nine independent Sources (8 x 20 HVAC + 10 HVAC), each with two binding
// outputs on this Destination. Exercise production association/binding APIs,
// not synthetic ChannelHandle pairs pretending to be persisted bindings.
TEST_F(SupLanBindings, LargeProfileServes170ResourcesWith340Contributors) {
  static_assert(SUPLAN_MAX_READ_DEPENDENCIES == 170, "Product resource bound");
  static_assert(SUPLAN_MAX_D2D_CONSUMERS == 340, "Product consumer bound");
  static_assert(SUPLAN_MAX_RESOURCE_BINDINGS == 340, "Product binding bound");
  static_assert(SUPLAN_MAX_BINDINGS_PER_PEER == 40, "Product wire bound");
  std::unique_ptr<Control::Relay> second(new Control::Relay(2));
  second->getChannel()->setDefault(SUPLA_CHANNELFNC_HEATORCOLDSOURCESWITCH);
  second->onLoadConfig(nullptr);
  second->onInit();
  ASSERT_TRUE(identity.registrationStarted());
  identity.registrationSucceeded();
  TSD_SuplaDeviceIdentities ids = {};
  ids.DeviceId = 202;
  ids.ChannelCount = 6;
  for (int i = 0; i < 6; ++i) ids.ChannelId[i] = 601 + i;
  ASSERT_EQ(identity.accept(ids).Result, SUPLA_SUPLAN_RESULT_OK);
  identity.syncDone();
  auto bindings = adapter.resourceBindings();
  auto resources = adapter.remoteResources();
  std::vector<std::vector<uint8_t>> bodies;
  auto provision = [&](int peer, uint32_t revision, bool grant) {
    request.PeerContext.SourceNodeId = 101 + peer;
    request.AclRevision = revision;
    request.ResourceCount = grant ? (peer == 8 ? 10 : 20) : 0;
    for (int i = 0; i < request.ResourceCount; ++i)
      request.Resources[i] = {
          1, static_cast<uint32_t>(1001 + peer * 20 + i), 1};
    return associations.accept(request).Result;
  };
  for (int peer = 0; peer < 9; ++peer) {
    ASSERT_EQ(provision(peer, 2, true), SUPLA_SUPLAN_RESULT_OK);
    const int sources = peer == 8 ? 10 : 20;
    std::vector<uint8_t> body(1 + 24 * sources, 0);
    body[0] = 2 * sources;
    for (int i = 0; i < 2 * sources; ++i) {
      auto entry = body.data() + 1 + 12 * i;
      entry[0] = entry[1] = entry[6] = 1;
      putUint32(entry + 2, 1001 + peer * 20 + i / 2);
      putUint32(entry + 7, i % 2 ? 606 : 604);
    }
    ASSERT_EQ(bindings->accept(peer, body.data(), body.size()), 3);
    bodies.push_back(body);
  }
  bindings->iterate(time.value);
  EXPECT_EQ(bindings->bindingCount(), 340);
  EXPECT_EQ(resources->consumerCount(), 340);
  EXPECT_EQ(resources->resourceCount(), 170);
  EXPECT_EQ(peers.entryCount(true), 170);
  TDS_SuplaDeviceChannel_E sample = {};
  sample.Number = 0xff;
  sample.Type = SUPLA_CHANNELTYPE_HVAC;
  sample.Default = SUPLA_CHANNELFNC_HVAC_THERMOSTAT;
  sample.ValueValidityTimeSec = 1;
  THVACValue sent = {};
  sent.Mode = SUPLA_HVAC_MODE_HEAT;
  sent.Flags = SUPLA_HVAC_VALUE_FLAG_SETPOINT_TEMP_HEAT_SET;
  for (int i = 0; i < 170; ++i) {
    sent.SetpointTemperatureHeat = 2100 + i;
    std::memcpy(sample.value, &sent, sizeof(sent));
    resources->receive(i / 20, {1, static_cast<uint32_t>(1001 + i)},
        reinterpret_cast<uint8_t *>(&sample), sizeof(sample), time.value);
    THVACValue received = {};
    ASSERT_TRUE(resources->state({1, static_cast<uint32_t>(1001 + i)},
                                 time.value).hvac(&received));
    EXPECT_EQ(received.SetpointTemperatureHeat, 2100 + i);
  }
  // A valid-looking value from a different authorized peer cannot replace it.
  resources->receive(8, {1, 1001}, reinterpret_cast<uint8_t *>(&sample),
                     sizeof(sample), time.value);
  THVACValue first = {};
  ASSERT_TRUE(resources->state({1, 1001}, time.value).hvac(&first));
  EXPECT_EQ(first.SetpointTemperatureHeat, 2100);
  // Isolate the global durable B limit with a non-full last-peer Q pool.
  request.PeerContext.SourceNodeId = 109;
  request.AclRevision = 3;
  request.ResourceCount = 1;
  request.Resources[0] = {2, 109, 1};
  ASSERT_EQ(associations.accept(request).Result, SUPLA_SUPLAN_RESULT_OK);
  auto globalOverflow = bodies[8];
  globalOverflow.resize(1 + 12 * 21);
  globalOverflow[0] = 21;
  auto globalExtra = globalOverflow.data() + 1 + 12 * 20;
  globalExtra[0] = globalExtra[1] = globalExtra[6] = 1;
  putUint32(globalExtra + 2, 9998);
  putUint32(globalExtra + 7, 604);
  const auto beforeGlobal = storage.events.size();
  EXPECT_EQ(bindings->accept(8, globalOverflow.data(), globalOverflow.size()),
            26);
  EXPECT_EQ(storage.events.size(), beforeGlobal);
  EXPECT_EQ(bindings->bindingCount(), 340);
  const auto writes = storage.events.size();
  ASSERT_EQ(bindings->accept(0, bodies[0].data(), bodies[0].size()), 3);
  EXPECT_EQ(storage.events.size(), writes);
  // Malformed oversized input must not persist a prefix.
  auto overflow = bodies[0];
  overflow.resize(1 + 12 * 41);
  overflow[0] = 41;
  EXPECT_EQ(bindings->accept(0, overflow.data(), overflow.size()), 24);
  EXPECT_EQ(storage.events.size(), writes);
  uint8_t empty = 0;
  storage.failCommit = true;
  EXPECT_NE(bindings->accept(0, &empty, 1), 3);
  EXPECT_EQ(bindings->bindingCount(), 340);
  EXPECT_EQ(resources->consumerCount(), 340);
  storage.failCommit = false;
  hvacSample(true);
  bindings->iterate(time.value);
  bool configured = false;
  EXPECT_TRUE(bindings->relayDemand(3, &configured));
  EXPECT_TRUE(configured);
  EXPECT_TRUE(bindings->relayDemand(5, &configured));
  EXPECT_TRUE(configured);
  const auto old = resources->state({1, 1001}, time.value);
  ASSERT_TRUE(old.available());
  // Sleeping Source cannot manufacture freshness; TTL independently expires.
  time.advance(1000);
  bindings->iterate(time.value);
  EXPECT_FALSE(resources->state({1, 1001}, time.value).available());
  // Existing HVAC safety policy retains last demand for up to 15 minutes.
  EXPECT_TRUE(bindings->relayDemand(3, &configured));
  time.advance(900000);
  EXPECT_FALSE(bindings->relayDemand(3, &configured));
  hvacSample(true);
  bindings->iterate(time.value);
  EXPECT_TRUE(bindings->relayDemand(3, &configured));
  ASSERT_EQ(provision(0, 3, false), SUPLA_SUPLAN_RESULT_OK);
  EXPECT_FALSE(old.available());
  bindings->iterate(time.value);
  EXPECT_EQ(bindings->bindingCount(), 300);
  EXPECT_EQ(resources->consumerCount(), 300);
  EXPECT_EQ(resources->resourceCount(), 150);
  ASSERT_EQ(provision(0, 4, true), SUPLA_SUPLAN_RESULT_OK);
  ASSERT_EQ(bindings->accept(0, bodies[0].data(), bodies[0].size()), 3);
  bindings->iterate(time.value);
  EXPECT_EQ(resources->consumerCount(), 340);
  EXPECT_EQ(resources->resourceCount(), 170);
  EXPECT_FALSE(resources->state({1, 1001}, time.value).available());
  EXPECT_FALSE(old.available());
  // Destination reload restores all durable edges, never cached values.
  storage.reboot();
  bindings->attachAssociations(&associations);
  bindings->iterate(time.value);
  EXPECT_EQ(bindings->bindingCount(), 340);
  EXPECT_EQ(resources->consumerCount(), 340);
  EXPECT_EQ(resources->resourceCount(), 170);
  EXPECT_FALSE(resources->state({1, 1001}, time.value).available());
  hvacSample(true);
  bindings->iterate(time.value);
  EXPECT_TRUE(bindings->relayDemand(3, &configured));
  EXPECT_TRUE(bindings->relayDemand(5, &configured));
  // Removing only one output retains the shared Source state and READ.
  auto one = bodies[0];
  one.erase(one.begin() + 13, one.begin() + 25);
  --one[0];
  ASSERT_EQ(bindings->accept(0, one.data(), one.size()), 3);
  bindings->iterate(time.value);
  EXPECT_EQ(bindings->bindingCount(), 339);
  EXPECT_EQ(resources->consumerCount(), 339);
  EXPECT_EQ(resources->resourceCount(), 170);
  EXPECT_TRUE(resources->state({1, 1001}, time.value).available());
  // Isolate Q from global storage and precise Expected capacity: a supported
  // Device READ grant permits a schema-valid 41st distinct Source entry.
  request.PeerContext.SourceNodeId = 101;
  request.AclRevision = 5;
  request.ResourceCount = 1;
  request.Resources[0] = {2, 101, 1};
  ASSERT_EQ(associations.accept(request).Result, SUPLA_SUPLAN_RESULT_OK);
  auto qOverflow = bodies[0];
  qOverflow.resize(1 + 12 * 41);
  qOverflow[0] = 41;
  auto extra = qOverflow.data() + 1 + 12 * 40;
  extra[0] = extra[1] = extra[6] = 1;
  putUint32(extra + 2, 9999);
  putUint32(extra + 7, 604);
  const auto beforeQ = storage.events.size();
  EXPECT_EQ(bindings->accept(0, qOverflow.data(), qOverflow.size()), 26);
  EXPECT_EQ(storage.events.size(), beforeQ);
  EXPECT_EQ(bindings->bindingCount(), 339);
}
TEST_F(SupLanBindings,
       R2SourceTwentyHvacCreatesFortyShareEdgesWithoutReadConsumers) {
  std::vector<std::unique_ptr<FollowupHvac>> extra;
  std::vector<Control::HvacBase *> sources{hvac};
  for (int i = 1; i < 20; ++i) {
    extra.emplace_back(new FollowupHvac(&output));
    auto source = extra.back().get();
    source->getChannel()->setDefault(SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
    source->onLoadConfig(nullptr);
    source->onInit();
    sources.push_back(source);
  }
  ASSERT_TRUE(identity.registrationStarted());
  identity.registrationSucceeded();
  TSD_SuplaDeviceIdentities ids = {};
  ids.DeviceId = 202;
  ids.ChannelCount = 24;
  for (int i = 0; i < 24; ++i) ids.ChannelId[i] = 601 + i;
  ASSERT_EQ(identity.accept(ids).Result, SUPLA_SUPLAN_RESULT_OK);
  identity.syncDone();
  for (auto source : sources) {
    TChannelConfig_HVAC wire;
    source->copyFullChannelConfigTo(&wire);
    wire.MainThermometerChannelId = wire.AuxThermometerChannelId = 0;
    wire.BinarySensorChannelId = wire.MasterThermostatChannelId = 0;
    wire.PumpSwitchChannelId = 9001;
    wire.HeatOrColdSourceSwitchChannelId = 9002;
    TSD_ChannelConfig config = {};
    config.Func = SUPLA_CHANNELFNC_HVAC_THERMOSTAT;
    config.ConfigSize = sizeof(wire);
    std::memcpy(config.Config, &wire, sizeof(wire));
    ASSERT_EQ(source->handleChannelConfig(&config, false),
              SUPLA_CONFIG_RESULT_TRUE);
  }
  std::vector<std::pair<uint32_t, uint32_t>> edges;
  auto bindings = adapter.resourceBindings();
  for (int i = 0; i < 40; ++i) {
    time.advance(1000);
    bindings->iterate(time.value);
    ASSERT_EQ(adapter.shares, i + 1);
    edges.emplace_back(adapter.lastShare.SourceResource.ResourceId,
                       adapter.lastShare.DestinationResource.ResourceId);
    TSD_SuplaEnsureResourceShareResult result = {};
    result.Result = SUPLA_SUPLAN_RESULT_OK;
    result.DestinationDeviceId = 303;
    bindings->ensureShareResult(result);
  }
  std::sort(edges.begin(), edges.end());
  EXPECT_EQ(std::unique(edges.begin(), edges.end()), edges.end());
  EXPECT_EQ(edges.size(), 40U);
  EXPECT_EQ(adapter.remoteResources()->consumerCount(), 0);
  EXPECT_EQ(adapter.remoteResources()->resourceCount(), 0);
  // Reconstruct volatile Source routing from the durable HVAC configs.
  storage.reboot();
  for (auto source : sources) source->onLoadConfig(nullptr);
  ResourceBindingManager restarted(&peers, nullptr,
                                   adapter.remoteResources(), &adapter);
  restarted.attachAssociations(&associations);
  for (int i = 0; i < 40; ++i) {
    time.advance(1000);
    restarted.iterate(time.value);
    ASSERT_EQ(adapter.shares, 41 + i);
    TSD_SuplaEnsureResourceShareResult result = {};
    result.Result = SUPLA_SUPLAN_RESULT_OK;
    result.DestinationDeviceId = 303;
    restarted.ensureShareResult(result);
  }
  EXPECT_EQ(adapter.remoteResources()->consumerCount(), 0);
  // Replies above are mocked routing approvals, not Core/E2E evidence.
}
#endif  // SUPLAN_R2_PRODUCT_TESTS

TEST_F(SupLanBindings, FencedIdleLoopsDoNotRepeatIdentityTeardown) {
  const int before = adapter.identityNotifications;
  adapter.iterate(0);
  EXPECT_EQ(adapter.identityNotifications, before);
  ASSERT_TRUE(ServerIdentity::configuredServerChanged(&storage));
  ASSERT_TRUE(identity.fullScopeFenced());
  ASSERT_GT(adapter.identityNotifications, before);
  const int notifications = adapter.identityNotifications;
  const int commits = storage.commits;
  for (int i = 0; i < 100; ++i) adapter.iterate(10 * i);
  EXPECT_EQ(adapter.identityNotifications, notifications);
  EXPECT_EQ(storage.commits, commits);
  EXPECT_EQ(adapter.remoteResources()->consumerCount(), 0);

  // A second explicit event must still invalidate immediately, even though
  // no intervening iterate has lifted the first barrier.
  ASSERT_TRUE(ServerIdentity::configuredServerChanged(&storage));
  EXPECT_GT(adapter.identityNotifications, notifications);
}

TEST_F(SupLanBindings, LoadersDoNotProbeAbsentPeerOrBindingSlots) {
  storage.missingSlotReads = 0;
  associations.load(&storage, &identity);
  auto bindings = adapter.resourceBindings();
  ASSERT_NE(bindings, nullptr);
  bindings->attachAssociations(&associations);
  adapter.iterate(1);
  EXPECT_EQ(storage.missingSlotReads, 0);
  ASSERT_NE(peers.get(0), nullptr);  // Existing persisted peer was restored.
}

TEST_F(SupLanBindings, BindingEnumerationFailureDoesNotAcceptNewPersistentSet) {
  auto bindings = adapter.resourceBindings();
  ASSERT_NE(bindings, nullptr);
  bindings->attachAssociations(&associations);
  storage.failEnumeration = true;
  const uint8_t empty[] = {0};
  EXPECT_NE(bindings->accept(0, empty, sizeof(empty)), 3);
  storage.failEnumeration = false;
  time.advance(1000);
  EXPECT_EQ(bindings->accept(0, empty, sizeof(empty)), 3);
}

TEST_F(SupLanBindings, PeerStoreRetryUsesLiveClockAndHandlesWrap) {
  time.value = 0xffffff00u;
  storage.failedBlobKey = "sl-peers";
  associations.load(&storage, &identity);
  EXPECT_FALSE(associations.storageReady());
  const auto first = storage.enumerations;
  time.advance(999);
  adapter.iterate(0);  // A caller may still hold an older loop timestamp.
  EXPECT_EQ(storage.enumerations, first);
  time.advance(1);
  adapter.iterate(0);
  EXPECT_EQ(storage.enumerations, first + 1);
  EXPECT_FALSE(associations.storageReady());
  storage.failedBlobKey.clear();
  time.advance(999);
  adapter.iterate(0);
  EXPECT_EQ(storage.enumerations, first + 1);
  time.advance(1);
  adapter.iterate(0);
  EXPECT_TRUE(associations.storageReady());
  EXPECT_NE(peers.get(0), nullptr);
}

TEST_F(SupLanBindings, PeerEnumerationFailureCannotRestoreOldGrant) {
  storage.failEnumeration = true;
  associations.load(&storage, &identity);
  EXPECT_EQ(peers.get(0), nullptr);
  storage.failEnumeration = false;
  associations.load(&storage, &identity);
  EXPECT_NE(peers.get(0), nullptr);
}

TEST_F(SupLanBindings, RemovedTargetBindingCannotActuateReusedChannelId) {
  auto manager = adapter.resourceBindings();
  auto body = binding();
  ASSERT_EQ(manager->accept(0, body.data(), body.size()), 3);
  manager->iterate(time.value);
  hvacSample(true);
  manager->iterate(time.value);
  bool configured = false;
  ASSERT_TRUE(manager->relayDemand(3, &configured));
  ASSERT_TRUE(relay->getChannel()->prepareForRemoval());
  EXPECT_EQ(manager->bindingCount(), 0);
  EXPECT_EQ(manager->relayBindingStatus(3), RelayBindingStatus::None);
  EXPECT_EQ(PeerStoreTest::size(storage, "slb_0"), -1);
  delete relay;
  relay = new Control::Relay(1);
  ASSERT_TRUE(relay->getChannel()->setChannelNumber(3));
  relay->getChannel()->setDefault(SUPLA_CHANNELFNC_PUMPSWITCH);
  relay->onLoadConfig(nullptr);
  relay->onInit();
  ASSERT_TRUE(identity.registrationStarted());
  identity.registrationSucceeded();
  TSD_SuplaDeviceIdentities ids = {};
  ids.DeviceId = 202;
  ids.ChannelCount = 5;
  for (int i = 0; i < 5; ++i) ids.ChannelId[i] = 601 + i;
  // Replacement is last in registration order, after the retained HVAC.
  ids.ChannelId[3] = 605;
  ids.ChannelId[4] = 604;
  ASSERT_EQ(identity.accept(ids).Result, SUPLA_SUPLAN_RESULT_OK);
  identity.syncDone();
  ASSERT_EQ(relay->getChannel()->getServerChannelId(), 604U);
  hvacSample(true);
  manager->iterate(time.value);
  EXPECT_FALSE(manager->relayDemand(3, &configured));
  EXPECT_FALSE(configured);
  associations.load(nullptr, nullptr);
  identity.load(nullptr);
  storage.reboot();
  identity.load(&storage);
  associations.load(&storage, &identity);
  manager->attachAssociations(&associations);
  manager->iterate(time.value);
  hvacSample(true);
  manager->iterate(time.value);
  EXPECT_EQ(manager->bindingCount(), 0);
  EXPECT_FALSE(manager->relayDemand(3, &configured));
  EXPECT_FALSE(configured);
}

TEST_F(SupLanBindings, RemovalPreservesUnrelatedBindingAndSharedConsumer) {
  auto other = std::unique_ptr<Control::Relay>(new Control::Relay(2));
  other->getChannel()->setDefault(SUPLA_CHANNELFNC_PUMPSWITCH);
  other->onLoadConfig(nullptr);
  other->onInit();
  ASSERT_TRUE(identity.registrationStarted());
  identity.registrationSucceeded();
  TSD_SuplaDeviceIdentities ids = {};
  ids.DeviceId = 202;
  ids.ChannelCount = 6;
  for (int i = 0; i < 6; ++i) ids.ChannelId[i] = 601 + i;
  ASSERT_EQ(identity.accept(ids).Result, SUPLA_SUPLAN_RESULT_OK);
  identity.syncDone();
  auto manager = adapter.resourceBindings();
  const auto one = binding();
  std::vector<uint8_t> body(one.begin(), one.end());
  body.resize(25);
  body[0] = 2;
  std::memcpy(body.data() + 13, one.data() + 1, 12);
  putUint32(body.data() + 20, 606);
  ASSERT_EQ(manager->accept(0, body.data(), body.size()), 3);
  manager->iterate(time.value);
  hvacSample(true);
  manager->iterate(time.value);
  ASSERT_TRUE(relay->getChannel()->prepareForRemoval());
  EXPECT_EQ(manager->bindingCount(), 1);
  std::array<char, 41> persisted = {};
  ASSERT_EQ(PeerStoreTest::size(storage, "slb_0"), persisted.size());
  ASSERT_TRUE(PeerStoreTest::read(
      storage, "slb_0", persisted.data(), persisted.size()));
  EXPECT_EQ(static_cast<uint8_t>(persisted[28]), 1);
  EXPECT_EQ(getUint32(reinterpret_cast<const uint8_t *>(persisted.data()) + 36),
            606U);
  // Before any registration/cleanup loop, no in-memory deleted edge remains.
  EXPECT_EQ(adapter.remoteResources()->consumerCount(), 1);
  EXPECT_FALSE(adapter.remoteResources()->state({1, 1001}, time.value)
                   .available());
  ASSERT_TRUE(identity.registrationStarted());
  identity.registrationSucceeded();
  ASSERT_EQ(identity.accept(ids).Result, SUPLA_SUPLAN_RESULT_OK);
  identity.syncDone();
  manager->iterate(time.value);
  hvacSample(true);
  manager->iterate(time.value);
  bool configured = false;
  EXPECT_FALSE(manager->relayDemand(3, &configured));
  EXPECT_FALSE(configured);
  EXPECT_TRUE(manager->relayDemand(5, &configured));
  EXPECT_TRUE(configured);
  associations.load(nullptr, nullptr);
  identity.load(nullptr);
  storage.reboot();
  identity.load(&storage);
  associations.load(&storage, &identity);
  manager->attachAssociations(&associations);
  manager->iterate(time.value);
  hvacSample(true);
  manager->iterate(time.value);
  EXPECT_EQ(manager->bindingCount(), 1);
  EXPECT_FALSE(manager->relayDemand(3, &configured));
  EXPECT_FALSE(configured);
  EXPECT_TRUE(manager->relayDemand(5, &configured));
  EXPECT_TRUE(configured);
}

TEST_F(SupLanBindings, BindingRemovalCommitFailureAbortsAndReplaysAfterReboot) {
  auto manager = adapter.resourceBindings();
  auto body = binding();
  ASSERT_EQ(manager->accept(0, body.data(), body.size()), 3);
  storage.failCommitNumber = storage.commits + 2;  // Fence, then binding erase.
  EXPECT_FALSE(relay->getChannel()->prepareForRemoval());
  EXPECT_EQ(relay->getChannel()->getServerChannelId(), 604U);
  bool configured = false;
  EXPECT_FALSE(manager->relayDemand(3, &configured));
  storage.failCommitNumber = 0;
  associations.load(nullptr, nullptr);
  identity.load(nullptr);
  storage.reboot();
  identity.load(&storage);
  associations.load(&storage, &identity);
  manager->attachAssociations(&associations);
  EXPECT_EQ(PeerStoreTest::size(storage, "slb_0"), -1);
  EXPECT_TRUE(relay->getChannel()->prepareForRemoval());
  manager->iterate(time.value);
  EXPECT_EQ(manager->bindingCount(), 0);
}

TEST_F(SupLanBindings, ServerIdentityChangesAdvancePeerTableRevision) {
  associations.refreshOwnership();
  const auto settled = peers.revision();
  for (int i = 0; i < 3; ++i) associations.refreshOwnership();
  EXPECT_EQ(peers.revision(), settled);
  // Removing a SERVER Channel changes resolve() without a PeerTable call.
  delete relay;
  relay = new Control::Relay(1);
  associations.refreshOwnership();
  const auto renumbered = peers.revision();
  EXPECT_NE(renumbered, settled);
  identity.disconnected();
  associations.refreshOwnership();
  EXPECT_NE(peers.revision(), renumbered);
}

}  // namespace BindingTest
