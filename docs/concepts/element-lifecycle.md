# Element lifecycle

This document describes the **Element lifecycle** in **supla-device**
and the callback execution order.

The lifecycle is identical across platforms
(Arduino, ESP-IDF and Linux).

---

## Overview

An **Element** represents an internal building block of device logic.

During device operation:
- Elements are created by the developer,
- registered internally by supla-device,
- executed in a defined and repeatable order.

The lifecycle consists of:
- initialization callbacks,
- runtime callbacks,
- optional periodic callbacks for timer subscribers.

---

## Lifecycle phases

### 1) Creation phase

Elements are created by the developer in firmware.

Important rules:
- all Elements should be created **before** the device runtime starts,
- Elements are automatically registered internally during creation,
- no callbacks are executed at this stage.

At this point:
- configuration is not yet loaded,
- storage is not yet available,
- network is not initialized.

---

### 2) Configuration loading phase

This phase occurs during device startup.

#### onLoadConfig

Called to load **configuration data** for the Element.

Typical use:
- read configuration values from configuration storage,
- restore settings configured via SUPLA Cloud,
- initialize internal parameters based on configuration.

Notes:
- configuration storage may be unavailable if not configured,
- this method should not access hardware.
- Elements that do not require configuration may ignore this callback.

---

### 3) State loading phase

#### onLoadState

Called to load **runtime state** from persistent storage.

Typical use:
- restore counters or positions,
- load calibration data,
- restore last known state.

Notes:
- state storage is optional,
- Elements that do not require state may ignore this callback.

---

### 4) Initialization phase

#### onInit

Called after configuration and state are loaded.

Typical use:
- initialize GPIOs,
- configure peripherals,
- set initial Channel state.

Notes:
- hardware access is expected here,
- configuration and state are already available.

---

## Runtime phase

After initialization, the device enters its main runtime loop.
During this phase, the following callbacks may be executed.

---

### iterateAlways

Called on **every iteration** of `SuplaDevice.iterate()`,
regardless of connection state.

Typical use:
- time-critical logic,
- internal housekeeping tasks,
- state checks independent of network connectivity.

Important:
- this method must be **non-blocking**,
- avoid long operations or delays.

---

### iterateConnected

Called on each iteration **only when the device is connected
and registered** with SUPLA Server.

Typical use:
- sending Channel state updates.

Notes:
- not called when the device is offline,
- should also remain non-blocking.

---

### onRegistered

Called **every time**, after the device successfully registers
with SUPLA Server.

Typical use:
- actions that require confirmed registration,
- initial synchronization with server state.

---

## Timer callbacks

Include `<supla/timer.h>` and inherit from `Supla::Timer` for `onTimer()`,
`Supla::FastTimer` for `onFastTimer()`, or both. These callbacks have moved
out of `Supla::Element`. Keep `override` on each callback to catch missing
bases at compile time. If a parent class already provides the timer base,
override the callback directly. A timer can also work without an Element.

```cpp
class PulseSampler final : public Supla::FastTimer {
 protected:
  void onFastTimer() override {
    // Sample the input.
  }
};
```

Objects constructed before platform timer startup subscribe automatically
unless the constructor passes `false` to the corresponding timer base.
`ElementMode::Detached` only controls the Element list. A component whose
owner forwards ticks should also disable automatic timer registration.

Objects constructed after timer startup remain inactive until explicitly
started. The owning task can manage a dynamic sampler as follows.

```cpp
auto *sampler = new PulseSampler;
sampler->startFastTimer();  // After construction and initialization.
// ...
sampler->stopFastTimer();   // Before destruction.
delete sampler;
```

The two subscriptions are independent. Start and stop are idempotent.
Use `isTimerActive()` or `isFastTimerActive()` to check membership.
Stop both subscriptions if both were started. Destroy the object through
its concrete type or a base with a virtual destructor such as `Element`.
The `Timer` and `FastTimer` destructors are protected and non-virtual.
They remove leftover entries, but run too late to protect derived destructors.

Start, stop and membership queries share the dispatcher's timer lock.
Never call them from a timer callback or while holding the timer lock.
On ESP32, stop waits for an in-progress callback to return. Serialize the
lifetime of the object in the owning task and detach any other references
before deletion. Stopping a timer does not remove actions or channel links.

On ESP32 and Linux, local actions run synchronously under the same recursive
lock as timer callbacks. A local action can trigger another action. Keep
handlers short and avoid waiting for a task that needs the timer lock.
Before destroying a handler, remove its registrations from the owning task
while the complete handler is still alive.

On AVR, a local action runs with the caller's interrupt state. An action
triggered by a timer ISR must still follow interrupt handler restrictions.

### onTimer

Called periodically (typically every ~10 ms).

Typical use:
- periodic checks,
- debouncing,
- scheduling lightweight tasks.

Important:
- must execute quickly,
- must not block.

---

### onFastTimer

Called at a higher frequency (typically ~1 ms, or ~0.5 ms on Arduino Mega).

Typical use:
- very time-sensitive logic,
- precise timing operations.

Important:
- **extremely time-critical**,
- keep logic minimal,
- avoid any blocking or heavy computation.

---

## State saving phase

### onSaveState

Called periodically during runtime.

Typical use:
- save runtime state to persistent storage,
- store counters or positions.

Notes:
- not called on every iteration,
- storage implementation controls write frequency,
- Elements should assume this method is called infrequently.

Note:
Frequent state writes may reduce Flash memory lifetime.
See also:
- [How-to: Storage](../howto/storage.md) – write frequency and wear considerations.

---

## Callback execution order (summary)

The typical execution order is:

1. Element creation  
2. onLoadConfig  
3. onLoadState  
4. onInit  
5. onRegistered (once, after successful registration)  
6. Runtime loop:
   - iterateAlways
   - iterateConnected (if connected)
   - onTimer and onFastTimer run independently on their own schedules
   - onSaveState (periodically)

---

## Best practices

- Keep callbacks short and non-blocking.
- Separate configuration logic from runtime logic.
- Use configuration storage for user-configurable parameters.
- Use state storage only when persistence is required.
- Preserve Channel numbering and Types when modifying firmware.


