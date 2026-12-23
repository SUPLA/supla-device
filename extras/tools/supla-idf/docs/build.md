# Build firmware

Activate the ESP-IDF environment required by the producer manifest. Use an incremental build from the board directory, or isolate a build for release and comparison.

Each board built through the toolkit needs `main/certs/aes_key_devdata.bin.age`
in its board directory for every build profile. Planning checks that the file
has an age header. Pinned builds check the committed producer snapshot. The
bundled example archives contain synthetic data.

Each board also needs the six partner Data Act exports for the product.
Place the Polish and English ODS, XLSX, and CSV files under the board directory
using these names:

```text
docs/data-act/data-act_pl.ods
docs/data-act/data-act_pl.xlsx
docs/data-act/data-act_pl.csv
docs/data-act/data-act_en.ods
docs/data-act/data-act_en.xlsx
docs/data-act/data-act_en.csv
```

Generate the reports before starting the firmware build. A missing or empty
report stops build planning for every profile, including debug and dry runs.
For pinned releases, commit the reports in the producer repository before
building so they are present in the source snapshot.

## Board build number

When the manifest specifies a `version_file` (default `version.txt`), build
planning and integrity checks require one identifier of up to 31 printable
ASCII characters without whitespace.
Use `<prefix>_vNN` or the legacy `<prefix>_sw_NN` with a nonempty prefix and
one or more decimal digits. A final newline in the file is optional.

For example, `BOARD_NEW_v02` is valid and `BOARD_NEW_02` fails validation.
`board_sw_v04` and `board_sw_4` both identify build 4 of `board_sw`.

For products with OTA metadata, the build also checks that the application
image contains the exact identifier from the file in `esp_app_desc_t.version`,
including leading zeroes. A mismatch produces an OTA validation warning in
ordinary builds and fails a pinned release.

## Local development

Add the toolkit's `bin` directory to `PATH`. When the toolkit is under
`supla-device/extras/tools/supla-idf`, the containing checkout is the default
library. Set `SUPLA_DEVICE_PATH` to choose another checkout or to configure a
standalone toolkit. Activate the ESP-IDF version specified by the project
manifest. From a board directory, run:

```sh
supla-idf debug
supla-idf monitor
```

To select an alternate SDK checkout and cap parallel build jobs, run
`supla-idf debug -j4 --supla-device-dir /path/to/supla-device`.
`--idf-path /path/to/esp-idf` selects the ESP-IDF checkout explicitly.
Activate its toolchain and Python environment before compiling.
Use `--dry-run` to print the local build plan.

`debug` selects the current board from the project catalog and configures
ESP-IDF in the board's `./build` directory. Later invocations reuse the
same incremental build. The board's `./sdkconfig` stays the active
configuration, so saved local settings take precedence according to ESP-IDF's
Kconfig rules. The toolkit's defaults supply settings when ESP-IDF creates
the configuration. Use `idf.py menuconfig` to change individual settings.

For boards marked with `flash_encryption: true` in the manifest, decrypt the
device-data image before a local debug build. The default image is
`main/certs/aes_key_devdata.bin` and the default partition is `supla_dev_data`.
The board's `factory_inputs.device-data` entry can specify a different image
and partition. A missing or still age-encrypted image stops the command before
configuration. The build registers the prepared image with ESP-IDF so
`idf.py flash` includes it.

Boards that include the [native CMake helper](sdkconfig.md#cmake-integration)
can run `idf.py build` directly from a fresh board directory. This uses the
same manifest and debug layers as `supla-idf debug`. Use `idf.py flash` or
`idf.py monitor` in that directory. `supla-idf monitor` is a shortcut for the
same serial monitor and accepts `-p PORT`. The `supla-idf build` command
provides the isolated workflow for release and comparison builds.

To erase or write just the device-data partition on a board already running
the same partition layout, run from the board directory after a local build:

```sh
supla-idf dev-data-erase -p /dev/ttyACM0
supla-idf dev-data-flash -p /dev/ttyACM0
```

Both commands check the connected device's partition against the local build
before operating. `dev-data-erase` erases the whole partition, and
`dev-data-flash` writes the decrypted image. Set `ESPPORT` to omit `-p`.

## Isolated builds

An isolated local build requires a Git checkout. It copies tracked producer
files from the working tree, including local edits and initialized submodules.
Use `git add` for new sources. Untracked files, deleted files, generated
build directories, the top-level `firmware/` directory and the private targets
file are skipped. A symlink is copied as a regular file only if its target
is also a tracked file included in the snapshot.

Generated files and Component Manager state stay in the workspace. Specify a
fresh output directory for each isolated build. New output directories use
mode `0700`. Existing directories keep their permissions.

Use `supla-idf build abc_board --profile debug --package` to produce the two
debug ZIPs in the producer's `firmware/` directory. Existing ZIP names stop
this command before compilation. For reviewed releases, follow the
[pinned release workflow](pinned-release.md).

## Dry-run planning

Use dry-run first to inspect the exact command and selected environment:

```text
bin/supla-idf build abc_board \
  --manifest "$PROJECT_DIR/catalog/vendors/abc.json" \
  --project-dir "${PROJECT_DIR}" \
  --supla-device-dir "$SUPLA_DEVICE_PATH" \
  --output-dir "$OUT" \
  --profile debug --dry-run --json
```

The command is an argument vector, not a shell string.  The plan contains the
target, profile, isolated `SDKCONFIG` path, ordered `SDKCONFIG_DEFAULTS`, and
the `idf.py` cache entries.  Dry-run does not create the output directory.

In the normal text mode, build stdout and stderr are streamed to the terminal
while `idf.py` is running.  JSON mode intentionally buffers the process output
and emits one complete JSON document at the end, which keeps CI parsers from
receiving interleaved log lines on their JSON stream.  The same output remains
available in `build-result.json`.

## Real build

With the required ESP-IDF environment active:

```text
source "$IDF_PATH/export.sh"
bin/supla-idf build abc_board \
    --manifest "$PROJECT_DIR/catalog/vendors/abc.json" \
    --project-dir "${PROJECT_DIR}" \
    --output-dir "$OUT" \
    --profile debug
```

The output directory is marked with `.supla-tools-owner`.  A non-empty
unmarked directory is rejected.  A successful or failed invocation writes
`build-plan.json` and `build-result.json`; these files make command, paths,
profile, process status, and provenance reviewable without inspecting shell
history.  Provenance records toolkit, producer, `supla-device`, and ESP-IDF
Git revisions when the corresponding directories are Git checkouts, together
with the manifest's expected ESP-IDF version.

Before `idf.py` starts, the build writes legacy board defaults to
`<output-dir>/sdkconfig-normalized/`. Target identity, architecture aliases,
IDF 6-removed options, and duplicate assignments are removed there; producer
files remain untouched. The generated paths are passed through
`SDKCONFIG_DEFAULTS`. The shared CMake helper can also read the board paths
from the `SUPLA_BOARD_DEFAULTS` and `SUPLA_BOARD_PRODUCTION_DEFAULTS`
environment variables. The normalization
rules and source files are recorded in `build-plan.json`. The build also writes
`cmake-overrides/sdkconfig.cmake` and passes it as
`CMAKE_PROJECT_INCLUDE_BEFORE`; this makes the normalized target and defaults
authoritative even when a legacy producer `board_config.cmake` force-writes its
own `SDKCONFIG_DEFAULTS` cache entry.

ESP-IDF Component Manager state is also redirected to
`<output-dir>/component-state/dependencies.lock`. If the producer has a lock
file, it is copied there as an input; the producer lock is never updated by a
toolkit build. The source lock hash remains in the provenance metadata.

`--idf-path` can point at an ESP-IDF checkout when `idf.py` is not on `PATH`.
`--supla-device-dir` overrides `SUPLA_DEVICE_PATH` explicitly.  The manifest
remains the source of the product target, supported profiles, and encryption
choice.

Migrated producer CMakeLists should include this repository's
`cmake/board_config.cmake` directly.  Legacy CMake files can still be built in
parallel: the external include-before adapter supplies the same target and
defaults contract without changing their source while migration comparisons
are performed.
