// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later
#include <gtest/gtest.h>
#include <authenticated_client_stub.h>
#include <SuplaDevice.h>
#include <arduino_mock.h>
#include <crypto_test_hooks.h>
#include <output_mock.h>
#include <simple_time.h>
#include <supla/channels/channel_state.h>
#include <supla/control/hvac_base.h>
#include <supla/control/hvac_config.h>
#include <supla/control/relay.h>
#include <supla/control/relay_hvac_aggregator.h>
#include <supla/control/virtual_valve.h>
#include <supla/control/virtual_relay.h>
#include <supla/device/register_device.h>
#include <supla/protocol/suplan_protocol.h>
#include <supla/protocol/supla_srpc.h>
#include <supla/sensor/container.h>
#include <supla/sensor/thermometer.h>
#include <supla/sensor/virtual_binary.h>
#include <supla/sensor/virtual_thermometer.h>
#include <supla/storage/key_value.h>
#include <supla/storage/storage.h>
#include <supla/suplan/resource_binding_manager.h>
#include <supla/suplan/bootstrap.h>
#include <supla/suplan/suplan_server_associations.h>
#include <supla/suplan/suplan_server_identity.h>
#include <supla/suplan/suplan_server_migration.h>
#include <suplan/suplan_wire.h>
#include <suplan_crypto_openssl.h>

#include <algorithm>
#include <array>
#include <chrono>  // NOLINT(build/c++11)
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "peer_store_test_helpers.h"

namespace {
using namespace Supla;          // NOLINT(build/namespaces)
using namespace Supla::Device;  // NOLINT(build/namespaces)
using namespace Supla::SupLan;  // NOLINT(build/namespaces)

class DurableConfig : public KeyValue {
 public:
  using KeyValue::getBlobSize;
  int getBlobSize(const char *key) override {
    if (failedBlobSizeKey == key) return -1;
    if (enumerating) {
      ++readsDuringEnumeration;
      return -1;
    }
    const int size = KeyValue::getBlobSize(key);
    if (size < 0 && (!strncmp(key, "slb_", 4) ||
                     !strncmp(key, "sl-peer-", 8))) ++missingSlotReads;
    return size;
  }
  ConfigIterationResult forEachKey(const char *filter,
      ConfigKeyCallback callback, void *context) override {
    ++enumerations;
    if (failEnumeration) return ConfigIterationResult::ERROR;
    EXPECT_FALSE(enumerating);
    enumerating = true;
    const auto result = KeyValue::forEachKey(filter, callback, context);
    enumerating = false;
    return result;
  }
  int enumerations = 0;
  bool enumerating = false;
  int readsDuringEnumeration = 0;
  bool failEnumeration = false;
  bool failPeerReadAfterCommit = false;
  int missingSlotReads = 0;
  bool init() override { return true; }
  bool commit() override {
    events.push_back("commit");
    ++commits;
    if (failCommit || commits == failCommitNumber) return false;
    std::array<uint8_t, 65536> buffer = {};
    const auto count = serializeToMemory(buffer.data(), buffer.size());
    if (count == SIZE_MAX) return false;
    disk.assign(buffer.begin(), buffer.begin() + count);
    if (failPeerReadAfterCommit) failedBlobKey = "sl-peers";
    return true;
  }
  bool setBlob(const char *key, const char *data, size_t size) override {
    events.push_back(std::string("write:") + key);
    if (failWrite) return false;
    return KeyValue::setBlob(key, data, size);
  }
  bool setInt32(const char *key, int32_t value) override {
    events.push_back(std::string("function:") + key);
    return !failFunction && KeyValue::setInt32(key, value);
  }
  bool getInt32(const char *key, int32_t *value) override {
    return KeyValue::getInt32(key, value);
  }
  bool getBlob(const char *key, char *data, size_t size) override {
    if (enumerating) {
      ++readsDuringEnumeration;
      return false;
    }
    if (!failedBlobKey.empty() && failedBlobKey == key) return false;
    return KeyValue::getBlob(key, data, size);
  }
  bool eraseKey(const char *key) override {
    events.push_back(std::string("erase:") + key);
    return !failErase && KeyValue::eraseKey(key);
  }
  void reboot() {
    removeAllMemory();
    ASSERT_TRUE(initFromMemory(disk.data(), disk.size()));
  }
  bool failFunction = false;
  std::string failedBlobKey;
  std::string failedBlobSizeKey;
  bool failCommit = false;
  int commits = 0;
  int failCommitNumber = 0;
  bool failWrite = false;
  bool failErase = false;
  std::vector<std::string> events;
  std::vector<uint8_t> disk;
};
class IdlePort : public DatagramPort {
 public:
  bool sendUnicast(const Endpoint &, const uint8_t *data,
                   size_t length) override {
    if (linked) linked->incoming.emplace_back(data, data + length);
    return true;
  }
  bool sendLocateMulticast(const uint8_t *data, size_t length) override {
    ++locates;
    if (linked) linked->incoming.emplace_back(data, data + length);
    return true;
  }
  int pollReceive(uint8_t *buffer, size_t capacity,
                  Endpoint *endpoint) override {
    if (incoming.empty() || incoming.front().size() > capacity) return 0;
    const int size = incoming.front().size();
    std::memcpy(buffer, incoming.front().data(), size);
    *endpoint = linked->address;
    incoming.erase(incoming.begin());
    return size;
  }
  size_t maxDatagramPayload() const override { return 250; }
  uint32_t nowMs() const override { return time->value; }
  SimpleTime *time = nullptr;
  int locates = 0;
  IdlePort *linked = nullptr;
  Endpoint address = {0x0100007f, 2016};
  std::vector<std::vector<uint8_t>> incoming;
};

class BindingReceiver : public ApplicationPort {
 public:
  bool fullChannelSnapshots() const override { return true; }
  uint8_t receiveBindings(uint8_t, const uint8_t *body,
                          size_t length) override {
    snapshots.emplace_back(body, body + length);
    return 3;
  }
  bool readResource(const ResourceId &, bool *, uint8_t *, size_t,
                    size_t *) override { return false; }
  uint8_t dispatchControl(const ResourceId &, uint32_t, const uint8_t *,
                          size_t) override { return 24; }
  void receiveState(uint8_t, const ResourceId &, uint32_t, const uint8_t *data,
                    size_t size) override {
    if (size == sizeof(TDS_SuplaDeviceChannel_E)) {
      std::memcpy(&state, data, size);
      ++states;
    }
  }
  void receiveAction(uint8_t, const ResourceId &, uint32_t, const uint8_t *,
                     size_t) override {}
  void operationAcknowledged(uint8_t, const ResourceId &, uint32_t,
                             uint8_t) override {}
  std::vector<std::vector<uint8_t>> snapshots;
  TDS_SuplaDeviceChannel_E state = {};
  int states = 0;
};

TEST(M4bFollowup, RemoteNoneIsUnavailableButLocalNoneRemainsCompatible) {
  Channel::resetToDefaults();
  Channel source(0);
  for (auto type : {SUPLA_CHANNELTYPE_BINARYSENSOR,
                    SUPLA_CHANNELTYPE_THERMOMETER, SUPLA_CHANNELTYPE_HVAC}) {
    source.setType(type);
    source.setDefaultFunction(0);
    const auto role = type == SUPLA_CHANNELTYPE_BINARYSENSOR
        ? ChannelCapability::BinaryState : type == SUPLA_CHANNELTYPE_THERMOMETER
        ? ChannelCapability::Temperature : ChannelCapability::HvacDemand;
    EXPECT_TRUE(ChannelState(&source).availableFor(role));
    TDS_SuplaDeviceChannel_E snapshot;
    ASSERT_TRUE(buildChannelSnapshot(&source, &snapshot));
    EXPECT_FALSE(ChannelState(&snapshot, true).availableFor(role));
  }
}

TEST(M4bFollowup, BroadActiveBinaryMatrixAndModernTemperatureTypes) {
  const uint32_t functions[] = {
      SUPLA_CHANNELFNC_BINARY_SENSOR, SUPLA_CHANNELFNC_FLOOD_SENSOR,
      SUPLA_CHANNELFNC_CONTAINER_LEVEL_SENSOR, SUPLA_CHANNELFNC_NOLIQUIDSENSOR,
      SUPLA_CHANNELFNC_OPENINGSENSOR_WINDOW,
      SUPLA_CHANNELFNC_OPENINGSENSOR_DOOR,
      SUPLA_CHANNELFNC_HOTELCARDSENSOR, SUPLA_CHANNELFNC_ALARMARMAMENTSENSOR,
      SUPLA_CHANNELFNC_MAILSENSOR, SUPLA_CHANNELFNC_MOTION_SENSOR,
      SUPLA_CHANNELFNC_OPENINGSENSOR_ROLLERSHUTTER,
      SUPLA_CHANNELFNC_OPENINGSENSOR_ROOFWINDOW,
      SUPLA_CHANNELFNC_OPENINGSENSOR_GARAGEDOOR,
      SUPLA_CHANNELFNC_OPENINGSENSOR_GATE,
      SUPLA_CHANNELFNC_OPENINGSENSOR_GATEWAY};
  TDS_SuplaDeviceChannel_E snapshot = {};
  snapshot.Type = SUPLA_CHANNELTYPE_BINARYSENSOR;
  for (auto function : functions) {
    snapshot.Default = function;
    for (auto role : {ChannelCapability::BinaryState,
                      ChannelCapability::FloodDetection,
                      ChannelCapability::ContainerLevel})
      EXPECT_TRUE(ChannelState(&snapshot, true).availableFor(role)) << function;
    EXPECT_FALSE(ChannelState(&snapshot, true).availableFor(
        ChannelCapability::Temperature));
  }
  snapshot.Default = SUPLA_CHANNELFNC_POWERSWITCH;
  EXPECT_FALSE(ChannelState(&snapshot, true).availableFor(
      ChannelCapability::BinaryState));
  snapshot.Type = SUPLA_CHANNELTYPE_RELAY;
  snapshot.Default = SUPLA_CHANNELFNC_BINARY_SENSOR;
  EXPECT_FALSE(ChannelState(&snapshot, true).availableFor(
      ChannelCapability::BinaryState));
  snapshot.Default = SUPLA_CHANNELFNC_THERMOMETER;
  snapshot.Type = 3000;
  EXPECT_FALSE(ChannelState(&snapshot, true).availableFor(
      ChannelCapability::Temperature));
  EXPECT_EQ(ChannelState(&snapshot, true).temperature(),
            TEMPERATURE_NOT_AVAILABLE);
  for (auto type : {SUPLA_CHANNELTYPE_THERMOMETER,
                    SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR}) {
    snapshot.Type = type;
    EXPECT_TRUE(ChannelState(&snapshot, true).availableFor(
        ChannelCapability::Temperature));
  }
}

class BindingAdapter : public Protocol::SupLan {
 public:
  using Protocol::SupLan::SupLan;
  bool share(const TDS_SuplaEnsureResourceShare &request) override {
    lastShare = request;
    ++shares;
    return true;
  }
  void suplanIdentityChanged() override {
    ++identityNotifications;
    Protocol::SupLan::suplanIdentityChanged();
  }
  int identityNotifications = 0;
  TDS_SuplaEnsureResourceShare lastShare = {};
  int shares = 0;
};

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

class FollowupHvac : public Control::HvacBase {
 public:
  using Control::HvacBase::HvacBase;
  using Control::HvacBase::setOutput;
  void clearPending() { clearChannelConfigChangedFlag(); }
  Control::HvacBase *getHvacBase() override {
    ++discoveryChecks;
    return this;
  }
  int discoveryChecks = 0;
};

class M4bDevice : public ::testing::Test {
 protected:
  void SetUp() override {
    Channel::resetToDefaults();
    RegisterDevice::resetToDefaults();
    Storage::SetConfigInstance(&storage);
    sensor = new Sensor::VirtualBinary;
    container = new Sensor::Container;
    valve = new Control::VirtualValve;
    relay = new Control::Relay(1);
    relay->getChannel()->setDefault(SUPLA_CHANNELFNC_PUMPSWITCH);
    relay->onLoadConfig(nullptr);
    relay->onInit();
    hvac = new FollowupHvac(&output);
    hvac->getChannel()->setDefault(SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
    hvac->onLoadConfig(nullptr);
    hvac->onInit();
    datagrams.time = &time;
    adapter.attachRuntime(&runtime);
    adapter.attachServerAssociations(&associations);
    identity.load(&storage);
    ASSERT_TRUE(identity.registrationStarted());
    identity.registrationSucceeded();
    TSD_SuplaDeviceIdentities ids = {};
    ids.DeviceId = 202;
    ids.ChannelCount = 5;
    for (int i = 0; i < 5; ++i) ids.ChannelId[i] = 601 + i;
    ASSERT_EQ(identity.accept(ids).Result, SUPLA_SUPLAN_RESULT_OK);
    identity.syncDone();
    associations.load(&storage, &identity);
    request.PeerContext = {1, 0, 1, 101, 1, 202, 123, 1};
    request.AclRevision = 1;
    request.PeerKeySize = 32;
    std::memset(request.PeerKey, 0x42, 32);
    request.ResourceCount = 1;
    request.Resources[0] = {1, 1001, 1};
    ASSERT_EQ(associations.accept(request).Result, SUPLA_SUPLAN_RESULT_OK);
  }
  void TearDown() override {
    adapter.attachServerAssociations(nullptr);
    delete hvac;
    delete relay;
    delete valve;
    delete container;
    delete sensor;
    identity.load(nullptr);
    Storage::SetConfigInstance(nullptr);
    Channel::resetToDefaults();
    RegisterDevice::resetToDefaults();
  }
  void binary(bool value, uint32_t function = SUPLA_CHANNELFNC_FLOOD_SENSOR,
              uint32_t validity = 1) {
    TDS_SuplaDeviceChannel_E state = {};
    state.Number = 0xff;
    state.Type = SUPLA_CHANNELTYPE_BINARYSENSOR;
    state.Default = function;
    state.Offline = SUPLA_CHANNEL_OFFLINE_FLAG_ONLINE;
    state.ValueValidityTimeSec = validity;
    state.value[0] = value;
    adapter.remoteResources()->receive(0, {1, 1001},
        reinterpret_cast<uint8_t *>(&state), sizeof(state), time.value);
  }
  void hvacSample(bool heating, uint32_t validity = 1) {
    TDS_SuplaDeviceChannel_E state = {};
    state.Number = 0xff;
    state.Type = SUPLA_CHANNELTYPE_HVAC;
    state.Default = SUPLA_CHANNELFNC_HVAC_THERMOSTAT;
    state.Offline = SUPLA_CHANNEL_OFFLINE_FLAG_ONLINE;
    state.ValueValidityTimeSec = validity;
    THVACValue value = {};
    value.Mode = SUPLA_HVAC_MODE_HEAT;
    value.Flags = SUPLA_HVAC_VALUE_FLAG_SETPOINT_TEMP_HEAT_SET |
        (heating ? SUPLA_HVAC_VALUE_FLAG_HEATING : 0);
    value.SetpointTemperatureHeat = 2150;
    std::memcpy(state.value, &value, sizeof(value));
    adapter.remoteResources()->receive(0, {1, 1001},
        reinterpret_cast<uint8_t *>(&state), sizeof(state), time.value);
  }
  TSD_ChannelConfig containerWire(uint32_t id = 1001) {
    TSD_ChannelConfig result = {};
    result.Func = SUPLA_CHANNELFNC_CONTAINER;
    result.ConfigSize = sizeof(TChannelConfig_Container);
    auto wire = reinterpret_cast<TChannelConfig_Container *>(result.Config);
    wire->SensorInfo[0].ChannelId = id;
    wire->SensorInfo[0].FillLevel = 80;
    return result;
  }
  TSD_ChannelConfig valveWire() {
    TSD_ChannelConfig result = {};
    result.Func = SUPLA_CHANNELFNC_VALVE_OPENCLOSE;
    result.ConfigSize = sizeof(TChannelConfig_Valve);
    auto wire = reinterpret_cast<TChannelConfig_Valve *>(result.Config);
    wire->SensorInfo[0].ChannelId = 1001;
    wire->CloseValveOnFloodType = SUPLA_VALVE_CLOSE_ON_FLOOD_TYPE_ON_CHANGE;
    return result;
  }
  TSD_ChannelConfig bindingConfig(uint32_t pump, uint32_t hocs) {
    TChannelConfig_HVAC wire;
    hvac->copyFullChannelConfigTo(&wire);
    wire.MainThermometerChannelId = wire.AuxThermometerChannelId = 0;
    wire.BinarySensorChannelId = wire.MasterThermostatChannelId = 0;
    wire.PumpSwitchChannelId = pump;
    wire.HeatOrColdSourceSwitchChannelId = hocs;
    TSD_ChannelConfig result = {};
    result.Func = SUPLA_CHANNELFNC_HVAC_THERMOSTAT;
    result.ConfigSize = sizeof(wire);
    std::memcpy(result.Config, &wire, sizeof(wire));
    return result;
  }
  Control::HvacStoredConfigV2 storedHvac() {
    Control::HvacStoredConfigV2 record;
    EXPECT_TRUE(storage.getBlob("4_hvac_cfg2",
        reinterpret_cast<char *>(&record), sizeof(record)));
    return record;
  }
  std::array<uint8_t, 13> binding() {
    std::array<uint8_t, 13> body = {};
    body[0] = body[1] = body[2] = body[7] = 1;
    putUint32(body.data() + 3, 1001);
    putUint32(body.data() + 8, 604);
    return body;
  }
  Element *familyElement(int family) {
    return family == 0 ? static_cast<Element *>(container) :
        family == 1 ? static_cast<Element *>(valve) : hvac;
  }
  const char *familyKey(int family) {
    return family == 0 ? "1_cnt_cfg2" :
        family == 1 ? "2_valve_cfg2" : "4_hvac_cfg2";
  }
  TSD_ChannelConfig familyRequest(int family, bool changed = false) {
    auto result = family == 0 ? containerWire() :
        family == 1 ? valveWire() : bindingConfig(1001, 0);
    if (changed) {
      if (family == 0) result.Func = SUPLA_CHANNELFNC_SEPTIC_TANK;
      if (family == 1) result.Func = 0;
      if (family == 2) {
        hvac->enableDifferentialFunctionSupport();
        result.Func = SUPLA_CHANNELFNC_HVAC_THERMOSTAT_DIFFERENTIAL;
      }
      result.ConfigSize = 0;
    }
    return result;
  }
  ChannelReference familyReference(int family) {
    return family == 0 ? container->sensorReference(0) :
        family == 1 ? valve->sensorReference(0) :
        hvac->bindingTarget(0);
  }
  void loadFamily(int family) { familyElement(family)->onLoadConfig(nullptr); }
  SimpleTime time;
  ::testing::NiceMock<DigitalInterfaceMock> io;
  DurableConfig storage;
  OutputSimulator output;
  ServerIdentity identity;
  PeerTable peers;
  IdlePort datagrams;
  OpenSslCryptoPort crypto;
  Runtime runtime{&crypto, &datagrams, &adapter, &peers, {1, 202}, 29};
  ServerAssociations associations{&peers, &runtime};
  BindingAdapter adapter{nullptr, &peers};
  Sensor::VirtualBinary *sensor = nullptr;
  Sensor::Container *container = nullptr;
  Control::VirtualValve *valve = nullptr;
  Control::Relay *relay = nullptr;
  Control::HvacBase *hvac = nullptr;
  TSDS_SuplaSetSuplanDestinationAssociation request = {};
};

TEST(M4bState, CapabilityUsesSelectedMetadataAndPreservesLocalFunctions) {
  Channel::resetToDefaults();
  Channel local(0);
  local.setType(SUPLA_CHANNELTYPE_BINARYSENSOR);
  local.setDefault(SUPLA_CHANNELFNC_MAILSENSOR);
  local.setNewValue(true);
  TDS_SuplaDeviceChannel_E snapshot;
  ASSERT_TRUE(buildChannelSnapshot(&local, &snapshot));
  EXPECT_TRUE(
      ChannelState(&local).availableFor(ChannelCapability::FloodDetection));
  EXPECT_TRUE(ChannelState(&snapshot, true)
                  .availableFor(ChannelCapability::ContainerLevel));
  snapshot.Default = SUPLA_CHANNELFNC_POWERSWITCH;
  snapshot.FuncList = UINT32_MAX;
  EXPECT_FALSE(ChannelState(&snapshot, true).availableFor(
      ChannelCapability::ContainerLevel));
  bool value;
  EXPECT_FALSE(ChannelState(&snapshot, true).binary(&value));
  snapshot.Default = SUPLA_CHANNELFNC_FLOOD_SENSOR;
  EXPECT_TRUE(ChannelState(&snapshot, true).binary(&value));
  EXPECT_TRUE(value);
}

TEST_F(M4bDevice, SharedContainerValveMetadataTtlAndRecovery) {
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

TEST_F(M4bDevice, FullSlotsAndUnavailableInputsAreRetained) {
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

TEST_F(M4bDevice, AcceptedRuntimeDoesNotRequireConfigBackend) {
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

TEST_F(M4bDevice, DeferredCommitFailureKeepsRuntimeAndRetriesLatestState) {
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

TEST_F(M4bDevice, LocalUpdatePreservesRemoteReferenceAndNoFallback) {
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

TEST_F(M4bDevice, OrdinaryReadDoesNotAllocateBindingOwner) {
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

TEST_F(M4bDevice, IdentityMigrationDoesNotAllocateUnusedBindingOwner) {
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

TEST_F(M4bDevice, FirstBindingCreatesOwnerAndOomRejectsInstallation) {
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

TEST_F(M4bDevice, RetainedBindingRestoresWithoutServerOrExplicitGetter) {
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

TEST_F(M4bDevice, LazyInventoryFailureBlocksRevokeWithoutAllocating) {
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

TEST_F(M4bDevice, RevokeDoesNotNeedToAllocateRetainedBindingOwner) {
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

TEST_F(M4bDevice, LateHvacTargetCreatesBindingOwner) {
  ASSERT_EQ(adapter.remoteResources()->bindings, nullptr);
  auto candidate = bindingConfig(9001, 0);
  ASSERT_EQ(hvac->handleChannelConfig(&candidate, false),
            SUPLA_CONFIG_RESULT_TRUE);
  EXPECT_EQ(adapter.remoteResources()->bindings, nullptr);
  adapter.iterate(time.value);
  EXPECT_NE(adapter.remoteResources()->bindings, nullptr);
}

TEST_F(M4bDevice, DynamicallyAddedHvacStartsBindingFeature) {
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

TEST_F(M4bDevice, BindingConfigReconciliationIsEventDriven) {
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

TEST_F(M4bDevice, BindingBootDiscoveryRetriesLazyAllocation) {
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

TEST_F(M4bDevice, SupersededPendingBindingsReleaseIntentSlots) {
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

TEST_F(M4bDevice, BindingDiscoveryWithoutRemoteTargetsDoesNotAllocate) {
  for (int i = 0; i < 100; ++i) adapter.iterate(++time.value);
  EXPECT_EQ(adapter.remoteResources()->bindings, nullptr);
  adapter.notifyConfigChange(hvac->getChannelNumber());
  adapter.iterate(++time.value);
  EXPECT_EQ(adapter.remoteResources()->bindings, nullptr);
}

TEST_F(M4bDevice, SourceGrantStillRequestsSessionForEmptyBindingSet) {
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

TEST_F(M4bDevice, RelayBindingStatusDistinguishesUnknownAndConfigured) {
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

TEST_F(M4bDevice, BindingWriteFailuresRejectWithoutChangingRuntimeAndRetry) {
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

TEST_F(M4bDevice, BindingStatusWithoutFirstServerIdentityIsNone) {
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

TEST_F(M4bDevice, BindingStatusRestoresBeforeSessionAndDuringTransition) {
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

TEST_F(M4bDevice,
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

TEST_F(M4bDevice, BindingStatusSurvivesTemporaryAuthorityLoss) {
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

TEST_F(M4bDevice, BindingReadFailureStaysUnknownAndRetriesAfterOneSecond) {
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

TEST_F(M4bDevice, BindingInvalidStoreIsRemovedAndLoadsEmpty) {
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

TEST_F(M4bDevice, BindingStatusMissingIdentityWithRetainedMapIsUnknown) {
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

TEST_F(M4bDevice, BindingStatusMissingPeerDoesNotDeleteStoredAssignment) {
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

TEST_F(M4bDevice, BindingFunctionChangeKeepsInactiveAssignment) {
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

TEST_F(M4bDevice, BindingStatusKeepsLocalAuthoritySetWithoutPeer) {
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

TEST_F(M4bDevice, BindingReloadDropsPreviousConsumer) {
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

TEST_F(M4bDevice, BindingMigrationRejectsIoFailureAndPreservesLocalRecord) {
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

TEST_F(M4bDevice, MigrationRemovesStoreExceedingProfileBounds) {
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

TEST(M4bFollowup, ServerStateInspectionDoesNotDiscardWrongTypePeerStore) {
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

TEST_F(M4bDevice, BindingMigrationCleansMalformedAndWrongTypeRecords) {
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

TEST_F(M4bDevice, BindingStatusEmptySurvivesRestartAndScopeFenceIsUnknown) {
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

TEST_F(M4bDevice, AssociationAndBindingRevokeShareOneCommitAndFailureBoundary) {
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

TEST_F(M4bDevice, RevokeDoesNotReadAfterCommitOrWaitForBindingLoadRetry) {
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

TEST_F(M4bDevice, BindingPresenceMetadataFollowsSuccessfulWrites) {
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

TEST_F(M4bDevice, LocalBindingMigrationMatchesRamAndStorage) {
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

TEST_F(M4bDevice, BindingDurabilityRebootRevocationAndEmpty) {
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

TEST_F(M4bDevice, BindingCapacityIsAtomicAndIndependentOfRemoteCache) {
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

TEST_F(M4bDevice, ReorderedDurableBindingSetSkipsStorageEvenWhenWritesFail) {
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

TEST_F(M4bDevice, BindingEventsTrackTargetChangesAndSameTickSnapshots) {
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

TEST_F(M4bDevice, ComposedProfileSaturationReclaimAndIndependentLocalOutput) {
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

TEST_F(M4bDevice, BindingGraceUsesFreshArrivalNotCachedPollAndLiveTtl) {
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

TEST_F(M4bDevice, BindingWithNoConsumerSlotCannotBorrowAnotherCache) {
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

TEST_F(M4bDevice, IndependentContributorsUseOrAndReplacementDropsOldDemand) {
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
// Measures the steady-state cost of one pass with 12 Sources x 15 bindings:
// nothing changes between passes, so the work should not scale with bindings.
TEST_F(M4bDevice, BindingIterateSteadyStateCost) {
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
  const int passes = 2000;
  const auto start = std::chrono::steady_clock::now();
  for (int i = 0; i < passes; ++i) manager->iterate(time.value);
  const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
      std::chrono::steady_clock::now() - start).count();
  std::printf("[ BINDCOST ] %d bindings: %" PRId64 " ns per pass\n",
              sources * channels, static_cast<int64_t>(elapsed / passes));
  const auto resourcesStart = std::chrono::steady_clock::now();
  for (int i = 0; i < passes; ++i)
    adapter.remoteResources()->iterate(time.value);
  const auto resourcesElapsed =
      std::chrono::duration_cast<std::chrono::nanoseconds>(
          std::chrono::steady_clock::now() - resourcesStart).count();
  std::printf("[ BINDCOST ] %d resources: %" PRId64 " ns per pass\n",
              sources * channels,
              static_cast<int64_t>(resourcesElapsed / passes));
  bool configured = false;
  EXPECT_FALSE(manager->relayDemand(3, &configured));
  EXPECT_TRUE(configured);
}
#endif  // SUPLAN_PROFILE == SUPLAN_PROFILE_LARGE

TEST_F(M4bDevice, BindingRejectsUnknownRoleTargetAndGenerationReplaces) {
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

TEST_F(M4bDevice, HvacAuxBinaryMasterShareCacheAndNeverInventFalse) {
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

TEST_F(M4bDevice, FunctionMetadataReachesPeerWithUnchangedValue) {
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

TEST_F(M4bDevice, HvacAcceptedNoneSurvivesReplayRebootAndKeepsLocalFunction) {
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

TEST_F(M4bDevice,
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

TEST_F(M4bDevice, AcceptedNoneRestoresInNewHvacWithoutServer) {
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

TEST_F(M4bDevice, NoneRecordRejectsCorruptVersionAndPartialScope) {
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

TEST_F(M4bDevice, ScalarEditPreservesNoneInOneCompleteRecord) {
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

TEST_F(M4bDevice, OriginalV2PrefixLoadsWithoutEagerRewrite) {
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

TEST_F(M4bDevice, NoneRecordStagingFailureDoesNotRollBackProjection) {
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

TEST_F(M4bDevice, HvacNoneScopeRejectsRemappedIdentityAndRootRotation) {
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

TEST_F(M4bDevice, LocalFunctionEditClearsAcceptedNoneWithoutCommit) {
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

TEST_F(M4bDevice, SourceFirstEnsureUsesRealHvacDesiredConfigAndSyncBarrier) {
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

TEST_F(M4bDevice, BlockedShareDoesNotStarveProvisionedBinding) {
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

TEST_F(M4bDevice, OverflowingBindingIntentsDoNotStarveIndependentPeer) {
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

TEST_F(M4bDevice, MissingPeerAuthorizationDoesNotStarveOtherPeer) {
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

TEST_F(M4bDevice, TransientShareFailureRetriesWithoutDeclaringEmpty) {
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

TEST_F(M4bDevice,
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

TEST_F(M4bDevice, FailedLegacyCleanupDoesNotScheduleBackgroundCommits) {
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

TEST(M4bPersistence, NeverRegisteredZeroMigrationCleanupFailureAndCorruption) {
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

TEST_F(M4bDevice, CoherenceMatchingFunctionRestoresAndMismatchRejectsLegacy) {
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

TEST_F(M4bDevice, CoherenceMissingUnsupportedAndZeroMarkerNeverSelectFunction) {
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

TEST_F(M4bDevice, CoherenceFunctionChangeAndReplayDeferMatchingPair) {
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

TEST_F(M4bDevice, CoherenceStorageFailuresDoNotRollBackRuntime) {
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

TEST_F(M4bDevice, CoherenceContainerNoneDoesNotRestoreActiveV2AfterRestart) {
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

TEST_F(M4bDevice, CoherenceHvacEmptyFunctionChangeHasNoSynchronousCommit) {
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


TEST_F(M4bDevice, CoherenceLocalOfflineChangesSurviveRestart) {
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

TEST_F(M4bDevice, SyncDoneBeforeConfigUploadResultDoesNotWaitForChannelConfig) {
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


TEST_F(M4bDevice, CoherenceColdHvacMissingFunctionUsesFirmwareSelection) {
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


TEST_F(M4bDevice, CoherenceNewMarkerWithOldFunctionFailsClosedAfterCrash) {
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

TEST_F(M4bDevice, CoherenceFullActiveFunctionReplacementSurvivesReboot) {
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


TEST_F(M4bDevice, CoherenceRestartBeforeSaveRestoresOldPairAndReplayConverges) {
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


TEST_F(M4bDevice, CoherenceMalformedVersionAndLengthRejectWholeRecord) {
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

}  // namespace

#ifdef SUPLAN_R2_PRODUCT_TESTS
// Nine independent Sources (8 x 20 HVAC + 10 HVAC), each with two binding
// outputs on this Destination. Exercise production association/binding APIs,
// not synthetic ChannelHandle pairs pretending to be persisted bindings.
TEST_F(M4bDevice, R2Product170Resources340ContributorsQ40) {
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
TEST_F(M4bDevice,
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

TEST_F(M4bDevice, DeviceIdMigrationSanitizesLiveFallbackBeforeCloudUpload) {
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

TEST_F(M4bDevice, FencedIdleLoopsDoNotRepeatIdentityTeardown) {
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

TEST_F(M4bDevice, LoadersDoNotProbeAbsentPeerOrBindingSlots) {
  storage.missingSlotReads = 0;
  associations.load(&storage, &identity);
  auto bindings = adapter.resourceBindings();
  ASSERT_NE(bindings, nullptr);
  bindings->attachAssociations(&associations);
  adapter.iterate(1);
  EXPECT_EQ(storage.missingSlotReads, 0);
  ASSERT_NE(peers.get(0), nullptr);  // Existing persisted peer was restored.
}

TEST_F(M4bDevice, BindingEnumerationFailureDoesNotAcceptNewPersistentSet) {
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

TEST_F(M4bDevice, PeerStoreRetryUsesLiveClockAndHandlesWrap) {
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

TEST_F(M4bDevice, PeerEnumerationFailureCannotRestoreOldGrant) {
  storage.failEnumeration = true;
  associations.load(&storage, &identity);
  EXPECT_EQ(peers.get(0), nullptr);
  storage.failEnumeration = false;
  associations.load(&storage, &identity);
  EXPECT_NE(peers.get(0), nullptr);
}

TEST_F(M4bDevice, IndependentD2dValidityDoesNotChangeD2sOrLocalSnapshots) {
  auto channel = relay->getChannel();
  auto other = sensor->getChannel();
  EXPECT_EQ(channel->getSupLanValidityTimeSec(), 180U);
  EXPECT_EQ(other->getSupLanValidityTimeSec(), 180U);
  for (uint32_t d2s : {0U, 777U}) {
    channel->setValidityTimeSec(d2s);
    TDS_SuplaDeviceChannel_E snapshot;
    bool eventOnly = false;
    size_t size = 0;
    ASSERT_TRUE(adapter.readResource({1, 604}, &eventOnly,
        reinterpret_cast<uint8_t *>(&snapshot), sizeof(snapshot), &size));
    EXPECT_EQ(snapshot.ValueValidityTimeSec, 180U);
  }
  EXPECT_TRUE(channel->isSleepingEnabled());
  for (uint32_t ttl : {30U, 600U, 0U}) {
    channel->setSupLanValidityTimeSec(ttl);
    EXPECT_EQ(channel->getValidityTimeSec(), 777U);
    EXPECT_TRUE(channel->isSleepingEnabled());
    EXPECT_EQ(other->getSupLanValidityTimeSec(), 180U);
    TDS_SuplaDeviceChannel_E snapshot;
    bool eventOnly = true;
    size_t size = 0;
    ASSERT_TRUE(adapter.readResource({1, 604}, &eventOnly,
        reinterpret_cast<uint8_t *>(&snapshot), sizeof(snapshot), &size));
    EXPECT_EQ(snapshot.ValueValidityTimeSec, ttl);
    ASSERT_TRUE(buildChannelSnapshot(channel, &snapshot));
    EXPECT_EQ(snapshot.ValueValidityTimeSec, 777U);
    EXPECT_EQ(ChannelState(channel).validityTimeSec(), 777U);
  }
  channel->setValidityTimeSec(0);
  EXPECT_FALSE(channel->isSleepingEnabled());
  EXPECT_EQ(channel->getSupLanValidityTimeSec(), 0U);
}

TEST_F(M4bDevice, D2dLeaseSurvivesSessionLossButExpiresAt180Seconds) {
  auto manager = adapter.remoteResources();
  ASSERT_TRUE(manager->consume({123, {1, 1001}, 1}));
  time.value = 100;
  binary(true, SUPLA_CHANNELFNC_FLOOD_SENSOR, 180);
  runtime.forgetSession(0);
  manager->sessionChanged(0);
  EXPECT_TRUE(manager->state({1, 1001}, 179100).available());
  EXPECT_FALSE(manager->state({1, 1001}, 180100).available());
  EXPECT_FALSE(manager->state({1, 1001}, 180101).available());
  // A later complete millis cycle cannot revive an expired cache.
  EXPECT_FALSE(manager->state({1, 1001}, 200).available());
  time.value = 181000;
  binary(true, SUPLA_CHANNELFNC_FLOOD_SENSOR, 180);
  EXPECT_TRUE(manager->state({1, 1001}, time.value).available());
}

TEST_F(M4bDevice, UnchangedSnapshotRenewsButAckAndSleepHintsDoNot) {
  auto manager = adapter.remoteResources();
  ASSERT_TRUE(manager->consume({123, {1, 1001}, 1}));
  time.value = 100;
  binary(true, SUPLA_CHANNELFNC_FLOOD_SENSOR, 180);
  time.value = 179000;
  binary(true, SUPLA_CHANNELFNC_FLOOD_SENSOR, 180);
  EXPECT_TRUE(manager->state({1, 1001}, 180100).available());
  adapter.operationAcknowledged(0, {1, 1001}, 3, 3);
  runtime.setPeerSleeping(0, true);
  uint8_t nonce[16] = {1};
  manager->peerAwake(0, 40000, false, nonce, time.value);
  EXPECT_TRUE(manager->state({1, 1001}, 358999).available());
  EXPECT_FALSE(manager->state({1, 1001}, 359000).available());
}

TEST_F(M4bDevice, D2dZeroWrapOfflineAndRevocation) {
  auto manager = adapter.remoteResources();
  ASSERT_TRUE(manager->consume({123, {1, 1001}, 1}));
  time.value = UINT32_MAX - 5000;
  binary(true, SUPLA_CHANNELFNC_FLOOD_SENSOR, 30);
  EXPECT_TRUE(manager->state({1, 1001}, 24998).available());
  EXPECT_FALSE(manager->state({1, 1001}, 24999).available());
  time.value = 100;
  binary(true, SUPLA_CHANNELFNC_FLOOD_SENSOR, 0);
  EXPECT_TRUE(manager->state({1, 1001}, 10000000).available());
  auto borrowed = manager->state({1, 1001}, 1000);
  ASSERT_TRUE(peers.replaceAcl(0, 2, nullptr, 0));
  manager->authorizationChanged();
  EXPECT_FALSE(borrowed.available());
  EXPECT_FALSE(manager->state({1, 1001}, 1000).available());
}

TEST_F(M4bDevice, ShortD2dTtlRefreshesWithinSpreadHalfLeaseMargin) {
  auto manager = adapter.remoteResources();
  ASSERT_TRUE(manager->consume({123, {1, 1001}, 1}));
  time.value = 100;
  manager->iterate(time.value);
  binary(true, SUPLA_CHANNELFNC_FLOOD_SENSOR, 30);
  runtime.removeReadDependency(0, {1, 1001});
  // A 30 s lease refreshes in [11.25, 15] s, retaining half-lease margin.
  time.value = 11349;
  manager->iterate(time.value);
  EXPECT_FALSE(runtime.readNeedsRefresh(0, {1, 1001}));
  for (time.value = 11350; time.value <= 15100; ++time.value) {
    manager->iterate(time.value);
    if (runtime.readNeedsRefresh(0, {1, 1001})) break;
  }
  EXPECT_LE(time.value, 15100U);
  EXPECT_TRUE(runtime.readNeedsRefresh(0, {1, 1001}));
  EXPECT_TRUE(manager->state({1, 1001}, time.value).available());
}

TEST_F(M4bDevice, FullD2dReadAndMetadataChangeRespectMeasurementValidity) {
  Sensor::VirtualThermometer thermometer;
  ASSERT_TRUE(identity.registrationStarted());
  identity.registrationSucceeded();
  TSD_SuplaDeviceIdentities ids = {};
  ids.DeviceId = 202;
  ids.ChannelCount = 6;
  for (int i = 0; i < 6; ++i) ids.ChannelId[i] = 601 + i;
  ASSERT_EQ(identity.accept(ids).Result, SUPLA_SUPLAN_RESULT_OK);
  identity.syncDone();
  TSDS_SuplaSetSuplanSourceAssociation source = {};
  source.PeerContext = {1, 0, 1, 202, 1, 303, identity.rootEpoch(), 1};
  source.AclRevision = 1;
  source.AclEntryCount = 1;
  source.Acl[0] = {1, 606, 1};
  source.Flags = SUPLA_SUPLAN_SOURCE_FLAG_RETURN_PEER_KEY;
  const auto provisioned = associations.accept(source);
  ASSERT_EQ(provisioned.Result, SUPLA_SUPLAN_RESULT_OK);
  PeerContext context;
  ASSERT_TRUE(decodePeerContext(peers.get(1)->contextBytes, &context));
  PeerTable destinationPeers;
  const AclEntry expected = {{1, 606}, 1};
  uint8_t index = 0;
  ASSERT_TRUE(destinationPeers.addPeer(&context, provisioned.PeerKey, 1,
                                      &expected, 1, &index, true));
  IdlePort destinationPort;
  destinationPort.time = &time;
  destinationPort.address = {0x0200007f, 2016};
  datagrams.linked = &destinationPort;
  destinationPort.linked = &datagrams;
  BindingReceiver receiver;
  Runtime destination(&crypto, &destinationPort, &receiver, &destinationPeers,
                      {1, 303}, 29);
  auto pump = [&]() {
    for (int i = 0; i < 50; ++i) {
      time.advance(10);
      runtime.iterate();
      destination.iterate();
    }
  };
  thermometer.setValue(21);
  thermometer.onInit();
  thermometer.getChannel()->setValidityTimeSec(999);
  ASSERT_TRUE(destination.requestRead(index, {1, 606}));
  pump();
  EXPECT_EQ(receiver.state.ValueValidityTimeSec, 180U);
  EXPECT_EQ(receiver.state.Offline, SUPLA_CHANNEL_OFFLINE_FLAG_ONLINE);
  const auto publications = runtime.diagnostics().stateNotificationTx;
  thermometer.getChannel()->setSupLanValidityTimeSec(30);
  pump();
  EXPECT_EQ(runtime.diagnostics().stateNotificationTx, publications + 1);
  EXPECT_EQ(receiver.state.ValueValidityTimeSec, 30U);
  EXPECT_EQ(thermometer.getChannel()->getValidityTimeSec(), 999U);
  ASSERT_TRUE(destination.requestRead(index, {1, 606}));
  pump();
  EXPECT_EQ(receiver.state.ValueValidityTimeSec, 30U);
  // Acquisition reports failure. READ must not invoke a new measurement or
  // make this sentinel look like a fresh usable temperature.
  thermometer.setValue(TEMPERATURE_NOT_AVAILABLE);
  thermometer.onInit();
  thermometer.setValue(25);  // Not acquired into the Channel yet.
  for (int i = 0; i < 3; ++i) {
    ASSERT_TRUE(destination.requestRead(index, {1, 606}));
    pump();
    EXPECT_EQ(receiver.state.Offline,
              SUPLA_CHANNEL_OFFLINE_FLAG_ONLINE_BUT_NOT_AVAILABLE);
    EXPECT_EQ(thermometer.getChannel()->getLastTemperature(),
              TEMPERATURE_NOT_AVAILABLE);
  }
  datagrams.linked = nullptr;
}

TEST_F(M4bDevice, ExpiredUnpolledLeaseBreaksBorrowedObserverContinuity) {
  auto manager = adapter.remoteResources();
  ASSERT_TRUE(manager->consume({123, {1, 1001}, 1}));
  time.value = 100;
  binary(true, SUPLA_CHANNELFNC_FLOOD_SENSOR, 1);
  auto old = manager->state({1, 1001}, time.value);
  const auto continuity = manager->continuity({1, 1001});
  time.value = 2100;
  binary(false, SUPLA_CHANNELFNC_FLOOD_SENSOR, 1);
  EXPECT_FALSE(old.available());
  EXPECT_NE(manager->continuity({1, 1001}), continuity);
  EXPECT_TRUE(manager->state({1, 1001}, time.value).available());
  TDS_SuplaDeviceChannel_E snapshot = {};
  snapshot.Number = 0xff;
  snapshot.Type = SUPLA_CHANNELTYPE_BINARYSENSOR;
  snapshot.Default = SUPLA_CHANNELFNC_FLOOD_SENSOR;
  snapshot.ValueValidityTimeSec = 600;
  snapshot.Offline = SUPLA_CHANNEL_OFFLINE_FLAG_OFFLINE;
  manager->receive(0, {1, 1001}, reinterpret_cast<uint8_t *>(&snapshot),
                   sizeof(snapshot), time.value);
  EXPECT_FALSE(manager->state({1, 1001}, time.value).available());
}

TEST_F(M4bDevice, RemovedTargetBindingCannotActuateReusedChannelId) {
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

TEST_F(M4bDevice, RemovalPreservesUnrelatedBindingAndSharedConsumer) {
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

TEST_F(M4bDevice, BindingRemovalCommitFailureAbortsAndReplaysAfterReboot) {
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

TEST_F(M4bDevice, ServerIdentityChangesAdvancePeerTableRevision) {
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
