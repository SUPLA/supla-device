// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef EXTRAS_TEST_SUPLANTESTS_RESOURCE_BINDING_FIXTURE_H_
#define EXTRAS_TEST_SUPLANTESTS_RESOURCE_BINDING_FIXTURE_H_

#include <gtest/gtest.h>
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
#include <cmath>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "peer_store_test_helpers.h"

namespace BindingTest {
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
  TDS_SuplaDeviceChannel_E state = {};
  int states = 0;
};

class BindingAdapter : public Protocol::SupLan {
 public:
  using Protocol::SupLan::SupLan;
  void suplanIdentityChanged() override {
    ++identityNotifications;
    Protocol::SupLan::suplanIdentityChanged();
  }
  int identityNotifications = 0;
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

class SupLanBindings : public ::testing::Test {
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
  using Edges = std::vector<TSuplaSuplanResourceBinding>;
  Edges binding() { return {{1001, 604}}; }
  TSD_SuplaSetSuplanResourceBindings snapshot(
      int peer, const Edges &edges, uint64_t revision = 1) {
    TSD_SuplaSetSuplanResourceBindings q = {};
    auto owner = peers.get(peer);
    if (!owner) return q;
    PeerContext ctx = {};
    EXPECT_TRUE(decodePeerContext(owner->contextBytes, &ctx));
    q.PeerContext = {ctx.authorityType, ctx.authorityId,
                     ctx.source.nameSpace, ctx.source.nodeId,
                     ctx.destination.nameSpace, ctx.destination.nodeId,
                     ctx.rootEpoch, ctx.peerGeneration};
    q.AclRevision = owner->aclRevision;
    q.ChangeRevision = revision;
    q.BindingCount = edges.size();
    std::copy(edges.begin(), edges.end(), q.Bindings);
    return q;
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

}  // namespace BindingTest

#endif  // EXTRAS_TEST_SUPLANTESTS_RESOURCE_BINDING_FIXTURE_H_
