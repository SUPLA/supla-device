# Reading remote channels

Use `RemoteChannel` or `ServerRemoteChannel` to access an existing SUPLA Channel
by its global **ChannelId** from Cloud. This is not
the device-local ChannelNumber. A handle does not create a local SUPLA Channel
or duplicate the remote value cache. These APIs are not available on AVR.

## Binding pool capacities

`ResourceBindingManager::relayBindingStatus()` reports the stored assignment of a
local PumpSwitch/HOCS relay, independently of peer sessions, values and temporary
authorization availability. `Configured` does not authorize actuation;
`relayDemand()` still applies the live permission and identity-transition checks.
Before storage is loaded, after failed key enumeration or during a full SERVER
scope fence, the status is `Unknown`. With no channel identity mapping, an empty
stored topology proves `None`; a nonempty topology remains `Unknown` rather than
guessing from a reused local channel number. Explicit revoke, empty binding sets
and identity migration remove the corresponding stored assignments. Missing
SERVER identity also means `Unknown` for a matching stored SERVER binding.

Cloud projects each configured HVAC and relay pair alongside the READ ACL.
After the Destination acknowledges its association, Server sends a complete
ordered snapshot. Retargeting a relay on the same device changes the snapshot
even if the READ ACL stays identical. Configuring a new pair requires Server.
The Destination restores the last accepted snapshot offline and uses ordinary
SupLAN READ for live HVAC values. A LOCAL gateway terminates this logic at its
own relay representation.

`SUPLAN_MAX_RESOURCE_BINDINGS` limits incoming pairs across all peers.
`SUPLAN_MAX_BINDINGS_PER_PEER` limits one snapshot. The defaults are 8 pairs
on Constrained and 32 on Standard and Large. The protocol allows up to 70.
An oversized snapshot is rejected in full.

## Choose the delivery mode

| Handle | Delivery | Permissions |
| --- | --- | --- |
| `Supla::RemoteChannel(id, permissions)` | SupLAN D2D: direct LAN communication with the Source | READ, CONTROL, ACTION_TRIGGER |
| `Supla::ServerRemoteChannel(id)` | Server Stream: the existing connection to SUPLA Server | READ only |

D2D needs a SupLAN Source and LAN discovery/UDP connectivity. Once provisioned,
it can operate without Internet or Server connectivity. Server Stream can read
a Source in another LAN, including one without SupLAN D2D support, but depends
on the Destination's Server connection. There is no automatic fallback between
the two modes. Access approval/provisioning is specific to the selected mode.

Choose **one** of these declarations for a thermometer:

```cpp
#include <SuplaDevice.h>
#include <math.h>
#include <supla/channels/remote_channel.h>

Supla::RemoteChannel thermometer(12345, Supla::READ);
```

Or, for delivery through Server:

```cpp
#include <SuplaDevice.h>
#include <math.h>
#include <supla/channels/server_remote_channel.h>

Supla::ServerRemoteChannel thermometer(12345);
```

Keep the handle alive, for example as a global object. Do not construct a new
handle on every loop iteration. Both modes require `enableSupLan()` before
`begin(SUPLA_SUPLAN_MIN_PROTO_VERSION)`, TLS registration, SERVER identity and
synchronization, and the appropriate access grant. The SDK handles ENSURE,
READ refresh, subscriptions and recovery; applications do not implement them.

`configure(newId, permissions)` retargets an existing handle and returns whether
the configuration was accepted. `deactivate()` stops using the handle. Obtain
fresh state after these operations. Deactivation/deletion removes the local
consumer; it does not revoke an already approved Cloud grant.

## Read the latest state

With network/storage configuration provided by your application, the common
read pattern for either declaration above is:

```cpp
bool deviceStarted = false;

void setup() {
  deviceStarted = SuplaDevice.enableSupLan() &&
                  SuplaDevice.begin(SUPLA_SUPLAN_MIN_PROTO_VERSION);
}

void loop() {
  if (!deviceStarted) return;
  SuplaDevice.iterate();

  const auto state = thermometer.state();
  const double temperature = state.temperature();
  if (isfinite(temperature)) {
    // Use temperature, in degrees Celsius.
  } else {
    // No usable temperature. Show "unavailable" or apply your safe fallback.
    // Do not substitute 0 C for missing data.
  }
}
```

Calling `state()` reads the latest received value. The SDK manages the
communication schedule independently of the frequency of your reads.

### Available values and their types

Local Channels and remote handles share the
[typed ChannelState readers](../concepts/channels.md#reading-a-value).
Use `type()` and `function()` for metadata. Use `receivedMs()` for the reception
time on the SDK monotonic clock and `validityTimeSec()` for the advertised
validity. Obtain the current view before checking availability.

Use the return value of `binary()` to check whether the input was read
successfully.

```cpp
Supla::RemoteChannel binaryInput(23456, Supla::READ);

void readBinaryInput() {
  const auto state = binaryInput.state();
  bool active = false;
  if (state.binary(&active)) {
    // active may legitimately be false. The read itself succeeded.
  } else {
    // Unavailable data or an incompatible Channel type.
  }
}
```

For a relay, use `state.relay(&on)`. Both methods leave the output
untouched if the read fails.

### Lifetime and freshness

`ChannelState` is a **borrowed, read-only view**, not an owned snapshot. Use it
immediately and obtain a new view after the next `SuplaDevice.iterate()`. Do not
retain it across handle reconfiguration/deactivation, deletion or manager
teardown. Copying the `ChannelState` object does not copy the cached value.
Copy a decoded scalar into your own variable if needed, and separately track
whether you may still use it.

For an available remote snapshot, its reception age can be calculated as
`uint32_t ageMs = millis() - state.receivedMs();`. This is delivery age, not the
age of the Source's physical measurement. A zero timestamp by itself does not
prove that no snapshot exists; use availability checks.

An SDK snapshot marked `FIRMWARE_UPDATE_ONGOING` remains readable during
OTA. The transition between this flag and `ONLINE` preserves condition
history. Normal authorization and expiration checks still apply.

D2D snapshots expire according to the Source's SupLAN validity (default 180 s).
The Source can override this, including zero to disable timed expiration.
A temporary session loss can leave an unexpired cached value available; expiry,
an unavailable Source snapshot or revoked access makes it unavailable. Server
Stream follows Server-owned Offline/expiry and becomes unavailable on loss of
the Destination's Server connection; do not add a local D2D TTL countdown to it.

## Permission is separate from data availability

`hasReadPermission()`, `hasControlPermission()` and
`hasActionTriggerPermission()` describe effective permissions for this handle.
They do not promise transport/session readiness or an available value. Request
READ to read snapshots; CONTROL also implies READ. ACTION_TRIGGER subscribes to
incoming Action Trigger events and is not a permission to execute a CONTROL.

Use `accessStatus()` for diagnostics and `channelAccessStatusName(status)` to
print a readable name:

| Status | Meaning |
| --- | --- |
| `AUTHORIZED` | All permissions requested by this handle are granted. A session or first value may still be missing. |
| `PENDING_APPROVAL` / `REJECTED` | Access is awaiting approval or has been rejected. |
| `PROVISIONING` | The requested permissions are not yet effective. |
| `IDENTITY_UNRESOLVED` | The SERVER identity needed to resolve the handle is not ready. |
| `RESOURCE_LIMIT` | The handle could not be admitted to the bounded manager resources. |
| `INVALID` | Invalid/deactivated handle or unsupported request. |
| `LOCAL_CHANNEL` | A generic `ChannelHandle` resolved to a local Channel; `RemoteChannel` requires a remote target. |

Always use the `state()` checks above to decide whether a value can be read.

For D2D CONTROL, `setValue(value[8], durationMs)` and
`executeAction(actionId, params, length)` require CONTROL permission. A `true`
result means local admission, not confirmation of remote execution or delivery.
Commands are best effort, with bounded transport handling; they do not provide
persistent state synchronization or replay the last selection after reconnect.
Server Stream is READ-only.

## Complete examples

- [SupLAN remote thermometer](../../examples/esp/SupLanRemoteThermometer/README.md)
- [Server Stream thermometer](../../examples/esp/ServerStreamThermometer/README.md)
- [D2D relay via setValue()](../../examples/esp/SupLanRemoteRelaySetValue/README.md)
- [D2D relay via executeAction()](../../examples/esp/SupLanRemoteRelayExecuteAction/README.md)

### Configuration persistence

The SDK accepts a configuration write when its Config setters (or key removal)
and `commit()` succeed; it does not read data back to verify the write or restore
previous staged values after failure. A failed candidate may therefore reach
storage during a later unrelated commit and appear after restart; binding and
association senders can retry their idempotent requests normally. SERVER identity,
root and migration-fence records retain their staging rollback protection.

### Binding storage allocation

Ordinary RemoteChannel READ/CONTROL does not allocate the HVAC binding manager
at startup. The manager is allocated on first binding use, explicit
`resourceBindings()` access, or discovery of retained binding
records in `sl-peers`. Existing records are considered without an Internet connection and
before an association replacement can acknowledge removal of related topology.
A Source grant alone requires no binding manager or dedicated session.
The Destination allocates contributor storage on the first nonempty snapshot
and releases it when the last binding is withdrawn.

### Peer and binding persistence

SERVER associations and received binding sets share the versioned, CRC-protected
`sl-peers` blob. An association update and its mandatory binding removal are one
Config write and commit; runtime changes follow only after success. The SDK
trusts the Config result without readback. A rejected candidate can still become
visible after restart on backends that wrote it before reporting a commit error.

Unreleased `sl-peer-*` and `slb_*` records are discarded before SERVER identity
is read; they are never converted. A failed cleanup or store read leaves peer
state unloaded and retries at most once per second. Invalid blob structure,
version, checksum or capacity is removed through Config and starts empty;
read/allocation errors leave the stored blob untouched. The previous unreleased
v1 binding format invalidates the entire blob. Devices with these records need
Server to provision their associations again. Full SERVER scope migration
removes the stored bindings and their revisions. Bindings still require live
authority to act, and their configured status is independent of transport
availability.

The whole-store update uses one temporary buffer for the existing blob plus
the incoming record, capped by the profile maximum. It does not reserve the
profile maximum for small configurations. NVS also needs room for the old and new blob during
replacement; the Standard maximum is not guaranteed to fit alongside other
settings in a 16 KiB NVS partition. Board partition sizing remains a product
choice, and failed writes are reported rather than increasing storage limits.
