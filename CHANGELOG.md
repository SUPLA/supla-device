# CHANGELOG.md

# 26.12 (SupLAN, MQTT lighting and platform improvements)

### Breaking changes

- Custom configuration backends must implement `bool Config::commit()` and return whether the write succeeded. State-storage backends still use `void Storage::commit()`.
- Custom `MqttChannelHandler` implementations must update their callbacks to accept the selected `Channel`. Firmware that builds channels directly with `Channel::setType()` may also need to register the corresponding MQTT handler explicitly. See [MQTT handler registration](extras/docs/mqtt/README.md#linking-channel-handlers-in-custom-firmware).
- Existing HVAC, valve and container settings migrate to a new storage format on startup, including with SupLAN disabled. Older firmware may require those settings to be restored after a downgrade.
- Exclude the SDK Modbus components from Arduino AVR builds.

### SupLAN & SUPLA protocol

SupLAN is experimental in this release. Its wire format is still subject to change, so interoperability with future releases is not guaranteed.

- Add opt-in SupLAN support for direct device-to-device reads, control and action triggers over the local network. Once provisioned, devices can communicate while disconnected from SUPLA Server.
- Add read-only Server Stream for remote channels reachable through SUPLA Server, including sources on other networks. Add SDK examples for reading remote thermometers and controlling remote relays. See [Reading remote channels](docs/howto/remote-channels.md).
- Support SUPLA protocol 30 for SupLAN and Server Stream. Both use TLS registration and server-managed access grants. `SuplaDevice.begin()` still defaults to protocol 23.
- Allow supported HVAC, valve, container and ActionTrigger configurations to reference remote channels. Preserve remote assignments when editing other settings in the local web interface.
- Add relay and ActionTrigger parameter actions and preserve the numeric IDs of the renamed program and manual mode actions.

### MQTT & Home Assistant

- Select dimmer, RGB and tunable-white controls from the active channel function. Publish white-temperature commands and state, with configurable Kelvin conversion for Home Assistant.
- Refresh lighting subscriptions when the channel function changes. Clear obsolete retained state and discovery entries after function changes and reconnects.
- Escape device names, units and topic strings in Home Assistant Discovery payloads. Route MQTT operations through channel handlers and use the selected channel for state and Discovery IDs on elements with two channels. See [MQTT topics](docs/mqtt/topics.md).
- Publish impulse-counter values and Home Assistant Discovery configurations, including custom units and expiry for sleeping channels.

### Devices, Storage & Networking

- Add persistent runtime settings and local web configuration for impulse counters. Route web resets through channel actions and preserve the owning MultiDS handler when resolving channel conflicts.
- Publish significant electricity-meter power changes after a configurable minimum interval. Keep the regular refresh limit and evaluate local conditions using each new measurement.
- Emit ActionTrigger lock events after the effective state settles and dispatch weekly schedule actions when the schedule flag changes.
- Keep unavailable flood sensors from triggering valve decisions and rearm change detection when they recover.
- Check factory reset writes and retry once on failure. Preserve device credentials and prevent pre-reset state from being saved while awaiting restart.
- Use cooperative DNS, TCP and TLS connection setup for SRPC on supported ESP and Linux targets. Keep the device loop responsive during connection attempts and start reconnect backoff after a failed attempt.
- Support custom firmware updater factories and preserve pending subdevice pairing results across reconnects.

### ESP-IDF

- Add the [`supla-idf` firmware toolkit](extras/tools/supla-idf/README.md) for manifest-driven builds, checksummed release packages, OTA metadata, SPDX SBOMs and factory flash preparation.
- Require CSRF validation on login and setup requests. Normalize device names used in HTTPS certificate common names and reject mismatches when validating embedded certificates.
- Report unknown products as up to date during ESP-IDF OTA checks.

### Linux / sd4linux

- Add `HvacRemote` for remote thermostat feedback, mode and setpoint synchronization, and output-state reporting. Support parser-driven channel availability overrides.
- Add SupLAN configuration and runtime diagnostics. Preserve the previous YAML configuration if serialization or a write fails, and fix command execution builds on macOS.

# 26.11 (2026-11-18 weekly schedules, ActionTrigger and platform improvements)

### Breaking changes
- Linux MQTT sources and outputs require an explicit `mqtt.use_ssl` boolean. TLS connections also require `mqtt.verify_ca`. Port `8883` no longer enables TLS by itself. See [Linux MQTT broker configuration](extras/examples/linux/README.md#mqtt-broker-connection).
- Remove explicit references to the old `extras/esp-idf/esp-modbus` component directory in ESP-IDF projects. The `supla-modbus` adapter now resolves `espressif/esp-modbus` through Component Manager. See [ESP-IDF dependency migration](docs/quickstart/esp-idf.md#upgrading-to-2611).

### Generic
- Track unsent channel configuration changes by type and retain them until acknowledgement. Reset retries for new edits, preserve the requested type in SRPC replies, and bound automatic corrections of rejected weekly schedules.
- Allow `Notification::RegisterNotification()` after startup. Each successful registration submits the configurations present before the device sends its channel list. `Send()` and `SendF()` return `false` for configurations still waiting for submission.
- Flush pending settings on software restart and Linux shutdown, report save failures, and retry failed delayed configuration writes.
- Add fixed state-storage factories for simple, byte wear-levelled and sector wear-levelled storage. Rewrite the requested data if `Storage::updateStorage()` gets a short read.
- Manage custom SRPC CA certificates across reconnects and configuration changes, and encode special characters in autodiscovery email addresses.
- Streamline startup, networking and SRPC diagnostics with scoped indentation, compact packet summaries and verbose logging for packet and certificate details. Preserve redaction of sensitive data.

### Weekly schedules, Relay & HVAC
- Add native weekly schedules for supported `Relay` and `ActionTrigger` channels. Enable them with `setWeeklyScheduleAvailable()`, including for `RelayRollerShutterPair` in relay mode. Use protocol 29 for the new relay and button modes.
- Support custom default schedules and externally provided schedule controllers for `HvacBase`, `Relay` and `ActionTrigger`. Release cached schedules when idle and retain existing schedules when a storage write fails.
- Add relay start, timed and persistent forced modes, with automatic mode support for relay implementations that opt in. Apply function-specific rules for impulse and staircase relays, including forced-off locking for impulse functions.
- Preserve relay manual overrides and countdown deadlines across equivalent weekly schedule edits. Report short impulse activations immediately and use the commanded countdown target when output readback is delayed.
- Reset HVAC schedule defaults when the channel function changes and add hooks for validating, importing and persisting remote HVAC settings.

### ActionTrigger, Button & Roller Shutter
- Add local `LOCK`, `UNLOCK` and `TOGGLE_LOCK` actions and an option to allow local unlock. While locked, buttons preserve the allowed configuration and lock actions and discard gestures interrupted by a lock change.
- Add protocol 29 temporary unlock for `ActionTrigger`. Start it by a command or a configured binary sensor edge, optionally use a weekly program's duration, and report remaining time and sender information. Button modes are enabled for an attached `Button` and can be enabled explicitly for a standalone `ActionTrigger`.
- Reject duplicate `Button` attachments to different `ActionTrigger` instances. Receive ActionTrigger configuration through the server's runtime configuration update mechanism.
- Keep a restored unknown `RollerShutter` position uncalibrated without requesting calibration. Validate roller shutter and facade blind configuration sizes and apply directional end margins after reaching the position and tilt endpoints.

### Sensors, Lighting & Modbus
- Wait for a stable filtered `Binary` input before emitting startup turn actions. Clear stale pending `ThermHygroMeter` configuration after applying server corrections.
- Reject cyclic `BlinkingLed` state-copy targets and persist `LightingPwmBase`'s legacy state migration marker.
- Validate Fronius and Afore response records and numeric ranges, preserve empty SolarEdge CSV fields, and bound copied inverter credentials.
- Validate stored and remote `ModbusConfigurator` settings, handle unsupported stop bits, and keep TCP and UDP unavailable. Fix Modbus input-register dispatch and energy-meter response addressing.

### MQTT, Networking & Web UI
- Publish MQTT discovery and state and subscribe to commands for valid channel numbers even when numbering has gaps. Accept channel numbers from 100 up to the SDK limit in discovery object IDs.
- Reject invalid or oversized MQTT topics and payloads, including fragmented ESP-MQTT input.
- Unify Wi-Fi and Ethernet link, IP and startup handling on Arduino ESP and ESP-IDF. Preserve link state on IP loss and improve recovery and diagnostics. Abort ESP32 TCP sockets before client cleanup on Arduino and ESP-IDF.
- Validate web request `Host` headers on Arduino ESP8266 and ESP-IDF, and link the local configuration logo to the home page. Use consistent formatting for HVAC temperature form fields, including auxiliary setpoints.

### Arduino IDE & PlatformIO
- Add `EspMqtt` support for Arduino ESP32 core 3.x and `ArduinoMqtt` for ESP8266. On ESP8266, MQTT runs without SRPC, uses QoS 0 or 1, and requires a broker CA for certificate verification. Store Home Assistant discovery templates in flash on ESP8266.
- Fix the lifetime of ESP8266 BearSSL CA stores during reconnects and security-mode changes.
- Fix `Clock` and `LocalAction` compatibility with Arduino AVR.

### ESP-IDF
- Update managed dependencies to ESP-MQTT `1.1.0` and cJSON `1.7.19~2`. `supla-modbus` declares the UART dependency and pulls managed ESP-Modbus `2.1.4` when selected.
- Throttle failed web password checks per client address and invalidate sessions after logout or a password change. Tighten CSRF and session cookie validation, improve HTTPS redirects and prevent redirect caching.
- Bound SSID copies by the ESP-IDF destination field size and use the fixed sector wear-levelling backend for state storage.
- Limit `OcrIc` response size and time and reject incomplete responses.

### Linux / sd4linux
- Add explicit phase support and optional measurement-based offline status for `ElectricityMeterParsed`. Add `RgbCctRemote` for logical lighting commands and feedback over the existing Linux transports.
- Enable relay and `ActionTriggerParsed` weekly schedules with `weekly_schedule: true` and support default channel functions in YAML. Add debug socket commands for inspecting channel values and reading or writing weekly schedules.
- Add parsed rotation actions and `related_channel` references for `ActionTriggerParsed`. Support configurable temporary unlock duration and binary sensor edge triggers, and add `ButtonParsed` inputs that can control relays or roller shutters.
- Enable command-driven movement in `CmdRollerShutter` when the complete set of output commands is configured.
- Add native PWM layouts, throttled duty-cycle output and local button attachment for `RgbCctParsed`. Add optional shutter and facade-blind state output to `CmdRollerShutter`.
- Add independent MQTT JSON documents with `document-id:/json-pointer` mappings and optional per-topic expiry. Keep incomplete meter data unavailable and handle expiry across millisecond counter rollover.
- Improve MQTT topic cache synchronization and fix TLS hostname handling. Stop logging credentials and write binary configuration files with owner-only access.
- Reject oversized or failed `File` reads and invalid `Simple` parser fields. Report `ContainerParsed` values as unavailable during source errors. Restrict `HttpSource` redirects to five HTTP(S) hops and disable redirects when custom headers are present.
- Build the Linux example with C++17 and handle shutdown signals from worker threads.

### Experimental
- Limit nesting in skipped JSON values in Suplet definitions, instance configuration and server commands.

# 26.09.02 (2026-09-23 input handling, channel configuration and platform improvements)

### Generic
- Preserve local channel configuration changes until the server acknowledges them.
- Add normal/low battery state reporting for channels and parsed Linux sensors.
- Add `IoGroup` to drive multiple physical GPIO/PWM outputs from one logical pin, including per-output polarity and interrupt mapping.
- Add version 29 weekly schedule handling and improve protocol registration, device synchronization and SRPC error reporting.
- Fix state-storage backup invalidation and roll back partially parsed key-value data after a failed load.

### Buttons, Roller Shutters & Lighting
- Improve bistable button and ActionTrigger handling for roller shutters, including directional press/release actions, click sequences and paired inputs.
- Fix roller shutter control through bistable buttons when ActionTrigger is enabled.
- Add persistent manual suspension for lighting PWM channels and reject control commands while suspended.
- Fix relay countdown startup when the millisecond counter is zero and refresh MQTT discovery after relay/roller-shutter mode changes.

### Channels & Sensors
- Validate channel numbers, electricity-meter type masks, HVAC channel assignments and temperature-control types before use.
- Fix MultiDS online state for invalid readings and add a configurable sensor refresh interval.
- Improve AC detection reliability, sensor input validation and recovery from disconnected or missing sensors.
- Add ESP-IDF drivers for PCF85063A clocks and SSD1306 displays, including 32-pixel-high displays and a percent character.

### MQTT, Networking & Web UI
- Add per-channel MQTT availability reporting and fix HVAC toggle handling for percentage-based heating devices.
- Add custom local pages to the ESP-IDF web server.
- Reduce web UI RAM use by serving static assets from program memory; improve Wi-Fi scan handling and HTML buffer validation.
- Improve ESP-IDF OTA error reporting and retries, and fix Arduino ESP Wi-Fi client lifetime when switching TLS modes.

### ESP-IDF & Arduino
- Update the stable ESP-IDF build environment to 6.0.2.
- Reduce SRPC buffer and packet-logging memory use on ESP targets, and move CA certificates out of the `SuplaDevice` header.
- Fix Arduino source filename collisions and add ESP RGB+CCT and relay/roller-shutter examples.

### Linux / sd4linux
- Validate YAML channel, icon, QoS, TLS and command settings, and support configurable SUPLA protocol version and custom HVAC/relay state mapping.
- Preserve arbitrary `CustomChannel` type values and fix YAML configuration object ownership.
- Add RGB+CCT state configuration and battery state reporting for parsed channels; secure state files and avoid logging parser source contents.

### Experimental
- Rework Suplet CALCFG transfers and add optional staged instance artifacts with atomic activation. Suplets remain disabled by default and are not production-ready.

# 26.08 (2026-08-14 security, configuration and platform improvements)

### Breaking changes
- Remove the ESP8266 RTOS SDK target. ESP8266 support through Arduino and PlatformIO remains available.
- Remove the `Supla::Io::Base` singleton mode. Custom I/O backends must now be passed explicitly, for example through `IoPin` definitions.
- Remove `SuplaDevice.setPermanentWebInterface()`. Start the local web interface explicitly from device code.
- Change the default `ModbusConfigurator` mode from RTU slave to disabled.

### Generic
- Update the SUPLA protocol from version 28 to 29, including device-sync and new device configuration definitions.
- Add `RelayRollerShutterPair` for devices that can operate as one roller shutter or two relay channels, including runtime and local web interface function switching and configurable relay defaults.
- Add `InputActivation` and `ThermalProtection` device configuration support.
- Add countdown-timer remaining-time conditions for local actions.
- Add automatic timeout handling to `VirtualBinary`, with an option to disable it.
- Add configurable static IP settings for ESP32 Ethernet and Ethernet SPI interfaces.
- Add OTA progress observers and Wi-Fi disconnect status reporting.
- Add a shared input-noise guard for Wi-Fi transitions and improve AC/DC input filtering during reconnects.
- Add an Arduino Mega W5500 example.

### Roller Shutter
- Improve roller shutter and facade blind handling when changing functions or configuration, including runtime GPIO cleanup and safer direction switching.
- Validate facade blind tilt angles, clear obsolete tilt configuration when changing to a non-tilt function and preserve the not-calibrated state when the position becomes unknown.
- Fix invalid relay state restoration, channel configuration routing and potential division-by-zero errors in roller shutter modes.

### Relay, HVAC & Binary channels
- Fix relay impulse-state restoration, HVAC protection priority/auxiliary limits and HVAC change handlers.
- Fix missing turn events for server-inverted Binary channels and add optional startup synchronization for those events.
- Add the `AlarmMuted` BinarySensor configuration field and fix invalid `BinaryParsed` state sequences.

### Sensors & Integrations
- Improve MultiDS / DS18B20 support by separating internal array indexes from `SubDeviceId`, adding an ESP-IDF backend and pairing/conflict observers.
- Add SHT10 library support with an example and validate the configured Fronius device type.
- Add SolarEdge support to `sd4linux` and certificate verification for SolarEdge and AQI.ECO connections.

### MQTT, Networking & Web UI
- Add MQTT broker certificate verification on ESP-IDF and Linux, with custom CA or system-bundle support, detailed TLS/connection errors and a legacy-compatible verification opt-out.
- Remove unused MQTT discovery and state topics after channel function or function-list changes.
- Fix Home Assistant device classes, balanced active/reactive energy discovery, MQTT initialization-order handling and an MQTT out-of-bounds write.
- Improve local Wi-Fi configuration with cyclic scanning, network selection, RSSI/signal quality and warning/error reporting.
- Add local web interface support for roller shutter/relay function settings, timer turn-on time, privacy mode and safer configuration form handling.

### Security, Storage & Reliability
- Redact credentials and other sensitive data from logs and improve HTTPS/OTA certificate handling, including protection against unintended HTTP fallback.
- Add CSRF protection to configuration forms and `SameSite=Lax` cookies on ESP-IDF; login/setup pages remain exempt by default for mobile-app compatibility.
- Add additional storage metadata, CRC and bounds validation, and fix state-storage writes beyond the configured partition.
- Fix buffer-boundary, memory-leak and use-after-free issues across OCR, MQTT, OTA, SRPC and related components.
- Improve SRPC handling of write failures, reconnect backoff and recovery after protocol version errors.
- Fix configuration-mode/offline-mode transitions and restore local actions correctly after startup.
- Document Arduino storage limitations and make the insecure `ButtonUpdate` path an explicit opt-in.

### ESP-IDF & Arduino
- Update the stable ESP-IDF build environment to ESP-IDF 6.0.1 and adapt the ESP-IDF components and examples.
- Fix ESP8266 Arduino stack corruption after `DeviceConfig`, Arduino Mega compilation issues, PWM scaling on platforms with non-10-bit resolution, lighting output cleanup after function changes and warm/cold output selection.

### Linux / sd4linux
- Add an HTTP source with a SmartThings washer example, optional `curl` support, compile-time extensions and manufacturer/product configuration.
- Improve TLS validation and YAML diagnostics, limit HTTP source responses and fix command injection in command-output handling.

### Experimental
- Add the work-in-progress Suplet subsystem with JSON definitions, cached definitions, instance management, runtime handlers and storage migration. It is not production-ready and remains disabled by default.

# 26.04 (2026-04-02 IoPin & Lighting PWM)

### Breaking changes
- Rename `setBrightnessLimits` and `setColorBrightnessLimits` to ratio-based variants. Existing code must switch to `setBrightnessRatioLimits` and `setColorBrightnessRatioLimits`.

### Generic
- Add `Supla::Io::IoPin` as a shared pin description with per-pin backend, direction, pull-up and polarity handling.
- Add `LedcIo` backend for ESP-IDF PWM with configurable resolution and frequency.
- Move PWM setup, pin direction and polarity handling into `IoPin` and `Io` backends.
- Add automatic default PWM function list selection in `LightingPwmLeds` based on the configured output count.
- Add ratio-based brightness limits for lighting PWM channels.
- Rename the lighting PWM base to `LightingPwmBase` and add `LightingPwmLeds` as the generic 1-5 output PWM implementation.

### Sensors & Devices
- Move `Binary` sensor GPIO handling to `IoPin`.
- Move `ImpulseCounter` GPIO handling to `IoPin`.
- Move `PinStatusLed`, `BlinkingLed`, `InternalPinOutput`, `Relay`, `LightRelay`, `RollerShutter`, `BistableRelay`, `TrippleButtonRollerShutter`, `Button`, `SimpleButton` and `SequenceButton` to `IoPin`-based constructors.

### LED & UI
- Refactor `RGBLeds`, `RGBWLeds`, `DimmerLeds` and `LightingPwmLeds` to use `IoPin`-based outputs.
- Keep legacy RGB / RGBW / Dimmer LED classes as compatibility wrappers.
- Improve lighting PWM scaling and deduplicate repeated duty writes.
- Add support for mixed GPIO backends per output, including GPIO expanders.

### Fixes
- Fix `BlinkingLed` mutex leak.
- Fix lighting PWM duty scaling for custom backend resolution.
- Fix lighting PWM initialization so child instances do not reconfigure parent outputs.
- Fix brightness floor handling for CCT / dimmer lighting combinations.

# 26.03.02 (2026-03-30 HTML helpers and config polish)

### Generic
- Add `setStartingChannelNumber(int)` to control automatic channel numbering.
- Add typed `selectInput` variants for integer values.
- Move HTML generation to helper methods and add more HTML tests.
- Add device name to the config page title.

### Linux / sd4linux
- Add `default_function` support for `BinaryParsed`.
- Improve parsing of numeric values from strings and error reporting in YAML config.
- Fix online/offline state handling and Yocto build issues in `sd4linux`.

### HTML
- Introduce the new `WebSender` HTML generation helpers and deprecate the old tag helpers.

# 26.03.01 (2026-03-12 typed parameters and refresh interval)

### Generic
- Add typed `CustomParameter` support for signed integers and floating point.
- Add default refresh interval setting to `GeneralPurposeChannelBase`.

### Sensors & Devices
- Add `DS18B20` support for multiple sensors on a single OneWire bus.
- Add support for Fronius 3-phase inverters and electricity meters.

### Fixes
- Add parser and MQTT connection status checks.
- Fix `setAutomaticResetOnConnectionProblem` behavior.
- Clean up compilation warnings and Arduino Mega build issues.

# 26.03 (2026-03-02 lighting and BinaryParsed polish)

### Generic
- Add `default_function` YAML support for `BinaryParsed`.
- Add `BlinkingLed::setInvert(bool)`.
- Add default hold-time support in HTML button parameters.

### Lighting
- Refactor RGB / Dim / CCT brightness handling into the common base class.
- Fix output state handling when channel function changes.

### ESP-IDF
- Add MQTT as an ESP-IDF component.

### Fixes
- Fix `BH1750` zero-light readings.
- Add retry handling for `SwUpdate`.
- Update the build for ESP-IDF 6.0 changes.

# 26.02.02 (2026-02-25 PWM frequency controls)

### Lighting
- Add configurable min / max / step PWM frequency to `RgbCctBase`.
- Add HTML `PwmFrequencyParameters` support.

### ESP-IDF
- Add PWM frequency and output inversion configuration to `RgbwPwm`.

### Fixes
- Swap white channel ordering in temperature calculations.
- Update the ESP-IDF stable dockerfile to 5.5.3.

# 26.02.01 (2026-02-23 RGBW PWM tweaks)

### ESP-IDF
- Add option to configure PWM frequency and output inverted state in `RgbwPwm`.

### Fixes
- Fix a missing variable assignment when dimming to zero in RGBCCT.
- Update the ESP-IDF stable dockerfile to 5.5.3.

# 26.02 (2026-02-02 RGB/CCT iteration improvements)

### Lighting
- Improve handling of `start` / `stop iterate` in `RgbCctBase`.

### ESP-IDF
- Add a dedicated component for RGBW / CCT handling.

# 26.01 (2026-01-20 RGBCCT migration and storage)

### Lighting
- Add parent instance handling for cascaded `RGBCCT` channels.
- Add `RgbCctBase` legacy migration methods.
- Add an option to keep the legacy storage format without migration.
- Add state storage migration support and `RgbCctBase` migration implementation.

### Generic
- Add automatic config initialization and `SpiffsStorage` re-init support.
- Add missing CMake entries and update the README.
- Add a simple Arduino IDE example.

### Fixes
- Improve `EspIdfClient` debug logs and build-system defines.
- Fix compilation issues on ESP-IDF 6.0.
- Add a few extra compilation fixes and warning cleanups.

# 25.12 (2025-12-10 impulse counters and RGBCCT groundwork)

### Relay
- Add support for cyclic relay mode.
- Improve relay and bistable relay timer handling.

### Sensors & Devices
- Add `ImpulseCounter` minimum signal time filtering.
- Add `VirtualImpulseCounter` default function, default config and `ON_IMPULSE` event generation.
- Add `BistableRelay` fixes and a separate I/O interface for the status pin.

### Lighting
- Add the first `RGBCCT` / `RGBW` draft and parent-instance handling for cascaded channels.
- Add legacy channel migration groundwork and the option to keep the legacy storage format.
- Improve `RgbCctBase` handling of iterate start/stop.

### Generic
- Add permanent web interface support.
- Add default `Supla::Clock` instance when the user does not provide one.

### ESP-IDF
- Update ESP-IDF to 5.5.1 and improve `EspIdfClient` last-state logging.
- Add `host` to last-state logs.

# 25.11.02 (2025-12-05 relay / HVAC improvements)

### Relay / HVAC
- Add offline detection in `RelayHvacAggregator` and ignore stale HVAC state.
- Add an internal state change check interval for relays.
- Improve relay state handling after external `turnOn` / `turnOff` commands.

### Storage
- Adjust relay state save scheduling to use a 2-5 s window after state changes.
- Improve `Storage::scheduleSave` min/max handling.

### ESP-IDF
- Add a sending buffer to `EspIdfWebServer`.

# 25.11.01 (2025-11-14 roller shutter and IO startup fixes)

### Roller Shutter
- Improve facade blind position and tilt calculations.
- Change app button behavior so up / down commands fully open or close, including tilt.
- Add support for explicit stop requests.
- Add support for tilt-related settings in the HTML configuration form.

### Generic
- Add `Io::isReady()` support for slow I/O backends.
- Make buttons ignore startup state changes until I/O is ready.
- Fix missing `ON_CLICK_1` when a button is held longer than `multiclickTimeMs`.

### HVAC / Modbus / ESP-IDF
- Allow initial configuration in `ModbusConfigurator` and enable RTU slave mode by default in ESP-IDF.
- Fix `HvacBase` behavior for externally controlled outputs.
- Fix `InterruptAcToDcIo` initial state handling in DC mode.
- Add `esp_idf_mutex` for Arduino.
- Make `EspIdfSecurityLogger` skip its HTML page when disabled.

# 25.11 (2025-11-12 Teddy Bear Edition)

### Roller Shutter
- Add support for facade blinds with tilt control.
- Add new internal button actions (INTERNAL_BUTTON_MOVE_UP, INTERNAL_BUTTON_MOVE_DOWN, INTERNAL_BUTTON_COMFORT_UP, INTERNAL_BUTTON_COMFORT_DOWN) for more precise control, including invertable options.
- Add ON_HOLD action support for tilt control.
- Add `CmdRollerShutter` support for `sd4linux` to configure roller shutters via commands.
- Add explicit "stop request" to halt motor actions regardless of the current state.
- Add tilt-related settings to the HTML configuration form.

### Relay
- Add `setRestartTimerOnToggle` method for impulse and staircase timers to prolong the "on" state.
- Add ability to configure a default duration for impulse and staircase functions.
- Add `purgeConfig` implementation.
- Fix for ignoring staircase extended config in some scenarios.

### Generic
- Add option to enable/disable ActionTrigger functionality.
- Add `setInitialMode` to `SuplaDevice` for defining behavior in the "factory default" state (e.g., start not configured, start offline).
- Add `ON_IDENTIFY` event to `SuplaDevice`.
- Add support for PCF8574 GPIO expander with Arduino example for Kincony KC868-A16 (thanks @lukfud)
- Add `CustomChannel` support for `sd4linux`.
- BinarySensor: Add support for "motion sensor" and "binary sensor" functions.
- BinarySensor: Add support for new configuration parameters: Timeout, Sensitivity, FilterinTime.
- Add `setFunction()` and `onFunctionChange()` methods to `Element`.
- Add `getChannelFunction` and `setChannelFunction` methods to `Config`.
- Channel: add sending event ON_CHANNEL_FUNCTION_CHANGE
- Split `examples` directory into `esp` and `arduino_mega` subdirectories.
- Enable TLS by default for secured devices in MQTT.
- Storage: Add EraseSector method to public interface.
- StatusLed: add new blink sequences: double blink (not configured mode), quick double blink for test mode indication, 4x quick blick on registered and ready in test mode.
- Add self-test logs on startup.
- Ethernet classes: cleanup
- Config: add getChannelFunction and setChannelFunction methods
- Add default Supla::Clock instance when clock wasn't added by user.

### Fixes
- **SuplaDevice**: Fix for potential memory corruption.
- **VirtualRelay**: Fix for staircase timer.
- **WebServer**: Fix for `/beta` page disabling Wi-Fi/Ethernet interfaces.
- **ElectricityMeter**: Fix reporting of values exceeding standard integer types.
- **MQTT**: Correct `device_class` from "garage" to "garage_door".
- **AtChannel**: Fix sending of channel value when only other fields (like online status) have changed.
- **FactoryTest**: Fix for invalid HTTPS certificate check.
- **SuplaSrpc**: Fix for certificate setup. Don't try to connect to a server when config is incomplete.
- **KeyValue**: Fix potential problem with string copy.
- **Tests**: Fix various ASAN errors in tests.

### esp-idf
- Add adjustments for esp-idf 6.0.
- Add security logger implementation.
- Replace "driver" dependency with "esp_driver_gpio".
- Include `cjson` as an external component.
- Increase `EspIdfWebServer` stack size to 6 KB.
- Fix for a heap corruption bug.
- Fix for `sslog` in `partitions.csv` example.
- Add "security log" partition to the example.

# 25.08.01 (2025-08-21)

### Generic
 - DEPERECATION WARNING: ESP8266 RTOS support will be removed from SuplaDevice.
 - SuplaDevice: change default device behavior in order to not start Wi-Fi soft AP by default on power on. Additionally, cfg mode will be disabled after 5 min inactivity timeout.  Device will leave config mode after timeout, without restart - in case when no HTTP POST requests were received.  If HTTP POST request was received, device will restart after config mode inactivity timeout.
    Add method setLeaveCfgModeAfterInactivityMin(int valueMin), to setup
    inactivity timeout (default 5 min). Value 0 -> disable timeout. Allowed
    range 1-255.
    Use:
    SuplaDevice.allowWorkInOfflineMode(0);
    SuplaDevice.setLeaveCfgModeAfterInactivityMin(0);
    to restore previous behavior (hovever it is not recommended).
    Warning: this new behavior will make devices without "cfg button" inaccessible.
 - MQTT fix: HA autodiscovery topics for EM should be published with "retain" flag set.
 - Rename Supla::Io class to Supla::Io::Base. Io is now a namespace.
 - Replace int64 prints with a workaround based on int32 prints. Some ESP platforms doesn't support printing int64 and they can crash on %llu, %lld, PRI.64 etc.
 - Add "automatic OTA policy" device config support.
 - Add support for Cloud/server OTA updates and checks for device's firmware.
 - Add support for "factory reset" button in Cloud.
 - Add "SuplaDevice (device name)/swVersion" HTTP Agent header in HTTP(s) requests form a device.
 - Leaveing config mode (after starting it from Cloud) will not trigger device reset anymore (without user interaction with a web interface).
 - Add getIntfName and getIP implementation for esp32eth.h

### Sensors & peripherals
 - Add Sensirion SGP41 VOC & NOx sensor support (thanks @malarz).
 - Add support for MCP23017 (IO expander) (thanks @lukfud).
 - Add support for TMP102 (temperature sensor) (thanks @lukfud).
 - Add support for ADS1115 (ADC expander) (thanks @lukfud).
 - Add support for Sensirion SCD4x therm/hygro/CO2 sensor (thanks @malarz).
 - Add aqi.ecu WeatherSender integration (thanks @malarz).
 - Add ButtonAggregator class to aggregate few buttons and capture 5s hold on both of them (i.e. to trigger cfg mode, or other action).
 - InterruptAcToDc: add ability to use inverted logic (setOffStateLevel(int)).
 - ActionTrigger: add option to use ON_CLICK_1 as a default button action even if other AT are not enabled (default is to use on_press).
 - Button: fix storing default multiclick and hold time, when they are not configured (i.e. don't save 0 to Config).
 - SimpleButton: skip GPIO actions when GPIO is not set (-1)
 - RollerShutter: add setPinUp(), setPinDown() methods, to change GPIO assignement for relays.
 - Button: add "Central control" button type (for roller shutters -> it sets position to 0 (up) or to 100 (down) ).
 - RollerShutter: add "central control" button support, add ability to attach multiple buttons, each with configurable direction and internal/external type. Internal buttons are inverted by upsidedown configuration, and external buttons aren't.


### Container
 - add "invalid sensor state" alarm when internal level reporting (i.e. via analog read) contain invalid value.

### HTML & WebServer
 - add "OTA automatic update policy" field to sw update form.
 - skip adding "addional box" when this HTML section is empty
 - add HTTPS support to web server (esp-idf).
 - add password protection for local web server (requires https to run, password can be reset via Cloud, or via factory reset).
 - Login page will block for 1 min after 5 failed login attempts.
 - fix styles for .wide-link

### Factory test
 - Add check if Flash Encryption in Release mode is enabled.
 - Add check for WebServer presence, validity of used https certificates, and NVS config encryption.

### esp-idf
 - Wi-Fi: limit max TX power in AP mode to 15 dBm.
 - NVS Config: add support for encrypted NVS storage on default nvs and suplanvs partitions (requires nvs keys partition).
 - EspIdfSectorWlStorage: add optional storage offset configuration.
 - move onTimer and onFastTimer execution to esp_timer instead of FreeRTOS timers.
 - esp-idf version increased to 5.5
 - enable logs in esp-idf example
 - changed logging to use ESP_LOGx methods directly.
 - change partitions.csv example for encryption purposes.
 - add support for "supla_dev_data" partition with storage for AES key, GUID, Authkey.
 - add starting https server with http redirect to https.
 - OTA procedures will use iot.updates.supla.org with Supla root CA verification.
 - Autodiscover will use iot.autodiscover.supla.org with Supla root CA verification.
 - SwUpdate: add option to skip iot.updates.supla.org Supla CA verification (only in manual update triggered from local web interface).
 - Esp-idf OTA: add "securityOnly" POST parameter.
 - SuplaDevice: add warning/info print about used OTA mode.

# 25.06 (2025-06-10)
### HVAC
- Fixed issue with antifreeze protection not working when thermostat was off after being in "manual override" mode.
- Fixed default binary sensor assignment when `initialConfig` is used.
- Fixed ignoring of "aux setpoint min/max" when thermostat is off.
- Fixed overheat/antifreeze protection edge cases.
- Added temperature control type support (it allows to switch between temperature control based on main vs auxiliary thermometer)
- Added support for AuxHysteresis and its getters/setters.
- Added method to suspend `iterateAlways` execution in HvacBase
- Added external thermostat support via `RemoteOutputInterface`.
- Added support for reporting and setting antifreeze/overheat active flag.
- HVAC now ignores "min off time" on device startup.

### Modbus
- Added Modbus configurator class and EM handler.
- Added validation for network and serial mode.
- Added HTML web config for Modbus.

### sd4linux
- Added support for `offline_on_invalid_state` for BinarySensor.

### Sensors & Devices
- Added support for BMP180/BMP280 sensors (#92).
- Added support for PM1006K Particle Sensor (from Ikea Vindriktning) (#89).
- Added **TemperatureDropSensor** with configurable threshold and detection delay.
- Added Arduino IDE example for VirtualBinary.
- fix for not applying temperature corrections to thermometers. Add extra check if temperature is reported in valid range.

### LED & UI
- Added blinking LED synchronization features.
- Added getCurrentSequence for `StatusLed`.

### Button
- Added sequence detection cancelation for long-press.
- Added support for "on hold" during boot if button already held.

### Relay
- Fixed overcurrent filtering (thanks @elmaya).
- Add support for overcurrent protection.
- Add channel config exchange for Staircase function.

### Valve
- Introduced new configuration logic for closing valve on flood (always/on-change).

### Container
- Fixed Condition handling in local actions
- Added getFillLevelForSensor(channelNumber) method
- Don't allow sensor fill level == 0
- Added option to mute sound alarms with internal logic for Containers.

### Storage & Flash
- Fixed `readSection` to prevent data corruption on read failure.
- Added `setDeleteAllMethodEnabled` to Storage class.

## Code Cleanup
- Removed default GPIO methods from custom IO.
- Removed deprecated Arduino CLI options.

## Tools & Build System
- Updated esp-idf Dockerfile to version 5.4.1.
- Added Arduino-PM1006K and OneWire libraries to arduino-cli Dockerfile.
- Added `compareSemVer` utility to Tools.
- allow rssiToSignalStrength function to convert any rssi level range to 0-100% value.


# 25.02 (2025-02-28)
### Core Changes
  - Consider "firmware update ongoing" as "online"
  - Renamed `set/isOnline/Offline` methods by adding prefix `setState` / `isState`
  - Renamed "offline" flag to "state"
  - Added "offline/state=3" support (remote wakeup not supported)
  - Added support for HVAC value flag "calibration error"
  - Replaced `setDefault()` with `setDefaultFunction()`
  - Thermometer & Hygrometer: Added support for adjustable min/max allowed temperature/humidity
  - ElectricityMeter: Added methods to remove voltage/current phase sequence values and flags from reports
  - Add HTML I2C scanner class (thanks @malarz-supla)
  - Added `deinitialize` method for `EspI2cDriver`
  - Changed `Mcp23008::init()` to return `bool` based on initialization result
  - Adjusted `EspSht30` code to accommodate device handler changes
  - Added a new link to `ClosedCube_SHT31D_Arduino` library (thanks @malarz-supla)
  - `Io`: Added `attachInterrupt` and `detachInterrupt` interfaces (not yet implemented)

### Valve
  - Added methods for Valve: `setValveMotorProblemFlag` and `isValveMotorProblemFlagActive`
  - Added support for `Valve OpenClose` channel type and function
  - Extended `Channel` class with Valve-related getters and setters
  - Added valve-related events: `ON_OPEN`, `ON_CLOSE`, `ON_FLOODING_ACTIVE`, `ON_FLOODING_INACTIVE`, `ON_VALVE_MANUALLY_CLOSED_ACTIVE`, `ON_VALVE_MANUALLY_CLOSED_INACTIVE`, `ON_MOTOR_PROBLEM_ACTIVE`, `ON_MOTOR_PROBLEM_INACTIVE`

### Web & HTML Enhancements
  - Fixed Arduino examples usage of HTML elements
  - Added options to place buttons before/after standard "submit" buttons in `HtmlGenerator`
  - Added `ButtonRefresh` example
  - Updated Arduino based web server, so it will redirect after form POST in order to prevent "form resubmission" on page refresh (thanks @petione)
  - `CustomTextParameter`: Restricted to 16-byte tags
  - `CustomTextParameter`: Added Doxygen documentation
  - Add HTML update button (thanks @petione)

### sd4linux
  - `sd4linux`: Fixed missing battery level in `CmdParsed`
  - Improved YAML error logging
  - Added error on channel configuration load when it contains unrecognized parameters
  - Fixed invalid command in YAML config example
  - Reorganized battery level info updates to improve efficiency
  - Disabled ASAN
  - Fixed method names in `Config MQTT`

# 25.01.03 (2025-01-30)

## Added
- **Nova Fitness Laser Sensor Support**: Added support for Nova Fitness PM2.5/PM10 laser sensor (#82, thanks @malarz-supla).
- **Supla Autodiscovery Service**: Devices can now automatically discover the server address based on the account email address, allowing the server address field in the configuration to be left empty. Works only for official servers.
- **MCP23008 Expander Support (esp-idf)**: Initial support for the MCP23008 I2C expander added.
- **I2C Driver Enhancement (esp-idf)**: Option to use internal pull-up resistors in the ESP-IDF I2C driver.
- **Container Enhancements**: Added HTML configuration and initial support for container configuration handling, event support, and debugging.
- **Doxygen Documentation**: Added documentation for `GeneralPurposeChannelBase`, `element.h`, and additional Doxygen improvements.
- **New Configuration Options for HVAC**: Added readonly checks for `ParameterFlags` and new configuration parameters related to "local UI lock".
- **New Methods for Factory Testing**: Added `setTestFinished` and `getTestStage` methods to `FactoryTest`.
- **Improved Logging for KeyValue Storage**: Enhanced log messages when the configuration storage size is too big.
- **VirtualBinary**: add option to keep state in storage.
- **ThermHygroMeter (and all thermometers)**: add setApplyCorrections method which disables applying corrections on SD side.

## Changed
- **OCR Impulse Counter Improvements**:
  - Default function set to water meter with 1000 impulses/unit.
  - Test mode added.
  - Increased HTTP buffer size to 2500 B for handling longer responses.
  - Improved LED timing (turn on for 2s before taking a photo, then turn off immediately after).
  - Removed max increment checking.
  - Improved handling of measurement validity from the OCR server.
- **ESP-IDF Updates**:
  - Replaced `HSPI` with `SPI2` in the SPI driver.
  - Changed factory reset to remove the whole NVS partition instead of clearing only current data.
  - Updated the Docker ESP-IDF version to `5.4-beta1`.
- **Improved Supla Device Initialization**:
  - Devices can now start in test mode without requiring Supla server configuration.
  - Improved `begin()` method logs with explicit info for each initialization stage.
  - `iterateConnected` handling improved to prevent one element from starving others in communication.
- **RollerShutter Enhancements**:
  - `setNotCalibrated` and `setCalibrationOngoing` methods added.
  - Add set/get for calibration failed, motor problem, calibration lost.
  - Ensure channel state updates at most every 300 ms.
  - Ensure config is sent to the server when some fields were previously disabled.
  - Extracted `RollerShutterInterface` as a base class.
- **NVS Configuration Cleanup**: Default `NVS` entries are now cleaned when `suplanvs` is used.
- **ElectricityMeter**:
  - Switch extended value to V3 variant.
  - Add voltage phase angle 12 & 13, and voltage/current phase sequence.

## Fixed
- **OCR Impulse Counter Stability**:
  - Ensured that `0` is sent when a photo reading is invalid or during device registration.
- **HVAC Configuration Fixes**:
  - Config fix is now sent only twice to avoid endless loops of read-only field modifications.
  - Fixed IsOn reporting for % values from `2..101 (1-100%)` to `2..102 (0-100%)`.
  - Prevented sending alternate weekly schedules for thermostats with a read-only subfunction set to "heat".
- **Container Fixes**:
  - Changed value range in alarm setters.
  - Added tests for sensor-based level evaluation.
- **LightRelay**: Fixed missing battery level and powered fields in the channel state.
- **ElectricityMeter**:
  - Fixed missing configuration reload when config is changed from Cloud.
  - Improved logs and ensured extended value updates always occur after registration.
- **SuplaDevice**:
  - Fixed detection issues for removed channels at the end of the conflict channel list.
  - Improved `sd4linux` storage handling, ensuring writes and reads remain within allocated limits.
- **General Fixes**:
  - Fixed an issue where channel state updates were not sent autonomously when only battery level was used.
  - Improved log messages and error handling in multiple areas.
  - Ensured GPIO operations in `RollerShutter` are ignored when the GPIO number is not initialized (`-1`).
- **LittleFsConfig**: add writing backup config file in case of reset during write which could cause configuration loss.

# 24.11.04 (2024-11-26)

   - Fix: RollerShutter: ensure that config is send to server when some config fields were previously disabled - fixes problem with missing new config fields after device firmware update

# 24.11.03 (2024-11-25)
   - Change: SuplaSrpc: remove sending ChannelState as ExtendedValue and revert to sending it only via dedicated message
   - Change: Channel: seperated "battery powered" and "battery level" channel state fields
   - Fix: PZEM: fix for invalid metering/measuement data when device starts and there is problem with PZEM communication. PZEM lib return read error only on first parameter read (every 200 ms). If subsequent read is performed before <200 ms, then unintialized values are returned.
   - Fix: 3-phase PZEM: clear phase data when measurments are not available.
   - Fix: HVAC: fix initialization of previous subfunction in order to prevent mode change when HVAC is in Weekly Program and during startup, Clock is not yet ready.
   - Fix: RelayHvacAggregator: fix for sending turn on/off logic, fix logic to not send turn off mulitiple times for relays that can't be turned off manually (in some scenarios), fix HVAC registration
   - Fix: HVAC: add missing ON_HVAC_STANDBY when configuration changes between heat and cool modes
   - Fix: HVAC: fix for attempt to apply empty config from server, further additions for PID algorithm, change check if output is controlled internally from algorithm based to explicit method on Output instance.
   - Fix: SRPC: fix for "sproto_in_buffer_append" bug
   - Add: ElectricityMeter: add resetReadParametersForPhase(int) which clears measuement parameters for a given phase.
   - Add: HVAC: add master thermostat parameter check for invalid values (when change was done locally).
   - Add: HVAC HTML parameters: add ability to configure master thermostat, pump switch, and heat or cold source switch, add option to "not set" main thermometer. Add PID algorithm
   - Add: GP Meter: add setKeepStateInStorage(bool) method, which enables storing counter value in Supla::Storage class.
   - Add: HVAC: add startup delay (30 s) which waits with some actions at startup (like switching to Program 1 on weekly schedule, when clock is not ready, or waiting for thermometers to be ready).
   - Add: Esp-idf: add Watchdog class implementation
   - Add: sd4linux: add reporting battery powered when battery level is configured
   - Add: PinStatusLed: add option to work onTimer (instead of on iterateAlways)
   - Add: Config: add purgeConfig implementation for HVAC, EM, RollerShutter, Termomter, Thermometer+Hygrometer, Hygrometer.
   - Add: SuplaDevice & StatusLed: add "identify device" calcfg handling. Device will repeat 3 quick blinks 5 times as identification sequence.


# 24.10.04 (2024-10-18 SOP edition)
   - Change: configuration tags (names used in internal config storage) are extracted from HTML related classes and moved to ./storage/config_tags.h file in order to cleanup some mess and dependency to HTML classes in other parts of code
   - Change: BlinkingLed: extracted base functionality from StatusLed class, so BlinkingLed can be used for purposes not related with device's status.
   - Change: OcrImpulseCounter: change default and minimum PhotoInterval to 60 min
   - Change: ElectricityMeter: in case of missing measurement, we set m_count to 0 and leave measured_values untouched
   - Change: Change CALCFG reply handling from "FALSE" to "NOT_SUPPROTED" for situations where received command is not supported by a class.
   - Fix: GPM: set setChannelRefreshIntervalMs as virtual
   - Fix: ElectricityMeter: fix kW/kvar/kVA units for high negative values of power
   - Fix: ElectricityMeter: fix refreshRate setting, so it will also affect how often extended value is send with measurements
   - Fix: BinarySensor: apply server's inverted logic to ON_TURN_ON and ON_TURN_OFF events
   - Fix: DS1307 & DS3231 RTC: fix missing RTC update in some rare scenario
   - Add: HVAC: add "pump switch" and "heat or cold source switch" support
   - Add: HVAC: add handling of master thermostat setting. Thermostats with configured master thermostat will ignore server and local (button) changes, and they will be overriden by master thermostat settings.  Mode and temperature setpoints are copied. If mode is not supported, thermostat is turned OFF.
   - Add: HVAC Channel: add support for "battery cover open" HVAC value flag
   - Add: GroupButtonControlRgbw: add setButtonControlType(rgbwIndex, type) to configure it in code instead of Config
   - Add: RelayHvacAggregator: add class to aggregate HVAC status and control relay output based on heating state
   - Add: Channel: add "offline=2" variant which informs server that channel in "online", but it is not available i.e. beacuse of specific configuration.
   - Add: esp-idf: add InterruptAcToDcIo class to handle "AC alternating" input handling.
   - Add: MQTT: add roller shutter (and similar functions) support for MQTT Autodiscovery Home Assistant
   - Add: Channel: add getters for roller shutter value.
   - Add: RollerShutter: add support for Config exchange with server, add handling of motor/buttons upside down, add handling for time margin setting, add support for RS related functions: terrace awning, projector screen, roof window, roller garage door, curtain.
   - Add: RollerShutter: add HTML component for configuration
   - Add: RollerShutter: add CALCFG recalibrate support. Add "calibration in progress" flag report.
   - Add: SRPC layer: add sending channel state (with battery level) as extended value message after registration and periodically every 1h for battery powered channels.
   - Add: Channel: add setBatteryPowered() method to indicate battery powered device without knowing exact battery level.
   - Add: Element: add isOwnerOfSubDeviceId method to get element reponsible for specific subdevice handling.

# 24.09 (2024-09-05)
   - Fix: Relay: change int to int32_t (potentially problem on Arduino Mega)
   - Fix: HVAC: small mem usage reduction
   - Fix: HVAC: add validation of stored THVACValues (currently only with warning log)
   - Fix: HVAC: fix "countDownTimerEnds" initial value causing inifinte sending of remaining timer value to server
   - Fix: HVAC: fix invalid initialization of some parameters
   - Fix: WearLevelingSector: fix storage write in case of storage sector size change (i.e. when new channel was added online)
   - Fix: HTML ProtocolParameters: fix HTML when addMqtt is false and conqurent is false
   - Fix: SuplaOcrIc: fix config sending after device removal on Cloud
   - Fix: SuplaOcrIc: fix picture fetching sequence, so we'll get latest photo instead of previous one. esp_camera is taking photos when photo buffer is empty (at esp_camera_fb_return and not at esp_camer_fb_get)
   - Change: Log improvements
   - Add: Storage: add enableChannelNumbers() option to store channel number first, before channel state data. This mode will keep state only for elements with valid channel number.
   - Add: GroupButtonControlRgbw: add setButtonControlType(rgbwIndex, type)
   - Add: Relay: add support for power and light switch channel config. Adjusted few classes to new handling of config for common usage in ElementWithChannelActions class.
   - Add: esp-idf NvsConfig: add option to use "suplanvs" partition for configuration storage
   - Add: SuplaDevice: add setMacLengthInHostname(int) to configure length of MAC part in hostname/WiFi AP name
   - Add: SuplaDevice: add handling of SUPLA_CALCFG_CMD_RESTART_DEVICE. Add bool isDeviceSoftwareResetSupported() method.


# 24.08.01 (2024-08-07)
  - Version increased to 24.08.01 for internal use

# 24.08 (2024-08-07)

  - Fix: Arduino ESP32: fix for generating device hostname and softAP name which is based on device's mac address. On ESP32 3.0.0 boards onwards, WiFi.macAddress() returns 0 when it's called before initialization of WiFi.
  - Fix: HTML: rename current transformer "133.2mA" to "133.3mA"
  - Fix: sd4linux: fix for rare random hang on connect()
  - Fix: Arduino IDE (ESP32): ETH classes update, compilation fix for ESP32 Arduino boards version 3.x,  wt32_eth01: code adjustment to changes in Network classes (thanks @lukfud)
  - Fix: StatusLed: fix not updateing status led settings when it was changed via cfg mode
  - Fix: StatusLed: ignore "always off" setting for config mode and sw update mode
  - Fix: ElectricityMeter: fix invalid handling of server channel config for CT type and PhaseLedType
  - Fix: Clock: moved "isReady" flag setting to last step of paring time from server.
  - Fix: HVAC: add extra weekly schedule initialization in "onInit" in order to apply proper program based on clock availability in early startup.
  - Change: ElectricityMeter, SolarEdge integration: change refreshRateSec to uint16_t, to allow 6 min refresh rate set in SolarEdge
  - Change: SuplaDevice: enforcing proto version >= 23
  - Change: HVAC: move setOutput() method to protected section. Allow setting negative value to OutputInterface in setOutputValue, adjusted getOutputValue to return last set output value.
  - Change: Hvac: outputs working in 0..100% mode, will report channel value IsOn as 0 or 2..101 in order to distinguish on/off (1/0) mode from 0..100% mode
  - Change: ImpulseCounter: change base class to VirtualImpulseCounter and make implementation shared.
  - Add: ESP32-LAN-SPI support with Arduino IDE examples (thanks @ermaya)
  - Add: Tools: add Supla::rssiToSignalStrength(int) method
  - Add: SuplaDevice: add timer execution/access mutex to prevent concurrent element creation/deletion and timer execution on it
  - Add:Channel: add isOnline() method
  - Add: Config: add eraseKey(key) method
  - Add: Thermometer, ThermHygroMeter: add purgeConfig method to cleanup config structures related to current class.
  - Add: Channel: setChannelNumber will swap channel numbers if we try to set it to value already used by other channel. Add isFunctionValid for channel function validation against channel type (currently implemented only for binary sensors).
  - Add: BinaryBase: add purgeConfig() implementation
  - Add: Channel: add bridge signal strength parameter to channel state report.
  - Add: FactoryTest: suspend test, when device entered cfg mode.
  - Add: PowerCycle: enable power cycle eneter to config mode, when device mode is not "normal" (i.e. when factory test is enabled)
  - Add: support for registerdevice_g variant (with SubDeviceId) - requires proto >= 25
  - Add: ActionTrigger: add isAnyActionEnabledOnServer() getter
  - Add: Button: add getLastStateChange() method for getting last timestamp of change
  - Add: logs with detailed information about channel conflict from server (proto >= 25).
  - Add: ChannelConflictResolver interface class - if device is able to resolve conflicts in some way, this functionality can be implemented in this class
  - Add: HvacBase: add ability to set channel state based on OutputInterface values (i.e. from external thermostat)
  - Add: EnterCfgModeAfterPowerCycle: add option to always enable this function, regardless of other config parameter values - add parameter in ctr and explicit method setAlwaysEnabled(bool)
  - Add: RemoteDeviceConfig: add support for PowerStatusLed option.
  - Add: Html: add form for PowerStatusLed settings
  - Add: HvacBase: add parameterFlags for readonly and hidden properties
  - Add: HVAC: add option to mark parameter as readonly (it's change won't be accepted and device will send back corrected config to server), add option to set parameter as hidden (for Cloud and also used in local cfg web page)
  - Add: SuplaDevice: add scheduleProtocolsRestart(timeMs) method
  - Add: SubdevicePairingHandler which is responsible for processing subdevice parining requests from server
  - Add: esp-idf: add setMaxTxPower to Wi-Fi class
  - Add: HVAC: add applyAdditionalValidation method for extra validations on HVAC derived classes (i.e. some MinTimeOffS limitations, etc.)
  - Add: TemperatureDropSensor, which tries to detect open window based on rapid temperature drop.
  - Add: HVAC: add HvacBase::stopCountDownTimer
  - Add: Html: add HomeScreenContentParameters to select what should be visible on device's screen/display via local cfg mode
  - Add: HVAC: add fixing readonly parameters in onLoadConfig and apply additional validations (if defined), add resetting channel config to defauls when funciton is set to "none"
  - Add: PowerCycle: add option to count power cycle only after power on reset
  - Add: RegisterDevice: add helper method to get "server compatible" text representation of device's GUID
  - Add: VirtualImpulseCounter: add handling of CALCFG reset counters.
  - Add: Supla::Sensor::OcrImpulseCounter - base class for impulse counter which sends photos to OCR server
  - Add: Supla::OrcIc - esp-idf implementation for Supla::Sensor::OcrImpulseCounter

# 24.06 (2024-06-03)

  - Fix: compilation fix for ESP32 boards for Arduino with version 3.x

# 24.05.02 (2024-05-31)

  - Change: default Supla proto version increased to 23
  - Change: registration message is using TDS_SuplaDeviceRegister_F and is send to server in chunks. This should reduce RAM memory usage on all boards.
  - Change: BH1750, MAX44009: set default GPM icon to 14 ("sun with light")
  - Add: Supla::Channel::setDefaultIcon(int) option that allow to configure initial default icon during registration of device.

# 24.05.01 (2024-05-22)

  - Fix: GPM: fix missing handling of "refresh interval ms" parameter
  - Fix: esp-idf ADC driver: deprecation warning fix for v5.2
  - Change: Storage: reduced minimum state save interval from 1 to 0.5 s
  - Change: esp-idf i2c driver: moved all i2c related classes to new i2c driver
  - Change: SuplaDevice: allowWorkInOfflineMode(2) will enable config mode for 1h if all protocols are not disabled.
  - Add: sd4linux: add support of MQTT client working as a gateway to Supla (thanks @Goral64)
  - Add: Clock: add option to disable remote device config flag setting
  - Add: StatusLed: add option to specify device's default status led setting
  - Add: HVAC: add initialConfig functionality which allows to define initial values of various HVAC parameters
  - Add: Relay: add Supla::Control::Relay::setRelayStorageSaveDelay(int delayMs) to modify default delay between state change and save to state storage
  - Add: ESP-IDF: add EspIdfSectorWlStorage class which use suplastorage partition and utilize wear leveling in "sector" mode
  - Add: sd4linux: Add a docker image for sd4linux (thanks @Goral64)
  - Add: sd4linux: Allow to use true/false in BinaryParsed
  - Add: StatusLed: add option LED_IN_CONFIG_MODE_ONLY - status led will blink only in config mode, otherwise it will be off. Additionally there is no device config for status led with this setting
  - Add: StatusLed: add option to disable device config usage
  - Add: HVAC: add getCountDownTimerEnds() method to get current countdown timer end timestamp
  - Add: DeviceConfig: add handling of ScreenDelayType
  - Add: HTML: add ScreenDelayTypeParameters form

# 24.03 (2024-03-14 Pi day)

  - Fix: MQTT: publish WiFi RSSI and signal strength only when those fields are available
  - Fix: Arduino esp32eth: code adjustment to changes in Network classes
  - Fix: GPM: fix for units longer than 14 bytes (last byte has to be null)
  - Change: sd4linux: update readme and airly_example.yaml with GPM classes descritpion
  - Change: sd4linux: change default proto version from 20 to 22
  - Change: esp-idf: supla-i2c-driver renamed to supla-i2c-deprecated, becasue esp-idf 5.2 introduced new format for i2c component. This should be removed when all components will be migrated to new driver
  - Change: Docker: update esp-idf to v5.2 in stable version
  - Add: Element, Channel: add setInitialCaption method which allow to define initial channel caption in Cloud and Apps
  - Add: Network: add option to define client builder in Network interface (createClient() method). Move network client initialization in supla srpc layer to later phase. By default supla srpc will use default network interface to build client instance.
  - Add: SuplaSrpc: add option to override client instance with setClient(Supla::Client\*) method
  - Add: Condition: add setThreshold method to update condition threshold. After calling setThreshold, condition is checked again and it will trigger when condition is met.
  - Add: Linux: add DistanceParsed channel
  - Add: esp-idf: add LAN8720 support
  - Add: Network: add obtaining of connection source IP address based on network client connection. Channel "state data" will be filled with source IP and then remaining state data is filled by network interface matching the source IP address. Add onLoadConfig to network classes.
  - Add: Linux: add IP address reporting in channel state.
  - Add: HTML: wifi parameters will show toggle for disabling this interface when more than one network interface is installed.
  - Add: HTML: add ethernet parameters to disable/enable ethernet interface.
  - Add: esp-idf: add SPI driver
  - Add: HVAC: add allowWrapAroundTemperatureSetpoints which enables wraping around on increase/decrease setpoint actions when they reach min and max setpoint value, i.e. setpoint 40 + 1 -> will set temeprature 5 (min)
  - Add: Esp-idf: add Wi-Fi connection fail return codes intruduced in esp-idf-v5.2
  - Add: SuplaDevice: add SuplaDevice.setProtoVerboseLog(true/false) to enable/disable Supla communiation logs
  - Add: ElectricityMeter: add support for vector balance parameters, add support for power active/reactive/apparent in kilo units
  - Add: MQTT: add filling IP address. Add publishing total fwd/rvr active energy vector balanced
  - Add: LocalAction, ActionHandlerClient: add methods to delete all actions related to trigger or client
  - Add: Config: add getter and setters for channel "cfg_chng" flag
  - Add: Html: add EmPhaseLed configuration for electricity meter phase indication LEDs.
  - Add: SelectInputParameter: add bool flag with information whether there was parameter change.
  - Add: Html: add EmCtTypeParameters for CT selection in EM
  - Add: Element: add setter for default channel function (setDefaultFunction)
  - Add: esp-idf: new version of supla-i2c-driver

# 24.02 (2024-02-14)

  - Fix: StatusLed: disable blinking for sleeping devices when other protocols are connected
  - Fix: WebServer: fix for invalid checkbox handling on beta web page
  - Fix: memory usage optimization
  - Change: Linux HVAC: "aux_thermometer_channel_no" is no longer mandatory
  - Change: SuplaDevice: default proto version increased to 21 (requires server version at least 23.11)
  - Change: LastStateLogger and HTML device info: add device uptime (seconds) information.
  - Change: HVAC: renamed "auto" mode and function to "heat_cool". WARNING: This may break compilation. Please rename all thermostat AUTO names to HEAT_COOL (in defines/consts) and "Auto" to "HeatCool" (in method names)
  - Change: StatusLed: disable status LED on soft reset state;
  - Add: GeneralPurposeMeasurement: add support
  - Add: GeneralPurposeMeter: add support
  - Add: LittleFsConfig: add option to define max buffer size for larger configs
  - Add: ExtPCA9685 - adding "setPWMFrequency" method (thanks lukfud)
  - Add: SuplaDevice: add hostname/wifi ssid generator support for "OH!" Supla devices. Improve method so it won't add "-" at the begining and it won't add duplicated "-".
  - Add: Button: add ActionHandler interface, add handling of ENABLE, TURN_ON, DISABLE, TURN_OFF, and TOGGLE actions which fully disables/enables the button
  - Add: Relay: add option to attach() multiple buttons.
  - Add: Relay: add storing and restoring configured function in Config storage
  - Add: HTML: add custom checkbox class (thanks lukfud)
  - Add: Storage: add wear leveling implementation for "byte access and write" memory types (like EEPROM, FRAM)
  - Add: Storage: add wear leveling implementation for "sector" mode (memory types like FLASH)
  - Add: Arduino IDE: add examples for GPM (KPOP & KLOP): GPM_BH1750_light_sensor, GP_Measurement, GPM_EspFreeHeap, GPM_MAX44009_light_sensor
  - Add: new sensors based on GPM added: BH1750, MAX44099, GpmEspFreeHeap
  - Add: HVAC: add events: ON_HVAC_WEEKLY_SCHEDULE_ENABLED, ON_HVAC_WEEKLY_SCHEDULE_ENABLED, ON_HVAC_WEEKLY_SCHEDULE_DISABLED, ON_HVAC_MODE_OFF, ON_HVAC_MODE_HEAT, ON_HVAC_MODE_COOL, ON_HVAC_MODE_HEAT_COOL

# 23.12 (2023-12-05)

  - Change: HVAC: allow invalid config with invalid main thermometer channel number.  Thermostat will be in "off" with theremometer error.
  - Change: RGBW, RGB, Dimmer: adjusted fading algorithm for smaller distances (target vs actuall PWM setting)
  - Change: MQTT: increased max username and password size to 255 chars.
  - Change: SuplaDevice: clear "LAST STATE" from detailed information about missing parameters in cofniguration in case of startup of fresh device with fully empty config. It will only have "Config mode" last state
  - Change: Button, ActionHandler: local actions which are "always enabled" are now not added to list of actions which are shown in Cloud as "disablesLocalOperation"
  - Change: SuplaDevice: enabled remote device config flag by default for proto >= 21
  - Change: ESP-IDF: version inrement to 5.1.2
  - Change: Adjusted isAnyUpdatePending method (used for sleeping devices) to runtime channel config support.
  - Change: SuplaDevice: change reporting "no connection to network" state from 10s to 20s timeout
  - Fix: HVAC: fix sending config after function being set to "none" and then to proper one
  - Fix: Linux: fix setting thermometer type for HVAC
  - Fix: CSS: restored label width 250px
  - Fix: HTML: fix for not concurent protocol selector HTML (Supla or MQTT)
  - Fix: ESP8266 RTOS example: update and adjustment to SDK changes. New default sdkconfig values.
  - Fix: Relay: fix manual turnOn command with no storage and with minimumAllowedDurationMs set
  - Fix: Clock::isReady fix fox DS1307RTC and DS3231RTC (thanks for @lukfud)
  - Fix: Uptime: calculation protection against invalid value in millis
  - Fix: Arduino ESP8266: SSL connection seems to have some memory leak and on each connection restart there is ~1 KB of memory less, which lead to quick OOM situation and board reset. Added Wi-Fi connection restart in case of lost SSL connection, which clears memory properly.
  - Fix: Arduino ESP8266: skip NTP time check for secured connection when Supla::Clock was already initialized earlier (thanks @lukfud)
  - Fix: HVAC: fix for multiple "weekly schedule save" problem on function change (thanks @lukfud)
  - Fix: HVAC: fix returning to manual mode during countdown timer in manual mode with different temperature setpoint
  - Fix: ESP-IDF: improved reconncetion procedure: add Wi-Fi connection retry on esp-idf level, add timeout for "got ip" event after wifi connection was established, for quicker reconnect, add ignoring first occurence of connection error (i.e. wifi scan may sometimes fail, so first occurence is ignored, but we report it when it repeats).
  - Fix: StatusLed: add mutex on access to interface methods in order to prevent potential error with led status change during runtime
  - Add: SuplaDevice: add setShowUptimeInChannelState(bool value) method to enable/disable uptime reporting by device (it may be disabled for deep sleep mode).
  - Add: PCA9685 expander support (thanks @lukfud)
  - Add: Hvac: add SUPLA_CHANNEL_FLAG_COUNTDOWN_TIMER_SUPPORTED flag
  - Add: ESP8266 RTOS: add support for local MQTT
  - Add: MQTT: add publishing of impulse relay functions (gate, door, garage door, gateway) as "always closed" with "open" button available for integration with step-by-step devices.
  - Add: MQTT: add support for binary sensor (with Home Assistant autodiscovery)
  - Add: RGBW, RGB, Dimmer: add option to specify PWM range. Add option to define Supla::Io interface for "leds" classes.
  - Add: Linux: add script for building the example and cmake improvements
  - Add: Relay: add minimum allowed duration ms parameter. If there will be turn on will lower (or 0) duration, then minumum value will be enforced.
  - Add: BinarySensor: add storing and obtaining function set on server
  - Add: Config: add method to provide default device config on device initialization and on factory reset
  - Add: Arduino ESP8266, ESP32: add logging SSL connection error to LAST STATE
  - Add: SuplaDevice: add method isRemoteDeviceConfigEnabled()
  - Add: ESP-IDF DS18B20: add sensor readout instant refresh after config change
  - Add: ESP-IDF: add bool guard for calling "disable" method, so it will be executed only when "start" was called before

# 23.11 (2023-11-07)

  - Change: LocalAction: changed variable that holds actions and events to uint16_t
  - Change: Button: Html fields now allow 200 ms as minimum time to be set (was 300 ms)
  - Change: Html: HVAC www reorganized
  - Change: HVAC: add reporting thermometer error when aux temperature protection is enabled, but thermometer reading is missing.
  - Change: Add handlig of "disabled" function from server (device will not try to send config for this channel to server anymore)
  - Fix: HVAC: change output behavior to respect min on/off time settings for anti-freeze/overheat protection and aux min/max setpoints.
  - Fix: HVAC: aux min/max setpoint should not override "off" mode
  - Fix: Relay: always send timer update to server on reconnect
  - Fix: HVAC: add earlier cleanup of HVAC flags for some scenarios
  - Fix: Relay: make sure that attached button was initialized before we read the state. It call onInit on button, so make sure that this method can be called multiple times.
  - Fix: RGBW, Dimmer: fix invalid value on analog write when turning off channel with configured max limit
  - Fix: RemoteDeviceConfig: fix handling of home screen off delay config from server
  - Fix: SRPC layer: add deinitialization of srpc and proto in order to cleanup data buffer on reconnect.
  - Fix: SuplaDevice: skip saving Storage and Config storage on soft reset request during reset to factory settings
  - Fix: ImpulseCounter: add initialization of previous GPIO state based on actual reading state from GPIO
  - Add: ActionTrigger: restored repeated "ON HOLD" action sending, however it has to be configured for >= 1000 ms. Otherwise AT for ON HOLD repeating is disabled.
  - Add: Html: add screen brightness HTML config
  - Add: Html CustomParameter: add default value
  - Add: MQTT: add support for Thermostat in MQTT and HA autodiscovery.
  - Add: ProtocolLayer: add config change notification
  - Add: SuplaDevice & Clock: add SUPLA_DEVICE_FLAG_CALCFG_SET_TIME support
  - Add: HVAC: add method to clear extra delay timestamps (i.e. after config change)
  - Add: Html: add H3 tag
  - Add: Html: RgbwButtonParameter - add option to specify custom field label
  - Add: RemoteDeviceConfig: Add "AjustmentForAutomatic" support for screen brightness. Adjusted HTML.
  - CSS: add class for input form range


# 23.10.01 (2023-10-17)

  - Change: HVAC: rename "screensaver" -> "home screen"
  - Fix: ESP-IDF MQTT: replace delay(0) with dedicated mutex in order to make sure that MQTT task will get CPU time ASAP
  - Fix: HVAC: fix for disabling anti-freeze mode when thermostat is off
  - Fix: BinaryBase: fix for handling channel config. Add handling of default invert state when config on server is missing
  - Fix: HVAC: add clearing of temperature in struct when value is missing from server
  - Fix: HVAC: anti-freeze function can be used only when heating mode is allowed. Overheat protection can be used only when cooling mode is allowed.
  - Fix: HVAC: add aux setpoint min/aux and antifreeze/overheat validation and runtime fix of invalid values
  - Fix: HVAC: init default temperature setpoint value after subfucntion change
  - Fix: Storage: invalidate storage when deleteAll was called
  - Add: HVAC: HVAC: add sending "timer state" extended channel value for timer function
  - Add: HVAC: add handling of AuxSetpointMinMaxEnabled
  - Add: HVAC: add button actions: TOGGLE_MANUAL_WEEKLY_SCHEDULE_MODES, TOGGLE_OFF_MANUAL_WEEKLY_SCHEDULE_MODES
  - Add: MQTT: add support for Dimmer, RGB, and RGBW channel with Home Assistant MQTT Autodiscovery
  - Add: RGBW, Dimmer, RGB: add support for commands (i.e. set only color, set brightness without turn on, etc.)
  - Add: RGBW, RGB, Dimmer: add actions for starting and stopping brightness iteration (by server). Add option to disable button local action from local config.
  - Add: GroupButtonControlRGBW: add class to handle group of RGBWs, RGBs, Dimmers by a single button

# 23.10 (2023-10-02)

  - Change: Correction: method "add" on temperature/humidity correction will modify existing correction if it was added earlier
  - Change: Arduino Config: moved blob structures to be stored in separate files in "/supla" directory
  - Change: HVAC: change how FuncList field is used (it stores only bits corresponding with supported functions instead of supported modes).
  - Change: ESP-IDF: bump esp-idf to 5.1.1
  - Change: HVAC: manually set temperature should be remembered and restored when manual mode is requested by user
  - Change: HVAC: change default temperature ranges per function
  - Fix: add fix for misspelled Supla server domain name svr->srv
  - Fix: SuplaSrpc: fix server ping problem when uptime is > 50 days
  - Fix: HVAC: multiple smaller bugfixes
  - Add: compilation flag SUPLA_EXCLUDE_LITTLEFS_CONFIG to exclude Supla LittleFs config implementation from compliation
  - Add: Linux: add HVAC channel integration
  - Add: Linux: add ability to specify proto version in yaml config file
  - Add: HVAC: add new algorithm "on/off at most" which enables heating when tempeature is below (setpoint - histeresis) and stops heating when setpoint is reached. This is default algorithm for DHW function. Other functions uses "on/off middle" algorithm
  - Add: Thermometer, ThermHygroMeter, HygroMeter: add ability to share correction configuration with server
  - Add: HVAC: add support for Domestic Hot Water function
  - Add: EnterCfgModeAfterPowerCycle: add class to trigger cfg mode after few quick power cycles
  - Add: BinarySensor: add handling of channel config
  - Add: HVAC: add handling of forced turn off of thremostat when i.e. window sensor detects open window
  - Add: HVAC: add "temperature setpoint change switch to manual mode" option for weekly schedule. Add weekly schedule manual override flag
  - Add: HVAC: add handling of CMD_SWITCH_TO_MANUAL_MODE
  - Add: BinaryBase: add handling of channel config finished
  - Add: HVAC: add option to control HVAC via addAction button integration
  - Add: SuplaDevice: add allowWorkInOfflineMode variant which requires all communication protocols to be disalbed in order to enable offline mode


# 23.08.01 (2023-08-17)

  - Change: ESP-IDF example: change partition scheme (factory removed, ota_0 and ota_1 size change to 1.5 M)
  - Change: Supla common update to proto v21
  - ESP-IDF SHT30: changed measurement period from 2s to 5s
  - Fix: ChannelElement: fix runAction (addAction is delegated to Channel, so runAction also should)
  - Fix: Clock: fix setting system time for esp32 targets
  - Fix: InternalPinOutput: add additional turnOn/Off during onInit after setting pinMode (in case of ESP32, GPIO state should be set after pinMode).
  - Fix: Arduino ESP8266: removed timezone setting from NTP request before creating ssl connection
  - Add HvacBase class for thermostats
  - Add VirtualImpulseCounter (to count from arbitary source). Add SecondsCounter (counts time of being enabled).
  - Add handling of "set device/channel config" for device and channel configuration sharign with server
  - Arduino IDE: add ThermostatBasic example
  - Linux cmake: add DOWNLOAD_EXTRACT_TIMESTAMP option
  - Proto, srpc: add methods for get/set device/channel config. Add weekly schedule get/set methods.
  - Linux compilation: add ccache
  - FreeRTOS: removed croutine.c from compilation (it was removed from FreeRTOS kernel)
  - Clock: add static getters for time
  - ESP-IDF SHT30: add initialization of values during onInit.
  - ESP-IDF: extracted i2c driver from sht30 (to share it with other devices on the same bus)
  - Button: add option to disable onLoadConfig
  - Add ThermometerDriver interface class for reading thermometer value from HW.
  - ESP-IDF: add ADC driver interface

# 23.07.01 (2023-07-20)

  - Change: default proto version for SuplaDevice changed from 16 to 20 (if you want to use other proto version, please specify it in SuplaDevice.begin(proto_version) call)
  - Change: supla-common update
  - Fix: Relay: fix for stackoverflow issue with ESP8266 and restoring countdown timer. Timer update message will be send on iterateConnected, instead of onRegistered callback.
  - Fix: Arduino IDE (ESP8266): for some reason when hostname is longer than 30 bytes, Wi-Fi connection can't be esablished. So as a workaround, we truncate hostname to 30 bytes
  - Add: abbility to send Push notifications directly from device
  - Add: Arduino IDE: add example with basic notifications usage (DSwithNotification)
  - Add: SuplaDevice: always print device's GUID in debug logs

# 23.07 (2023-07-07)

  - Change: Relay with Staircase function: duration of staircase timer is now fetched from server after registration. It is no longer required to turn on timer from Supla app in order to store a new timer value on device.
  - Change: Relay: keepTurnOnDuration() function is DEPRECATED. It can be removed from all application. Currently it is left empty in order to not break compilation of user applications.
  - Change: Impulse counter: restrict updates send to server to at most 1 Hz
  - Fix: Uptime: fix for uptime calculation error which resulted in very large number in "channel state info"
  - Fix: Electricity Meter: fixed clearing EM parameters in case of any problem with data reading. Only "energy" parameters will be send in case of problems and all other fields (including current) are cleared. Previous implmentation was leaving "current" field reported with previous value.
  - Fix: ESP-IDF: fix for reporting Wi-Fi connection fail reason
  - Add: ESP-IDF: ADC driver interface
  - Add: Relay: add countdowm timer support for Light and PowerSwitch functions. By default timer function is enabled and it will be updated on server after device firmware update. Countdown timer function can be disabled by calling disableCountdownTimerFunction() method. IMPORTANT: countdown timer fuction can't be removed from device without removing device from Cloud. WARNING: some custom implementation of classes inherit from Relay, may require adjustements to countdowm timer function.
  - Add: SuplaDevice: add info print in log with device name and SW version
  - Add: Element class: add onSoftReset callback
  - Add: ImpulseCounter: add support for counter reset from Cloud button


# 23.05 (2023-05-25)

  - Change: ESP-IDF version update to 5.0.2
  - Change: Config: rename of MQTT AT config parameter tag
  - Fix: Sleeping channel: channel value change should be always send after successful registration to Supla server (for sleeping channels) - fix for invalid binary sensor value for sleeping device.
  - Fix: RGBW, Dimmer: fix min range setting on "turn off". Min range should be adjusted only if bightness is > 0%, otherwise set 0 to HW.
  - Fix: RGBW: fix button toggle action - toggle with both RGB and W subchannels should turn off or turn on both subchannels, instead of toggleing both brightness and color brightness individually
  - Fix: Linux: fix CMake config for yaml-cpp lib, so it will work on MacOs also
  - Add: HTML: add SelectInputParameter for generic dropdown HTML select field with configurable tag, label and values
  - Add: RGBW, Dimmer: add option to specify brightness scaling function. Add smoother brighness change.
  - Add: Button: add detection of max configured multiclick value - button will send proper multiclick event without waiting for release or next press, when max configured click amount was reached (alignement with older framework behavior)
  - Add: Button: add events CONDITIONAL_ON_PRESS, CONDITIONAL_ON_RELEASE, CONDITIONAL_ON_CHANGE - those events are generated only on first press or release in sequence (i.e. only during first click, and ignored for other muliclicks. on release is also ignored after on hold).
  - Add: Button: add explicit setButtonType method for: monostable, bistable, motion sensor type setting.
  - Add: Button: add "motion sensor" button type
  - Add: HTML: add new HTML elements for button configuration (button type, hold time detection) and for RGBW setting (selection of which subchannel should be controlled by button).
  - Add: Relay, RGBWBase: add option to attach(button), which will be configured with default actions during onInit.
  - Add: HTML: add "use button as IN Config" HTML element
  - Add: Button: add option to automatically configure input as config based on Config Storage

# 23.04 (2023-04-19)

  - Change: (Arduino ESP32) Dimmer, RGB, RGBW: ESP32 LEDC channel frequency changed from 12 kHz to 1 kHz.
  - Change: ESP-IDF example: change partition scheme (factory removed, ota_0 and ota_1 size change to 1.5 M)
  - Change: change Supla communication send/recv log level to verbose.
  - Fix: RGBW: handling of command TurnOnOff value (server or app may send value 1, 2, 3 depending on source/channel type, which should be handled in the same way by device).
  - Fix: Arduino Mega ENC28J60: fix compilation error. Changed library for ENC28J60 to EthernetENC.
  - Add: sd4linux: add documentation for Humidity, Pressure, Rain, Wind parsed sensors.
  - Add: RollerShutter: add getters for closing/opening time

# 23.02.01 (2023-02-22)

  - Add: Roller shutter: add handling of server commands: up or stop, down or stop, step-by-step.
  - Change: Roller shutter: change local handling of "step by step" (i.e. by button) to use moveUp/Down instead of open/close.

# 23.02 (2023-02-20)

  - Add: Linux: add support for ActionTrigger for CmdRelay and BinaryParsed
  - Add: Distance sensor: add setReadIntervalMs method to set delay between sensor readouts (default 100 ms).
  - Add: Improved handlign of custom GPIO interface (i.e. for port expanders) for Relay, Binary, all buttons, all RollerShutter classes, BistableRelay, InternalPinOutput, PinStatusLed, StatusLed
  - Change: HC_SR04: changed delayMicroseconds 20 to 30 to make it work also wtih JSN-SR20-Y1 sensor
  - Fix: Linux: terminate SSL connection on critical SSL error
  - Fix: change logging from Serial to SUPLA_LOG_ macro for esp_wifi.h file (thanks @arturtadel)

# 22.12.01 (2023-01-09)

  - Fix: RGBW/Dimmer fix starting at lowest brighness when previously set brightness level was < 5%
  - Add: RGBW/Dimmer add option to set delay between dim direction change during dimming by button (setMinMaxIterationDelay)
  - Add: (ESP-IDF, ESP8266 RTOS) add HTTP status code to LAST STATE when it is different than 200

# 22.12 (2022-12-19)

  - Fix: Afore: fix crash on initialization
  - Fix: allow 32 bytes of Wi-Fi SSID
  - Fix: TrippleButtonRollerShutter add initialization of GPIO for STOP button
  - Fix: fixed reset to factory defaults for LittleFsConfig for Arduino IDE
  - Fix: Config mode: add escaping of HTML special characters when rendering user input values
  - Fix: (ESP-IDF, ESP8266 RTOS) always run full Wi-Fi scan even if we are performing reconnection procedure. Sometimes device fails in finding best AP during scan and without full scan option it connects to the first one found. Then device remembers it as last AP and adjacent connections will be performed to not optimal AP. In multi-AP Wi-Fi network this old behaviour can lead to stucking with connecting to distant APs instead of the one with the best signal.
  - Change: add CRC calculation and verification for Storage classes
  - Add: MQTT support for ElectricityMeter
  - Add: Linux support for ThermHygroMeterParsed
  - Add: getter for RollerShutter current direction
  - Add: RGBW, Dimmer: add events on turn on/off for each sub-channel
  - Add: Linux: add battery_level option
  - Add: Html: add CustomTextParameter for user defined text input in config mode
  - Add: Arduino: add example ConfigModeInputs
  - Add: Linux: add JSON parsing by path (JSON pointer)
  - Add: Linux: add example Airly integration
  - Add: Linux: add Afore integration
  - Add: Linux: add state storage file
  - Add: Linux: VirtualRelay - add option to define initial relay state (on/off/restore)
  - Add: Linux: add option to disable time expriation check for File source
  - Add: Linux: add CmdRelay - allows to execute Linux command on relay state change


# 22.11.03 (2022-11-28)

  - Fix: THW-01: enabled more detailed logging of connection problem in "LAST STATE" field
  - Fix: allow going back to "server disconnected" device state, when device is in error state
  - Add: (Arduino ESPx) add log with BSSID on connection to Wi-Fi establishment
  - Change: CALCFG handling - moved checking of "super user authorized" flag from supla_srpc to individual CALCFG handlers. Note: if your code use CALCFG then you should add checking if received CALCFG message has "authorized" flag set (if required by message).
  - Change: Storage: removed not used section types "device config" and "element config".
  - Add: Storage class: add "special storage section" functionality (see [4cf87f516c91](https://github.com/SUPLA/supla-device/commit/4cf87f516c91f2955f4b6eddd9069fa1cddc8112))
  - Add: ElectricityMeter: add handling of CALCFG reset counters message. Add EM channel flag informing about reset counters capability. It still requires implementation of resetStorage() method to work.
  - Add: ElectricityMeter: handling of Supla::RESET action
  - Add: TextCmdInputParameter HTML elements. It creates text input HTML field. You can register any text command that will trigger local action
when form is saved.
  - Add: SelectCmdInputParameter HTML element - works in the same way as TextCmdInputParameter, but generates select HTML input type with all available options


# 22.11.02 (2022-11-03)

  - Fix: "beta" config HTML page stuck at "Loading..."


# 22.11.01 (2022-11-02)

  - Change: THW-01 will try to connect for 15 s and then go to sleep in order to prevent internal heating.

# 22.10.05 (N/A)

  - Change: New CSS and HTML layout for web interface
  - Add: (Arduino ESPx, Arduino Mega) DS1307 external RTC support (thanks @lukfud)
  - Add: (ESP-IDF) add sending Action Trigger over MQTT
  - Add: ability for device to work in offline mode - allow normal functions without Wi-Fi, when Wi-Fi/server configuration is empty.


# 22.10.04 (2022-10-18)

  - Add: ActionTrigger support for publishing Home Assistant MQTT auto discovery
  - Add: Linux: support for new parsed sensors: HumidityParsed, PressureParsed, RainParsed, WindParsed
  - Fix: THW-01: Fixed random hang during encrypted connection establishment on private Supla servers.
  - Fix: Linux reading of uint8_t from yaml config should use int conversion instead of char (ASCII value)

# 22.10.03 (2022-10-12)

  - Change: Linux example extended with security_level setting
  - Add: support for factory test mode
  - Fix: watchdog timeout when using BME280 sensor or any other element with secondary channel

# 22.10.01 (2022-10-03)

  - Change: versioning format changed to year.month.number
  - Change: startup procedure and iterate methods adjusted to support concurrent multiprotocol scenarios (i.e. concurrent Supla and MQTT mode, MQTT only)
  - Change: device hostname/Wi-Fi AP name use 6 bytes of MAC address instead of 3
  - Change: ability to exit config mode depends on whether minimum configuration is provided
  - Change: logging improvement. All logs from supla-device use now SUPLA_LOG_ macros. It is recommended method to logging. It will optimize RAM usage (similar to F() macro in Arduino) and it is possible to remove all logs from binary file (please check log_wrapper.h) to reduce binary file size.
  - Change: LocalActions (like button handling) are now disabled when device enters config mode and it has minimum config fullfiled.
  - Change: (ESP-IDF) adjusted GPIO handling, so SW reset will not affect Relay's GPIO state
  - Change: (ESP-IDF) adjust OTA procedure for new updates server
  - Change: RGBW, Dimmer: dimming via button will change direction on each button press
  - Add: add SuplaDevice.setCustomHostnamePrefix method that override DHCP hostname and Wi-Fi SSID in CFG mode to user defined value (instead of using device name)
  - Add: support for conditional triggers in dimmers and RGB channels (thanks @lukfud)
  - Add: invert logic support for Binary sensor (thanks @lukfud)
  - Add: (Arduino ESPx, Arduino Mega) AHT sensor support (thanks @milanos)
  - Add: (Arduino ESPx, Arduino Mega) support for HX711 weight sensor (thanks @lukfud)
  - Add: (Arduino ESPx, Arduino Mega) DS3231 external RTC support (thanks @lukfud)
  - Add: (Arduino ESPx) add factory reset for configuration storage
  - Add: (ESP-IDF) SHT4x sensor support
  - Add: (ESP-IDF) SHT3x sensor support
  - Add: support for Supla root CA verification. Supla public servers cerficate is verified against Supla CA. Separate root CA is provided for verification of private Supla servers.
  - Add: ActionTrigger: add option to store list of activated actions from server in order to disable local action after power on reset (if it was disabled by server)
  - Add: ActionTrigger: option to decide if specific action can be disabled by server (i.e. we don't want to override enter to config mode)
  - Add: Button: multiclick time setting to HTML config
  - Add: Button: configureAsConfigButton method for simplified button configuration
  - Add: support for sending channel state info (i) for sleeping devices
  - Add: support for enter to config mode as device registration result for sleeping devices
  - Add: (ESP-IDF) support for MQTT for thermometers, thermometers with humidity, relays with Home Assistant MQTT autodiscovery.
  - Fix: selecting between raw and encrypted connection and between encyrpted with/without certficate verification.

# 2.4.2 (2022-06-20)

  - Change: (Arduino ESPx) Wi-Fi class handling change to support config mode
  - Change: StatusLed - change led sequence on error (300/100 ms)
  - Change: SuplaDevice removed entering to "No connection to network" state during first startup procedure for cleaner last status messages
  - Change: SuplaDevice renamed "Iterate fail" to "Communication fail" last state name.
  - Change: default device names adjustment
  - Change: Moved onInit methods for thermometers and therm-hygro meters to base classes.
  - Add: SuplaDevice: add handling of actions: enter config mode, toggle config mode, reset to factory default settings
  - Add: SuplaDevice: automatic GUID and AuthKey generation when it is missing and storage config is available. This functionality requires Storage Config class implementation of GUID/AuthKey generation on specific platform. By default it won't generate anything.
  - Add: RGBW, dimmer: add option to limit min/max values for brightness and colorBrightness
  - Add: SuplaDevice: ability to set user defined activity timeout
  - Add: VirtualThermometer
  - Add: VirtualThermHygroMeter.
  - Add: Element::onLoadConfig() method in which Element's config can be loaded
  - Add: set, clear, toggle methods for VirtualBinary
  - Add: SuplaDeviceClass::generateHostname method to generate DHCP hostname and AP Wi-Fi SSID in config mode
  - Add: support for SUPLA_CALCFG_CMD_ENTER_CFG_MODE (requires Storage::Config instance)
  - Add: Supla::Device::LastStateLogger to keep track of previous statuses and provide data for www
  - Add: WebServer class
  - Add: HTML blocks: DeviceInfo, ProtocolParameters, SwUpdate, SwUpdateBeta, WiFiParameters, CustomSwUpdate, StatusLedParameters
  - Add: (Arduino ESPx) LittleFsConfig class for configuration storage
  - Add: (ESP8266 RTOS, ESP IDF, Arduino ESPx, Linux): add GUID and AuthKey generation
  - Add: (ESP8266 RTOS, ESP IDF, Arduino ESPx): add web server for config mode
  - Add: (ESP8266 RTOS, ESP IDF) NvsConfig class for configuration storage
  - Add: (ESP8266 RTOS, ESP IDF) added detailed log to Last State for Wi-Fi connection problems and Supla server connection problem.
  - Add: (ESP8266 RTOS, ESP IDF) Sha256 and RsaVerificator implementation
  - Add: (ESP8266 RTOS, ESP IDF) OTA SW update procedure
  - Add: (Linux) time methods, timers implementation,
  - Add: (Linux) add ThermometerParsed, Supla::Source::Cmd, Supla::Parser::Simple, Supla::Parser::Json, ImpulseCouterParsed, ElectricityMeterParsed, Source::File, BinaryParsed
  - Add: (Linux) YAML config file support
  - Add: (Linux) file storage for last state log
  - Add: (Arduino ESPx) WebInterface Arduino example

# 2.4.1 (2022-03-23)

  - Change: (Arduino) move WiFi events for ESP8266 Arduino WiFi class to protected section
  - Change: (Arduino) Arduino ESP32 boards switch to version 2.x. Older boards will not compile ([see instructions](https://github.com/SUPLA/supla-device/commit/c533e73a4c811c026187374635dd812d4e294c8b))
  - Add: `Supla::Device::StatusLed` element (LED informing about currend device connection status)
  - Add: (Linux) support for compilation under Linux environment (partial implementation). Provided docker file for environment setup and example application.
  - Add: (FreeRTOS) support for compilation under FreeRTOS environment (partial implementation). Provided docker file for environment setup and example application.
  - Add: (ESP8266 RTOS) support for ESP8266 RTOS SDK envirotnment (partial implementation). Provided docker file for environment setup and example application.
  - Add: (ESP IDF) support for ESP IDF envirotnment (partial implementation). Provided docker file for environment setup and example application.
  - Add: `Supla::Io::pulseIn` and `Supla::Io::analogWrite` to interface
  - Add: (ESP8266 RTOS, ESP IDF) logging via ESP IDF logging lib
  - Add: (ESP8266 RTOS, ESP IDF) implementation for `delay`, `delayMicroseconds`, `millis`
  - Add: (ESP8266 RTOS, ESP IDF) implementation for `pinMode`, `digitalRead`, `digitalWrite`
  - Add: (ESP8266 RTOS, ESP IDF, Linux, FreeRTOS) `ChannelState` basic data reporting
  - Add: (ESP8266 RTOS, ESP IDF) `Supla::Storage` implementation on `spiffs`
  - Add: getters for electricity meter measured values
  - Add: PZEMv3 with custom PZEM address setting (allow to use single TX/RX pair for multiple PZEM units)

# 2.4.0 (2021-12-07)

All changes for this and older releases are for Arduino IDE target.

  - Add: Action Trigger support
  - Add: Conditions for Electricity meter
  - Add: MAX thermocouple
  - Change: Supla protocol version updated to 16
  - Fix: Roller shutter was sending invalid channel value for not calibrated state
  - Fix: Compilation error and warnings cleanup (especially for ESP32)
