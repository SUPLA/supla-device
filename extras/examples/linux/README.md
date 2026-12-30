# supla-device for Linux

This application can be run on a Linux platform and work as a background
service.

supla-device is an application which provides channels in Supla
(see https://www.supla.org), which can be controlled and viewed by
Supla application on mobile phone, or via web interface on
https://cloud.supla.org.

# Build

## Install dependencies

For Debian based distributions:

    sudo apt install git libssl-dev libcurl4-openssl-dev build-essential libyaml-cpp-dev cmake

The `libcurl4-openssl-dev` package is required for `source.type: HTTP`.
If sd4linux is built without CURL, HTTP sources are not available and YAML
configuration using `type: HTTP` will be rejected at startup. HTTP source
support is enabled by default when CURL is found. Use
`SUPLA_LINUX_ENABLE_HTTP_SOURCE` to control this feature and
`SUPLA_LINUX_REQUIRE_CURL` to make missing CURL a configuration error.

## Get supla-device sources

    git clone https://github.com/SUPLA/supla-device.git

## Compilation

We use CMake to control build process.
    cd supla-device/extras/examples/linux
    mkdir build
    cd build
    cmake .. && make

If you want to speed up compilation you can call `make -j5` instead of `make`.
It will run 5 parallel compilation jobs. However, it is not recommended to use
on a PC with low RAM.

It should produce `supla-device-linux` binary file. Check if it is working:

    ./supla-device-linux --version

## Build with extensions

sd4linux can be built with additional channel implementations from external
repositories. Pass extension directories with `SUPLA_LINUX_EXTENSION_DIRS`.
Each directory has to provide `supla_linux_extension.cmake`.

Example:

    cmake .. -DSUPLA_LINUX_EXTENSION_DIRS=/path/to/private/custom-extension
    make

An extension declares its sources with:

    supla_linux_register_extension(
      NAME custom_extension
      INIT_FUNCTION initCustomExtension
      SOURCES /path/to/source.cpp
      INCLUDE_DIRS /path/to/include
    )

The channel type provided by an extension is selected directly in
`supla-device.yaml`:

    channels:
      - type: custom_extension_channel

This repository also includes a public example extension:

    cmake .. -DSUPLA_LINUX_EXTENSION_DIRS=../../../porting/linux/extensions/sos_binary
    make
    ./supla-device-linux -c ../sos_binary.yaml

The `sos_binary` example publishes a binary sensor that blinks `SOS` in Morse
code. Timings are configured in YAML with:

    channels:
      - type: sos_binary
        short_ms: 200
        long_ms: 600
        pause_ms: 200

# Usage

Currently, there is no automated installation available. So please follow below
instructions.

## Working modes

supla-device may work in 3 modes:
1. "normal" - default mode, when you call `./supla-device-linux` from command
line. In this mode logs are printed to console (standard output). Application
working directory depends on current working directory in a console.
2. "daemon" - can be started by calling `./supla-device-linux -d`. Application
is forked and runs in background. Logs are routed to syslog
(see /var/log/syslog). Current working directory is changed to `/`.
supla-device doesn't create PID file.
3. "service" - can be started by calling `./supla-device-linux -s`. Logs are
routed to syslog and current working directory is changed to `/`
(as in daemon mode). However, separate process isn't forked and application
runs in foreground.

Use `./supla-device-linux --help` to list all command-line options. In builds
with the insecure debug interface enabled, `--debug-socket` reads local debug
commands from a Unix socket and `--debug-log-port PORT` streams logs over TCP
(`0` disables the stream). These interfaces are intended for development only.
See `debug_socket/README.md` for build and usage details.

## Logs, problems, bugs, help

In case of any problem, please check first logs from supla-device. By default,
they are printed on a console, however in daemon/service mode those can be
found in syslog:

    tail -n 100 /var/log/syslog | grep supla-device-linux

This command will show last 100 entries in syslog and filter it for
supla-device-linux string.

You can change log level by adding `-D` (debug) or `-V` (verbose debug) to your
command line, or in `supla-device.yaml` config file.

If you need further help, please ask on
[forum](https://en-forum.supla.org/viewforum.php?f=7) (or use any other
language variant on forum, however majority of Supla forum users speaks
English and Polish). For Polish language, you may ask questions
[here](https://forum.supla.org/viewforum.php?f=18).

If you encounter any bug, or have some new feature proposal, please report it
either on forum (links above) or as a
[Github issue](https://github.com/SUPLA/supla-device/issues).

Feel free to contribute.

## Config file location

supla-device use supla-device.yaml file for configuration. By default it checks
`etc/supla-device.yaml` relative path. So it will look in current folder when
run in "normal" mode, however in "daemon" or "service" mode, it will look
for a config file in `/etc/supla-device.yaml`.

You can specify your own config file:

    ./supla-device-linux -c /path/to/your/file/supla-cfg.yml

## SupLAN

Enable SupLAN with:

```yaml
supla:
  proto: 30
suplan:
  enabled: true
  unicast_port: 2016
```

The Server supplies channel identities and Source/Destination associations.
SupLAN requires TLS for the Server connection. Restored associations permit
D2D operation without an Internet connection; they do not require static peer
credentials in YAML.

To select a specific IPv4 interface, add `bind_address: 192.168.0.177`
using that interface's current local address. This pins the SupLAN unicast
source address and multicast interface; SRPC networking stays independent.
The default `0.0.0.0` keeps automatic multicast interface selection.
UDP opens after the network is ready and joins the discovery multicast group.
When SupLAN is absent or disabled, no SupLAN protocol layer is created.

The existing Unix debug socket supports `show-status`, `show-resources`,
`show-counters`, `show-pools`, `remote-state`, `channel-state`, `hvac-config`,
`read` and `control`. These commands remain
subject to the existing debug-socket configuration and current authorization.

### Read remote channels without registering local channels

Each entry in the top-level `remote_channels` map requests READ access to
a Server ChannelId. Entries do not create an Element or local Channel and do
not affect local channel numbering. They work alongside `channels`. For a new
test device, sd4linux also accepts a configuration with only remote channels.
Keep the existing `channels` list when updating a registered device.

The following example compares the same sensor over two independent paths.
Replace the address, email, ChannelId and paths. Create a private, writable
state directory for the test device. Omit the MQTT section and its output to
run without a broker.

```yaml
name: Remote monitor
state_files_path: /var/lib/sd4linux-monitor
supla:
  server: svr.example.org
  mail: user@example.org
  proto: 30
suplan:
  enabled: true
mqtt:
  host: localhost
  use_ssl: false
remote_channels:
  outdoor:
    channel_id: 12345
    delivery: ServerStream
    output:
      type: File
      file: /var/lib/sd4linux-monitor/outdoor.json
  outdoor_lan:
    channel_id: 12345
    delivery: SupLanPeer
    output:
      type: MQTT
      control_topic: supla/monitor/outdoor
      qos: 1
```

Names must be unique and contain only letters (ASCII), digits, underscores,
dots and hyphens. Purely numeric names are reserved for the existing debug
command. `channel_id` must be a positive integer up to 2147483647.
Specify `delivery` explicitly. Both paths use Server registration with TLS,
proto 30 or later and `suplan.enabled: true`.

- `ServerStream` receives state over SRPC. Disconnecting from the Server
  invalidates the reading. The Server manages expiry.
- `SupLanPeer` uses authorized D2D communication and the SDK's local validity
  checks. The Source must support SupLAN and be reachable by the peer.
- The paths never substitute for one another. Consumers of the same ChannelId
  and delivery share the SDK subscription. An entry without `output` still
  subscribes and is visible in the debug socket.

Outputs contain the latest state as JSON. File replaces the contents of a
dedicated file. MQTT publishes to `control_topic` with QoS 0 (default), 1 or 2
without retain. Give each reading a separate file or topic. The initial state
may be unavailable while waiting for identity, access or the first reading.

```json
{"name":"outdoor","channel_id":12345,"delivery":"ServerStream","access":"AUTHORIZED","available":true,"type":3034,"function":40,"validity_sec":0,"value":21.75,"raw":[0,0,0,0,0,192,53,64]}
```

Check `available` before using a reading. Unavailable readings have null
`value` and `raw`. For available readings, `raw` contains the eight SUPLA
value bytes. `value` is a boolean for relays and binary sensors, an integer
for impulse counters, or the SDK's primary numeric value. It is null when
there is no valid scalar projection. `validity_sec` is snapshot metadata.
The output does not provide a heartbeat or an event history. Check the
monitor's own liveness separately when consuming files.

The SDK loop exports changes in access, availability, type, function,
validity or value bytes. Identical refreshes only advance diagnostics.
Multiple snapshots in one pass can produce a single output. Failed writes
retry the latest state after one second. A detected MQTT disconnect forces
a fresh publication when the client reconnects.

#### Checking a subscription with the Server

Start sd4linux with a private `--debug-socket` and follow the
[debug socket instructions](debug_socket/README.md#suplan-commands).

1. Inspect `remote-list` after registration. For a new permission request
   check `PENDING_APPROVAL`, then approve the request in Cloud.
2. Check `remote-state outdoor` for `AUTHORIZED` and a first snapshot.
   Confirm that the monitor registers no extra local channels.
3. Change the sensor value. Compare the JSON file, MQTT topic and both
   snapshot counters. A new snapshot can contain the same reading.
4. Disconnect the Source and check expiry. Disconnect the monitor from SRPC
   while leaving the LAN up. ServerStream must lose its value. A valid
   SupLanPeer reading can remain available.
5. Reconnect and verify fresh data. Revoke the last applicable READ grant
   and check that previously available bytes disappear from the output.

### SupLAN test commands

Remove `suplan.mode` and `suplan.role` from older YAML files. A previously used
PoC fixture requires registration and real grants to communicate with peers.

Test builds configured with `-DSUPLAN_BUILD_TEST_HARNESS=ON` enable
`fault`, `mtu`, `sleep-hint`, `wake-hint`, `local-valve-open`,
`local-channel-function`, `hvac-upload`, `forget-session`, `clear-endpoint`
and `transport on|off`. The test build uses the same SupLAN configuration.
Use `run_suplan_smoke.py` to check UDP startup and restart on a host with
multicast support. Configure with `-DBUILD_TESTING=ON` to run the focused
command-isolation test with CTest.

## GUID, AUTHKEY and persistent state files

GUID and AUTHKEY is automatically generated (if missing) and stored in location:
`var/lib/supla-device/guid_auth.yaml`. Directory may be modified, but file
name can't.
Please make sure that user, under which supla-device will be started, has write
access to the `var/lib/supla-device` location. I.e. by calling:

    sudo mkdir -p /var/lib/supla-device
    sudo chown supla_user /var/lib/supla-device
    sudo chmod 700 /var/lib/supla-device

The application creates these persistent files with owner-only permissions
(`0600`): `guid_auth.yaml`, `config_storage.bin`, `state.bin`, and
`last_state.txt`.

When rewriting these files, the application also restricts existing file
permissions to `0600`.

`config_storage.bin` stores runtime configuration in binary form, separately
from the input YAML configuration file. It is rewritten when configuration
changes are committed.

Failed delayed configuration saves are retried every five seconds. SIGINT,
SIGTERM, SIGHUP and SIGQUIT request termination even when delivered to a worker
thread. Shutdown uses the SDK's shared reset/stop preparation: element reset
callbacks, state storage, configuration commit and network teardown. A normal
stop exits with status 0; a failed final configuration commit exits with status 1.
Software reset retains its existing status 1 exit. Legacy configuration backends
can keep overriding `commit()`; backends that report write errors override
`commitWithResult()`.

Adjust "supla_user" to your user name.

`last_state.txt` contains the last runtime "last state" log (similar to
"last state" log available on web interface for i.e. ESP8266 devices). It is
rewritten on each startup.

The application will fail to start when it doesn't have access to this location.

The location for these files may be modified by providing `state_files_path` in
your config YAML file.

## Example supla-device.yaml config file

Example config file is available in `extras/examples/linux/supla-device.yaml`.
Please copy it and adjust to your needs.
If you are not familiar with YAML format, please check some examples online
before you start. Data is case sensitive and indentation is important.

## Config file parameters

### Generic configuration

#### Parameter `name`

Device name with which it registers to Supla Server.
Parameter is optional.

Example:

    name: My fancy device

#### Parameter `manufacturer_id`

Sets the manufacturer identifier sent in the device registration header.
Parameter is optional. Default value is `0`.
Allowed values are integers from `0` to `32767`. Values other than `0` are
reserved for official Supla products.

#### Parameter `product_id`

Sets the product identifier sent in the device registration header.
Parameter is optional. Default value is `0`.
Allowed values are integers from `0` to `32767`. Values other than `0` are
reserved for official Supla products.

#### Parameter `log_level`

Use it to change log level to different value.
Parameter is optional. Default log level is `info`.
Allowed values: `info`, `debug`, `verbose`, `warning`, `error`

Example:

    log_level: debug

#### Parameter `proto_verbose_log`

Enables insecure low-level SRPC packet logging.
When turned on, protocol dumps may include secrets and raw payloads.
Parameter is optional. Default value is `false`.

Example:

    proto_verbose_log: true

#### Parameter `state_files_path`

Defines location where supla-device will read/write GUID, AUTHKEY and
`config_storage.bin`, `last_state.txt`, and `state.bin`.
Parameter is optional. Default value is: `var/lib/supla-device` (relative path).
Allowed values: any valid relative or absolute path where supla-device will have
proper rights to write and read files.
Please put path in double quotes.

Example:

    state_files_path: "/home/supla_user/.supla-device"

#### Parameter `security_level`

Defines if Supla server certificate should be validated against root CA.
Values:
 - 0 - Supla root CA is used for validation (default).
 - 2 - skip certificate validation (not recommended).
Value `1` (custom CA) is not supported by sd4linux and causes a configuration
error.
Parameter is optional. Default value 0.

Example:

    security_level: 0

### Supla server connection

Below parameters should be defined under `supla` key (as in examples below).
sd4linux always uses the TLS connection on port `2016`; the port is fixed and is
not configurable in YAML.

#### Parameter `server`

Defines Supla server address.
Mandatory.

#### Parameter `mail`

Defines mail address which is used for user account on Supla Server.
Mandatory.

#### Parameter `proto`

Defines the SUPLA protocol version used by sd4linux.
Parameter is optional. Default value is `27`.
Effective values are in the range `23`–`30`.
Values below `23` are raised to `23`, and values above `30` are capped at `30`
by the implementation.

Example:

    supla:
      server: svr12.supla.org
      mail: user@my_mail_server.com
      proto: 27

### MQTT broker connection

Below parameters should be defined under `mqtt` key (as in examples below).
Required if using [`MQTT` as source](#parsed-channel-source-parameter) or
output.

#### Parameter `host`

Defines MQTT broker address (IP or host name).
Mandatory.

#### Parameter `port`

Defines MQTT broker port to which device should connect to. This application
can use SSL/TLS encrypted connection. Parameter is optional. The default is
`1883` when `use_ssl` is `false` and `8883` when `use_ssl` is `true`. An
explicit `port` value overrides these defaults, including custom TLS ports.
Port `8883` requires `use_ssl: true`; `use_ssl: false` with this port is rejected.
The port never enables TLS implicitly.

#### Parameter `username`

Defines username which is used for user account on MQTT broker.
Parameter is optional - default value: "".

#### Parameter `password`

Defines password which is used for user account on MQTT broker.
Parameter is optional - default value: "".

#### Parameter `client_name`

Defines unique id for this client device.
Parameter is optional - default value: hostname.

#### Parameter `use_ssl`

Defines whether an encrypted SSL/TLS connection is to be used.
Mandatory boolean whenever an MQTT source or output is used, including named
sources and references through `use`. Set explicitly to `true` or `false`.

#### Parameter `verify_ca`

Defines whether the MQTT broker certificate and host name are to be verified.
Mandatory boolean when `use_ssl: true`; there is no implicit choice.
With `use_ssl: false`, this parameter is not required. Explicit `false` keeps
TLS encryption without verifying the broker identity and logs an INSECURE
warning. Explicit `true` enables verification using system CAs or `ca_file`.

Incomplete configurations and invalid boolean types are rejected at startup,
before the MQTT client is created or connects. Existing MQTT configurations
must add `use_ssl`, and TLS configurations must also add `verify_ca`.
Configurations that do not use MQTT are unaffected.

#### Parameter `ca_file`

Defines the location of the CA certificate file that will be
used to verify the MQTT broker certificate.
Parameter is optional - default value: "".

Example (no SSL/TLS, anonymous):

    mqtt:
      host: mqtt.example.org
      port: 1883
      client_name: sl4d_client_001
      use_ssl: false

Example (TLS with CA and host-name verification):

    mqtt:
      host: mqtt-ssl.example.org
      port: 8883
      username: my_username
      password: my_s3cr3t-PSWD
      client_name: sl4d_client_001
      use_ssl: true
      verify_ca: true

If the server is trusted but its certificate is self-signed or its CA is not in
the system's trusted certificate store, we can use a PEM file with the certificate
path and specify the file location as `ca_file`.

      ca_file: ca_chain.pem

Example (TLS without certificate verification, explicitly chosen by the operator):

    mqtt:
      host: mqtt-ssl.example.org
      use_ssl: true
      verify_ca: false

This encrypts traffic but does not authenticate the broker. It is vulnerable to
an attacker impersonating the broker; use verification whenever possible.

# Supla channels configuration

Channels are defined as YAML array under `channels` key. Each array element
starts with `-` and should have proper indentation.

Order of channels is important. First channel will get number 0, second 1, etc.
and will be registered in Supla server with those numbers. In Supla,
device is not allowed to change order of channels, nor to change channel type,
nor to remove channel. If you do so, device will not be able to register on
Supla server and will have "Channel conflict" error (visible in logs and in
`last_state.txt` file). In such case you will have to remove device from Supla
Cloud with all measurement history and configuration, and register it again.

It is ok to add channels later at the end of the list.

Currently only limited number of channels are supported. Please let us know
if you need something more.

Relay channels and `ActionTriggerParsed` can opt in to the native weekly
schedule with `weekly_schedule: true`. It defaults to `false`. For relays, use
a function that supports schedules, such as `light_switch` or `power_switch`.
After enabling it, the channel advertises weekly schedule support to Supla
Cloud, where you can configure the schedule.
The default ActionTrigger programs are unlocked and locked, with no time slots
assigned.

    - type: VirtualRelay
      default_function: light_switch
      weekly_schedule: true

    - type: ActionTriggerParsed
      name: scheduled_actions
      weekly_schedule: true

Supported channel types:
* `VirtualRelay` - related class `Supla::Control::VirtualRelay`
* `CmdRelay` - related class `Supla::Control::CmdRelay`
* `CustomRelay` - related class `Supla::Control::CustomRelay`
* `CmdValve` - related class `Supla::Control::CmdValve`
* `CmdRollerShutter` - native shutter and blind control via commands, with optional state output.
* `Fronius` - related class `Supla::PV::Fronius`
* `SolarEdge` - related class `Supla::PV::SolarEdge`
* `Afore` - related class `Supla::PV::Afore`
* `ThermometerParsed` - related class `Supla::Sensor::ThermometerParsed`
* `ThermHygroMeterParsed` - related class `Supla::Sensor::ThermHygroMeterParsed`
* `ImpulseCounterParsed` - related class `Supla::Sensor::ImpulseCounterParsed`
* `ElectricityMeterParsed` - related class `Supla::Sensor::ElectricityMeterParsed`
* `BinaryParsed` - related class `Supla::Sensor::BinaryParsed`
* `ActionTriggerParsed` - related class `Supla::Control::ActionTriggerParsed`
* `HumidityParsed` - related class `Supla::Sensor::HumidityParsed`
* `PressureParsed` - related class `Supla::Sensor::PressureParsed`
* `WindParsed` - related class `Supla::Sensor::WindParsed`
* `RainParsed` - related class `Supla::Sensor::RainParsed`
* `GeneralPurposeMeasurementParsed` - related class `Supla::Sensor::GeneralPurposeMeasurement`
* `GeneralPurposeMeterParsed` - related class `Supla::Sensor::GeneralPurposeMeter`
* `WeightParsed` - related class `Supla::Sensor::Weight`
* `DistanceParsed` - related class `Supla::Sensor::Distance`
* `ContainerParsed` - related class `Supla::Sensor::ContainerParsed`
* `Hvac`, `HvacRemote`, `CustomHvac` - related class `Supla::Control::HvacBase`
* `CustomChannel` - supports arbitrary channel type
* `RgbCctParsed` - native PWM lighting (`LightingPwmBase`), with optional duty-cycle output and local buttons.
* `RgbCctRemote` - logical commands and feedback for external lighting controllers.

Example channels configuration (details are explained later):

    channels:
      - type: VirtualRelay
        name: vr1 # optional, can be used as reference for adding actions (TBD)
        initial_state: on

      - type: VirtualRelay
        name: vr2
        initial_state: restore

    # CmdRelay with state kept in memory and stored in storage
      - type: CmdRelay
        name: command_relay_1
        initial_state: restore
        cmd_on: "echo 1 > command_relay_1.out"
        cmd_off: "echo 0 > command_relay_1.out"

    # CmdRelay with state read from data source
      - type: CmdRelay
        name: command_relay_2
        cmd_on: "echo 1 > command_relay_1.out"
        cmd_off: "echo 0 > command_relay_1.out"
        source:
          type: Cmd
          command: "cat in_r2.txt"
        parser:
          type: Simple
          refresh_time_ms: 1000
        state: 0

    # Single phase Fronius inverter
      - type: Fronius
        ip: 192.168.1.7
        port: 80
        device_id: 1
        device_type: 0

    # Three phase Fronius inverter
      - type: Fronius
        ip: 192.168.1.7
        port: 80
        device_id: 1
        device_type: 1

    # Three phase Fronius meter
      - type: Fronius
        ip: 192.168.1.7
        port: 80
        device_id: 0
        device_type: 2

    # SolarEdge inverter
      - type: SolarEdge
        api_key: your_api_key
        site_id: your_site_id
        inverter_serial_number: your_inverter_serial_number

      - type: Afore
        ip: 192.168.1.17
        port: 80
    # login_and_password is base64 encoded "login:password"
    # You can use any online base64 encoder to convert your login and password,
    # i.e. https://www.base64encode.org/
    login_and_password: "bG9naW46cGFzc3dvcmQ="

      - type: ThermometerParsed
        name: t1
        temperature: 0
        multiplier: 1
        parser:
          name: parser_1
          type: Simple
          refresh_time_ms: 200
        source:
          name: s1
          type: File
          file: temp.txt

      - type: ThermometerParsed
        name: t2
        temperature: 3
        multiplier: 1
        parser:
          use: parser_1

      - type: ImpulseCounterParsed
        name: i1
        counter: total_m3
        multiplier: 1000
        source:
          type: File
          file: "/var/log/wmbusmeters/meter_readings/water.json"
        parser:
          type: Json

      - type: ElectricityMeterParsed
        parser:
          type: Json
        source:
          type: File
          file: tauron.json
        phase_1:
          - voltage: voltage_at_phase_1_v
            multiplier: 1
          - fwd_act_energy: total_energy_consumption_tariff_1_kwh
            multiplier: 1
          - rvr_act_energy: total_energy_production_tariff_1_kwh
            multiplier: 1
          - power_active: current_power_consumption_kw
            multiplier: 1000
          - rvr_power_active: current_power_production_kw
            multiplier: 1000
        phase_2:
          - voltage: voltage_at_phase_2_v
            multiplier: 1
          - fwd_act_energy: total_energy_consumption_tariff_2_kwh
            multiplier: 1
          - rvr_act_energy: total_energy_production_tariff_2_kwh
            multiplier: 1
        phase_3:
          - voltage: voltage_at_phase_3_v
            multiplier: 1

      - type: ThermometerParsed
        temperature: 0
        source:
          type: Cmd
      # call sensors, take line with word "temp3", split it on ":" and return second
      # value
          command: "sensors | grep temp3 | cut -d : -f2"
        parser:
          type: Simple

      - type: BinaryParsed
        state: 1
        default_function: mail
        parser:
          use: parser_1

      - type: BinaryParsed
        state: 1
        state_on_values: [1, true, "ON"]
        parser:
          type: Json
          refresh_time_ms: 1000
        source:
          type: File
          file: bs01.json

      - type: ThermHygroMeterParsed
        name: th1
        source:
          type: File
      # use file "temp_humi.txt" from current folder
          file: "temp_humi.txt"
        parser:
          type: Simple
          refresh_time_ms: 200
      # temperature is read from first line of txt file
        temperature: 0
      # humidity is read from second line of txt file
        humidity: 1
        multiplier_temp: 1
        multiplier_humi: 1
        battery_level: 2
        multiplier_battery_level: 100
        # Optional channel-state values can be mapped from this same parser:
        # wifi_rssi: 3                    # signed dBm
        # wifi_signal_strength: 4         # 0..100 percent
        # bridge_signal_strength: 5       # 0..100 percent
        # switch_cycle_count: 6           # unsigned integer
        # battery_level_applies_to_whole_device: true

    # with MQTT source/output
    - type: ThermometerParsed
      temperature: temperature
      multiplier: 1
      parser:
        type: Json
        refresh_time_ms: 200
      source:
        type: MQTT
        state_topic: "sd4l/sensors/temp/0/state"

    - type: ThermHygroMeterParsed
      temperature: temperature
      humidity: humidity
      multiplier_temp: 1
      multiplier_humi: 1
      parser:
        type: Json
        refresh_time_ms: 200
      source:
        type: MQTT
        state_topic: "sd4l/sensors/temphum/0/state"

    - type: ThermHygroMeterParsed
      name: th5
      temperature: 0
      humidity: 1
      multiplier_temp: 1
      multiplier_humi: 1
      parser:
        type: Simple
        refresh_time_ms: 200
      source:
        type: MQTT
        state_topic: "sd4l/sensors/temphum/2/state"
        sub_topics: [temperature, humidity]

    - type: BinaryParsed
      state: state
      parser:
        type: Json
        refresh_time_ms: 1000
      source:
        type: MQTT
        state_topic: "sd4l/sensors/binary/4/state"

    - type: BinaryParsed
      state: state
      state_on_values: ["connect"]
      parser:
        type: Json
        refresh_time_ms: 1000
      source:
        type: MQTT
        state_topic: "sd4l/sensors/binary/2/state"

    - type: CustomRelay
      name: custom_relay_1
      state: state
      set_state: 0
      turn_on_payload: 1
      turn_off_payload: 0
      source:
        type: File
        file: "state0.json"
      parser:
        type: Json
        refresh_time_ms: 1000
      output:
        type: Cmd
        command: "echo %d > custom_relay_1.out"
      payload:
        type: Simple

    - type: CustomRelay
      name: custom_relay_2
      state: state
      set_state: 0
      turn_on_payload: "ON"
      turn_off_payload: "OFF"
      source:
        type: MQTT
        state_topic: "sd4l/sensors/binary/2/state"
      parser:
        type: Json
        refresh_time_ms: 1000
      output:
        type: MQTT
        control_topic: "sd4l/relays/2/set"
      payload:
        type: Simple

    - type: CustomRelay
      name: custom_relay_3
      state: state
      set_state: state
      turn_on_payload: "ON"
      turn_off_payload: "OFF"
      source:
        type: MQTT
        state_topic: "sd4l/relays/2/state"
      parser:
        type: Json
        refresh_time_ms: 1000
      output:
        type: MQTT
        control_topic: "sd4l/relays/2/state"
      payload:
        type: Json

    - type: Hvac
      name: thermostat_1
      cmd_on: "echo 'true' > /run/shm/hvac.floor.Hallway && /home/pi/check_heating"
      cmd_off: "echo 'false' > /run/shm/hvac.floor.Hallway && /home/pi/check_heating"
      main_thermometer_channel_no: 10

    - type: CustomHvac
      name: thermostat_2
      turn_on_payload: 1
      turn_off_payload: 0
      output:
        type: MQTT
        control_topic: "thermostat/2"
      payload:
        type: Simple
      main_thermometer_channel_no: 1

      # CmdValve example. It will write 'open' or 'close' to command_valve.out
      # file on each open/close request (i.e. from server).
      # State is read from valve_state.txt file from the first line (state: 0)
      - type: CmdValve
        name: command_valve
        cmd_open: "echo 'open' > command_valve.out"
        cmd_close: "echo 'close' > command_valve.out"
        state: 0
        source:
          type: Cmd
          command: "cat valve_state.txt"
        parser:
          type: Simple
          refresh_time_ms: 200

    - type: CustomChannel
      initial_caption: "Custom channel"
      channel_type: 1000
      default_function_number: 80
      value: 01 00 00 00 00 00 00 00

  - type: CmdRollerShutter
    cmd_up_on: "echo 1 >> up.txt"
    cmd_up_off: "echo 0 >> up.txt"
    cmd_down_on: "echo 1 >> down.txt"
    cmd_down_off: "echo 0 >> down.txt"
    initial_caption: "Cmd RS"
    battery_level: 0
    parser:
      type: Simple
      refresh_time_ms: 200
    source:
      type: File
      file: rs_battery.txt

There are some new classes (compared to standard non-Linux supla-device) which
names end with "Parsed" word. In general, those channels use `parser` and
`source` functions to get some data from your computer and put it to that
channel.

More examples can be found in subfolders of `extras/examples/linux`.

### Common parameters

All channels accept the following parameters:
`initial_caption` - allows to define initial caption for channel.
`default_function_number` - numeric `SUPLA_CHANNELFNC_*` value used as the
initial channel function.
`channel_number` - optional channel number override. Allowed values are from
`0` to `127`; explicitly configured channel numbers must be unique. Duplicate
channel numbers cause a configuration error.
`icon_id` - optional default icon identifier, from `0` to `255`. The server
applies this value when the channel has no icon configured yet.

### VirtualRelay

`VirtualRelay` is pretending to be a relay channel in Supla. You can turn it on
and off from Supla App, etc.

It is virtual, because it doesn't control anything - it just keeps state that
was set on it.

There are three optional parameters:
`name` - name of channel in YAML file - it doesn't have any functional meaning
so far.
`initial_state` - allows to define what state should be set on relay when
supla-device application is started. Following values are allowed:
on, off, restore.
"off" is default value.
"restore" will use state storage file to keep and restore relay state.
`default_function` - initial relay function. Accepted values are
`gateway_lock`, `gate`, `garage_door`, `door_lock`, `power_switch`,
`light_switch`, and `staircase_timer`. `default_function_number` can be used
instead when a numeric function identifier is more convenient.

For example, a virtual light switch exposes native weekly schedule support:

    channels:
      - type: VirtualRelay
        default_function: light_switch

### CmdRelay

`CmdRelay` is pretending to be a relay channel in Supla. It is very similar to
`VirtualRelay`, however additionally it allows to configure Linux command to
be executed on every turn on/off action.

`CmdRelay` accepts the same parameters as `VirtualRelay`. Additionally it supports
two extra configuration options:
`cmd_on` - command to be executed on turn on.
`cmd_off` - command to be executed on turn off.

When `CmdRelay` is added without `state` parameter, then it will use internal
memory to keep its state, which will be always consistent with last executed
action on relay channel. Such state can be saved to Storage.

Another option for `CmdRelay` is to define `state` parameter. When `state`
parameter is defined, it requires to use `Parser` instance (and underlying `Source`)
which is used to read state of this relay channel. It works exactly the same as
for `BinaryParsed` channel. So you can define data source as file or command and
use any available `Parser` to read your relay state. Please remember to keep
state refresh rate at reasonable level (i.e. fetching data remotely every
100 ms may not be the best idea :) ).

Parameter `offline_on_invalid_state` set to `true` will change channel to "offline"
when its state is invalid (i.e. source file wasn't modified for a long time, or
value was set to -1).

Parameter `state_on_values` allows to define array of integers, bools or strings, which are interpreted
as state "on". I.e. `state_on_values = [3, "connect", "online"]` will set channel to "on"
when state is `3`, `"connect"` or `"online"`. Otherwise, it will set channel to "off" with exception to
value -1 which is used as invalid state. The default values for `state_on_values` are used. In addition 
to the value `1`, the following values will be treated as state on: `true`, `"ON"`, `"On"`, `"on"`, `"Y"`,
`"YES"`, `"Yes"` and `"yes"`.

Parameter `action_trigger` allows to use `ActionTriggerParsed` channel to send actions
to Supla server depending on channel state (or value). Example:

    action_trigger:
      - use: at1
      - on_state: [1, 0]
      - on_state: [2, 1]

Exact values and configuration is explained in `ActionTriggerParsed` section.
Parameter `use: at1` indicates which `ActionTriggerParsed` instance should be used
to send actions. "at1" is a name of `ActionTriggerParsed` instance.

### CmdValve

`CmdValve` is a channel which allows to control a valve using a Linux command.

`CmdValve` requires the following parameters:
`cmd_open` - command executed when valve should open,
`cmd_close` - command executed when valve should close,
`state` - state of the valve based on `source` and `parser` configuration.

### CmdRollerShutter

`CmdRollerShutter` is a channel which allows to control a roller shutter using a Linux command.

`CmdRollerShutter` requires the following parameters:
`cmd_up_on` - command executed when roller shutter should go up,
`cmd_up_off` - command executed when roller shutter should stop going up,
`cmd_down_on` - command executed when roller shutter should go down,
`cmd_down_off` - command executed when roller shutter should stop going down.

`CmdRollerShutter` is a "Parsed" channel, so it allows to use `parser` and
`source` configuration with `battery` settings.

`output` optionally publishes actual runtime state through `File`, `Cmd`
or `MQTT`. `payload` defaults to `{type: Json}`. Specify `{type: Simple}` for one
value per line in the order below, with booleans encoded as `0` or `1`.
`Cmd` receives the complete payload as one argument. MQTT publishes it as
one message.

| Field | Meaning |
| --- | --- |
| `position` | `0` open, `100` closed, `-1` unknown. |
| `tilt` | `0` at the up end of tilting, `100` at the down end, `-1` unknown or unavailable. |
| `direction` | `0` stopped, `1` down, `2` up. |
| `target_position` | `0`–`100`, `-1` unknown, `-2` stop, `-3` move up, `-4` move down. |
| `target_tilt` | `0`–`100`, `-1` unknown or unavailable. |
| `tilt_enabled` | The active function has tilt. |
| `calibrated` | The native controller considers its position calibrated. |
| `calibration_requested` | Calibration is pending and can start with the current settings. |
| `calibration_in_progress` | Calibration is running. |
| `calibration_failed` | The native controller reports a calibration failure. |
| `calibration_lost` | The native controller reports loss of calibration. |

These are positions tracked by the native timing algorithm. A configured
tilt function can have an unknown tilt. Check the calibration fields even when
a position is present.

`output_interval_ms` sets the minimum time between output attempts. It
defaults to `250` and accepts `10`–`60000` when an output is configured.
The first iteration sends the initial or restored state. Later it sends only
changes, including movement samples and the final stopped state. A failed
output is retried with the latest state at the configured interval. The four
motor commands work independently of the optional state output.

Each motor command runs synchronously with a `motor_command_timeout_ms`
limit (default `1000`, allowed `10`–`10000`). Use short foreground commands
that exit with status zero only after completing the operation. A timeout
terminates the command's process group. A failed motor command cancels the
target, marks the position unknown and reports a motor fault. A failed
`OFF` blocks the next `ON` in that operation. A new movement command checks
the opposite output again before starting. While a motor command runs, it
can delay the other timer callbacks.

For a new shutter, `opening_time_ms` and `closing_time_ms` can provide both
initial travel times (`1`–`600000` ms each). With neither set, the native
defaults apply. To configure tilt timing in YAML, select a tilt function
with `default_function_number` (`900` for a facade blind) and supply both
`tilting_time_ms` (`1`–`600000`) and `tilt_control_type` (`1` stays in position
while tilting, `2` changes position while tilting, `3` tilts only when fully
closed). For modes `1` and `3` the tilt time must be shorter than both
travel times. Native saved settings and remotely configured times take
precedence. Calibrate before using percentage targets on a new device.
See [shutter_state.yaml](shutter_state.yaml) for a shutter and a facade blind
that log motor commands and publish their state to separate files.

### Channel availability

`availability` reads the channel's SUPLA status from a parser. A scalar uses
the channel's parser. Use a JSON field name or JSON Pointer for `Json`, or a
zero-based index for `Simple`. To read availability from a separate named
parser, specify both `parser` and `field`:

```yaml
  - type: VirtualRelay
    availability:
      parser: boiler_status
      field: /status
```

The parser can report an integer, a string containing its single-digit code,
or one of the following names:

| Code | Name |
| --- | --- |
| 0 | `online` |
| 1 | `offline` |
| 2 | `online_but_not_available` |
| 3 | `offline_remote_wakeup_not_supported` |
| 4 | `firmware_update_ongoing` |

When the availability source disconnects, the channel reports `offline`.
If the source is connected and the field is missing or invalid, the channel
reports its normal status. On a two-channel element the setting applies to both
channels. The setting changes the channel state used by SUPLA reports, the
MQTT bridge, and local automation. A valid availability reading takes
precedence over automatic online/offline updates from the value parser.

### Hvac

`Hvac` is a local thermostat. It calculates heating or cooling demand and
switches its outputs on and off.

Required parameters:

`main_thermometer_channel_no` - channel number of a main thermometer channel for this HVAC device,
`cmd_on` - command executed when thermostat starts heating or cooling,
`cmd_off` - command executed when thermostat stops heating or cooling.

Optional parameters:

`cmd_on_secondary` and `cmd_off_secondary` - commands for the secondary heating
or cooling output. They are required when `default_function` is `heat_cool`.
`aux_thermometer_channel_no` - channel number of an auxiliary thermometer,
`binary_sensor_channel_no` - channel number of a binary sensor used by HVAC.
`default_function` - default HVAC function. Supported values are `heat`, `cool`,
`heat_cool`, `dhw`, and `diff`.

### Fronius

`Fronius` reads data from a Fronius inverter or meter over HTTP.

Required parameter: `ip` - inverter IP address.
Optional parameters: `port` (default `80`), `device_id` (default `1`), and
`device_type` (default `0`). Supported device types are `0` (single-phase
inverter), `1` (three-phase inverter), and `2` (three-phase meter).

### SolarEdge

`SolarEdge` reads data from the SolarEdge monitoring API.

Required parameters: `api_key`, `site_id`, and `inverter_serial_number`.
The Linux client also requires a configured system clock.

### Afore

`Afore` reads data from an Afore inverter over HTTP.

Required parameters: `ip` and `login_and_password`. The latter is Base64-encoded
`login:password` text. Optional parameter: `port` (default `80`).

## Output channels which publish payloads

### `output` parameter
`output` specifies where supla device will publish data for `payload` to change 
channel state. It must be defined as a channel sub-element.

`output` have one common mandatory parameter `type` which defines type
of the used output. There is also an optional `name` parameter. If you name your
output, then it can be reused by multiple channels.

There are three supported output types:
1. `File` - use file as an output. File name is provided by `file` parameter
2. `Cmd` - use Linux command line as an output. Command is provided by `command`
   field.
3. `MQTT` - publish to an MQTT broker. The mandatory `control_topic` parameter
   specifies the topic. Optional `qos` selects the MQTT publish QoS, defaults
   to `0`, and accepts values from `0` to `2`. Other values cause a
   configuration error.

`Cmd` uses a trusted command template executed by POSIX `/bin/sh`. Use portable
POSIX shell syntax in the template; trusted redirections, pipelines, `&&`,
`||`, command substitutions, variables and command sequences remain supported.
The template supports `{}`, `%s`, and `%d`. Placeholder selection is ordered as
`{}`, then `%s`, then `%d`, and only the first placeholder of the selected type
is replaced. Ambiguous unsupported constructs, such as heredocs, arithmetic
expansion, or comments in a no-placeholder fallback, are rejected.

The payload is passed to `/bin/sh -c` as process arguments, not inserted into
the command text and not shell-quoted into that text. For a scalar payload the
replacement is a positional parameter (`$1`), and when there is no placeholder
the command receives a safely appended `"$1"`. A `vector<int>` is passed as a
list of separate positional arguments and uses `"$@"` (including when no
placeholder is present). Payload data is therefore never interpreted as shell
syntax; shell operators in the payload are ordinary argument characters.

### `payload` parameter
`payload` converts channel state change values to the values to be published to 
a predefined `output`. I.e. in CustomRelay turn on/off commands are published
to the `output` in format defined by `payload` based on the `set_state`. Then
`turn_on_payload` and `turn_off_payload` are written to the `output`.

There are two templates defined:
1. `Simple`
2. `Json`

### CustomRelay

`CustomRelay` is pretending to be a relay channel in Supla. It is very similar to `VirtualRelay`,
but additionally allows you to configure publishing state according to a sub elements `payload` 
to a specific `output` with each turn on/off action. Currently, there are 2 templates available: 
`Simple` and `Json`, for which there are 3 outputs: `File`, `Cmd` and `MQTT`.\
Templates are functionally similar to parsers and outputs are functionally similar to sources.

`CustomRelay` requires `output` and `payload` parameters. It accepts the same
state-related parameters as `CmdRelay`: `initial_state`, `state`,
`state_on_values`, `offline_on_invalid_state`, and `action_trigger`.
`initial_state` accepts `on`, `off`, or `restore`. Without `state`, the relay
uses its internal state.

It supports the following payload options:\
`set_state` - field name used by a `Json` payload. It is required for `Json` and
optional for `Simple`, which publishes the raw value.\
`turn_on_payload` - value to be published on turn on,\
`turn_off_payload` - value to be published on turn off.

### HvacRemote

`HvacRemote` connects SUPLA to a thermostat that regulates temperature itself.
Provide a `parser` for device feedback, an `output` for desired settings, and
`main_thermometer_channel_no` for the thermostat's temperature channel.

Use `default_function: heat` (the default), `cool`, or `heat_cool`. For a
heating output, choose `heating_opening` for 0–100% feedback or
`heating_active` for binary feedback. A cooling output uses `cooling_active`.
Binary feedback uses 0 and 1. A malformed field leaves the last valid output
reading in place. Use a JSON key or pointer for `Json`, or a zero-based line
index for `Simple`.
When the feedback source disconnects, the channel goes offline and keeps its
last valid output reading. A valid `availability` reading takes precedence.

The optional fields `mode`, `setpoint_heat`, and `setpoint_cool` map the
settings read back from the thermostat. Modes are `off`, `heat`, `cool`,
and `heat_cool`. Temperatures are in degrees Celsius. The first complete
readback and subsequent device-side changes update the SUPLA channel without
sending the same settings back. With no settings feedback configured,
sd4linux sends settings when the SUPLA mode or setpoint changes.

The output receives one JSON object per change, for example
`{"mode":"heat","setpoint_heat":21.5}`. The object includes the setpoints
relevant to the mode when they are set.

For app or server testing, use a file as the source and a separate file for
outgoing settings. In this example, channel 0 is an existing thermometer.

```yaml
  - type: HvacRemote
    main_thermometer_channel_no: 0
    source:
      type: File
      file: hvac-test.txt
    parser:
      type: Simple
      refresh_time_ms: 250
    output:
      type: File
      file: hvac-command.json
    heating_opening: 0
    availability: 1
```

Write `35` on the first line of `hvac-test.txt` and `online` on the second.
Edit either line while sd4linux is running. Changes made in the SUPLA app
appear in `hvac-command.json`.

### CustomHvac

`CustomHvac` is `Hvac` channel with `output` support.

`CustomHvac` requires `output`, `payload`, and
`main_thermometer_channel_no` parameters. It accepts the following additional
options:\
`turn_on_payload` - value to be published on turn on,\
`turn_off_payload` - value to be published on turn off,\
`set_state` - field name used by a `Json` payload. For a `Simple` payload,
omit `set_state` because the output is the raw value,\
`aux_thermometer_channel_no` - channel number of an auxiliary thermometer,\
`binary_sensor_channel_no` - channel number of a binary sensor used by HVAC,\
`default_function` - default HVAC function: `heat`, `cool`, `heat_cool`, `dhw`,
or `diff`.

For example, with `payload.type: Json` and `set_state: state`, the output is
`{"state": "1"}` when the HVAC output is enabled and `{"state": "0"}` when it
is disabled.

### CustomChannel

`CustomChannel` can be used to send any value with any channel type (mainly for testing).

`CustomChannel` accepts configuration options:\
`channel_type` - int value representing channel type,\
`default_function_number` - int value representing default function number for this channel type.
`value` - 8 B hex string representing value to be published, for example "01 00 00 00 00 00 00 00". First value corresponds with value[0] and so on.

### RgbCctParsed

`RgbCctParsed` uses the native PWM lighting channel type
`SUPLA_CHANNELTYPE_DIMMERANDRGBLED`. `layout` selects the default native
function and the available physical output count. As on `LightingPwmLeds`,
the channel also advertises functions in the table that need fewer outputs.
When the active function changes, the receiver must apply slots in the order
for that function.

| YAML `layout` | Active outputs | Slot order |
| --- | ---: | --- |
| `dimmer` | 1 | white |
| `cct` | 2 | warm white, cold white |
| `rgb` | 3 | red, green, blue |
| `rgbw` | 4 | red, green, blue, white |
| `rgbcct` | 5 | red, green, blue, warm white, cold white |
| 2×CCT | 2 per channel | Two `layout: cct` entries, one per independently controlled pair |

Omitting `layout` keeps the previous RGB+CCT default and full set of native
functions. With an explicit layout, `default_function_number` can select a
compatible initial function. Each half of a 2×CCT installation uses a
distinct output or MQTT topic. There is no single native 2×CCT function.

* `pwm_resolution_bits` defaults to `10` and accepts `1`–`15`. Duty cycles
  are integers from `0` through `max_pwm` (`2^bits - 1`).
* `fade_effect_ms` sets the native fade duration in ms (default `500`,
  `0` for immediate changes).
* `initial_state` selects `restore` (default), `on` or `off`, using native
  startup and brightness behavior.
* `output` is optional. `File`, `Cmd` and `MQTT` support the PWM state
  payload. `payload: {type: Json}` is the default. `{type: Simple}` sends
  seven lines with the five PWM slots, active output count, and maximum
  PWM value in that order. With `Cmd`, the complete payload is one argument.
* `output_interval_ms` sets the minimum time between output attempts.
  It defaults to `250` and accepts `10`–`60000` when an output is configured.

Example JSON payload for CCT at 10-bit resolution:

```json
{"pwm":[612,411,0,0,0],"active_outputs":2,"max_pwm":1023}
```

Each publication includes all five slots. Slots beyond `active_outputs`
are always zero so the receiver can turn off outputs left over from a
previous layout. A disabled channel publishes zeros with `active_outputs: 0`.
Treat the payload as a complete snapshot and assign all physical slots
as one update. The native SDK calculates the PWM values using the configured
brightness, color, white temperature and fade.

The fast timer keeps the latest snapshot. The main loop sends the initial
frame and any changes, coalescing intermediate fade values. The final changed
frame remains pending until it can be sent, including after an output failure.
File and MQTT outputs suit frequent updates. A `Cmd` output runs one command
per published frame and waits for it in the main loop. Use a short-running
command and a longer interval for command-based consumers.

See [pwm_lighting.yaml](pwm_lighting.yaml) for all layouts, both payload
formats, File and Cmd outputs, and a local button. To publish the PWM
snapshot to a broker, use the existing [MQTT configuration](#mqtt-broker-connection)
and replace the channel's `output` with:

```yaml
output: {type: MQTT, control_topic: lights/dimmer/pwm, qos: 1}
```

### RgbCctRemote

Use `RgbCctRemote` when the external controller handles its own dimming,
color mixing and transitions. `RgbCctParsed` publishes native PWM duty
cycles. `RgbCctRemote` sends a complete logical command for the current
function. Both use the same native channel type, layout selection, local
actions and button attachment.

| Parameter | Meaning |
| --- | --- |
| `layout` | `dimmer`, `cct`, `rgb`, `rgbw`, or `rgbcct` (default). As with `RgbCctParsed`, the channel supports functions that use fewer outputs. |
| `default_function_number` | Optional native function within the layout's capabilities. |
| `initial_state` | `restore` (default), `on`, or `off`. With feedback, startup adopts valid external settings. In output-only mode, explicit `on` or `off` is sent at startup, and `restore` waits for a new local command. |
| `output` | Required. Use `File`, `Cmd`, or `MQTT`. |
| `payload` | `{type: Json}` (default) or `{type: Simple}`. A `Cmd` output receives the full payload as one argument. |
| `source`, `parser` | Optional feedback. Map each desired field with a JSON key, JSON Pointer, or zero-based Simple line index. |
| `output_interval_ms` | Minimum interval between publication attempts, default `100`, range `10`–`10000`. Fast changes coalesce to the latest request. |
| `sync_timeout_ms` | Retry and feedback window starting at the first output attempt, default `2000` or `output_interval_ms` if larger. Set it between `output_interval_ms` and `60000`. Use a window longer than the external controller's transition and parser refresh interval. |
| `availability` | Optional [generic override](#channel-availability). Applies to both feedback and output-only operation. |

The table gives the exact output names and Simple line order. Fields for inactive
parts of the layout are omitted and consume no lines. Feedback mappings are
optional and may use different input names. Every mapped field applicable to
the active function must be valid in the same sample.

| Field | Range | Applicable layout |
| --- | --- | --- |
| `state` | JSON boolean or Simple `0`/`1`. Feedback also accepts `on`/`off`, `true`/`false`, and `0`/`1` as text. | All |
| `white_brightness` | Integer `0`–`100` percent | Dimmer, CCT, RGBW, RGB+CCT |
| `white_temperature` | Integer `0`–`100`. `0` is warm and `100` is cold. | CCT, RGB+CCT |
| `rgb_brightness` | Integer `0`–`100` percent | RGB, RGBW, RGB+CCT |
| `red`, `green`, `blue` | Integers `0`–`255`, in that order | RGB, RGBW, RGB+CCT |

Zero brightness switches that part off. Feedback with `state: false`
reports both parts off while remembering supplied nonzero brightness,
color and temperature. A later native ON restores the remembered brightness.
Without a state mapping, the mapped brightness fields determine whether
their part is on. Feedback that says ON with all applicable brightness
fields explicitly zero is invalid. PWM resolution and fade duration are
configured on the external controller.

The channel waits for valid feedback at startup and adopts it without echo.
An explicit local command may be sent before feedback arrives. During
synchronization, the latest local request wins until a newer sample agrees
on the mapped fields or the window expires. Intermediate transition samples
can update availability during this window. The command stays in effect
in the SUPLA channel until synchronization ends. After timeout the latest
valid sample wins, if available. Otherwise the channel keeps its last
logical value and waits for valid feedback. A successful output call
confirms submission only. Failed output attempts retry the latest command
within the window. There is no command replay from restored state. Losing
the source connection drops the pending command. New explicit commands can
still use the output while feedback is unavailable. After reconnection the
next valid sample is used, subject to any new bounded command window.
A runtime function change discards commands for the old function.

An invalid, missing, disconnected or expired sample makes a feedback-enabled
channel offline until valid data returns, subject to the generic availability
override. With no feedback mappings, the channel is available by default and
follows its internal state. A parser may still be used for availability.
An empty or unreadable File sample is invalid for feedback even during the
File source's legacy cache grace period.

See [remote_devices.yaml](remote_devices.yaml) for a meter and all five light
layouts with File sources and outputs. To use MQTT with CCT, add the broker
settings described in [MQTT broker connection](#mqtt-broker-connection) and
use this entry under `channels`:

```yaml
- type: RgbCctRemote
  name: kitchen
  layout: cct
  source: {type: MQTT, state_topic: lights/kitchen/state, expiration_time_sec: 120}
  parser: {type: Json, refresh_time_ms: 100}
  state: state
  white_brightness: brightness
  white_temperature: temperature
  availability: availability
  output: {type: MQTT, control_topic: lights/kitchen/set}
```

For feedback, the controller can publish
`{"state":true,"brightness":80,"temperature":35,"availability":"online"}`.
A command to the controller uses
`{"state":true,"white_brightness":50,"white_temperature":70}`.

## Parsed channel `source` parameter

`source` defines from where supla-device will get data for `parser` to parsed
channel. It should be defined as a sub element of a channel.

Common sources can also be defined once in the top-level `sources` map. The map
key is a source name and the value is the same source configuration that can be
used inside a channel:

    sources:
      shared_file:
        type: File
        file: temp.txt

Channels can then reference it with either short form:

    source: shared_file

or the older explicit form:

    source:
      use: shared_file

`source` have one common mandatory parameter `type` which defines type
of used source. There is also optional `name` parameter. If you name your
source, then it can be reused for multiple parsers.

There are four supported source types:
1. `File` - use file as an input. File name is provided by `file` parameter and
additionally you can define `expiration_time_sec` parameter. If last modification
time of a file is older than `expiration_time_sec` then this source will be
considered as invalid. `expiration_time_sec` is by default set to 10 minutes. 
In order to disable time expiration check, please set `expiration_time_sec` to 0.
2. `Cmd` - use Linux command line as an input. Command is provided by `command`
   field.
3. `MQTT` - use subscribe topic from MQTT broker. Requires defining the [`mqtt`](#mqtt-broker-connection)
   section. A subscribed topic name containing status information is provided by
   `state_topic`. Both `state_topic` and `sub_topics` require exact names.
   MQTT wildcards (`+` and `#`) are unsupported.
   If we need more simple data that are in different subtopics,
   we can define them as a `sub_topics` array and assign them an index in this array
   in the parameters, just like with the `Simple` parser (index counting starts with 0).
   I.e. please take a look at `th5` channel above.
   Optional `expiration_time_sec` defaults to `0` (no expiration).
   The maximum is `2147483` seconds (about 24.8 days). Each source expires its
   documents independently, even when other sources subscribe to the same topic.
   If source was already defined earlier, and you want to reuse it, you can specify
   `use` parameter with proper name of previously defined source. When `use`
   parameter is used, then no other source configuration parameters are allowed.
   When the connection to the MQTT broker is lost, all channels using `MQTT` source
   will be automatically set to offline state. They return to online state once the
   connection is restored and data is received.
4. `HTTP` - use HTTP/HTTPS GET response body as an input. It supports `method`
   (currently only `GET`, default), static headers, `auth.type: none`,
   `auth.type: bearer_file` with `auth.token_file`, `refresh_time_ms`,
   `timeout_ms`, `expiration_time_sec`, and `max_body_size_bytes`.
   Defaults are `30000 ms`, `10000 ms`, `600 s`, and `1048576 bytes`,
   respectively. `refresh_time_ms` must be at least `10`, `timeout_ms` must be
   positive, `expiration_time_sec` must be non-negative, and
   `max_body_size_bytes` must be positive. HTTP source keeps the last successful
   response in memory and returns cached content until `refresh_time_ms` expires.
   Failed requests don't clear the cache. If cached content is older than
   `expiration_time_sec`, the source is considered invalid. More details and an
   example are available in `http_source/README.md`.

## Parsed channel `parser` parameter

Parser takes text input from previously defined `source` and converts it to
value which can be used for a parsed channel value.

Common parsers can also be defined once in the top-level `parsers` map. The map
key is a parser name. Top-level parser definitions reference a top-level source
with `source`:

    parsers:
      shared_json:
        type: Json
        source: shared_file
        refresh_time_ms: 1000

Channels can then reference the parser with either short form:

    parser: shared_json

or the older explicit form:

    parser:
      use: shared_json

There are two parsers defined:
1. `Simple` - it takes input from source and try to convert each line of text
to a floating point number. Value from each line can be referenced later by
using line index number (index counting starts with 0). I.e. please take a look
at `t1` channel above.
2. `Json` - it takes input from source and parse it as JSON format. Values can
be referenced in parsed channel by JSON key name or by JSON pointer and each
value is converted to a floating point number. I.e. please check `i1`
channel above. More details about parsing JSON can be found in JSON parser
section of this document.

Type of parser is selected with a `type` parameter. You can provide a name for
your parser with `name` parameter (named parsers can be reused for different
channels). Additionally, parsers allow to configure `refresh_time_ms` parameter
which provides period of time in ms, how often parser will try to refresh data
from source. Values below `10 ms` are clamped to `10 ms`. Please keep in mind
that it doesn't override refresh times which are used in channel itself. I.e.
thermometers are refreshed every 10 s, while
binary sensors are refreshed every 100 ms. Default refresh time for parser is
set to 5 s, so in that case thermometer value will update every 10 s, and
binary sensor every 5 s. If you'll set `refresh_time_ms` to `200`, then
thermometer value will still refresh every 10 s, but binary sensor value will
update every 200 ms.

If parser was already defined earlier, you can reuse it by providing `use`
parameter with a parser name.

### Multiple independent JSON documents

`parser.multi_document` is optional and defaults to `false`. In the default
mode, JSON keys and JSON Pointers (for example `/data/val`) work as before.
`Simple` also keeps its existing newline/index behavior for multiple MQTT topics.

With `type: Json` and `multi_document: true`, mappings use
`document-id:/json-pointer`. Each MQTT `sub_topics` entry is a **text** document
identifier, including leading zeroes. The full subscription is
`state_topic + "/" + document-id`. Reordering `sub_topics` or receiving messages
in a different order does not change mappings. Duplicate or empty identifiers,
unknown identifiers in mappings, and malformed JSON Pointers are rejected when
loading channels. JSON Pointer supports objects, array indices, `~0` for `~` and
`~1` for `/` (RFC 6901).

Each document is parsed independently; multiline JSON is preserved. No combined
JSON document is generated. A source without subtopics exposes one document
named `default`, so a mapping can use `default:/data/val`. Other ordinary sources
also expose their existing content as the `default` document. Snapshot reads do
not consume data, and named sources and parsers can be shared as before.

MQTT sources accept optional `expiration_time_sec` (integer seconds,
`0..4294967295`, default `0`, meaning no time expiration). Age is measured with a
monotonic clock, independently for each topic. Receiving a new message renews
only that topic. Expiration keeps the cached payload and identity but marks the
document unavailable for parsing. No first message and a received empty payload
are distinct source states; neither supplies a valid JSON measurement. With an
explicit nonzero expiration, legacy `getContent()` returns an empty result if
any topic has not received a message or has expired. Complete snapshots retain
all positions, including received empty payloads, so `Simple` indices cannot
shift. With the default `0`, the existing concatenation behavior is unchanged.

In multi-document mode, a missing, expired, empty or malformed **required**
document makes the parser source snapshot invalid until a later refresh succeeds.
A missing field or failed numeric conversion invalidates the value read, while
`isSourceValid()` still describes the successfully parsed documents.
`ElectricityMeterParsed` checks all configured numeric measurements before
updating them; incomplete or invalid measurements are unavailable (`m_count = 0`),
rather than valid zero readings. Recovery happens on a subsequent parser/channel
refresh. Freshness checks follow `parser.refresh_time_ms` and the channel's
refresh interval. Broker disconnection continues to mark channels offline.

Complete MQTT meter configuration (also in
[`mqtt_meter.yaml`](mqtt_meter.yaml); supply your SUPLA credentials):

```yaml
supla:
  server: svr1.supla.org
  mail: user@example.com

mqtt:
  host: localhost
  use_ssl: false

channels:
- type: ElectricityMeterParsed
  name: meter
  source:
    type: MQTT
    state_topic: "data/dev/1/0b04"
    sub_topics: ["0505", "0508", "0509"]
    expiration_time_sec: 600
  parser:
    type: Json
    multi_document: true
    refresh_time_ms: 1000
  phase_1:
  - voltage: "0505:/data/val"
  - current: "0508:/data/val"
  - power_active: "0509:/data/val"
```

Publish `{"data":{"val":"230.5"}}`, `{"data":{"val":"4.2"}}` and
`{"data":{"val":"966.0"}}` to `data/dev/1/0b04/0505`,
`data/dev/1/0b04/0508` and `data/dev/1/0b04/0509`, respectively.
These values represent volts, amperes and watts. Energy mappings continue to use
kWh. The identifiers are examples; choose the actual topics for your device.

### JSON parser
JSON parser takes input from source and parse it as JSON format. Values can
be referenced in parsed channel by JSON key name or by JSON pointer and each
value is converted to a floating point number.

JSON pointer is specified in [RFC6901](https://www.rfc-editor.org/rfc/rfc6901).

I.e. consider following JSON:

    {
      "my_temperature": 23.5,
      "measurements": [
        {
          "name": "humidity",
          "value": 84.1
        },
        {
          "name": "pressure",
          "value": 1023
        }
      ]
    }

Temperature value can be accessed by providing key name, because it is directly
under the root of JSON structure:

    temperature: "my_temperature"

Alternatively you can use JSON pointer to access the same value:

    temperature: "/my_temperature"

All keys are considered as JSON pointer when they start with "/", otherwise
keys are expected to be name of parameter in the root structure.

In order to access humidity or pressure values, you have to specify JSON
pointer, because they are not in the root:

    pressure: "/measurements/1/value"
    humidity: "/measurements/0/value"

If you use such JSON with arrays as a source, please make sure that order of
array elements will not change, because it will change JSON pointer and
your integration will not work properly.

Above examples show part of YAML configuration file. Each of those lines has
to be part of a proper channel definition.

## Parsed channel definition

Each parsed channel type defines its own parameter key for fetching data
from `parser`.

Value of that parameter depends on used `parser` type. `Simple` parser use
indexes as a key (i.e. number 0, 1, 23). `Json` parser use text keys.

Additionally most values have additional `multiplier` parameter which allows to
convert input value by multiplying it by provided `multiplier`.

All channels can have `name` parameter defined. In next versions it will be
used to define relations between channels and other elements in your application.

Below you can find specification for each parsed channel type.

### `ThermometerParsed`

Add channel with "thermometer" type.

Mandatory parameter: `temperature` - defines key/index by which data is fetched
from `parser`.
Optional parameter: `multiplier` - defines multiplier for fetched value
(you can put any floating point number).

### `ThermHygroMeterParsed`

Add channel with "thermometer + hygrometer" type.

Mandatory parameters: `temperature` - defines key/index by which data is fetched
from `parser` for temperature value, `humidity` - defines key/index by which
data is fetched from `parser` for humidity value;
Optional parameter: `multiplier_temp` - defines multiplier for temperature value
(you can put any floating point number), `multiplier_humi` - defines multiplier
for humidity value.

### `ImpulseCounterParsed`

Add channel with "impulse counter" type. You can define in Supla Cloud what
function it should use (i.e. energy meter, water meter, etc.)

Mandatory parameter: `counter` - defines key/index by which data is fetched
from `parser`.
Optional parameter: `multiplier` - defines multiplier for fetched value
(you can put any floating point number).
Optional parameter: `default_impulses_per_unit` - defines default impulse
counter channel configuration sent to the server. It doesn't scale parser
value locally. For example, use `1000` when raw counter is in Wh and the
function should report kWh, or `1000000` when raw counter is in ml and the
function should report m3.
Optional parameter: `default_function` - defines default impulse counter
function. Supported values: `electricity_meter`, `energy_meter`, `gas_meter`,
`water_meter`, `heat_meter`, `events`, `seconds`.
Optional parameter: `default_function_number` - defines default impulse counter
function by its numeric identifier. When both `default_function` and
`default_function_number` are specified, the numeric value takes precedence.

### `BinaryParsed`

Add channel with "binary sensor" type (on/off, 0/1 values etc.)

Mandatory parameter: `state` - defines key/index by which data is fetched
from `parser`.
Optional parameter: `multiplier` - defines multiplier for fetched value
(you can put any floating point number).
Optional parameter: `timeout_s` - default timeout in seconds. The value can be
fractional, with 0.1 s resolution, for example `2.5`.
Timeout is evaluated against the logical ON/OFF state, so it respects
`serverInvertLogic`.

Values equal to "1" (approx) are considered as on/1/true. All other values
are considered as off/0/false.

Optional parameter: `default_function` - defines default function for binary
sensor. Allowed values: `opening_door`, `opening_window`, `opening_roller_shutter`,
`opening_roof_window`, `opening_garag_edoor`, `opening_gate`, `opening_gateway`,
`no_liquid`, `hotel_card`, `alarm_armament`, `mail`, `container_level`, `flood`,
`binary`, `motion`.

### `ElectricityMeterParsed`

* `supported_phases` is an optional non-empty list of distinct phase numbers
  `1`, `2`, and `3`. Omit it to advertise all three phases, regardless of
  the supplied mappings. A mapped measurement on an explicitly unsupported
  phase is a configuration error.
* `offline_on_invalid_measurements` defaults to `false`. Set it to `true`
  to report offline when there is no valid sample, the source is disconnected
  or expired, or any configured measurement is missing or invalid. All mapped
  measurements must pass before the channel reports online. A value is
  invalid if it does not fit the SDK field after unit conversion (for
  example a negative or above 655.35 V voltage). With a `Simple` parser, a
  line must contain only the number (`21.5C` is invalid). While a `File`
  source serves its cached content after a failed read, the previous values
  and status are kept. An explicit `availability` value takes precedence. Measurement reset and counter
  retention follow the existing meter behavior.

For a single-phase meter, see [remote_devices.yaml](remote_devices.yaml).


Add 3-phase electricity meter channel.

All parameters are optional, however it is reasonable to provide at least one ;).

There are two "global" parameters, and few parameters associated with
specific phases.

Global parameters:
* `frequency` - defines mapping for fetching voltage frequency from parser
* `multiplier` - defines multiplier value for frequency (default unit is Hz, so
if your data source provide data in Hz, you can put `multiplier: 1` or remove
this parameter completely.

Phase specific parameters:

Phase parameters are defined under `phase_1`, `phase_2`, and `phase_3` keys as
an array (each item starts with `-`).
Each parameter allows to configure optional `multiplier`.
List of allowed parameters:
* `voltage` - voltage in V
* `current` - current in A
* `fwd_act_energy` - total forward active energy in kWh
* `rvr_act_energy` - total reverse active energy in kWh
* `fwd_react_energy` - total forward reactive energy in kVA
* `rvr_react_energy` - total reverse reactive energy in kVA
* `power_active` - forward active power in W
* `rvr_power_active` - reverse active power in W
* `power_reactive` - Reactive power in VAR
* `power_apparent` - Apparent power in VA
* `phase_angle` - Phase angle (angle between voltage and current)
* `power_factor` - Power factor

`ElectricityMeterParsed` in example config file above contain definition of
mapping that can be used with
[wmbusmeters](https://github.com/weetmuts/wmbusmeters) integration with Tauron
AMIplus meter on two tariff billing. Supla doesn't provide tariffs, however
in this example phase_1 energy is used for tariff 1 data, and phase_2 energy is
used for tariff 2 data.
Additionally this AMIplus integration provides separate fields for active power
as "consumption" and "production". Those are mapped to Supla active power and
reverse active power fields and then shown as one positive or negative number
(depending on actual value).

Below example may be used for
[wmbusmeters](https://github.com/weetmuts/wmbusmeters) integration for Tauron
AMIplus meter on standard single tariff:

      - type: ElectricityMeterParsed
        parser:
          type: Json
        source:
          type: File
          file: tauron.json
        phase_1:
          - voltage: voltage_at_phase_1_v
          - fwd_act_energy: total_energy_consumption_kwh
          - rvr_act_energy: total_energy_production_kwh
          - power_active: current_power_consumption_kw
            multiplier: 1000
          - rvr_power_active: current_power_production_kw
            multiplier: 1000
        phase_2:
          - voltage: voltage_at_phase_2_v
        phase_3:
          - voltage: voltage_at_phase_3_v

### `ActionTriggerParsed`

Creates instance of "action trigger" channel. There is only one mandatory
parameter `name` which is used in other channels to reference this channel.

Optional `temporary_unlock_duration_sec` sets the default temporary unlock
duration (`TemporaryUnlockDurationSec` in the Action Trigger channel config).
It accepts an integer from `0` to `64800` seconds. When present, it is applied
at each startup as a local channel config change and synchronized with the
SUPLA server. Other Action Trigger config fields are preserved. When omitted,
the saved/server configuration is used. For example, to test a 30-second unlock:

```yaml
channels:
  - type: ActionTriggerParsed
    name: test_button
    temporary_unlock_duration_sec: 30
```

Optional `temporary_unlock_sensor` names a `BinaryParsed` or another binary
sensor channel in the same YAML file. Set `temporary_unlock_sensor_edge` together
with it: `rising` (0 -> 1), `falling` (1 -> 0), or `both`. Names must be unique;
the sensor may appear before or after the Action Trigger and channel 0 is valid.
A missing reference, a reference to the AT itself, or a non-binary target is
rejected. To clear a saved sensor binding, use
`temporary_unlock_sensor_edge: none` and omit `temporary_unlock_sensor`.

Like the duration override, sensor settings are applied at startup as a local
channel config change and synchronized with the server. Omitted fields retain
their saved/server values. A YAML override is applied again after each restart. Set
`temporary_unlock_factory_defaults: true` to use these settings only when
there is no saved temporary unlock configuration. In this mode the values
initialize the channel without queuing a local configuration upload.
With protocol 29 or later, if the server sends only the action bitmap,
the device sends its saved or factory unlock settings back after the
configuration exchange. A full server configuration takes precedence,
including an explicit zero duration and a disabled sensor.
The first sensor reading establishes a baseline and does not trigger an unlock.
An edge unlocks only in mode 6 (locked with temporary unlock allowed); it does
not restart or extend an already active timer. Set that mode in SUPLA Cloud.
Without an active weekly program override, the configured default duration must
be greater than zero.

The complete [temporary unlock example](at_temporary_unlock.yaml) reads a binary
sensor from `binary.txt`. Copy it to a separate working directory, set your
SUPLA server and email, create a `state` directory, and start sd4linux from there
with `-c config.yaml`. Use protocol 29 or newer. After the sensor's initial
reading of `0`, set the AT to mode 6 and change the file to `1` to unlock:

```sh
printf '0\n' > binary.txt
# Wait for the initial reading, then select mode 6 in SUPLA Cloud.
printf '1\n' > binary.txt
```

Wait at least one parser refresh period between file changes (200 ms in the
example). The AT should unlock for 30 seconds and then lock again. For another
rising edge, write `0`, wait for it to be read, and write `1` again.

Optional `related_channel` names another channel in the same YAML configuration.
It accepts any channel type, including a relay, roller shutter or sensor. Several
action triggers can reference the same channel. The target may appear before or
after the action trigger; channel names used in these references must be unique.
This declares a channel relationship and does not add local control actions.

```yaml
channels:
  - type: VirtualRelay
    name: motor
  - type: ActionTriggerParsed
    name: button_up
    related_channel: motor
  - type: ActionTriggerParsed
    name: button_down
    related_channel: motor
```

Action trigger can be used in `BinaryParsed`, `CmdRelay`, and `CustomRelay`
channels.
Here is example configuration of action trigger for `BinaryParsed` channel:

    action_trigger:
      - use: myAt2001
      - on_state: [-1, 0]
      - on_state_change: [0, 1, 1]
      - on_value: [5, 2]
      - on_value_change: [6, 7, 3]

Above config will use `ActionTriggerParsed` channel with `name` "myAt2001".
It will publish action "0" when channel enters state "-1" (offline).
Action "1" will be published when channel state changes from "0" (off) to "1" (on).
Action "2" will be published when value from `parser` is "5".
Action "3" will be published when value from `parser` changes from "6" to "7".

`BinaryParsed`, `CmdRelay`, and `CustomRelay` have state which can be equal to
"0" (off) or "1" (on). Additionally `CmdRelay` can have state "-1" which is
set when channel is offline.
So `state` refers to channel state reported to Supla. On the other hand, `value` represents
value which is read from `parser`. I.e. we can take input from file, which can have
values from -1 to 10. Value "-1" for `CmdRelay` will be interpret as "offline" (when
`offline_on_invalid_state` is set). Then by default value "1" is interpreted as
"on" state and all other values are interpreted as "off" (this can be modified
by setting `state_on_values` array).

Action trigger can be configured when channel enters selected state or value, and
for specific transition between states or values.

Parameters `on_state` and `on_value` will configure action trigger run when channel
enters selected state or value. First number in array defines state/value and second
number defines action number to be send. So format is:

    on_state: [STATE, ACTION]
    on_value: [VALUE, ACTION]

Similarly, parameters `on_state_change` and `on_value_change` will configure action
trigger run when state or value changes between two selected values. Format is:

    on_state_change: [FROM_STATE, TO_STATE, ACTION]
    on_value_change: [FROM_VALUE, TO_VALUE, ACTION]

It is allowed to configure multiple "on_" conditions to generate the same action.

For action, please use only following numbers: 0, 1, 2, 3, 4, 5, 6, 7, 8, and
10, 11, 12, 13, 14, 15. Action 7 is `ROTATE_RIGHT` and action 8 is `ROTATE_LEFT`.
Unsupported action numbers are ignored. Events are suppressed while the action
trigger is disabled or locked, including locks applied by its weekly schedule.

When an action is used and device is registered in Cloud, there will be action
trigger channel with actions corresponding to buttons, as defined in:
[proto.h](https://github.com/SUPLA/supla-device/blob/660a79b66676c995730b5aa8452543440f519772/src/supla-common/proto.h#L2111)

I.e. action 3 corresponds with:

    #define SUPLA_ACTION_CAP_TOGGLE_x2 (1 << 3)

(last number in bracket is action number, please check above link to `proto.h`
for more details). These action capabilities are reused for parsed events.

### `HumidityParsed`
Add channel with "humidity" type.

Mandatory parameter: `humidity` - defines key/index by which data is fetched
from `parser`.
Optional parameter: `multiplier` - defines multiplier for fetched value
(you can put any floating point number).

### `PressureParsed`
Add channel with "pressure" type.

Mandatory parameter: `pressure` - defines key/index by which data is fetched
from `parser`.
Optional parameter: `multiplier` - defines multiplier for fetched value
(you can put any floating point number).

### `WindParsed`
Add channel with "wind" type.

Mandatory parameter: `wind` - defines key/index by which data is fetched
from `parser`.
Optional parameter: `multiplier` - defines multiplier for fetched value
(you can put any floating point number).

### `RainParsed`
Add channel with "rain" type.

Mandatory parameter: `rain` - defines key/index by which data is fetched
from `parser`.
Optional parameter: `multiplier` - defines multiplier for fetched value
(you can put any floating point number).

### `GeneralPurposeMeasurementParsed`
Add channel with "general purpose measurement" type.

Mandatory parameter: `value` - defines key/index by which data is fetched
from `parser`.
Optional parameters:
* `multiplier` - defines multiplier for fetched value (you can put any floating point number).
* `default_value_multiplier` - defines default multiplier for value (you can put any floating point number).
* `default_value_divider` - defines default divider for value (you can put any floating point number).
* `default_value_added` - defines default added value (you can put any floating point number).
* `default_value_precision` - defines default precision (number of digits after decimal point) - allowed values: 
0, 1, 2, 3, 4.
* `default_unit_before_value` - defines unit displayed before value (you can put any string up to 14 bytes).
* `default_unit_after_value` - defines unit displayed after value (you can put any string up to 14 bytes).
* `state` and `state_on_values` - optionally define a parser state key and
  values for which the measurement is active. When state is configured and the
  current state doesn't match, the channel reports `NaN` value and stays online.

### `GeneralPurposeMeterParsed`
Add channel with "general purpose meter" type.

Mandatory parameter: `value` - defines key/index by which data is fetched
from `parser`.
Optional parameters:
* `multiplier` - defines multiplier for fetched value (you can put any floating point number).
* `default_value_multiplier` - defines default multiplier for value (you can put any floating point number).
* `default_value_divider` - defines default divider for value (you can put any floating point number).
* `default_value_added` - defines default added value (you can put any floating point number).
* `default_value_precision` - defines default precision (number of digits after decimal point) - allowed values:
0, 1, 2, 3, 4.
* `default_unit_before_value` - defines unit displayed before value (you can put any string up to 14 bytes).
* `default_unit_after_value` - defines unit displayed after value (you can put any string up to 14 bytes).

### `WeightParsed`
Add channel with "weight" type.

Mandatory parameter: `weight` - defines key/index by which data is fetched
from `parser`.
Optional parameter: `multiplier` - defines multiplier for fetched value
(you can put any floating point number).


### `DistanceParsed`
Add channel with "distance" type.

Mandatory parameter: `distance` - defines key/index by which data is fetched
from `parser`.
Optional parameter: `multiplier` - defines multiplier for fetched value
(you can put any floating point number).

### `ContainerParsed`
Add channel with "container level" type.

The channel requires a `parser`. Optional parameter: `level` - defines the
key/index by which the container fill level is fetched from the parser.
`multiplier` can be used to scale the fetched level. If `level` is omitted, the
reported fill level is `0`.


## Channel state information for Parsed channels

Map any of the following fields to a JSON key or pointer, or to a zero-based
line index with the Simple parser. Each channel uses its own mappings, even
when several channels share a parser. The source supplies each value directly.

| YAML field | Accepted integer values |
| --- | --- |
| `wifi_rssi` | −128 to 127 dBm |
| `wifi_signal_strength` | 0 to 100% |
| `bridge_signal_strength` | 0 to 100% |
| `switch_cycle_count` | 0 to 4294967295 |

For example, the following channel reads a JSON file containing
`{"temp":21.5,"rssi":-63,"wifi":72,"signal":46,"cycles":1234}`.

```yaml
- type: ThermometerParsed
  source: {type: File, file: sensor.json}
  parser: {type: Json}
  temperature: temp
  wifi_rssi: rssi
  wifi_signal_strength: wifi
  bridge_signal_strength: signal
  switch_cycle_count: cycles
```

Missing or invalid fields are omitted from the channel state response.
Zero is valid. After a detected disconnect, reporting resumes once the parser
successfully reads the source again. For MQTT, cached messages from a previous
connection do not restore these fields. With `multi_document: true`, each
document can supply metadata even if a required measurement document is
missing or expired. When combining MQTT topics, the parser reports metadata
only after all topics have received messages on the current connection.
With expiration disabled, an empty first topic also suppresses metadata
because the legacy concatenation shifts line indices.

`CustomChannel` and `HvacRemote` also support these mappings.

## Battery information for Parsed channels

Each Parsed channel may have additional `battery_level` and
`multiplier_battery_level` fields. Battery level information is added to the
channel state response (the (i) button in mobile apps). Battery level has to be
in the 0 to 100 range. The multiplier allows simple conversion. For example,
if the battery level in the source is in the 0 to 1 range, use a multiplier of
100 to convert it to the 0 to 100 range.

Set `battery_level_applies_to_whole_device: true` to indicate that the
reported level belongs to the whole device. By default it applies only to
the channel.

The optional `battery_state` field defines the parser key or index containing
the battery state. Accepted source values are `normal`, `low`, `0` (normal),
and `1` (low). Invalid or unavailable values disable battery-state reporting.

Set `battery_state_applies_to_whole_device: true` when the reported state
describes the battery powering the whole device instead of only this channel:

```yaml
- type: ThermometerParsed
  temperature: temperature
  battery_state: battery
  battery_state_applies_to_whole_device: true
  parser:
    type: Json
  source:
    type: File
    file: sensor.json
```

Example `sensor.json`:

```json
{"temperature": 21.5, "battery": "low"}
```

The optional `battery_powered` field defines a parser key or index containing
the battery-powered flag. It requires a parser. Use
`force_battery_powered: true` to mark a channel as battery-powered with a fixed
value, including channels without a parser.

# Buttons configuration

Optional top-level `buttons` section adds local buttons
(`Supla::Control::ButtonParsed`, a regular `Supla::Control::Button` reading its
input from `source`/`parser` instead of a GPIO). Buttons are not channels and
are not visible in Supla Cloud. They can be attached to roller shutters
(`CmdRollerShutter`), relays (`VirtualRelay`, `CmdRelay`, `CustomRelay`),
and lights (`RgbCctParsed`, `RgbCctRemote`)
and behave as physical buttons attached in firmware, which is useful for
testing local button logic.

Buttons are loaded after `channels`, so they refer to channels by `name`.

Parameters:
* `source`, `parser` - the same as for Parsed channels (mandatory parser).
  For an inline parser without `refresh_time_ms` and a `File` or `MQTT`
  source, 20 ms is used (the parser default of 5 s is too slow for a button).
  For other sources (e.g. `Cmd`, which runs a process on each refresh) and for
  named parsers set `refresh_time_ms` explicitly; otherwise the parser default
  is used. For a `File` source set `expiration_time_sec: 0`, otherwise the
  button is released when the file isn't modified for 10 minutes.
* `state` - parser key/index with the input state (mandatory). Value 1 (or
  `state_on_values`) means pressed. Invalid or unavailable input is treated
  as released.
* `state_on_values` - optional, as in `BinaryParsed`.
* `name` - optional, used in logs.
* `type` - `monostable` (default), `bistable`, `motion_sensor`, `central`.
* `invert_logic` - optional, `true` makes 0 mean pressed.
* `hold_time_ms` - default 700.
* `multiclick_time_ms` - default 300.
* `attach` - one entry or a list of entries:
  * `channel` - channel name,
  * `direction` - `up` or `down`, mandatory for roller shutters only,
  * `internal` - roller shutters only, default `true`. Internal buttons follow
    the "buttons upside down" setting from Supla Cloud.
  * `button_control` - `RgbCctParsed` and `RgbCctRemote`. Select `all`, `rgb`, `white` or
    `disabled`. Omit to use the native setting (normally `all`). Attach one
    button per lighting channel. Monostable buttons toggle on click and
    adjust brightness on hold. Bistable buttons toggle on a state change.
    Motion-sensor and central modes follow press and release.

Button actions are set up by the attached channel, the same way as in
firmware. E.g. a monostable button on a roller shutter with tilt functions
supported (as `CmdRollerShutter`) acts on click (up/down or stop) and on hold
(move while held).

Example with a roller shutter controlled by two buttons:

    channels:
      - type: CmdRollerShutter
        name: blind
        cmd_up_on: "echo up_on >> rs.log"
        cmd_up_off: "echo up_off >> rs.log"
        cmd_down_on: "echo down_on >> rs.log"
        cmd_down_off: "echo down_off >> rs.log"

    buttons:
      - name: blind_up
        state: 0
        source:
          type: File
          file: btn_up.txt
          expiration_time_sec: 0
        parser:
          type: Simple
        attach:
          channel: blind
          direction: up
      - name: blind_down
        state: 0
        source:
          type: File
          file: btn_down.txt
          expiration_time_sec: 0
        parser:
          type: Simple
        attach:
          channel: blind
          direction: down

Click "up" from a shell:

    echo 1 > btn_up.txt; sleep 0.2; echo 0 > btn_up.txt

The same configuration is available in `rs_buttons.yaml`.

# Running supla-device as a service

Following example will use `systemctl` for running supla-device as a service.

First, prepare configuration file in `/etc/supla-device.yaml`.

Create directory for GUID and state files with proper access rights:

    sudo mkdir -p /var/lib/supla-device
    sudo chown supla_user_name /var/lib/supla-device
    sudo chmod 700 /var/lib/supla-device

Prepare service file: `/etc/systemd/system/supla-device.service`:

    [Unit]
    Description=Supla Device
    After=network-online.target

    [Service]
    User=supla_user_name
    UMask=0077
    ExecStart=/home/supla/supla-device/extras/examples/linux/build/supla-device-linux -s

    [Install]
    WantedBy=multi-user.target

Please adjust `supla_user_name` and ExecStart path to your needs.

Then call:

    sudo systemctl enable supla-device.service
    sudo systemctl start supla-device.service

And check if it works:

    sudo systemctl status supla-device.service

Example output:

    ● supla-device.service - Supla  Device
      Loaded: loaded (/etc/systemd/system/supla-device.service; enabled; vendor preset: enabled)
      Active: active (running) since Wed 2022-05-18 14:38:52 CEST; 8s ago
    Main PID: 7944 (supla-device-li)
       Tasks: 3 (limit: 4699)
      Memory: 980.0K
     CGroup: /system.slice/supla-device.service
             └─7944 /home/supla/supla-device/extras/examples/linux/build/supla-device-linux -s

    maj 18 14:38:52 supla-dev-01 supla-device-linux[7944]: Enter normal mode
    maj 18 14:38:52 supla-dev-01 supla-device-linux[7944]: Using Supla protocol version 27
    maj 18 14:38:52 supla-dev-01 supla-device-linux[7944]: LAST STATE ADDED: SuplaDevice initialized
    maj 18 14:38:52 supla-dev-01 supla-device-linux[7944]: Current status: [5] SuplaDevice initialized
    maj 18 14:38:52 supla-dev-01 supla-device-linux[7944]: Establishing connection with: beta-cloud.supla.org (port: 2016)
    maj 18 14:38:54 supla-dev-01 supla-device-linux[7944]: Connected to Supla Server
    maj 18 14:38:54 supla-dev-01 supla-device-linux[7944]: LAST STATE ADDED: Register in progress
    maj 18 14:38:54 supla-dev-01 supla-device-linux[7944]: Current status: [10] Register in progress
    maj 18 14:38:54 supla-dev-01 supla-device-linux[7944]: LAST STATE ADDED: Registered and ready
    maj 18 14:38:54 supla-dev-01 supla-device-linux[7944]: Current status: [17] Registered and ready
