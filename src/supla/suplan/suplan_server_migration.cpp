// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "suplan_server_migration.h"
#ifndef ARDUINO_ARCH_AVR
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <supla/channels/channel.h>
#include <supla/crc16.h>
#include <supla/crypto.h>
#include <supla/log_wrapper.h>
#include <supla/control/action_trigger.h>
#include <supla/control/hvac_config.h>
#include <supla/control/valve_base.h>
#include <supla/sensor/container.h>
#include <supla/storage/config.h>
#include <supla/suplan/suplan_server_associations.h>
#include <supla/suplan/suplan_peer_store.h>
#include <suplan/suplan_config.h>
#include <suplan/suplan_wire.h>
namespace Supla {
namespace Device {
bool validBindingRecord(const uint8_t *bytes, size_t size) {
  SupLan::PeerContext context;
  if (!bytes || size < 37 || bytes[0] != 2 ||
      size != 37U + 8U * bytes[36] || !SupLan::getUint64(bytes + 28) ||
      !SupLan::decodePeerContext(bytes + 1, &context) ||
      context.authorityType != SupLan::kAuthorityServer) return false;
  for (uint16_t i = 0; i < bytes[36]; ++i) {
    const auto entry = bytes + 37 + 8 * i;
    const auto source = SupLan::getUint32(entry);
    const auto target = SupLan::getUint32(entry + 4);
    if (!source || source > INT32_MAX || !target || target > INT32_MAX ||
        (i && memcmp(entry - 8, entry, 8) >= 0)) return false;
  }
  return true;
}
namespace {
uint32_t word(const uint8_t *p) {
  return p[0] | (static_cast<uint32_t>(p[1]) << 8) |
      (static_cast<uint32_t>(p[2]) << 16) |
      (static_cast<uint32_t>(p[3]) << 24);
}
bool save(Config *cfg, const char *key, const void *data, int size) {
  // The fence remains durable on a failed/partial feature write. A later
  // commit may install this sanitized value, which is safe and replayable.
  return cfg->setBlob(key, static_cast<const char *>(data), size) &&
      cfg->commit();
}
// Short-lived feature-key snapshot: four families x 255 slots.
// Callbacks only inspect metadata; Config reads/writes happen after iteration.
struct Inventory {
  uint8_t present[4][32] = {};
  uint8_t wrongType[4][32] = {};
  bool has(int family, int slot) const {
    return present[family][slot / 8] & (1u << (slot % 8));
  }
  // Replace only malformed records, never a record we failed to read.
  // Persist defaults so a live element also reloads the sanitized value.
  bool read(Config *cfg, const char *key, int family, int slot,
            void *data, int size, int legacySize = -1) const {
    if (wrongType[family][slot / 8] & (1u << (slot % 8))) {
      if (!cfg->eraseKey(key)) return false;
    } else {
      const int length = cfg->getBlobSize(key);
      if (length < 0) return false;
      if (length == size || length == legacySize)
        return cfg->getBlob(key, static_cast<char *>(data), length);
    }
    SUPLA_LOG_WARNING("SupLAN: resetting damaged configuration %s", key);
    return save(cfg, key, data, size);
  }
  static bool visit(const char *key, ConfigValueType type, void *context) {
    auto self = static_cast<Inventory *>(context);
    const char *number = key;
    if (*number < '0' || *number > '9') return true;
    const auto slot = strtol(number, nullptr, 10);
    if (slot < 0 || slot >= 255) return true;
    char expected[SUPLA_CONFIG_MAX_KEY_SIZE];
    for (int family = 0; family < 4; ++family) {
      // Four fixed formats only; no untrusted formatting input.
      switch (family) {
        case 0: snprintf(expected, sizeof(expected), "%d_hvac_cfg2",
                         static_cast<int>(slot)); break;
        case 1: snprintf(expected, sizeof(expected), "%d_cnt_cfg2",
                         static_cast<int>(slot)); break;
        case 2: snprintf(expected, sizeof(expected), "%d_valve_cfg2",
                         static_cast<int>(slot)); break;
        default: snprintf(expected, sizeof(expected), "%d_at_tmp",
                          static_cast<int>(slot)); break;
      }
      if (strcmp(key, expected)) continue;
      // A known name with another type is damaged storage, not absent state.
      if (type == ConfigValueType::UNKNOWN) return false;
      if (type != ConfigValueType::BLOB)
        self->wrongType[family][slot / 8] |= 1u << (slot % 8);
      self->present[family][slot / 8] |= 1u << (slot % 8);
      break;
    }
    return true;
  }
  bool load(Config *cfg) {
    return cfg && cfg->forEachKey("", visit, this) ==
        ConfigIterationResult::COMPLETED;
  }
};
}  // namespace
bool ServerMigration::hasServerState(Config *cfg) {
  Inventory keys;
  if (!keys.load(cfg)) return true;  // Unknown inventory must fail closed.
  char key[SUPLA_CONFIG_MAX_KEY_SIZE];
  for (int n = 0; n < 255; ++n) {
    snprintf(key, sizeof(key), "%d_hvac_cfg2", n);
    int size = keys.has(0, n) ? cfg->getBlobSize(key) : -1;
    if (keys.has(0, n) && size < 0) return true;
    if (size >= 0) {
      Control::HvacStoredConfigV2 record;
      if ((size != sizeof(record) &&
           size != offsetof(Control::HvacStoredConfigV2, serverNone)) ||
          !cfg->getBlob(key, reinterpret_cast<char *>(&record), size) ||
          record.referenceNamespace !=
              Control::HvacReferenceNamespace::LOCAL_CHANNEL_NUMBER ||
          record.serverNone.rootEpoch) return true;
    }
    snprintf(key, sizeof(key), "%d_cnt_cfg2", n);
    size = keys.has(1, n) ? cfg->getBlobSize(key) : -1;
    if (keys.has(1, n) && size < 0) return true;
    if (size >= 0) {
      Sensor::ContainerStoredConfigV2 record;
      if (size != sizeof(record) ||
          !cfg->getBlob(key, reinterpret_cast<char *>(&record), size))
        return true;
      for (const auto &slot : record.config.sensorData)
        if (slot.source.kind ==
            static_cast<uint8_t>(ChannelReferenceKind::SERVER_CHANNEL))
          return true;
    }
    snprintf(key, sizeof(key), "%d_valve_cfg2", n);
    size = keys.has(2, n) ? cfg->getBlobSize(key) : -1;
    if (keys.has(2, n) && size < 0) return true;
    if (size >= 0) {
      Control::ValveStoredConfigV2 record;
      if (size != sizeof(record) ||
          !cfg->getBlob(key, reinterpret_cast<char *>(&record), size))
        return true;
      for (const auto &slot : record.config.sensorData)
        if (slot.kind ==
            static_cast<uint8_t>(ChannelReferenceKind::SERVER_CHANNEL))
          return true;
    }
    snprintf(key, sizeof(key), "%d_at_tmp", n);
    size = keys.has(3, n) ? cfg->getBlobSize(key) : -1;
    if (keys.has(3, n) && size < 0) return true;
    if (size >= 0) {
      Control::ActionTriggerStoredConfig record;
      if (size != sizeof(record) ||
          !cfg->getBlob(key, reinterpret_cast<char *>(&record), size) ||
          !record.valid() || record.sensor.reference().kind ==
              ChannelReferenceKind::SERVER_CHANNEL) return true;
    }
  }
  SupLanPeerStore store(cfg);
  // Inspection never repairs storage; unknown/corrupt data remains fenced.
  return !store.load(0, false) || store.hasServerState();
}
ChannelReference ServerMigration::translate(ChannelReference ref) const {
  if (!ref.valid()) return {};
  if (ref.kind == ChannelReferenceKind::NONE) return ref;
  if (ref.kind == ChannelReferenceKind::LOCAL_CHANNEL_NUMBER) {
    const bool survives = ref.id < 255 &&
        (record[12 + ref.id / 8] & (1u << (ref.id % 8))) &&
        Channel::GetByChannelNumber(ref.id);
    return survives ? ref : ChannelReference();
  }
  for (int i = 0; i < record[3]; ++i) {
    const auto entry = record + kPrefix + 6 * i;
    if (word(entry + 1) != ref.id) continue;
    if (record[2]) {
      return entry[5] && Channel::GetByChannelNumber(entry[0])
          ? ChannelReference::local(entry[0]) : ChannelReference();
    }
    // Selective map/lifecycle change clears only the affected old own ID.
    return entry[5] ? ref : ChannelReference();
  }
  return record[2] ? ChannelReference() : ref;
}
bool ServerMigration::migrate(Config *cfg) const {
  Inventory keys;
  if (!keys.load(cfg)) return false;
  char key[SUPLA_CONFIG_MAX_KEY_SIZE];
  for (int number = 0; number < 255; ++number) {
    if (keys.has(0, number)) {
      snprintf(key, sizeof(key), "%d_hvac_cfg2", number);
      Control::HvacStoredConfigV2 stored;
      if (!keys.read(cfg, key, 0, number, &stored, sizeof(stored),
                     offsetof(Control::HvacStoredConfigV2, serverNone)))
        return false;
      Control::HvacConfiguration decoded;
      auto next = stored;
      if (!Control::restoreHvacConfig(stored, &decoded)) {
        // An unknown reference namespace cannot be interpreted safely.
        next = {};
        if (stored.version == 2) {
          next.function = stored.function;
          next.scalars = stored.scalars;
        }
      } else {
        for (int i = 0; i < 6; ++i) {
          auto ref = translate(decoded.reference(stored.references[i]));
          next.references[i] = {};
          if (record[2] || stored.referenceNamespace ==
                  Control::HvacReferenceNamespace::LOCAL_CHANNEL_NUMBER) {
            if (ref.kind == ChannelReferenceKind::LOCAL_CHANNEL_NUMBER)
              next.references[i].local = {
                  static_cast<uint8_t>(ref.id), 1, {0, 0}};
          } else {
            next.references[i].channelId = ref.id;
          }
        }
        if (record[2]) {
          next.referenceNamespace =
              Control::HvacReferenceNamespace::LOCAL_CHANNEL_NUMBER;
          next.serverNone = {};
        }
      }
      if (memcmp(&stored, &next, sizeof(next)) &&
          !save(cfg, key, &next, sizeof(next))) return false;
    }
    if (keys.has(1, number)) {
      snprintf(key, sizeof(key), "%d_cnt_cfg2", number);
      Sensor::ContainerStoredConfigV2 stored;
      if (!keys.read(cfg, key, 1, number, &stored, sizeof(stored)))
        return false;
      auto next = stored;
      for (auto &slot : next.config.sensorData) {
        slot.source.assign(translate(slot.source.reference()));
        if (slot.fillLevel > 100) slot = {};
      }
      if (next.version != 2 || !next.config.valid()) next = {};
      if (memcmp(&stored, &next, sizeof(next)) &&
          !save(cfg, key, &next, sizeof(next))) return false;
    }
    if (keys.has(2, number)) {
      snprintf(key, sizeof(key), "%d_valve_cfg2", number);
      Control::ValveStoredConfigV2 stored;
      if (!keys.read(cfg, key, 2, number, &stored, sizeof(stored)))
        return false;
      auto next = stored;
      for (auto &slot : next.config.sensorData)
        slot.assign(translate(slot.reference()));
      if (next.version != 2 || !next.config.valid()) next = {};
      if (memcmp(&stored, &next, sizeof(next)) &&
          !save(cfg, key, &next, sizeof(next))) return false;
    }
    if (keys.has(3, number)) {
      snprintf(key, sizeof(key), "%d_at_tmp", number);
      Control::ActionTriggerStoredConfig stored;
      if (!keys.read(cfg, key, 3, number, &stored, sizeof(stored)))
        return false;
      auto next = stored;
      next.sensor.assign(translate(stored.sensor.reference()));
      if (!next.valid()) next = {};
      if (memcmp(&stored, &next, sizeof(next)) &&
          !save(cfg, key, &next, sizeof(next))) return false;
    }
  }
  SupLanPeerStore store(cfg);
  return store.load() && store.migrate(*this);
}
}  // namespace Device
}  // namespace Supla
#endif
