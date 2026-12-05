# Compare firmware artifacts

Inspect individual build outputs or compare two directories or ZIPs. Use the build-backed comparison when you also need to run the legacy and toolkit builds.

## Inspect one artifact

```text
bin/supla-idf inspect /tmp/shared-build --json
```

The JSON report contains `members` and a summary of total bytes and
classifications. Text output is intended for a quick review; JSON is suitable
for CI records and later comparison. Classifications include `configuration`,
`partition`, `flash-layout`, `firmware`, `metadata`, and `other`.

```sh
bin/supla-idf inspect /tmp/shared-build
```

The exit status is `0` when the input is safely inspected and `2` when it is
missing, malformed, or contains an unsafe member (for example a traversal or
symbolic-link entry).

## Compare directories

```text
bin/supla-idf compare \
  /tmp/legacy-build/package \
  /tmp/shared-build/package \
  --json
```

The exit status is `0` when every member matches, `1` when there are
unignored differences, and `2` when an input cannot be inspected.  The JSON
report includes identical members, missing members, byte differences, and a
classification for each difference:

- `configuration` for `sdkconfig`;
- `partition` for `partitions.csv`;
- `flash-layout` for `flash_args` and `flasher_args.json`;
- `firmware` for `.bin` and `.elf` files;
- `metadata` for package metadata and checksum files;
- `other` for all remaining files.

## Compare ZIP archives

The same command accepts ZIP files.  Member names are checked for traversal,
backslash, NUL, duplicate, and symbolic-link entries before comparison.

```text
bin/supla-idf compare \
  /tmp/legacy-firmware.zip \
  /tmp/shared-firmware.zip \
  --ignore package-info.json \
  --ignore SHA256SUMS \
  --json
```

`--ignore` accepts a repeatable shell-style member glob.  Ignored differences
remain visible in the report but do not make the comparison fail.  Use this
only for documented metadata or path differences; configuration, partition,
flash-layout, and firmware differences should normally remain fatal.

The comparator intentionally does not infer that a renamed member is equal to
another member.

## Compare a legacy build with the toolkit

```text
source "$IDF_PATH/export.sh"
OUTPUT_ROOT=$(mktemp -d "${TMPDIR:-/tmp}/supla-compat.XXXXXX")
REPORT="$OUTPUT_ROOT/report.json"
tools/bin/supla-idf compatibility compare abc_board \
  --manifest "$PROJECT_DIR/catalog/vendors/abc.json" \
  --project-dir "$PROJECT_DIR" \
  --supla-device-dir "$SUPLA_DEVICE_PATH" \
  --output-root "$OUTPUT_ROOT" \
  --idf-path "$IDF_PATH" \
  --format json --cleanup --build-jobs 4 > "$REPORT"
```

The command runs both builds and then compares these logical members:

* final `sdkconfig`;
* application, bootloader, partition-table, and OTA images;
* `partitions.csv`, `flash_args`, and `flasher_args.json`.

Without `--cleanup`, the output root contains both source snapshots, the raw
toolkit build, and two normalized directories.  With `--cleanup`, the command
also copies the raw comparison inputs below `artifacts/legacy` and
`artifacts/toolkit`, then removes only the output-owned snapshot and `build`
trees.  The normalized directories remain the inputs to the deterministic
comparator; producer checkouts are never cleaned.

ESP-IDF embeds compile time, the application ELF digest, and image footer
checksums in `.bin` files.  The normalized copy clears only those known
build-metadata fields, so builds performed at different times or checkout
paths can be compared without hiding code, configuration, partition, or
flash-layout changes.  Use the raw build directories with the standalone
`supla-idf compare` command when byte-for-byte output is required.

`--ignore GLOB` is repeatable and keeps ignored differences visible in the
report.  It should be reserved for a documented product-specific exception.
The command returns `0` only when both builds succeed and no unignored
difference remains; `1` means a build or comparison failure, and `2` means
the inputs cannot be prepared safely.

## Matrix

`ci/run-compatibility-matrix.sh` runs the compatibility comparison for every
product selected from one manifest.  The existing `ci/run-matrix.sh` package
pipeline remains the release entry point; this second matrix is the migration
gate used while a producer is moved to shared tooling.  Each product receives
its own output directory and a failure stops the matrix unless
`--continue-on-error` is given.  Use `--jobs COUNT` to run multiple products
concurrently; use `--cleanup` to retain compact comparison artifacts and
remove output-owned build trees after each product.
`--build-jobs COUNT` limits compiler processes in both the legacy and toolkit
builds (default `6`, maximum `6`).  The matrix also enforces the global limit
`--jobs COUNT * --build-jobs COUNT <= 6`; for example, use `--jobs 2
--build-jobs 3` when two products should run concurrently.

```text
source "$IDF_PATH/export.sh"
OUTPUT_ROOT=$(mktemp -d "${TMPDIR:-/tmp}/supla-compat.XXXXXX")
tools/ci/run-compatibility-matrix.sh \
  --manifest "$PROJECT_DIR/catalog/vendors/abc.json" \
  --project-dir "$PROJECT_DIR" \
  --supla-device-dir "$SUPLA_DEVICE_PATH" \
  --output-root "$OUTPUT_ROOT" \
  --idf-path "$IDF_PATH" \
  --expected-tools-commit <tools-sha> \
  --expected-project-commit <producer-sha> \
  --expected-supla-commit <supla-device-sha> \
  --cleanup
```

The matrix runner does not clone, fetch, clean, modify, or delete a producer
checkout.  Both source snapshots and all build trees are output-owned;
`--cleanup` only removes those output-owned snapshots and build trees;
the compact `artifacts/` and `normalized/` directories remain available.
For local dirty worktrees the compatibility command snapshots the current
files (including untracked files) and excludes only `.git` and generated
`build`/`build_*` directories.  CI should still use clean, pinned checkouts
and pin all three repository commits plus the ESP-IDF image or commit.

## Verification scope

Host comparisons cover artifact contents, configuration and flash maps.
Target builds check compiler output and partition fit. Hardware validation
covers flashing, boot, peripheral behavior and production settings on the device.
