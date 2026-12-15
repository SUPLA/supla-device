# Class size budgets

`extras/tools/check_class_sizes.py` compiles a generated probe with the AVR
Mega, ESP8266, ESP32, or host compiler. The probe contains `static_assert`
checks for the classes listed in `extras/tools/class_size_budgets.json`.
A missing platform limit excludes that class from the platform probe. SupLAN
classes are excluded on AVR, where SupLAN is not supported or compiled. Other
AVR class-size checks remain enabled.

Run the fast host check with:

```sh
python3 extras/tools/check_class_sizes.py --platform host
```

Run the target checks with the installed Arduino cores:

```sh
python3 extras/tools/check_class_sizes.py \
  --platform avr --platform esp8266 --platform esp32
```

To refresh the exact current values in the JSON file, first measure each
target:

```sh
python3 extras/tools/check_class_sizes.py --measure \
  --platform host --platform avr --platform esp8266 --platform esp32
```

The checked-in limits currently equal those measured values; there is no
unreviewed safety margin.

The baseline was measured on 2026-12-15 with host `g++`,
`arduino:avr:mega`, `esp8266:esp8266:generic`, and
`esp32:esp32:esp32wrover` using the locally installed Arduino core versions.
The host probe uses the same `SUPLA_TEST` and `SUPLA_DEVICE` configuration as
the host library build.

The sensor entries cover the shared channel bases and the main public sensor
families: general-purpose measurements/meters, temperature/humidity/pressure,
electricity, binary and impulse sensors, pressure/wind/rain, distance, weight,
particle, container, temperature-drop, virtual, and multi-DS sensors.
Individual third-party driver wrappers are intentionally not all listed
separately; their common sensor base is guarded here.

All generated sketches and target build directories are placed in the
system temporary directory (respecting `TMPDIR`) and removed when the check
finishes. A budget is an upper bound for the complete `sizeof(T)` on that architecture; it includes padding and
virtual bases, not just the fields added by a change.

This guard measures object/RAM layout only. It does not claim a limit for
flash, IRAM, stack, heap, or the total firmware image. Those values depend on
the selected application and linker configuration and must be checked by the
corresponding target build.

When a deliberate change needs more room, measure and review the target build
first, then update only the affected architecture entries in the JSON file.
Adding a new long-lived core class should include a corresponding entry.

## SupLAN RAM budgets

`Supla::SupLan::Runtime` shares one ACK history across sessions. Each entry
uses six bytes. `SUPLAN_ACK_HISTORY_SIZE` overrides the profile default in
`src/suplan/suplan_config.h`. Each session retains its own replay window.

| Profile | Retry slots | Deferred events | ACK entries | Host without test hooks |
| --- | ---: | ---: | ---: | ---: |
| Constrained | 2 | 4 | 16 | 4752 B |
| Standard | 4 | 8 | 32 | 6528 B |
| Large | 12 | 16 | 32 | 12128 B |

The host budget includes test hooks and measures 4864 B for Constrained.
The Arduino probes measure 4736 B for ESP8266 (Constrained) and 6512 B for
ESP32 (Standard). The budgets for `RemoteResourceManager` and
`ResourceBindingManager` exclude tables allocated on demand.

## Earlier measurements

The figures below describe earlier revisions and specific build settings.
Use the JSON limits for the current default builds.

Binding reconciliation keeps fixed revision counters and uses the existing
padding for peer/channel lookup hints. Remote consumer lookups use a bounded
filter (four bits per consumer, at least eight bytes) and two slot hints.
For the ESP32-C3 Box profile (400 bindings, 400 consumers, 200 resources),
compiler `sizeof` measurements are 16784 → 16816 B for
`ResourceBindingManager` and 19080 → 19300 B for `RemoteResourceManager`.
The latter includes 16 B for identity, topology and admission guards on the
dependency sweep, shared by all HVACs rather than retained per reference.
Together with the four-byte aggregator revision this adds 256 B of static
metadata. This excludes optional profiling and is not a runtime heap measure.

With `SUPLAN_READ_PROFILING_ENABLED=1`, `SupLAN crypto` reports call counts and
average/maximum wall time in milliseconds for peer material and session key
derivation. `SupLAN handshake` reports INIT/ACCEPT handler times, failed pending
slot admissions, and the peak retry occupancy sampled at iteration end. Handler
times include nested key derivation and sends; do not add them to crypto times.
The counters reset with each existing ten-second READ profiling window and
add 72 B to `Runtime` only when READ profiling is enabled.

Channel handles traverse the stable registry linearly, falling back to an
owner-token lookup only after callback-driven registry mutation. The registry
revision adds one shared 4-byte static counter. ESP32-C3 compiler probes show
no per-object growth: `ChannelHandle` remains 56 B. ACL revalidation uses the existing
PeerTable change event; retries and interests do not add permission caches.

The RAM representation follow-up preserves those capacities and the wire and
storage formats. For the Box definitions above (32 peers, 200 resources,
400 consumers, 400 bindings, 40 bindings per peer and 64 runtime interests),
ESP32-C3 compiler probes measure `RemoteResourceManager` 19300 -> 16900 B,
`ServerAssociations` 2268 -> 1736 B and `Runtime` 11216 -> 10960 B without
profiling (12592 -> 12336 B with READ profiling). The combined reduction is
3188 B. Consumers now own stable resource slots instead of duplicate ChannelIds
(12 -> 8 B); a resource is freed only after its last consumer is removed.
Channel cache slots omit the constant CHANNEL type (64 -> 60 B), runtime
interests retain their resource type in a reordered 12 B record instead of
16 B, and association validation uses the existing normalized ACL without a
second wire-entry array. No new allocation, generation table or reference
counter is introduced. These are object sizes, not measured firmware heap or
stack peaks.
