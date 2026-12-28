# Channels

**Channels** represent user-visible device functionality in **supla-device**.
They define what users can see and control in SUPLA.

---

## What is a Channel

A **Channel** represents a single, user-visible device function.

Examples include:
- relay,
- temperature sensor,
- roller shutter,
- thermostat,
- impulse counter and electricity meter,
- binary sensor,
- etc.

Channels are created in device firmware. Then they are registered in SUPLA Server
during device startup.

---

## Channels vs Elements

Channels and **Elements** serve different roles:

- **Elements** implement internal device logic.
- **Channels** expose selected functionality of Elements to SUPLA.

An Element:
- may contain one or more Channels,
- may exist without exposing any Channel.

You can think of:
- Channels as *what the user sees*,
- Elements as *how the device works internally*.

---

## Channel implementation

Core Channel implementations are located in:

- `src/supla/channels/`

This directory contains:
- base Channel classes,
- concrete Channel Type implementations,
- logic shared across all supported platforms.

---

## Channel creation, order and numbering

Channels are created during device startup.

### Creation order
By default, Channels are assigned numbers based on the **order of creation**
in firmware.
If you remove a Channel and do not assign numbers explicitly, remaining Channels
will be compacted on the next start.

Example:
- originally created Channels: 0, 1, 2, 3, 4
- Channel 1 is removed
- during next startup, remaining Channels are created as: 0, 1, 2, 3

This behavior is often **not desired**, especially in gateway-like devices.

---

### Manual channel numbering (firmware)

Channel numbers can be **assigned manually in firmware**.

This is primarily intended for:
- gateway devices,
- devices where Channels may be added or removed dynamically,
- preserving stable numbering of existing Channels.

Example:
- original Channels: 0, 1, 2, 3, 4
- Channel 1 is removed
- remaining Channels keep their numbers: 0, 2, 3, 4

Without manual numbering, the device would recreate them as:
0, 1, 2, 3

In code this is done via the Channel API (e.g. `setChannelNumber(...)`).

## Channel registration and conflicts

SUPLA Server validates device structure during registration.

Important rules:
- adding new Channels is accepted by the server,
- removing Channels or changing existing structure may cause conflicts,
- reordering Channels without proper numbering may cause conflicts.

### Channel conflict

A **channel conflict** occurs when the server detects a mismatch between:
- Channels registered previously (channel's type has to be preserved),
- Channels reported by the device after a firmware change.

If a conflict occurs:
- SUPLA Cloud will display a channel conflict warning,
- in some cases deleting the conflicted Channel in Cloud is sufficient,
- as a last resort, the device must be removed and registered again.

Channel conflicts are a common source of registration problems
after DIY firmware changes.

---

## Channel type and function

Each Channel has a **Type** and a configurable **Function**.

### Channel Type (registration contract)
Channel Type defines the structural meaning of the Channel from the server perspective
and must remain stable.

- Type is validated during device registration.
- Changing the Type of an existing Channel is treated as a structural change and may
  cause conflicts or rejected registration.

### Channel Function (configuration)
Within a given Type, SUPLA Cloud allows selecting a Function that affects behavior
and UI presentation.

- Function is not validated during registration (Type is).
- Function can be changed in configuration without firmware changes.
- Function set to `"none"` is not shown in client apps.

---

## Channel visibility in client applications

For a Channel to be visible in mobile and other client applications,
all of the following conditions must be met:

- the Channel is registered by the device,
- a valid Function is selected (not "none"),
- the Channel is assigned to a Location,
- **"Show on the Client’s devices"** option is enabled,
- the Location is visible for the Access Identifier used by the client.

If any of these conditions is not met, the Channel:
- may be visible in SUPLA Cloud,
- but will not appear in client applications.

---

## Locations and Access Identifiers

Channels are not shown directly to users.

Visibility is controlled by:
- **Locations** – logical groupings of devices and Channels,
- **Access Identifiers** – permissions assigned to client applications.

A Channel is visible to a client only if:
- it is assigned to a Location,
- the Location is accessible by the client’s Access Identifier.

This enables fine-grained access control and multi-user setups.

---

## Channel state and updates

Channels:
- report state changes to SUPLA Server,
- receive control commands from clients via the server.

State updates:
- set a new Channel value (via the Channel API, e.g. `setNewValue(...)`),
- are triggered by Element logic,
- are sent during `SuplaDevice.iterate()` execution,

Channels may also be marked as online/offline using the Channel API,
which is useful for gateway-like devices and integrations.

### Reading a value

Call `state()` on a `Supla::Channel` or a [remote Channel handle](../howto/remote-channels.md).
Both return a borrowed `Supla::ChannelState` for the latest stored value.
The read does not poll hardware, request a packet, register a Channel or
clear a pending update. Obtain a fresh view each time you handle an event.

```cpp
#include <math.h>
#include <supla/channels/channel.h>

void checkTemperature(const Supla::Channel &channel) {
  const auto state = channel.state();
  const double celsius = state.temperature();
  if (!isfinite(celsius)) return;
  // A finite reading, including 0 °C, can be used here.
}
```

| Read | Result |
| --- | --- |
| `available()` | The source is usable and online. A particular measurement may still be invalid. |
| `availableFor(capability)` | Checks availability and the type and function for the requested role. Typed readers perform this check themselves. |
| `temperature()`, `humidity()` | Degrees Celsius and percent relative humidity. Each component is checked independently. |
| `numeric()` | Primary measurement for thresholds. Uses calculated values for general-purpose measurements and meters, the logical state for binary inputs, and the level in percent for containers. |
| `numeric(true)` | Selects humidity on a combined sensor or color brightness on a combined dimmer/RGB controller. A single-component Channel keeps its primary reading. |
| `readNumeric(&value, secondary)` | Returns `false` for an unavailable source or unsupported reading and leaves the output unchanged. Returns `true` for a supported reading, including `NaN` for an invalid sample. The default for `secondary` is `false`. |
| `binary(&active)`, `relay(&on)` | Separate `bool` outputs for a sensor and a relay. Sensor inversion is applied exactly once. |
| `shutter(&position)` | `ChannelState::Shutter` with position and tilt. Position −1 means calibration. Tilt −1 means unused or calibrating. Either field outside −1 to 100 causes the read to fail. |
| `valve(&valve)` | `ChannelState::Valve` with `openPercent` from 0 to 100 and valve flags. An on/off valve returns 0 or 100. |
| `container(&tank)` | `ChannelState::Container` with `level` in percent and alarm flags. Level −1 means unknown. Flags are still readable. |
| `counter(&count)` | Exact `uint64_t` impulse count. Use this for counters that exceed the precision of `double`. |
| `rgbw(&light)` | `TRGBW_Value` with brightness, color brightness, B/G/R and white temperature. |
| `hvac(&value)`, `hvacDemand(&active)` | `THVACValue`, or a `bool` indicating a heating or cooling request. |
| `value(bytes)` | Copies the eight effective bytes when available, including any invalid-reading sentinel. |

Floating-point reads return `NaN` for unavailable, invalid or unsupported
values. Check `isfinite()`. Reads with an output pointer return `true` on
success and leave the output untouched on failure. A successful read can
return zero or `false`. A disabled remote function (`NONE`) has no typed
reading. Local Channels can be used by type before a function is assigned.

When a local relay has no assigned function, it uses the shutter layout only
if its function list is nonempty and contains only shutter functions.
A mixed relay/shutter pair defaults to relay mode.

A plain hygrometer reports humidity as its primary reading. A combined
sensor reports temperature first. A shutter uses the relay Channel type
but has a position instead of a binary state. Use `shutter()` for it.
Shutter position measures how far the shutter is closed. Valve opening
measures how far the valve is open. Read both with their named readers.

### Storage, transport and extended values

- `ChannelReference` stores identity. Resolving a reference or reading a
  handle supplies a view. Keep the reference or handle between events.
- `Channel::fillRawValue()` copies the stored bytes for native device
  logic and server transport. Low-level `Channel::getValue…` accessors
  can expose sentinels, offline data and unscaled measurements.
  `BinarySensorChannel::getValueBool()` includes the configured inversion.
- Local views and SupLAN snapshots apply the same binary inversion and
  general-purpose conversion. Snapshots carry the result, so the receiving
  side must not convert it again. A bare local general-purpose Channel
  without an associated calculator returns its stored number locally.
  Snapshot export fails until the calculator is available.
- `ONLINE` and `FIRMWARE_UPDATE_ONGOING` both allow readings. During an
  update, HVAC can keep using the last valid temperature and accept new
  samples. The update flag does not extend a remote sample's lifetime or
  turn an invalid sample into a valid one. Use `state().isFirmwareUpdateOngoing()`
  to distinguish an update from normal operation. Temporary unlock and valve
  flood detection still ignore sensor edges during an update.
- `ONLINE_BUT_NOT_AVAILABLE` counts as online for `isStateOnline()` but has
  no usable reading. An unavailable source does not fire `OnInvalid`
  or reset an already fired threshold. Conditions also ignore unsupported
  readings. For example, an electricity meter needs a getter for a specific
  quantity such as voltage. An online sensor can supply an
  invalid measurement, which can fire `OnInvalid`. SupLAN peer delivery
  marks a temperature or humidity sensor unavailable when none of its
  supported components is valid. An explicit offline flag takes precedence.
- Electricity meter phase readings use the extended V3 value.
  `Sensor::ElectricityMeter` provides `readVoltageV()`, `readCurrentA()`,
  `readPowerActiveW()`, `readPowerApparentVA()` and `readPowerReactiveVar()`.
  Conditions can use a newer local sample during adaptive reporting.
  MQTT reads the published sample. Remote eight-byte views carry no phase
  history. Phase indices start at zero. Pass `true` as the third argument
  to a current or power reader for the sum of all three phases. A relay
  compares its native current threshold in hundredths of an ampere using
  the same meter sample and integer milliamperes.

### Migrating existing code

Use `channel.state()` in place of `channel.channelState()`. Replace
`Channel::getLastTemperature()` with `state().temperature()` and check for
a finite result. The driver-level wire sentinel stays unchanged.
Raw reads are const. Custom overrides of `Channel::getValueBool()` must
be `const` as well. `getValuePtr()` returns a read-only pointer. Use
`setNewValue()` when changing the local value.

| Previous `ChannelState` read | Replacement |
| --- | --- |
| `getValueDouble()`, `getValueDoubleFirst()` | A named reading such as `temperature()`, or `numeric()` for a generic threshold |
| `getValueDoubleSecond()` | `humidity()` or `numeric(true)` |
| `numeric(secondary, &valid)` | `numeric(secondary)` followed by `isfinite()` |
| `getValueBool(&value)` | `binary(&value)` or `relay(&value)` according to the expected role |
| `getValueInt64(&value)` | `counter(&value)` |

For shutters, replace the local closing percentage, calibration and tilt
getters with `state().shutter(&position)`. Review conditions on general-purpose
Channels that used thresholds in raw units. They now compare the calculated
measurement, just like conditions attached through a handle.

`WeatherSender::addSensor()` takes a `Channel *` or a
`Sensor::GeneralPurposeChannelBase *`. Use the actual source type instead of
a `LocalAction *`. Custom meter conditions can call
`Sensor::ElectricityMeter::measurementFor(element)` and the unit-specific
readers in place of the old protected `ConditionGetter::getMeasurement()`.
Container subclasses should use `sensorState(slot)` for a configured input.
The protected `Condition::readStateValue(&value, &valid)` returns whether
there is an available source to evaluate. Check `valid` separately.

If you maintain a custom source list, include
`src/supla/sensor/electricity_meter_readings.cpp` alongside the meter
driver. Arduino and the SDK CMake source list already include it.
The packed number conversion helpers in `<supla/tools.h>` are available
only on targets with a four-byte `double` and in SDK tests. Targets with
an eight-byte `double` copy the value directly. The old `IEEE754tools.h`
bitfield definitions have been removed.

---

## Platform considerations

The Channel model is identical across all supported platforms:
- Arduino,
- ESP-IDF,
- Linux (sd4linux).

Platform differences affect:
- timing and scheduling,
- available resources,
- storage implementations.

The conceptual Channel behavior remains the same.

