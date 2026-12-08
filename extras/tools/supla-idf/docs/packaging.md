# Firmware packaging

The toolkit creates a firmware ZIP and a second ZIP with the application ELF.

## Package

The package version may be explicit.  When `--version` is omitted, the tool
uses the `auto` resolver:

```text
bin/supla-idf package abc_board \
  --manifest "$PROJECT_DIR/catalog/vendors/abc.json" \
  --project-dir "${PROJECT_DIR}" \
  --build-output-dir "$BUILD_OUT" \
  --output-dir "$PACKAGE_OUT" \
  --version auto --profile release
```

The build output may come directly from `supla-idf build`: its resolved
`sdkconfig` is at the output root while ESP-IDF binaries are under the nested
`build/` directory. The packager accepts this layout as well as a traditional
`build/sdkconfig` directory.

CI should normally pass an explicit release label.  `--version auto` and an
omitted `--version` read `SUPLA_SHORT_VERSION` from the selected
`supla-device` checkout and the product `version_file`, then produce
`<SUPLA_SHORT_VERSION>_v<N>`.  For example, `abc_board_sw_v07` becomes `v7`.

Add `--dry-run --json` to validate the sdkconfig profile and list all payload
members without writing ZIP files.  Required payloads include `sdkconfig`,
bootloader, partition table, OTA data, the application binary, flash argument
files, the manifest partition CSV, and declared board extras. An existing README
is included when present. The second archive additionally contains the
application ELF.

Both ZIPs require and include the board's `main/certs/aes_key_devdata.bin.age`
under that same path. Packaging checks the age header and includes the archive
once if it also appears in `extra_artifacts`. Pinned packages take it from the
committed producer snapshot. The archive is checksummed and stays outside the
flash arguments. For packages with `device_data_contract_version` in
`package-info.json`, `verify-package` also checks that the archive is present
and has an age header. Packaging rejects plaintext private keys.

Both ZIPs also require the [six Data Act exports](build.md) from the board.
They retain their `docs/data-act/` paths and are covered by `SHA256SUMS`.
An existing `extra_artifacts` entry for the same path is included once.
Pinned packaging reads the reports from the committed producer snapshot.
`verify-package` checks for the complete set in packages created under this
requirement.

Each archive contains:

- `package-info.json` with product, target, profile, version, member list, and
  stable build provenance when `build-plan.json` is available;
- `SHA256SUMS` for every payload member;
- `updates.json` with the parameters for the SUPLA firmware update catalog;
- ZIP timestamps in local time. Source files keep their last modification
  time. Generated members and source timestamps outside the ZIP date range
  use the package time. ZIP timestamps have two-second resolution.

The package output is marked with `.supla-tools-owner`; a non-empty unmarked
directory is rejected and existing archives are never overwritten.

## SBOM and CVE scan for an ordinary package

Each ordinary `build --package` or `package` run generates a fresh SPDX SBOM
from the build's `project_description.json` and scans that SBOM for CVEs. The
same pair goes into both ZIP variants for that run. Existing scan files in the
workspace and manifest artifacts with the same ZIP member names are ignored.
The toolkit runs `esp-idf-sbom` from PATH and queries the NVD API, with a
120-second limit for generation and another 120 seconds for scanning.

```sh
supla-idf build abc_board --profile release --package
```

The warning reports the scanner's matches by CVSS severity before any
product assessment. Potential matches are counted separately. Findings
leave ordinary packages usable. If SBOM generation fails, packaging warns
and omits both files. If the CVE scan fails after generation, packaging warns
and includes the fresh SBOM.

Use `--include-scan` to require both files to be generated successfully before
writing the ZIPs. Set `OUT` to the build workspace:

```sh
supla-idf package abc_board --profile release --build-output-dir "$OUT" --include-scan
```

Both ZIPs cover the attachments in `SHA256SUMS`. The report also records the
SHA-256 of the exact SBOM scanned. [Pinned releases](pinned-release.md) use
their own build evidence and CVE review workflow.

## Firmware update metadata

Both ZIP variants include a checksummed `updates.json`. It identifies the
firmware binary, target, build profile, package version, and SUPLA platform ID.
The `platform` IDs for ESP32, ESP32-C2, ESP32-C3, and ESP32-C6 are 2, 7, 5,
and 8.

The `manufacturerId`, `productId`, and `productName` fields come from the
[product's `ota` entry](manifests.md#supla-firmware-update-identity).
Pinned builds require this entry in the committed producer manifest.
Ordinary packages for products without the entry have
`status: "unconfigured"` and null identity fields.
The build records the OTA identity, source versions and changelog in
`build-plan.json` for later packaging. For configured OTA products, the toolkit
checks the preprocessed producer code for a `setSwVersion` call that resolves
to the pinned or selected `SUPLA_SHORT_VERSION`. Supported versions are numeric,
such as `26.11` or `26.11.1`. For pinned releases the same check also
compares the arguments of `SuplaDevice.setManufacturerId`,
`SuplaDevice.setProductId`, and `SuplaDevice.setName` in the active configuration
with the manifest values. The name must be a string literal after preprocessing.
For numeric IDs, the build's C++ compiler also verifies constant expressions
such as `constexpr` variables and enum conversions. Missing, conflicting,
or unconfirmed values stop the release.
Pinned packaging requires the matching validation recorded by the build.
Ordinary packages warn and leave the OTA `version` unset if the firmware
version cannot be confirmed, including when packaging an older build without
the recorded validation. `buildVersion` is the board revision and
`packageVersion` is the full package label.

Record release notes in the board's `CHANGELOG.md` alongside its version
file. Use a second-level heading for each release:

```markdown
## 26.11 v4 (2026-11-29)

- Improved startup diagnostics.
```

The date is optional and must be a valid calendar date in `YYYY-MM-DD` format.
Each version and build pair can appear only once. The matching section body
becomes `description`, the Markdown field accepted by the update service.
A missing or empty entry or an invalid date warns for ordinary `release` and
`release_logs` packages and leaves `description` null. Debug packages can
omit the entry. Pinned packaging requires a valid matching entry from the
producer source snapshot, including in CVE report-only mode.

### OTA publication options

Pass `--ota-beta`, `--ota-security`, or `--ota-targets targets.json` to
`package` or to `build --package`. These options describe publication.
The same build profile and firmware version can be used for a beta and its
subsequent public release.

```sh
supla-idf build abc_board --profile release --package \
  --ota-beta --ota-targets targets.json
```

```json
[
  { "email": "Tester.One@Example.com" },
  { "guid": "00112233-4455-6677-8899-aabbccddeeff" },
  { "email": "qa@example.com", "guid": "11223344-5566-7788-99aa-bbccddeeff00" }
]
```

In `updates.json`, `schemaVersion` is 1. `isBeta` and `isSecurityUpdate`
default to false, and `targets` defaults to an empty list for all recipients.
An explicitly supplied targets file must contain at least one valid entry.
The toolkit trims and lowercases ASCII email addresses before hashing. It
decodes a GUID with or without hyphens and hashes its 16 raw bytes. The ZIP
contains the resulting SHA-256 hex strings as `userEmailHash` and
`guidHash`. Each list item describes a recipient. Within one item, all
specified hashes must match.

When building and packaging together, the toolkit excludes the recipient file
from the build source snapshot. Keep the file outside the producer checkout
when building first and supplying the recipient file later at packaging time.

Use the JSON when preparing a catalog entry after signing the application
binary and uploading the OTA image.

## Portable flash inputs

New packages contain a checksummed `factory-inputs.json` and declare
`flash_contract_version: 1` in `package-info.json`. Flash references are
rewritten to package-relative member names. Unknown external references are
rejected instead of copied automatically. Absolute checkout paths are omitted
from the packaged version metadata; full paths remain in local build reports.

Station-supplied images must be explicitly declared on the product:

```json
"factory_inputs": {
  "device-data": {
    "source": "main/certs/aes_key_devdata.bin",
    "partition": "supla_dev_data"
  }
}
```

The source is used only to recognize the producer's flash reference. Its
contents are not read or included in the ZIP. Offset and maximum size are
derived from the named partition in the binary partition table on the flash
plan. The original CSV is packaged for reference. The requirement is kept
even if ESP-IDF omits an optional custom flash target. Both flash argument
files use `factory-input:device-data` instead of a temporary key path. This is
an intentionally unresolved input, not a file that raw esptool can flash.

`verify-package` accepts a complete package with declared factory requirements
and reports those requirements as warnings. It checks the bootloader and
partition table addresses against the built `sdkconfig` and checks that the
application image fits the application partition at its specified address.
It also validates factory partition bounds, reserved-region overlaps, the
flash chip, and consistency of both argument files. Use the
[factory planner](factory.md) to bind prepared inputs.
An encrypted `.age` archive remains a separately packaged artifact; the
toolkit does not decrypt it or treat it as a ready-to-flash image.

## Verify

```text
bin/supla-idf verify-package \
  "$PACKAGE_OUT/abc_board_1.0.0_release.zip" \
  --product abc_board --profile release --version 1.0.0 --json
```

Verification checks archive member safety, metadata, required member
consistency, and both checksum sources.  It returns a non-zero status for
missing or modified payloads and can therefore be used as a CI gate.  No
certificate, key, FEK, eFuse, or hardware operation is performed by package
or verify-package.

## Producer-wide package artifacts

Set the optional top-level `package_artifacts` array in the producer
manifest to include shared files in both ZIP variants for every board in
that manifest:

```json
"package_artifacts": ["tools/abc_test_mode.bin"]
```

Paths are relative to the producer checkout and each file is stored at
the ZIP root under its filename. These files are checksummed ancillary
artifacts. A test-mode image stays out of the generated flash arguments.
Pinned packages take the files from the build's producer snapshot.

## Version and provenance

The board revision and `SUPLA_SHORT_VERSION` determine the automatic package
label. Use `supla-idf version resolve abc_board --json` to see the source values.
The toolkit accepts explicit labels and refuses to overwrite existing ZIPs.

Inspect `package-info.json` for available checkout commits, dirty state,
ESP-IDF version and dependency lock hash. Legacy outputs without
`build-plan.json` carry null provenance.

Pinned builds that record their manifest path package the changelog, shared
artifacts and board files such as the partition CSV and README from the
producer snapshot. Older pinned build plans use the supplied checkout for
board-level files.
