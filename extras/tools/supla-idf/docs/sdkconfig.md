# ESP-IDF configuration

The toolkit composes shared and producer-owned `sdkconfig` layers for each target and build profile.

## Layer order

For a debug build the order is:

1. `sdkconfig/common.defaults`
2. `sdkconfig/targets/<target>.defaults`
3. each board `sdkconfig.defaults` file from the manifest
4. `sdkconfig/profiles/debug.defaults`

For `release`, the profile layer is `sdkconfig/common.prod.defaults`, followed
by the optional flash-encryption feature, an optional target production layer,
and the board production files.  `release_logs` adds
`sdkconfig/profiles/release_logs.defaults` after the board production files.
The shared Wi-Fi policy follows the profile layers, then the optional
certificate-bundle opt-in. Later assignments win, just
as they do in ESP-IDF's `SDKCONFIG_DEFAULTS` processing.

Products may explicitly set `"certificate_bundle": true` in their manifest.
This appends `sdkconfig/features/certificate-bundle.defaults` after all board
and profile layers, preserving ESP-IDF's FULL public CA bundle. The shared
TLS policy sets `CONFIG_MBEDTLS_CERTIFICATE_BUNDLE=n` after board and profile
defaults; the opt-in does not
change insecure-TLS flags, certificate date checks, or other TLS settings.
Direct CMake users can select the same feature with
`set(SUPLA_CERTIFICATE_BUNDLE ON)` before including `board_config.cmake`.

Products declare bundle use explicitly in their own manifest.

Check a board's selection and its source layer with:

```sh
bin/supla-idf sdkconfig explain abc_board CONFIG_MBEDTLS_CERTIFICATE_BUNDLE \
  --manifest "$PROJECT_DIR/catalog/vendors/abc.json" --project-dir "${PROJECT_DIR}" \
  --profile release
PYTHONPATH=src pytest -q tests/test_certificate_bundle.py --integration
```

The ESP32-C3 shared target layer explicitly selects RISC-V.  This corrects the
stale Xtensa selection found in older producer checkouts without modifying
those checkouts.

## Shared TLS policy

`sdkconfig/features/tls.defaults` applies after board and profile defaults
for every product. It sets TLS record content limits to
16 KiB RX and 2 KiB TX and keeps the peer certificate after the handshake.
Dynamic TLS record buffers are enabled where ESP-IDF supports them.
Early cleanup of handshake configuration and CA certificates stays disabled.

Server session tickets are enabled with a 24-hour timeout. ESP-IDF 6.0.2
requires `CONFIG_MBEDTLS_CLIENT_SSL_SESSION_TICKETS=y` to expose the server
ticket API, so client ticket support is compiled into mbedTLS.
`CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS` remains disabled.
HTTPS session resumption also requires a `supla-device` revision that sets
`configHttps.session_tickets` when server tickets are enabled.

The hardware MPI layer applies to ESP32, ESP32-C3, and ESP32-C6. The X.509
CSR writer is disabled. Local HTTPS certificate generation uses the separate
X.509 certificate writer.

## System defaults and hardware settings

The shared system event loop uses the ESP-IDF default stack size of 2304 bytes.
The debug profile selects a VERBOSE compile-time ceiling for ESP-IDF logs.

The toolkit defaults to 4 MiB flash. Boards with 8 MiB flash retain their
hardware-specific settings. Smaller flash devices are outside the supported
hardware scope. Crystal frequency follows the fitted hardware.

## Shared Wi-Fi RX policy

Every product and profile uses six static RX buffers and an RX Block Ack
window of six. `sdkconfig/features/wifi-rx.defaults` is applied after all
board/profile layers in both the CLI and direct CMake integration. This
intentionally overrides copied producer values such as RX=4; the linter
reports the explicit policy override as INFO. Legacy ESP32-prefixed RX/BA
aliases are removed from generated board layers. Producer files are unchanged.
The same policy selects four static RX management buffers and zero encrypted
ESP-NOW peers. Dynamic data RX buffers keep their existing SDK default.
The hidden `CONFIG_ESP_WIFI_DYNAMIC_RX_MGMT_BUF` integer is removed from
generated board layers: Kconfig derives it as 0 from the static buffer choice.

```sh
bin/supla-idf sdkconfig explain abc_board CONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM \
  --manifest "$PROJECT_DIR/catalog/vendors/abc.json" --project-dir "${PROJECT_DIR}" --profile release
PYTHONPATH=src pytest -q tests/test_wifi_rx_policy.py --integration
```

## Release logging and explicit production omissions

`release_logs` keeps `CONFIG_SUPLA_DEBUG_BUILD=n` and production encryption,
but enables ordinary SUPLA logs as well as ESP-IDF INFO output. A deferred
CMake policy removes the supla-device component's bare `SUPLA_DISABLE_LOGS`
definition from its own and exported compile definitions after target setup.
It does not enable `SUPLA_DEBUG` or insecure development interfaces, and does
not remove explicit caller overrides such as `SUPLA_DISABLE_LOGS=1`. The
canonical profile name remains `release_logs`.

The shared CMake adapter and direct `board_config.cmake` integration both
apply this policy. CMake 3.19 or newer is required for this profile.

A product may declare `sdkconfig.production_omit_symbols` to remove
exact legacy overrides from generated production layers.

Production omissions are an optional array of unique `CONFIG_` symbol names.
They describe intentional migration decisions, not automatic corrections or
wildcard filtering. The resolver, normalization, and migration comparator all
honor them.

Enabling logs can increase firmware size. A successful link is insufficient:
the generated image must still fit the board's existing app/OTA partitions.
## CLI

```text
bin/supla-idf sdkconfig plan PRODUCT \
  --manifest "$PROJECT_DIR/catalog/vendors/abc.json" \
  --project-dir "${PROJECT_DIR}" \
  --profile release --json

bin/supla-idf sdkconfig explain PRODUCT CONFIG_IDF_TARGET \
  --manifest "$PROJECT_DIR/catalog/vendors/abc.json" \
  --project-dir "${PROJECT_DIR}" \
  --profile release

bin/supla-idf sdkconfig lint PRODUCT \
  --manifest "$PROJECT_DIR/catalog/vendors/abc.json" \
  --project-dir "${PROJECT_DIR}" \
  --profile release --json
```

`plan` reports every input file and the final resolved symbols.  `explain`
shows all assignments of one symbol and its final value.  `lint` fails on
duplicate assignments inside a single file, a target/architecture mismatch,
or a production target invariant.  The standard debug-to-production logging
overrides are reported as `INFO`; other cross-layer overrides remain
`WARNING` so board-specific differences stay visible.

See the [shared target audit](#audit-shared-targets) and [device audit](#device-audit)
for catalog-wide checks.

## CMake integration

To run `idf.py build` directly from a board directory with the same debug
inputs as `supla-idf debug`, point `SUPLA_TOOLS_PATH` at the toolkit. Include
the native helper before selecting SDK components and before ESP-IDF's
`project.cmake`:

```cmake
if(NOT SUPLA_TOOLS_PATH)
    set(SUPLA_TOOLS_PATH "$ENV{SUPLA_TOOLS_PATH}")
endif()
include("${SUPLA_TOOLS_PATH}/cmake/native_debug.cmake")
```

The [synthetic board](../examples/abc-supla-device/abc_board/CMakeLists.txt)
also shows how to derive the toolkit location from `SUPLA_DEVICE_PATH`.
Both entry points resolve the board from its manifest, normalize the same
defaults, and keep any existing board-local `sdkconfig`. For a fresh
configuration, set the old `sdkconfig` aside before building. The native
helper leaves configuration to the adapter when an isolated `supla-idf build`
has already supplied one.

An existing board can include `cmake/board_config.cmake` before ESP-IDF's
`project.cmake`, after setting `SUPLA_IDF_TARGET`.  It accepts `SUPLA_BUILD_PROFILE`,
`SUPLA_FLASH_ENCRYPTION`, `SUPLA_BOARD_DEFAULTS`, and
`SUPLA_BOARD_PRODUCTION_DEFAULTS`. The helper also accepts the board defaults,
production defaults, and `SUPLA_CERTIFICATE_BUNDLE` through the environment.
`SUPLA_TOOLS_PATH` may be a CMake variable or environment variable pointing
at this checkout. The file sets
`IDF_TARGET` and `SDKCONFIG_DEFAULTS`; factory key provisioning remains
outside the shared toolkit.  The build command additionally supplies an
external `CMAKE_PROJECT_INCLUDE_BEFORE` adapter, so legacy producer CMake files
that force-write their own defaults cache still consume the normalized
external layers without source edits.

## Audit shared targets

Run `supla-idf sdkconfig audit` from the toolkit checkout to check the shared
target layers. This host check needs no ESP-IDF environment or producer
checkout. It covers ESP32, ESP32-C2, ESP32-C3 and ESP32-C6. ESP32-C2 uses
canonical 26 MHz crystal settings. Generated normalization handles supported
legacy board overrides.

## Device audit

From the producer checkout, run:

```sh
"$TOOLS_DIR/bin/supla-idf" sdkconfig audit-devices --require-manifests --json
```

The audit checks products and profiles in that project's catalog and flags
conventional board directories without a manifest entry. From another
directory, pass `--project-dir "$PROJECT_DIR"` and optionally
`--manifest FILE` or `--manifest-dir DIR`. Target layer auditing
(`sdkconfig audit`) uses only the toolkit's own configuration.

## Compare snapshots

```text
bin/supla-idf sdkconfig compare \
  "$LEGACY_SDKCONFIG" \
  "$SHARED_SDKCONFIG" \
  --format text
```

The report compares effective symbol values and distinguishes changed values
from symbols missing on either side. Repeated assignments with the same value
count as one symbol. Assignments with conflicting values are rejected. The command
returns status `0` when all symbols match, `1` for non-ignored differences, and
`2` when an input cannot be read or parsed.

Expected differences can be listed repeatedly with shell-style symbol globs:

```text
bin/supla-idf sdkconfig compare legacy/sdkconfig shared/sdkconfig \
  --ignore CONFIG_IDF_TARGET \
  --ignore CONFIG_BUILD_DIR_* \
  --json
```

Ignored entries remain visible in the report and are excluded from the failure
status.  Configuration, security, and target symbols should only be ignored
when the migration record explains the difference.

JSON output includes the absolute input paths, sorted identical symbols,
differences with left/right values, ignored entries, and a count summary.  It
is suitable for CI migration evidence and artifact review.
