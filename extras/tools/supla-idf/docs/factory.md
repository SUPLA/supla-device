# Factory inputs and flash planning

Use the factory planner to verify an extracted package and prepare an esptool command. The station prepares and approves any required input files.

## Flash plan

The planner expects a package extracted by the release workflow.  It reads
`package-info.json`, `flasher_args.json`, and `SHA256SUMS`, then verifies every
image selected by `flash_files` before constructing an argument-vector:

```text
bin/supla-idf factory flash-plan "$PACKAGE_DIR" \
  --port /dev/ttyUSB7 --format text
```

The result contains the package product/version, chip, image offsets and
sizes, SHA-256 values, and a complete command such as:

```text
esptool --chip esp32c2 --port /dev/ttyUSB7 \
  --before default-reset --after no-reset --no-stub write-flash \
  --flash-mode dio --flash-size 4MB --flash-freq 60m \
  0x0 bootloader/bootloader.bin ...
```

Package paths must be normalized and remain inside the extracted directory;
images must be 0x1000-aligned and non-overlapping.  Only the generated flash
settings (`--flash-mode`, `--flash-size`, and `--flash-freq`) are accepted from
`flasher_args.json`; port, chip, reset modes, and the write subcommand are
controlled by the planner.  `--write-command write_flash` is available for
older esptool installations.

JSON output is suitable for a station UI or an audit record:

```text
bin/supla-idf factory flash-plan "$PACKAGE_DIR" \
  --port /dev/ttyUSB7 --json > "$OUT/flash-plan.json"
```

## Required station inputs

Packages with `factory-inputs.json` may be valid without being ready to flash.
The planner verifies all checksummed payloads and the flash contract, then
requires a binding for every declared input. Missing, unknown, duplicate,
empty, oversized, absolute, traversal, and symlink file bindings are rejected.

```sh
bin/supla-idf factory flash-plan "$PACKAGE_DIR" \
  --factory-input-dir "$FACTORY_INPUT_DIR" \
  --factory-input device-data=prepared-device-data.bin --json
```

Each binding is a normalized relative file inside the explicitly supplied
input directory. Its size must fit the partition recorded in the package.
The plan labels each image's `origin` as `package` or `factory-input` and
includes observed SHA-256 digests. Factory digests record the supplied bytes;
they do not authenticate their identity or certify the input for production.
Station tooling remains responsible for preparing and approving those bytes.
The `ready` flag means a complete validated plan, not hardware approval.

Do not feed the packaged `flash_args` directly to esptool when factory inputs
are required: unresolved `factory-input:` tokens deliberately prevent that
incomplete invocation. This command performs no decryption, FEK/eFuse work,
erase, or flashing.

## Product layout

The canonical command resolves the manifest board and partition file, checks
alignment, overlaps, and optional flash bounds, and lists all `data,nvs`
partitions:

```text
bin/supla-idf layout plan abc_board \
  --manifest "$PROJECT_DIR/catalog/vendors/abc.json" \
  --project-dir "${PROJECT_DIR}" \
  --flash-size 4M --json
```

The JSON document contains the effective partition offsets and sizes, the
selected target, and the NVS rows.  A non-zero status means that the
partition input is invalid; an omitted `--flash-size` deliberately means that
no capacity bound was requested.

## NVS plan

An NVS values CSV and an external output path can be included in the same
document.  The ESP-IDF generator is inspected but not started:

```text
bin/supla-idf layout plan abc_board \
  --manifest "$PROJECT_DIR/catalog/vendors/abc.json" \
  --project-dir "${PROJECT_DIR}" \
  --nvs-input "$NVS_CSV" \
  --nvs-output "$OUT/nvs.bin" \
  --idf-path "$IDF_PATH" --json
```

`--nvs-input` and `--nvs-output` are a pair.  The output must be outside the
producer checkout and an existing file is never overwritten.  Use the
separate `nvs generate` command only when an explicit host-side image
generation step is authorized.

## Package flash plan

An extracted toolkit package can be attached to verify that its product and
target match the manifest and to include the shell-free `esptool` argument
vector:

```text
bin/supla-idf layout plan abc_board \
  --manifest "$PROJECT_DIR/catalog/vendors/abc.json" \
  --project-dir "${PROJECT_DIR}" \
  --package-dir "$PACKAGE_DIR" \
  --port /dev/ttyUSB7 --json
```

The package is checksum-verified through the existing factory planner.
With `--package-dir`, partition validation and any NVS plan use the
package's binary partition table. Without a package they use the product CSV.
If the package declares a station input, supply `--factory-input-dir DIR` and
one `--factory-input NAME=RELATIVE_FILE` per requirement. The command never
starts `esptool`, opens a serial port, flashes, encrypts, or provisions a device.

## Plan and generate

`nvs plan` validates the input CSV, partition table, selected partition, and
ESP-IDF generator, then prints the exact argument vector without creating an
output file:

```text
bin/supla-idf nvs plan values.csv \
  --partition-table "${PROJECT_DIR}"/abc_board/partitions.csv \
  --partition-name nvs \
  --output ${OUT}/abc_board.bin \
  --idf-path "$IDF_PATH" --json
```

`nvs generate` runs that command and verifies that the resulting file has the
partition's exact size:

```text
bin/supla-idf nvs generate values.csv \
  --partition-table "${PROJECT_DIR}"/abc_board/partitions.csv \
  --output ${OUT}/abc_board.bin \
  --idf-path "$IDF_PATH" --format text
```

The ESP-IDF format can be selected with `--nvs-version 1` or `--nvs-version 2`
(the default).  A second invocation never overwrites an existing file.  Use
`--dry-run` with `generate` to validate and display the command without
creating the output or starting the generator.  Output paths must be external
to the producer checkout; `--project-dir` enables an explicit checkout-boundary
check.

The command only creates the requested NVS binary.  It does not flash a
device, encrypt firmware, provision keys, or modify `supla-device` or producer
source files.  Flashing and any factory security procedure remain separate
steps on the flashing station.
