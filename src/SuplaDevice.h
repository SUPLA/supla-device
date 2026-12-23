// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef SRC_SUPLADEVICE_H_
#define SRC_SUPLADEVICE_H_

#include <supla-common/log.h>
#include <supla-common/proto.h>
#include <supla/action_handler.h>
#include <supla/channels/channel_handle.h>
#include <supla/device/device_mode.h>
#include <supla/local_action.h>
#include <supla/suplet/config.h>
#if SUPLA_SUPLET_ENABLED
#include <supla/suplet/definition_cache.h>
#include <supla/suplet/storage.h>
#endif
#include <supla/uptime.h>

#include "supla/device/security_logger.h"

#define STATUS_UNKNOWN                   -1
#define STATUS_ALREADY_INITIALIZED       1
#define STATUS_MISSING_NETWORK_INTERFACE 2
#define STATUS_UNKNOWN_SERVER_ADDRESS    3
#define STATUS_UNKNOWN_LOCATION_ID       4
#define STATUS_INITIALIZED               5
#define STATUS_SERVER_DISCONNECTED       6
#define STATUS_ITERATE_FAIL              7
#define STATUS_NETWORK_DISCONNECTED      8
#define STATUS_ALL_PROTOCOLS_DISABLED    9

#define STATUS_REGISTER_IN_PROGRESS 10  // Don't change
#define STATUS_REGISTERED_AND_READY 17  // Don't change

#define STATUS_TEMPORARILY_UNAVAILABLE 21
#define STATUS_INVALID_GUID            22
#define STATUS_CHANNEL_LIMIT_EXCEEDED  23
#define STATUS_PROTOCOL_VERSION_ERROR  24
#define STATUS_BAD_CREDENTIALS         25
#define STATUS_LOCATION_CONFLICT       26
#define STATUS_CHANNEL_CONFLICT        27
#define STATUS_DEVICE_IS_DISABLED      28
#define STATUS_LOCATION_IS_DISABLED    29
#define STATUS_DEVICE_LIMIT_EXCEEDED   30
#define STATUS_REGISTRATION_DISABLED   31
#define STATUS_MISSING_CREDENTIALS     32
#define STATUS_INVALID_AUTHKEY         33
#define STATUS_NO_LOCATION_AVAILABLE   34
#define STATUS_UNKNOWN_ERROR           35
#define STATUS_COUNTRY_REJECTED        36

#define STATUS_CONFIG_MODE              40
#define STATUS_SOFTWARE_RESET           41
#define STATUS_SW_DOWNLOAD              50
#define STATUS_SUPLA_PROTOCOL_DISABLED  60
#define STATUS_TEST_WAIT_FOR_CFG_BUTTON 70
#define STATUS_OFFLINE_MODE             80
#define STATUS_NOT_CONFIGURED_MODE      90

typedef void (*_impl_arduino_status)(int status, const char *msg);

#ifdef ARDUINO
class __FlashStringHelper;
#else
#define __FlashStringHelper char
#endif

namespace Supla {
class Clock;
class Mutex;
class Element;
namespace Device {
class SwUpdateObserver;
}

// 10 days
constexpr uint32_t AutomaticOtaCheckInterval = (10ULL * 24 * 60 * 60 * 1000);

enum class SwUpdateMode : uint8_t {
  NotSet,
  PeriodicCheckAndUpdate,
  OnlyCheck,
  CheckAndUpdate,
  RetryCheckAndUpdate,
};

/**
 * @enum InitialMode
 */
enum class InitialMode : uint8_t {
  /** When device starts with factory defaults, it will enable AP and enter
   * config mode (legacy behavior).
   */
  StartInCfgMode = 0,
  /** When device starts with factory defaults, it will enter offline mode
   *  immediately. No AP will be started and no config mode will be entered
   *  automatically.
   */
  StartOffline = 1,
  /** When device starts with factory defaults, it will enable AP and enter
   *  config mode for 1 hour and then if will fall back to offline mode.
   */
  StartWithCfgModeThenOffline = 2,
  /** When device starts with factory defaults, it will enter not configured
   *  mode (default).
   */
  StartInNotConfiguredMode = 3
};

enum class CfgModeState : uint8_t {
  NotSet = 0,
  CfgModeStartedFor1hPending = 1,
  CfgModeStartedPending = 2,
  CfgModeOngoing = 3,
  Done = 4,
};

struct ConfigurationState {
  uint8_t wifiEnabled : 1;
  uint8_t wifiSsidFilled : 1;
  uint8_t wifiPassFilled : 1;
  uint8_t protocolFilled : 1;
  uint8_t protocolNotEmpty : 1;
  uint8_t configNotComplete : 1;
  uint8_t atLeastOneProtoIsEnabled : 1;

  bool isEmpty() const;

  ConfigurationState() {
    wifiEnabled = 0;
    wifiSsidFilled = 0;
    wifiPassFilled = 0;
    protocolFilled = 0;
    protocolNotEmpty = 0;
    configNotComplete = 0;
    atLeastOneProtoIsEnabled = 0;
  }
};

const char *getInitialModeName(const InitialMode mode);

namespace Device {
class SwUpdate;
class ChannelConflictResolver;
class ChannelConflictResolverList;
class SubdevicePairingHandler;
class StatusLed;
class LastStateLogger;
class SecurityLogger;
}  // namespace Device

namespace Protocol {
class SuplaSrpc;
}  // namespace Protocol

namespace Suplet {
class CapabilityRegistry;
class Manager;
class Registry;
class ServerConfigHandler;
enum class ServerConfigResult : uint8_t;
}  // namespace Suplet

}  // namespace Supla

class SuplaDeviceClass : public Supla::ActionHandler,
                         public Supla::LocalAction {
 public:
  SuplaDeviceClass();
  ~SuplaDeviceClass();

  void fillStateData(TDSC_ChannelState *channelState) const;
  void addClock(Supla::Clock *clock);  // DEPRECATED
  Supla::Clock *getClock() const;

  bool begin(const char GUID[SUPLA_GUID_SIZE],
             const char *Server,
             const char *email,
             const char authkey[SUPLA_AUTHKEY_SIZE],
             unsigned char protoVersion = 23);

  bool begin(unsigned char protoVersion = 23);

  // Opt-in before begin(SUPLA_SUPLAN_MIN_PROTO_VERSION). True records intent
  // (idempotent); begin confirms
  // initialization. Late calls/unsupported platforms return false with a log.
  // A complete manual SERVER stack takes precedence and remains caller-owned.
  bool enableSupLan();

  // Use ASCII only in name
  void setName(const char *Name);

  void setGUID(const char GUID[SUPLA_GUID_SIZE]);
  void setAuthKey(const char authkey[SUPLA_AUTHKEY_SIZE]);
  void setEmail(const char *email);
  void setServer(const char *server);
  void setSwVersion(const char *);

  // Do not set the manufacturer ID to anything other than 0. Values other than
  // 0 are reserved for official Supla products only
  void setManufacturerId(int16_t);

  // Do not set the product ID to anything other than 0. Values other than
  // 0 are reserved for official Supla products only
  void setProductId(int16_t);

  void addFlags(int32_t);
  void removeFlags(int32_t);
  bool isSleepingDeviceEnabled() const;

  int generateHostname(char *, int macSize = 6);

  // Timer with 100 Hz frequency (10 ms)
  void onTimer(void);
  // Timer with 2000 Hz frequency (0.5 ms or 1 ms)
  void onFastTimer(void);
  void iterate(void);

  void status(int status,
              const __FlashStringHelper *msg,
              bool alwaysLog = false);
  void setStatusFuncImpl(_impl_arduino_status impl_arduino_status);
  void setServerPort(int value);

  int handleCalcfgFromServer(TSD_DeviceCalCfgRequest *request,
                             TDS_DeviceCalCfgResult *result = nullptr);

  void enterConfigMode();
  void leaveConfigModeWithoutRestart();
  void enterNormalMode();
  // Schedules timeout to restart device. When provided timeout is 0
  // then restart will be done asap.
  void scheduleSoftRestart(int timeout = 0);
  void scheduleProtocolsRestart(int timeout = 0);
  void softRestart();
  // Shared reset/stop preparation; the caller selects the platform action.
  bool prepareForShutdown();
  void saveStateToStorage();
  void extendCfgModeForPublicPage();
  void restartCfgModeTimeout(bool requireRestart);
  void resetToFactorySettings();
  bool resetToFactorySettingsChecked();
  void disableLocalActionsIfNeeded();
  void restoreLocalActionsAfterConfigMode();
  void requestCfgMode();

  int8_t getCurrentStatus() const;
  bool getSelfTestFailed() const;
  int getSelfTestFailureReason() const;
  bool loadDeviceConfig();
  bool prepareLastStateLog();
  char *getLastStateLog();
  void addLastStateLog(const char *);
  void enableLastStateLog();
  void disableLastStateLog();
  void setRsaPublicKeyPtr(const uint8_t *ptr);
  const uint8_t *getRsaPublicKey() const;
  enum Supla::DeviceMode getDeviceMode() const;

  void setActivityTimeout(_supla_int_t newActivityTimeout);
  uint32_t getActivityTimeout();

  void handleAction(int event, int action) override;

  /**
   * Enables automatic software reset of device in case of network/server
   * connection problems longer than timeSec.
   * timeSec is always round down to multiplication of 10 s.
   * timeSec < 60 will disable automatic restart.
   *
   * @param timeSec time in seconds
   */
  void setAutomaticResetOnConnectionProblem(unsigned int timeSec);

  void setLastStateLogger(Supla::Device::LastStateLogger *logger);

  void setSuplaCACert(const char *);
  void setSupla3rdPartyCACert(const char *);
  const char *getSuplaCACert() const;

  Supla::Uptime uptime;

  Supla::Protocol::SuplaSrpc *getSrpcLayer();

  void enableNetwork();
  void disableNetwork();
  bool getStorageInitResult();
  /**
   * Defers permission to enter sleep mode for the given number of
   * milliseconds.
   *
   * A new request never shortens an already active deferral.
   */
  void deferSleep(uint32_t delayMs);
  bool isSleepingAllowed();

  /**
   * Allows device to work in offline mode
   * DEPRECATED: use setInitialMode() instead
   *
   * @param mode
   *      1 - offline mode with empty config, but communication protocols may be
   *          enabled
   *      2 - offline mode only with empty config and communication protocols
   *          disabled
   *      0 - no offline mode
   */
  void allowWorkInOfflineMode(int mode = 1);

  /**
   * Sets the initial mode of the device. This defines the behavior when the
   * device starts up with factory defaults (missing configuration).
   * @See Supla::InitialMode
   *
   * @param mode the initial mode
   */
  void setInitialMode(Supla::InitialMode mode);

  /**
   * Returns the initial mode of the device
   * @See Supla::InitialMode
   *
   * @return the initial mode
   */
  Supla::InitialMode getInitialMode() const {
    return initialMode;
  }

  /**
   * Checks if remote device configuration is enabled
   *
   * @return true if remote device configuration is enabled
   */
  bool isRemoteDeviceConfigEnabled() const;

  /**
   * Sets if "uptime" should be added to channel state (i)
   *
   * @param value true if "uptime" should be added
   */
  void setShowUptimeInChannelState(bool value);

  /**
   * Sets global Supla log level.
   *
   * Messages with priority higher than provided level are filtered out before
   * formatting. Use LOG_INFO, LOG_DEBUG, LOG_VERBOSE, etc.
   *
   * @param level maximum log level to emit
   */
  void setLogLevel(int level);

  /**
   * Returns current global Supla log level.
   *
   * @return current maximum log level emitted
   */
  int getLogLevel();

  /**
   * Enables/disables verbose logging of Supla protocol
   *
   * @param value true to enable verbose logging
   * @warning Enabling verbose logging is insecure. It may expose raw protocol
   * payloads and secrets such as GUIDs, auth keys, and registration data in
   * logs.
   */
  void setProtoVerboseLog(bool value);

  Supla::Mutex *getTimerAccessMutex();

  void setChannelConflictResolver(
      Supla::Device::ChannelConflictResolver *resolver);
  bool addChannelConflictResolver(
      Supla::Device::ChannelConflictResolver *resolver);
  bool removeChannelConflictResolver(
      Supla::Device::ChannelConflictResolver *resolver);
  void setSupletRuntime(Supla::Suplet::Manager *manager,
                        Supla::Suplet::Registry *registry);
  void setSupletCapabilityRegistry(Supla::Suplet::CapabilityRegistry *registry);
  void setSupletServerConfigHandler(
      Supla::Suplet::ServerConfigHandler *handler);
  Supla::Suplet::ServerConfigResult applySupletCommandJson(
      const char *commandJson);
  Supla::Suplet::ServerConfigResult validateSupletCommandJson(
      const char *commandJson) const;
  void setSubdevicePairingHandler(
      Supla::Device::SubdevicePairingHandler *handler);

  /**
   * Sets the byte length of MAC address in hostname and Wi-Fi Soft AP name.
   * Default value is 6. Only values 2 and 6 are accepted by Supla mobile app
   * in Add Device Wizard.
   * MAC appendix will consume 1 + 2*value bytes of hostname (which is 31 chars)
   *
   * @param value byte length of MAC address to be used in hostname.
   */
  void setMacLengthInHostname(int value);

  /**
   * Sets custom hostname prefix to be used in hostname and Wi-Fi Soft AP name.
   * By default device name is used as prefix. If custom prefix is set, it will
   * be used instead.
   * Prefix length is limited to 31 chars minus MAC appendix length (1 +
   * 2*macLengthInHostname)
   * Hostname prefix has to start with "SUPLA" in order to be accepted by Supla
   * mobile app in Add Device Wizard. There are also vendor specific prefixes
   * supported by Supla mobile app, but their usage is only for vendor's use.
   *
   * @param prefix custom hostname prefix
   */
  void setCustomHostnamePrefix(const char *prefix);

  void setStatusLed(Supla::Device::StatusLed *led);

  /**
   * Sets the leave configuration mode after inactivity timeout in minutes.
   * Device will automatically leave configuration mode after specified
   * inactivity timeout (no HTTP GET/POST requests).
   *
   * @param valueMin inactivity timeout in minutes. Use 0 to disable
   */
  void setLeaveCfgModeAfterInactivityMin(int valueMin);
  uint32_t getCfgModeInactivityTimeLeftMs() const;
  void setSwUpdateObserver(Supla::Device::SwUpdateObserver *observer);

  using SwUpdateFactory = Supla::Device::SwUpdate *(*)(
      SuplaDeviceClass *device, const char *url, Supla::SwUpdateMode mode);

  /**
   * Registers a factory for subsequent OTA attempts. Call before begin().
   * The factory returns a new updater owned by the device, or nullptr to
   * decline the attempt. Pass nullptr as the factory to restore the platform
   * default. See supla/device/sw_update.h for the updater contract.
   *
   * The factory is a plain function pointer, so a lambda passed here must not
   * capture anything. Keep any state the updater needs in globals or pass it
   * through the updater's constructor from such state.
   */
  void setSwUpdateFactory(SwUpdateFactory factory);

  /**
   * Checks if leave configuration mode after inactivity is enabled.
   * It requires leaveCfgModeAfterInactivityMin > 0 and
   * initialMode to be set to: StartWithCfgModeThenOffline, StartOffline,
   * StartInNotConfiguredMode
   *
   * @return true if function is enabled
   */
  bool isLeaveCfgModeAfterInactivityEnabled() const;

  /**
   * Checks if automatic firmware update is supported
   *
   * @return true if automatic update is supported
   */
  bool isAutomaticFirmwareUpdateEnabled() const;

  /**
   * Sets automatic firmware update support
   *
   * @param value true to enable, false to disable
   */
  void setAutomaticFirmwareUpdateSupported(bool value);

  /**
   * Triggers "identify" action on status LED
   *
   */
  void identifyStatusLed();

  /**
   * Triggers special status LED flashing sequence based on provided "times"
   *
   * @param times number of times to flash
   */
  void testStepStatusLed(int times);

  /**
   * Adds security log. It requires instance of Supla::Device::SecurityLogger
   * to be added earlier by calling setSecurityLogger
   *
   * @param source source of security log, i.e. IP address. Values < 10 have
   *               special meaning
   * @param log log text (max 52 B)
   */
  void addSecurityLog(uint32_t source, const char *log) const;

  /**
   * Adds security log. It requires instance of Supla::Device::SecurityLogger
   * to be added earlier by calling setSecurityLogger
   *
   * @param source source of security log
   * @param log log text (max 52 B)
   */
  void addSecurityLog(Supla::SecurityLogSource source, const char *log) const;

  /**
   * Sets instance of Supla::Device::SecurityLogger
   *
   * @param logger
   */
  void setSecurityLogger(Supla::Device::SecurityLogger *logger);

  /**
   * Checks if security log is enabled
   *
   * @return true if security log is enabled
   */
  bool isSecurityLogEnabled() const;

 protected:
  /**
   * Performs software update if needed
   *
   */
  void iterateSwUpdate();

  /**
   * Initializes SW update instance
   *
   * @param mode whether to check, install or retry an update
   * @param securityOnly 0 to check for all updates, 1 to check for security
   *                       updates, -1 will use value from device config
   *
   * @return true if SW update instance was initialized
   */
  bool initSwUpdateInstance(Supla::SwUpdateMode mode, int securityOnly = -1);

  void iterateAlwaysElements(uint32_t _millis);
  bool iterateNetworkSetup();
  bool iterateSuplaProtocol(uint32_t _millis);
  void handleLocalActionTriggers();
  void checkIfLeaveCfgModeOrRestartIsNeeded();
  void createSrpcLayerIfNeeded();
  bool loadSupletRuntime();
  bool handleSupletRuntimeRefresh();
  void rewriteStateStorageIfInvalidAfterTopologyChange();
  void setupDeviceMode();

  uint32_t networkIsNotReadyCounter = 0;
  uint32_t deviceRestartTimeoutTimestamp = 0;
  uint32_t protocolRestartTimeoutTimestamp = 0;
  uint32_t waitForIterate = 0;
  uint32_t lastIterateTime = 0;
  uint32_t enterConfigModeTimestamp = 0;
  uint32_t forceRestartTimeMs = 0;
  uint32_t protocolRestartTimeMs = 0;
  uint32_t resetOnConnectionFailTimeoutSec = 0;
  uint32_t lastSwUpdateCheckTimestamp = 0;
  uint32_t sleepDeferStartMs = 0;
  uint32_t sleepDeferDurationMs = 0;

  enum Supla::DeviceMode deviceMode = Supla::DEVICE_MODE_NOT_SET;
  bool triggerResetToFactorySettings : 1;
  bool factoryResetAttempted : 1;
  bool triggerStartLocalWebServer = false;
  bool triggerStopLocalWebServer = false;
  bool triggerCheckSwUpdate = false;
  bool requestNetworkLayerRestart = false;
  bool isNetworkSetupOk = false;
  bool skipNetwork = false;
  bool storageInitResult = false;
  bool showUptimeInChannelState = true;
  bool lastStateLogEnabled = true;
  // used to indicate if begin() method was called - it will be set to
  // true even if initialization procedure failed for some reason
  bool initializationDone = false;
  bool goToConfigModeAsap = false;
  bool publicPageExtendedTimeout = false;
  bool selfTestFailed = false;
  int selfTestFailureReason = 0;

  uint8_t leaveCfgModeAfterInactivityMin = 5;
  uint8_t macLengthInHostname = 6;
  int8_t currentStatus = STATUS_UNKNOWN;
  uint8_t swUpdateAttempts = 0;
  // Mode requested for the current attempt, after retry mapping.
  Supla::SwUpdateMode swUpdateMode = Supla::SwUpdateMode::NotSet;

  Supla::InitialMode initialMode = Supla::InitialMode::StartInNotConfiguredMode;
  Supla::CfgModeState cfgModeState = Supla::CfgModeState::NotSet;
  Supla::ConfigurationState configurationState = {};

  Supla::Protocol::SuplaSrpc *srpcLayer = nullptr;
  Supla::Device::SwUpdate *swUpdate = nullptr;
  SwUpdateFactory swUpdateFactory = nullptr;
  Supla::Device::SwUpdateObserver *swUpdateObserver = nullptr;
  Supla::Device::ChannelConflictResolverList *channelConflictResolvers =
      nullptr;
#if SUPLA_SUPLET_ENABLED
  Supla::Suplet::Manager *supletManager = nullptr;
#endif
  Supla::Element *iterateConnectedPtr = nullptr;
  Supla::Device::LastStateLogger *lastStateLogger = nullptr;
  Supla::Mutex *timerAccessMutex = nullptr;
  Supla::Device::SubdevicePairingHandler *subdevicePairingHandler = nullptr;
  Supla::Device::StatusLed *statusLed = nullptr;
  Supla::Device::SecurityLogger *securityLogger = nullptr;
  const uint8_t *rsaPublicKey = nullptr;
  char *customHostnamePrefix = nullptr;
  _impl_arduino_status impl_arduino_status = nullptr;
};

extern SuplaDeviceClass SuplaDevice;
#endif  // SRC_SUPLADEVICE_H_
