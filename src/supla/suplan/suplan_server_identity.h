// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef SRC_SUPLA_SUPLAN_SUPLAN_SERVER_IDENTITY_H_
#define SRC_SUPLA_SUPLAN_SUPLAN_SERVER_IDENTITY_H_

#ifndef ARDUINO_ARCH_AVR

#include <stdint.h>
#include <supla-common/proto.h>

namespace Supla {
class Config;
class Channel;
namespace Device {

enum class ServerChannelLocation : uint8_t { kLocal, kRemote, kUnresolved };

struct ServerChannelResolution {
  ServerChannelLocation location;
  uint8_t channelNumber;
  Channel *channel;
};

// Accepted SERVER identity and channel IDs, independent of peer sessions.
// ChannelIds are positional in registration order, never ChannelNumbers.
class ServerIdentity {
 public:
  ~ServerIdentity();
  ServerIdentity();
  ServerIdentity(const ServerIdentity &) = delete;
  ServerIdentity &operator=(const ServerIdentity &) = delete;
  void load(Config *config);
  bool loadForLegacy(Config *config);
  bool retryLegacyCleanup();
  bool capable() const;
  bool storageUnsupported() const { return storageEnumerationUnsupported; }
  static const ServerIdentity *current() { return active; }
  bool rotateRoot();
  static bool configuredServerChanged(Config *config);
  static bool configuredService(Config *config, const char *server);
  bool scopeFenced() const { return migrationPending && !identitiesAccepted; }
  bool fullScopeFenced() const { return scopeFenced() && fullMigration; }
  bool configurationReady() const {
    return identityValid && identityDurable && !scopeFenced() &&
        (!identityTransition() || identitiesAccepted);
  }
  bool configurationChannel(uint8_t number, uint32_t *id) const;
  static void factoryReset();
  // Thin local lifecycle hook. Configuration must honor failure before reuse.
  static bool channelChanging(uint8_t channelNumber, bool removing = false);
  bool registrationStarted();
  static TDS_SuplaDeviceChannel_D *registrationChannel_D(int index);
  static TDS_SuplaDeviceChannel_E *registrationChannel_E(int index);
  void registrationSucceeded();
  void disconnected();
  void syncDone();
  TDS_SuplaDeviceIdentitiesResult accept(
      const TSD_SuplaDeviceIdentities &snapshot);

  ServerChannelResolution resolve(uint32_t channelId) const;
  bool reverse(uint8_t channelNumber, uint32_t *channelId) const;
  // Configuration must durably forget an association before reusing its number.
  bool forgetChannel(uint8_t channelNumber);
  bool registrationContextValid() const;
  bool acceptedForRegistration() const {
    return registrationValid && registrationContextValid() &&
        identitiesAccepted && identityDurable;
  }
  bool registrationInvalidated() const;
  bool identityAvailable() const;
  bool identityTransition() const;
  bool serverSyncComplete() const;
  uint32_t rootEpoch() const { return rootValid ? epoch : 0; }
  const uint8_t *rootKey() const { return rootValid ? root : nullptr; }
  int32_t serverDeviceId() const { return identityAvailable() ? deviceId : 0; }
  // Changes whenever any query above, including resolve(), may change.
  uint32_t revision() const;

 private:
  static const int kIdentityPrefix = 6;
  static const int kIdentityMaxSize =
      kIdentityPrefix + 5 * SUPLA_CHANNELMAXCOUNT + 2;
  bool ensureRoot();
  bool checkService(const TSD_SuplaDeviceIdentities *next = nullptr);
  static bool rememberService(Config *config, const char *server,
      const TSD_SuplaDeviceIdentities *next = nullptr);
  bool beginMigration(bool full,
      const TSD_SuplaDeviceIdentities *next = nullptr, int removed = -1,
      bool legacyDowngrade = false);
  bool resumeMigration(bool reload);
  bool clearMigrationFence();
  void notifyMigration();
  static ServerIdentity *active;
  void abandonRegistration();
  bool persist(const char *key, const uint8_t *data, int size);

  bool legacyCleanupPending = false;
  bool storageEnumerationUnsupported : 1;
  Config *config = nullptr;
  uint8_t *registrationNumbers = nullptr;
  uint8_t root[32] = {};
  uint32_t epoch = 0;
  int32_t deviceId = 0;
  uint32_t identityGeneration = 0;
  uint32_t changes = 0;
  uint8_t registrationCount = 0;
  bool rootValid : 1;
  bool identityValid : 1;
  bool rootDurable : 1;
  bool identityDurable : 1;
  bool registrationPrepared : 1;
  bool registrationValid : 1;
  bool transition : 1;
  bool syncComplete : 1;
  bool identitiesAccepted : 1;
  bool contextInvalidated : 1;
  bool migrationPending : 1;
  bool fullMigration : 1;
  bool topologyReady : 1;
};

}  // namespace Device
}  // namespace Supla
#endif  // !ARDUINO_ARCH_AVR

#endif  // SRC_SUPLA_SUPLAN_SUPLAN_SERVER_IDENTITY_H_
