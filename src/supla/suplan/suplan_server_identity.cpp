// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef ARDUINO_ARCH_AVR

#include <supla/suplan/suplan_server_identity.h>

#include <inttypes.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <supla/crypto.h>
#include <supla/suplan/suplan_server_associations.h>
#include <supla/suplan/bootstrap.h>
#include <supla/suplan/suplan_server_migration.h>
#include <supla/suplan/suplan_peer_store.h>
#include <supla/suplan/resource_binding_manager.h>
#include <supla/suplan/remote_resource_manager.h>
#include <supla/element.h>
#include <supla/protocol/protocol_layer.h>
#include <supla/channels/channel_handle.h>
#include <supla/channels/channel.h>
#include <supla/crc16.h>
#include <supla/device/register_device.h>
#include <supla/storage/config.h>
#include <supla/log_wrapper.h>

namespace {
const char kRootKey[] = "sl-root";
const char kIdentityKey[] = "sl-identity";
const char kMigrationKey[] = "sl-migration";
using Supla::Device::ServerMigration;
const int kRootSize = 39;

// Size queries cannot distinguish missing keys from read errors.
struct ServerKeys {
  bool identity = false;
  bool migration = false;
  bool service = false;
  bool damaged = false;

  bool read(Supla::Config *cfg) {
    return cfg->forEachKey("sl-", visit, this) ==
           Supla::ConfigIterationResult::COMPLETED;
  }

  static bool visit(const char *key, Supla::ConfigValueType type, void *ctx) {
    auto keys = static_cast<ServerKeys *>(ctx);
    if (!strcmp(key, kIdentityKey)) {
      keys->identity = true;
    } else if (!strcmp(key, kMigrationKey)) {
      keys->migration = true;
    } else {
      if (!strcmp(key, "sl-service")) keys->service = true;
      return true;
    }
    if (type != Supla::ConfigValueType::BLOB) keys->damaged = true;
    return true;
  }
};

// v1 was already an explicit ChannelNumber/ChannelId record. v2/v3 preserve
// its layout and encode synchronized/pending-transition state respectively.
const uint8_t kIdentityReady = 2;
const uint8_t kIdentityTransition = 3;

void put32(uint8_t *p, uint32_t v) {
  for (int i = 0; i < 4; ++i) {
    p[i] = static_cast<uint8_t>(v >> (8 * i));
  }
}
uint32_t get32(const uint8_t *p) {
  uint32_t v = 0;
  for (int i = 0; i < 4; ++i) {
    v |= static_cast<uint32_t>(p[i]) << (8 * i);
  }
  return v;
}
void seal(uint8_t *data, int size) {
  uint16_t crc = calculateCrc16(data, size - 2);
  data[size - 2] = static_cast<uint8_t>(crc);
  data[size - 1] = static_cast<uint8_t>(crc >> 8);
}
bool valid(const uint8_t *data, int size) {
  return calculateCrc16(data, size - 2) ==
             (data[size - 2] | (static_cast<uint16_t>(data[size - 1]) << 8));
}
// Counts on entry and exit: a callback reading revision() mid-update still
// observes a different value once the update completes.
struct ChangeScope {
  explicit ChangeScope(uint32_t *counter) : counter(counter) { ++*counter; }
  ~ChangeScope() {
    ++*counter;
    Supla::ChannelHandle::observationsChanged();
  }
  uint32_t *counter;
};

bool uniform(const uint8_t *data, int size, uint8_t value) {
  for (int i = 0; i < size; ++i) {
    if (data[i] != value) {
      return false;
    }
  }
  return true;
}
bool validIds(const TSD_SuplaDeviceIdentities &s) {
  if (s.DeviceId <= 0 || s.ChannelCount < 0 ||
      s.ChannelCount > SUPLA_CHANNELMAXCOUNT) {
    return false;
  }
  for (int i = 0; i < s.ChannelCount; ++i) {
    if (s.ChannelId[i] <= 0) {
      return false;
    }
    for (int j = 0; j < i; ++j) {
      if (s.ChannelId[i] == s.ChannelId[j]) {
        return false;
      }
    }
  }
  return true;
}
bool validMigration(const uint8_t *record, int size) {
  if (size < ServerMigration::kPrefix + 2 ||
      size > ServerMigration::kMaxSize || !valid(record, size) ||
      record[0] != 1 || record[1] > 2 || record[2] > 1 ||
      record[3] > SUPLA_CHANNELMAXCOUNT ||
      size != ServerMigration::kPrefix + 6 * record[3] + 2 ||
      get32(record + 4) > INT32_MAX || get32(record + 8) > INT32_MAX ||
      (record[3] && !get32(record + 4))) return false;
  for (int i = 0; i < record[3]; ++i) {
    const auto entry = record + ServerMigration::kPrefix + 6 * i;
    if (entry[0] >= SUPLA_CHANNELMAXCOUNT || entry[5] > 1 ||
        !get32(entry + 1) || get32(entry + 1) > INT32_MAX) return false;
    for (int j = 0; j < i; ++j) {
      const auto prior = record + ServerMigration::kPrefix + 6 * j;
      if (prior[0] == entry[0] || get32(prior + 1) == get32(entry + 1))
        return false;
    }
  }
  return true;
}
// Bounded, transient serialization storage; never a frame-sized stack array.
struct Buffer {
  explicit Buffer(int size) : data(static_cast<uint8_t *>(calloc(size, 1))) {}
  ~Buffer() { free(data); }
  void reset() { free(data); data = nullptr; }
  uint8_t *data;
};
}  // namespace

Supla::Device::ServerIdentity *Supla::Device::ServerIdentity::active = nullptr;

Supla::Device::ServerIdentity::ServerIdentity() {
  rootValid = identityValid = rootDurable = identityDurable = false;
  registrationPrepared = registrationValid = transition = syncComplete = false;
  identitiesAccepted = contextInvalidated = false;
  migrationPending = fullMigration = false;
  legacyCleanupPending = false;
  storageEnumerationUnsupported = false;
  topologyReady = true;
}

Supla::Device::ServerIdentity::~ServerIdentity() {
  abandonRegistration();
  if (active == this) {
    active = nullptr;
    Supla::ChannelHandle::observationsChanged();
  }
  memset(root, 0, sizeof(root));
}

bool Supla::Device::ServerIdentity::channelChanging(uint8_t number,
                                                     bool removing) {
  if (!active) {
    return true;
  }
  const ChangeScope change(&active->changes);
  for (int i = 0; active->registrationPrepared &&
                  i < active->registrationCount; ++i) {
    if (active->registrationNumbers[i] == number) {
      active->contextInvalidated = true;
      active->identitiesAccepted = false;
      break;
    }
  }
  if (active->forgetChannel(number)) {
    return true;
  }
  if (!removing) {
    return false;
  }
  // A destructor cannot retain the removed object. Forget all associations
  // with a durable barrier rather than leave one eligible for number reuse.
  // Persistent configuration changes must preflight forgetChannel() and honor
  // failure; no durable lifecycle change is possible on an unwritable backend.
  active->identityValid = false;
  active->transition = true;
  active->syncComplete = false;
  uint8_t tombstone[kIdentityPrefix + 2] = {kIdentityTransition};
  put32(tombstone + 2, active->deviceId);
  seal(tombstone, sizeof(tombstone));
  return active->persist(kIdentityKey, tombstone, sizeof(tombstone));
}

void Supla::Device::ServerIdentity::factoryReset() {
  if (active) {
    // Config reset already erased records. Drop runtime credentials/context.
    auto owner = active;
    auto cfg = owner->config;
    owner->load(nullptr);
    owner->config = cfg;
    active = owner;
  }
}

bool Supla::Device::ServerIdentity::rotateRoot() {
  const ChangeScope change(&changes);
  if (legacyCleanupPending) return false;
  bool previousValid = rootValid;
  rootValid = false;
  if (!ensureRoot()) {
    rootValid = previousValid;
    return false;
  }
  abandonRegistration();
  syncComplete = false;
  return true;
}

bool Supla::Device::ServerIdentity::capable() const {
#if defined(ESP32) || defined(SUPLA_DEVICE_ESP32) || defined(ESP_PLATFORM) || \
    defined(ARDUINO_ARCH_ESP8266) || defined(ESP8266) || \
    defined(SUPLA_LINUX) || defined(SUPLA_TEST)
  return config != nullptr && !storageUnsupported();
#else
  return false;
#endif
}

void Supla::Device::ServerIdentity::abandonRegistration() {
  const ChangeScope change(&changes);
  free(registrationNumbers);
  registrationNumbers = nullptr;
  registrationValid = registrationPrepared = identitiesAccepted = false;
}

void Supla::Device::ServerIdentity::load(Config *cfg) {
  const ChangeScope change(&changes);
  abandonRegistration();
  active = cfg ? this : nullptr;
  if (config != cfg) legacyCleanupPending = false;
  config = cfg;
  epoch = 0;
  memset(root, 0, sizeof(root));
  for (auto ch = Supla::Channel::Begin(); ch; ch = ch->next()) {
    ch->serverChannelId = 0;
  }
  rootValid = identityValid = registrationValid = registrationPrepared = false;
  rootDurable = identityDurable = false;
  transition = syncComplete = false;
  migrationPending = fullMigration = false;
  storageEnumerationUnsupported = false;
  if (!config) {
    return;
  }
  bool unsupported = false;
  const bool cleaned = SupLanPeerStore::cleanupLegacy(
      config, &legacyCleanupPending, &unsupported);
  storageEnumerationUnsupported = unsupported;
  legacyCleanupPending = !cleaned && !unsupported;
  if (unsupported) return;
  if (legacyCleanupPending) return;
  uint8_t rootRecord[kRootSize] = {};
  if (config->getBlobSize(kRootKey) == kRootSize &&
      config->getBlob(kRootKey, reinterpret_cast<char *>(rootRecord),
                      sizeof(rootRecord)) &&
      rootRecord[0] == 1 && valid(rootRecord, kRootSize)) {
    uint32_t storedEpoch = get32(rootRecord + 1);
    if (storedEpoch != 0 && storedEpoch != UINT32_MAX &&
        !uniform(rootRecord + 5, 32, 0) && !uniform(rootRecord + 5, 32, 0xFF)) {
      memcpy(root, rootRecord + 5, sizeof(root));
      epoch = storedEpoch;
      rootValid = rootDurable = true;
    }
  }
  // Keep SERVER unavailable until the complete stored map is validated.
  ServerKeys keys;
  migrationPending = fullMigration = true;
  if (!keys.read(config)) return;
  migrationPending = fullMigration = keys.identity || keys.migration;
  if (!keys.identity || keys.damaged) return;
  int size = config->getBlobSize(kIdentityKey);
  if (size < kIdentityPrefix + 2 || size > kIdentityMaxSize) {
    return;
  }
  Buffer workspace(kIdentityMaxSize);
  auto record = workspace.data;
  if (!record) {
    return;
  }
  if (!config->getBlob(kIdentityKey, reinterpret_cast<char *>(record), size) ||
      (record[0] != 1 && record[0] != kIdentityReady &&
       record[0] != kIdentityTransition) ||
      !valid(record, size)) {
    return;
  }
  uint8_t count = record[1];
  int32_t storedDeviceId = static_cast<int32_t>(get32(record + 2));
  if (count > SUPLA_CHANNELMAXCOUNT || storedDeviceId <= 0 ||
      size != kIdentityPrefix + 5 * count + 2) {
    return;
  }
  for (int i = 0; i < count; ++i) {
    const uint8_t *entry = record + kIdentityPrefix + 5 * i;
    uint32_t id = get32(entry + 1);
    if (entry[0] >= SUPLA_CHANNELMAXCOUNT || id == 0 || id > INT32_MAX) {
      return;
    }
    for (int j = 0; j < i; ++j) {
      const uint8_t *previous = record + kIdentityPrefix + 5 * j;
      if (entry[0] == previous[0] || id == get32(previous + 1)) {
        return;
      }
    }
  }
  // Validate the whole record before changing any Channel fields.
  for (auto ch = Supla::Channel::Begin(); ch; ch = ch->next()) {
    ch->serverChannelId = 0;
  }
  bool missing = false;
  for (int i = 0; i < count; ++i) {
    const uint8_t *entry = record + kIdentityPrefix + 5 * i;
    auto ch = Supla::Channel::GetByChannelNumber(entry[0]);
    if (ch) {
      ch->serverChannelId = get32(entry + 1);
    } else {
      missing = true;
    }
  }
  deviceId = storedDeviceId;
  identityGeneration = Supla::Channel::identityGeneration();
  identityValid = true;
  migrationPending = fullMigration = keys.migration;
  // Existing Channels remain usable; removed associations need cleanup/sync.
  identityDurable = !missing;
  transition = missing || record[0] == kIdentityTransition || migrationPending;
  workspace.reset();
  if (topologyReady) {
    // At boot the channel directory exists but element configs have not
    // loaded yet. Stage the change without calling live element callbacks.
    topologyReady = false;
    const bool ready = checkService();
    topologyReady = true;
    if (!ready) {
      migrationPending = fullMigration = transition = true;
      return;
    }
    if (migrationPending) resumeMigration(false);
  }
  SUPLA_LOG_INFO(
      "SupLAN SERVER identity loaded: device=%" PRId32
      ", channels=%u, rootEpoch=%" PRIu32,
      deviceId, static_cast<unsigned>(count), rootEpoch());
}

bool Supla::Device::ServerIdentity::loadForLegacy(Config *cfg) {
  load(cfg);
  if (!cfg || storageUnsupported()) return true;

  ServerKeys keys;
  if (legacyCleanupPending || !keys.read(cfg) || keys.damaged ||
      (keys.identity && !identityValid)) {
    migrationPending = fullMigration = transition = true;
    return false;
  }
  const bool hasSupLanState = cfg->getBlobSize(kRootKey) >= 0 ||
      cfg->getBlobSize(SupLanPeerStore::kKey) >= 0;
  if (!keys.identity && !keys.migration &&
      !(hasSupLanState && ServerMigration::hasServerState(cfg))) return true;

  // Element configuration has not been loaded yet.
  migrationPending = keys.migration;
  if (!beginMigration(true, nullptr, -1, true)) return false;

  // Keep the replay record until all references and peer state have been
  // converted and the old map has been durably removed.
  if (keys.identity && (!cfg->eraseKey(kIdentityKey) || !cfg->commit()))
    return false;
  // Conversion and map removal are durable. Either outcome of an interrupted
  // fence removal is safe on the next boot.
  if (!cfg->eraseKey(kMigrationKey) || !cfg->commit()) return false;
  load(cfg);
  SUPLA_LOG_INFO("SupLAN: migrated stored configuration to legacy protocol");
  return true;
}

bool Supla::Device::ServerIdentity::retryLegacyCleanup() {
  const ChangeScope change(&changes);
  if (legacyCleanupPending) load(config);
  return !legacyCleanupPending;
}

bool Supla::Device::ServerIdentity::registrationStarted() {
  const ChangeScope change(&changes);
  abandonRegistration();
  syncComplete = false;
  int count = Supla::RegisterDevice::getChannelCount();
  if (count < 0 || count > SUPLA_CHANNELMAXCOUNT) {
    return false;
  }
  int n = 0;
  for (auto ch = Supla::Channel::Begin(); ch; ch = ch->next(), ++n) {
    int number = ch->getChannelNumber();
    if (n >= count) {
      abandonRegistration();
      return false;
    }
    if (number < 0 || number >= SUPLA_CHANNELMAXCOUNT ||
        Supla::Channel::GetByChannelNumber(number) != ch) {
      return false;
    }
  }
  if (n != count) {
    return false;
  }
  registrationNumbers = static_cast<uint8_t *>(malloc(count ? count : 1));
  if (!registrationNumbers) {
    return false;
  }
  n = 0;
  for (auto ch = Supla::Channel::Begin(); ch; ch = ch->next(), ++n) {
    registrationNumbers[n] = static_cast<uint8_t>(ch->getChannelNumber());
  }
  registrationCount = static_cast<uint8_t>(count);
  contextInvalidated = false;
  registrationPrepared = true;
  active = this;
  return true;
}
TDS_SuplaDeviceChannel_D *
Supla::Device::ServerIdentity::registrationChannel_D(int index) {
  if (!active || !active->registrationContextValid() || index < 0 ||
      index >= active->registrationCount) {
    return nullptr;
  }
  return Supla::RegisterDevice::getChannelByNumberPtr_D(
      active->registrationNumbers[index]);
}
TDS_SuplaDeviceChannel_E *
Supla::Device::ServerIdentity::registrationChannel_E(int index) {
  if (!active || !active->registrationContextValid() || index < 0 ||
      index >= active->registrationCount) {
    return nullptr;
  }
  return Supla::RegisterDevice::getChannelByNumberPtr_E(
      active->registrationNumbers[index]);
}
bool Supla::Device::ServerIdentity::registrationContextValid() const {
  return registrationPrepared && !contextInvalidated;
}
bool Supla::Device::ServerIdentity::registrationInvalidated() const {
  return registrationPrepared && !registrationContextValid();
}
void Supla::Device::ServerIdentity::registrationSucceeded() {
  const ChangeScope change(&changes);
  registrationValid = registrationContextValid();
}
void Supla::Device::ServerIdentity::disconnected() {
  const ChangeScope change(&changes);
  abandonRegistration();
  syncComplete = false;
  // An unfinished identity transition survives an ordinary reconnect.
}
void Supla::Device::ServerIdentity::syncDone() {
  const ChangeScope change(&changes);
  if (registrationValid && registrationContextValid() &&
      identitiesAccepted &&
      identityDurable) {
    if (identityTransition()) {
      Buffer workspace(kIdentityMaxSize);
      auto record = workspace.data;
      int size = config ? config->getBlobSize(kIdentityKey) : -1;
      if (!record || size < kIdentityPrefix + 2 || size > kIdentityMaxSize ||
          !config->getBlob(kIdentityKey,
                           reinterpret_cast<char *>(record), size) ||
          !valid(record, size)) {
        return;
      }
      record[0] = kIdentityReady;
      seal(record, size);
      if (!persist(kIdentityKey, record, size)) {
        return;
      }
      identityDurable = true;
    }
    if (migrationPending && !clearMigrationFence()) return;
    syncComplete = true;
    transition = false;
    identityGeneration = Supla::Channel::identityGeneration();
  }
}
bool Supla::Device::ServerIdentity::clearMigrationFence() {
  // Restage the replay record on failure so later commits cannot release it.
  Buffer fence(ServerMigration::kMaxSize);
  const int size = config->getBlobSize(kMigrationKey);
  if (!fence.data || size < ServerMigration::kPrefix + 2 ||
      size > ServerMigration::kMaxSize ||
      !config->getBlob(kMigrationKey,
          reinterpret_cast<char *>(fence.data), size)) return false;
  if (!config->eraseKey(kMigrationKey) || !config->commit()) {
    config->setBlob(kMigrationKey,
        reinterpret_cast<const char *>(fence.data), size);
    return false;
  }
  migrationPending = fullMigration = false;
  return true;
}

bool Supla::Device::ServerIdentity::identityTransition() const {
  return transition || (identityValid && identityGeneration !=
      Supla::Channel::identityGeneration());
}
bool Supla::Device::ServerIdentity::serverSyncComplete() const {
  return syncComplete && !identityTransition();
}

bool Supla::Device::ServerIdentity::persist(const char *key,
                                            const uint8_t *data, int size) {
  if (!config) {
    return false;
  }
  // Restore staged data on failure so an unrelated later commit cannot install
  // an unacknowledged update behind the still-valid runtime snapshot.
  const int capacity = !strcmp(key, kMigrationKey)
      ? ServerMigration::kMaxSize : kIdentityMaxSize;
  Buffer workspace(capacity);
  auto previous = workspace.data;
  if (!previous) {
    return false;
  }
  int previousSize = config->getBlobSize(key);
  bool saved = previousSize >= 0 && previousSize <= capacity;
  if (saved && !config->getBlob(key, reinterpret_cast<char *>(previous),
                              previousSize)) {
    return false;
  }
  if (config->setBlob(key, reinterpret_cast<const char *>(data), size) &&
      config->commit()) {
    return true;
  }
  // A failed write/commit may damage either record in a shared Config file.
  // Keep valid runtime state, but require confirmed persistence before OK.
  rootDurable = identityDurable = false;
  if (saved) {
    config->setBlob(key, reinterpret_cast<const char *>(previous),
                    previousSize);
  } else if (previousSize < 0) {
    config->eraseKey(key);
  }
  return false;
}

bool Supla::Device::ServerIdentity::ensureRoot() {
  const ChangeScope change(&changes);
  if (legacyCleanupPending || storageUnsupported()) return false;
  if (rootValid && rootDurable) {
    return true;
  }
#ifdef ARDUINO_ARCH_AVR
  return false;
#else
  uint8_t record[kRootSize] = {1};
  uint32_t nextEpoch = epoch;
  if (rootValid) {
    // Repair persistence of the same root; storage failure never rotates it.
    put32(record + 1, epoch);
    memcpy(record + 5, root, sizeof(root));
  } else {
    if (!Supla::Crypto::fillRandom(record + 5, 32)) {
      return false;
    }
    if (uniform(record + 5, 32, 0) || uniform(record + 5, 32, 0xFF) ||
        (epoch && memcmp(record + 5, root, sizeof(root)) == 0)) {
      return false;
    }
    nextEpoch = 0;
    for (int i = 0; i < 8; ++i) {
      if (!Supla::Crypto::fillRandom(record + 1, 4)) {
        return false;
      }
      nextEpoch = get32(record + 1);
      if (nextEpoch != 0 && nextEpoch != UINT32_MAX && nextEpoch != epoch) {
        break;
      }
    }
    if (nextEpoch == 0 || nextEpoch == UINT32_MAX || nextEpoch == epoch) {
      return false;
    }
  }
  seal(record, sizeof(record));
  if (!persist(kRootKey, record, sizeof(record))) {
    return false;
  }
  memcpy(root, record + 5, sizeof(root));
  epoch = nextEpoch;
  rootValid = rootDurable = true;
  return true;
#endif
}

TDS_SuplaDeviceIdentitiesResult Supla::Device::ServerIdentity::accept(
    const TSD_SuplaDeviceIdentities &snapshot) {
  const ChangeScope change(&changes);
  identitiesAccepted = false;
  TDS_SuplaDeviceIdentitiesResult result = {};
  result.Result = SUPLA_SUPLAN_RESULT_INVALID_ARGUMENT;
  result.RootEpoch = rootEpoch();
  if (legacyCleanupPending) {
    result.Result = SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR;
    return result;
  }
  if (!registrationValid || !registrationContextValid() ||
      !validIds(snapshot) || snapshot.ChannelCount != registrationCount) {
    return result;
  }
  // Interpret positions using the captured transmitted ChannelNumber sequence.
  bool identical = identityValid && deviceId == snapshot.DeviceId;
  bool changed = identityValid && (deviceId != snapshot.DeviceId ||
                                   identityTransition());
  for (auto ch = Supla::Channel::Begin(); ch; ch = ch->next()) {
    uint32_t newId = 0;
    for (int i = 0; i < registrationCount; ++i) {
      if (registrationNumbers[i] == ch->getChannelNumber()) {
        newId = static_cast<uint32_t>(snapshot.ChannelId[i]);
        break;
      }
    }
    if (newId != ch->serverChannelId) {
      identical = false;
      if (ch->serverChannelId) {
        changed = true;
      }
    }
  }
  result.Result = SUPLA_SUPLAN_RESULT_PERSISTENCE_ERROR;
  if (!checkService(&snapshot)) {
    if (identityValid && !fullScopeFenced()) {
      migrationPending = fullMigration = transition = true;
      notifyMigration();
    }
    return result;
  }
  if (!ensureRoot()) return result;
  result.RootEpoch = rootEpoch();
  const bool full = fullScopeFenced() ||
      (identityValid ? deviceId != snapshot.DeviceId
                     : ServerMigration::hasServerState(config));
  if (full || changed || migrationPending) {
    if (!beginMigration(full, &snapshot)) return result;
  }
  if (!identical || !identityDurable) {
    Buffer workspace(kIdentityMaxSize);
    auto record = workspace.data;
    if (!record) {
      return result;
    }
    record[0] = (transition || changed) ?
        kIdentityTransition : kIdentityReady;
    record[1] = registrationCount;
    put32(record + 2, snapshot.DeviceId);
    // Canonical persistence order avoids rewrites for reordered registration.
    int outputIndex = 0;
    for (int number = 0; number < SUPLA_CHANNELMAXCOUNT; ++number) {
      for (int i = 0; i < registrationCount; ++i) {
        if (registrationNumbers[i] == number) {
          uint8_t *entry = record + kIdentityPrefix + 5 * outputIndex++;
          entry[0] = static_cast<uint8_t>(number);
          put32(entry + 1, snapshot.ChannelId[i]);
          break;
        }
      }
    }
    int size = kIdentityPrefix + 5 * registrationCount + 2;
    seal(record, size);
    if (!persist(kIdentityKey, record, size)) {
      return result;
    }
    identityDurable = false;
    if (!registrationContextValid()) {
      return result;
    }
    if (identical && identityValid) {
      identityDurable = true;
      identitiesAccepted = true;
      result.Result = SUPLA_SUPLAN_RESULT_OK;
      return result;
    }
    for (auto ch = Supla::Channel::Begin(); ch; ch = ch->next()) {
      ch->serverChannelId = 0;
      for (int i = 0; i < registrationCount; ++i) {
        if (registrationNumbers[i] == ch->getChannelNumber()) {
          ch->serverChannelId = static_cast<uint32_t>(snapshot.ChannelId[i]);
          break;
        }
      }
    }
    deviceId = snapshot.DeviceId;
    identityValid = identityDurable = true;
    // Initial bootstrap has no previous relations to suspend.
    transition = transition || changed;
    if (transition) {
      syncComplete = false;
    }
    identityGeneration = Supla::Channel::identityGeneration();
  }
  identitiesAccepted = true;
  result.Result = SUPLA_SUPLAN_RESULT_OK;
  return result;
}

bool Supla::Device::ServerIdentity::forgetChannel(uint8_t number) {
  const ChangeScope change(&changes);
  auto forgotten = Supla::Channel::GetByChannelNumber(number);
  if (!forgotten || !identityValid) {
    return !migrationPending || beginMigration(false, nullptr, number);
  }
  if (!forgotten->serverChannelId) {
    // Explicit local references also require lifecycle cleanup for a Channel
    // added since registration, before its number can be reused.
    return beginMigration(false, nullptr, number);
  }
  if (!beginMigration(false, nullptr, number)) return false;
  Buffer workspace(kIdentityMaxSize);
  auto record = workspace.data;
  if (!record) {
    return false;
  }
  record[0] = kIdentityTransition;
  put32(record + 2, deviceId);
  int count = 0;
  for (int n = 0; n < SUPLA_CHANNELMAXCOUNT; ++n) {
    auto ch = Supla::Channel::GetByChannelNumber(n);
    if (ch && ch != forgotten && ch->serverChannelId) {
      uint8_t *entry = record + kIdentityPrefix + 5 * count++;
      entry[0] = static_cast<uint8_t>(n);
      put32(entry + 1, ch->serverChannelId);
    }
  }
  record[1] = static_cast<uint8_t>(count);
  int size = kIdentityPrefix + 5 * count + 2;
  seal(record, size);
  if (!persist(kIdentityKey, record, size)) {
    return false;
  }
  forgotten->serverChannelId = 0;
  for (int i = 0; registrationPrepared && i < registrationCount; ++i) {
    if (registrationNumbers[i] == number) {
      contextInvalidated = true;
      break;
    }
  }
  identityDurable = true;
  transition = true;
  identitiesAccepted = false;
  syncComplete = false;
  return true;
}

uint32_t Supla::Device::ServerIdentity::revision() const {
  // identityTransition() also follows Channel identity changes lazily.
  return changes + Supla::Channel::identityGeneration();
}
bool Supla::Device::ServerIdentity::identityAvailable() const {
  return identityValid && (!fullMigration || !scopeFenced());
}
Supla::Device::ServerChannelResolution Supla::Device::ServerIdentity::resolve(
    uint32_t channelId) const {
  if (!channelId || channelId > INT32_MAX ||
      !identityAvailable() || identityTransition()) {
    return {ServerChannelLocation::kUnresolved, 0, nullptr};
  }
  for (auto ch = Supla::Channel::Begin(); ch; ch = ch->next()) {
    if (ch->serverChannelId == channelId) {
      return {ServerChannelLocation::kLocal,
              static_cast<uint8_t>(ch->getChannelNumber()), ch};
    }
  }
  return {ServerChannelLocation::kRemote, 0, nullptr};
}
bool Supla::Device::ServerIdentity::reverse(uint8_t channelNumber,
                                            uint32_t *channelId) const {
  auto ch = Supla::Channel::GetByChannelNumber(channelNumber);
  if (!channelId || !identityAvailable() || identityTransition() ||
      !ch || !ch->serverChannelId) {
    return false;
  }
  *channelId = ch->serverChannelId;
  return true;
}

void Supla::Device::ServerIdentity::notifyMigration() {
  ServerAssociations::scopeChanged(this);
  if (fullScopeFenced()) Supla::ChannelHandle::invalidateServerScope();
  for (auto layer = Supla::Protocol::ProtocolLayer::first(); layer;
       layer = layer->next()) layer->suplanIdentityChanged();
}

bool Supla::Device::ServerIdentity::configuredServerChanged(Config *cfg) {
  if (!cfg) return false;
  // User provisioning can happen before normal boot identity restoration.
  ServerIdentity temporary;
  auto identity = active;
  if (identity && identity->config != cfg) return false;
  if (!identity) {
    ServerKeys keys;
    if (!keys.read(cfg)) return false;
    if (!keys.identity && !keys.migration) return true;
    temporary.topologyReady = false;
    temporary.load(cfg);
    identity = &temporary;
  }
  if (identity->legacyCleanupPending) return false;
  if (!identity->identityValid && !identity->migrationPending) return true;
  if (identity->beginMigration(true)) return true;

  // Keep the old map for recovery. The old service name also survives a
  // failed fence write, so boot can detect the change before restoring peers.
  SUPLA_LOG_WARNING("SupLAN: SERVER migration deferred");
  return false;
}

bool Supla::Device::ServerIdentity::configuredService(
    Config *cfg, const char *server) {
  if (!cfg || !server || strlen(server) >= SUPLA_SERVER_NAME_MAXSIZE)
    return false;
  ServerKeys keys;
  if (!keys.read(cfg)) return true;
  bool scoped = keys.identity || keys.migration;
  for (auto layer = Supla::Protocol::ProtocolLayer::first(); !scoped && layer;
       layer = layer->next()) scoped = supLanRequested(layer->getSdc());
  if (!scoped) return true;  // Legacy devices need no extra persistence.
  // A persistence failure must not reject the user's SRPC configuration.
  rememberService(cfg, server);
  return true;
}

bool Supla::Device::ServerIdentity::rememberService(
    Config *cfg, const char *server, const TSD_SuplaDeviceIdentities *next) {
  char previous[SUPLA_SERVER_NAME_MAXSIZE] = {};
  const bool hadService = cfg->getString("sl-service", previous,
                                        sizeof(previous));
  if (hadService && !strcmp(previous, server)) return true;

  // Only a confirmed missing key permits an upgrade without migration.
  // An unreadable record is handled just like a change of service.
  ServerKeys keys;
  if (!hadService && !keys.read(cfg)) return false;
  if (hadService || keys.service) {
    if (next) {
      if (!active || active->config != cfg ||
          !active->beginMigration(true, next)) return false;
    } else if (!configuredServerChanged(cfg)) {
      return false;
    }
    // A key of the wrong type cannot be overwritten with a string.
    if (!hadService && !cfg->eraseKey("sl-service")) return false;
  }
  if (cfg->setString("sl-service", server) && cfg->commit()) return true;
  if (hadService) cfg->setString("sl-service", previous);
  else cfg->eraseKey("sl-service");
  SUPLA_LOG_WARNING("SupLAN: could not persist the configured server name");
  return false;
}

bool Supla::Device::ServerIdentity::checkService(
    const TSD_SuplaDeviceIdentities *next) {
  if (!config) return false;
  char server[SUPLA_SERVER_NAME_MAXSIZE] = {};
  const bool stored = config->getString("suplaserver", server, sizeof(server));
  if (!stored && config->getStringSize("suplaserver") >= 0) return false;
  if (*server) return rememberService(config, server, next);
  // YAML and application configuration can supply the service without a
  // stored endpoint. An explicitly empty endpoint waits for autodiscovery.
  const auto configured = Supla::RegisterDevice::getServerName();
  if (configured && *configured)
    return rememberService(config, configured, next);
  ServerKeys keys;
  return !stored && keys.read(config) && !keys.service;
}

bool Supla::Device::ServerIdentity::beginMigration(bool full,
    const TSD_SuplaDeviceIdentities *next, int removed, bool legacyDowngrade) {
  const ChangeScope change(&changes);
  if (!config) return false;
  int size = config->getBlobSize(kMigrationKey);
  bool existed = size >= 0;
  bool damaged = false;
  if (migrationPending) {
    ServerKeys keys;
    if (!keys.read(config)) return false;
    damaged = keys.damaged || (keys.identity && !identityValid);
    if (!damaged && keys.migration && !existed) return false;
  }
  const bool oldPending = migrationPending;
  const bool oldFull = fullMigration;
  const bool oldTransition = transition;
  const bool oldSync = syncComplete;
  const bool oldAccepted = identitiesAccepted;
  const auto restoreScopeAfterRefusal = [&] {
    migrationPending = oldPending;
    fullMigration = oldFull;
    transition = oldTransition;
    syncComplete = oldSync;
    identitiesAccepted = oldAccepted;
  };
  migrationPending = true;
  fullMigration = fullMigration || full;
  identitiesAccepted = syncComplete = false;
  transition = true;
  // Full scope loss also invalidates borrowed views if scratch allocation or
  // the very first fence write fails. LOCAL authority remains independent.
  if (full) notifyMigration();
  Buffer workspace(ServerMigration::kMaxSize);
  if (!workspace.data) return false;
  auto fence = workspace.data;
  if (existed && !damaged) {
    if (size <= ServerMigration::kMaxSize && size > 0 &&
        !config->getBlob(kMigrationKey,
            reinterpret_cast<char *>(fence), size)) return false;
    damaged = !validMigration(fence, size) ||
        (fence[1] == 0 && fence[3] && !identityValid);
  }
  if (damaged) {
    // Rebuild only from a fresh snapshot. Drop the identity durably before
    // removing its fence so a reset cannot restore old SERVER associations.
    if (!next) return false;
    SUPLA_LOG_WARNING("SupLAN: rebuilding SERVER identity");
    full = fullMigration = true;
    identityValid = identityDurable = false;
    notifyMigration();
    if (!config->eraseKey(kIdentityKey) || !config->commit() ||
        !config->eraseKey(kMigrationKey)) return false;
    memset(fence, 0, ServerMigration::kMaxSize);
    existed = false;
  }
  if (existed) {
    // Legacy boot verified the map is absent. A completed full conversion
    // only needs to remove its fence after an interrupted cleanup.
    if (legacyDowngrade && !identityValid && fence[1] == 2 && fence[2])
      return true;
    bool oldMapIsCurrent = identityValid &&
        get32(fence + 4) == static_cast<uint32_t>(deviceId);
    for (int i = 0; i < fence[3] && oldMapIsCurrent; ++i) {
      const auto entry = fence + ServerMigration::kPrefix + 6 * i;
      const auto ch = Supla::Channel::GetByChannelNumber(entry[0]);
      oldMapIsCurrent = ch && ch->getServerChannelId() == get32(entry + 1);
    }
    int currentCount = 0;
    for (auto ch = Supla::Channel::Begin(); ch; ch = ch->next())
      if (ch->getServerChannelId()) ++currentCount;
    oldMapIsCurrent = oldMapIsCurrent && currentCount == fence[3];
    bool changesCurrent = next && next->DeviceId != deviceId;
    for (int i = 0; next && i < registrationCount; ++i) {
      const auto ch =
          Supla::Channel::GetByChannelNumber(registrationNumbers[i]);
      if (!ch || ch->getServerChannelId() !=
                     static_cast<uint32_t>(next->ChannelId[i]))
        changesCurrent = true;
    }
    if (fence[1] == 2 &&
        ((!next && full) ||
         (next && (!identityValid || (!oldMapIsCurrent && changesCurrent))))) {
      // A second ownership change after installation needs the CURRENT map,
      // rather than replaying provenance from an earlier completed normalize.
      memset(fence, 0, ServerMigration::kMaxSize);
      existed = false;
    } else if (removed < 0 && (!full || fence[2])) {
      const bool notify = fence[1] != 2 || full || changesCurrent;
      workspace.reset();
      if (notify) notifyMigration();
      return resumeMigration(!legacyDowngrade);
    } else if (full) {
      fence[2] = 1;
    }
  }
  if (!existed) {
    fence[0] = 1;
    fence[2] = full;
    put32(fence + 4, deviceId);
    put32(fence + 8, next ? next->DeviceId : 0);
    for (auto ch = Supla::Channel::Begin(); ch; ch = ch->next()) {
      const int n = ch->getChannelNumber();
      if (n < 255 && n != removed)
        fence[12 + n / 8] |= 1u << (n % 8);
    }
    // Read the persisted OLD map, not incidental current registration order.
    const int oldSize = config->getBlobSize(kIdentityKey);
    if (identityValid || (legacyDowngrade && oldSize >= 0)) {
      Buffer previous(kIdentityMaxSize);
      if (!identityValid || !previous.data ||
          oldSize < kIdentityPrefix + 2 || oldSize > kIdentityMaxSize ||
          !config->getBlob(kIdentityKey,
              reinterpret_cast<char *>(previous.data), oldSize) ||
          !valid(previous.data, oldSize) ||
          oldSize != kIdentityPrefix + 5 * previous.data[1] + 2) {
        if (removed >= 0 && !full) restoreScopeAfterRefusal();
        return false;
      }

      fence[3] = previous.data[1];
      for (int i = 0; i < fence[3]; ++i) {
        auto out = fence + ServerMigration::kPrefix + 6 * i;
        memcpy(out, previous.data + kIdentityPrefix + 5 * i, 5);
        auto ch = Supla::Channel::GetByChannelNumber(out[0]);
        bool survives = ch && ch->getServerChannelId() == get32(out + 1);
        if (!full && next) {
          bool same = false;
          for (int j = 0; j < registrationCount; ++j)
            if (registrationNumbers[j] == out[0] &&
                static_cast<uint32_t>(next->ChannelId[j]) == get32(out + 1))
              same = true;
          survives = survives && same;
        }
        out[5] = survives && out[0] != removed;
      }
    }
    size = ServerMigration::kPrefix + 6 * fence[3] + 2;
  }
  if (removed >= 0) {
    fence[12 + removed / 8] &= ~(1u << (removed % 8));
    for (int i = 0; i < fence[3]; ++i) {
      auto entry = fence + ServerMigration::kPrefix + 6 * i;
      if (entry[0] == removed) entry[5] = 0;
    }
  }
  fence[1] = topologyReady ? 1 : 0;
  seal(fence, size);
  if (!persist(kMigrationKey, fence, size)) {
    if (!full && !existed) {
      // The proposed local removal/renumbering was refused. Nothing migrated.
      restoreScopeAfterRefusal();
    } else {
      notifyMigration();
    }
    return false;
  }
  workspace.reset();
  notifyMigration();
  return topologyReady ? resumeMigration(!legacyDowngrade) : true;
}

bool Supla::Device::ServerIdentity::resumeMigration(bool reload) {
  const ChangeScope change(&changes);
  Buffer workspace(ServerMigration::kMaxSize);
  auto fence = workspace.data;
  const int size = config->getBlobSize(kMigrationKey);
  if (!fence || size < ServerMigration::kPrefix + 2 ||
      size > ServerMigration::kMaxSize ||
      !config->getBlob(kMigrationKey,
            reinterpret_cast<char *>(fence), size) ||
      !validMigration(fence, size)) return false;
  fullMigration = fence[2];
  if (!topologyReady) return true;
  if (fence[1] == 0) {
    // Deferred explicit user intent was recorded before dynamic topology load.
    if (fence[3] && !identityValid) return false;
    memset(fence + 12, 0, 32);
    for (auto ch = Supla::Channel::Begin(); ch; ch = ch->next()) {
      const auto n = ch->getChannelNumber();
      if (n < 255) fence[12 + n / 8] |= 1u << (n % 8);
    }
    for (int i = 0; i < fence[3]; ++i) {
      auto entry = fence + ServerMigration::kPrefix + 6 * i;
      const auto ch = Supla::Channel::GetByChannelNumber(entry[0]);
      entry[5] = ch && ch->getServerChannelId() == get32(entry + 1);
    }
    fence[1] = 1;
    seal(fence, size);
    if (!persist(kMigrationKey, fence, size)) return false;
  }
  if (fence[1] == 1) {
    const ServerMigration migration = {fence};
    if (!migration.migrate(config)) return false;
    if (!fence[2]) {
      for (auto layer = Supla::Protocol::ProtocolLayer::first(); layer;
           layer = layer->next()) {
        const auto resources = layer->remoteResources();
        if (resources && resources->bindings)
          resources->bindings->migrate(this, migration);
      }
    }
    if (!ServerAssociations::reloadSourceRights(this)) return false;
    fence[1] = 2;
    seal(fence, size);
    if (!persist(kMigrationKey, fence, size)) return false;
  }
  if (reload) {
    for (auto element = Supla::Element::begin(); element;
         element = element->next()) element->onServerScopeMigration();
  }
  return true;
}

bool Supla::Device::ServerIdentity::configurationChannel(
    uint8_t number, uint32_t *id) const {
  auto ch = Supla::Channel::GetByChannelNumber(number);
  if (!id || !configurationReady() || !ch || !ch->getServerChannelId())
    return false;
  *id = ch->getServerChannelId();
  return true;
}

#endif  // !ARDUINO_ARCH_AVR
