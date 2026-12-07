# Pinned releases and SBOMs

Set `supla_device_commit` on each product to the full lowercase commit SHA
used for that board. If the last released commit is unknown, omit the pin
until it can be verified. To prepare a later release, update the selected
product's pin and commit the manifest in the producer repository.

CI should select exact commits for the producer, toolkit and SUPLA library.
Use a pinned ESP-IDF checkout with its pinned toolchain or a build container
pinned by digest. Install a pinned version of Espressif's
[`esp-idf-sbom`](https://github.com/espressif/esp-idf-sbom) in that environment.
From the producer repository, build the release candidate with:

```sh
supla-idf build abc_board --profile release --pinned-release -j4
```

The build captures the producer's full HEAD SHA before looking for a manifest.
It reads the manifest and its SDK pin, sources, sdkconfig layers, component
lock, version and changelog from that commit. Staged, unstaged and untracked
files may be present. The build logs the SHA and reports when it skips local
changes. It records the SHA in build provenance and release evidence.
Use `--project-dir` to select a producer checkout from another directory.
With `--manifest` or `--manifest-dir`, the selected path must belong to the
producer checkout and exist in the captured commit.

Pinned builds require a committed producer manifest with a board pin and a
clean, committed toolkit tree. With a bundled toolkit, the tools revision is
the containing `supla-device` checkout's HEAD, and only the toolkit directory
is checked for changes and exported for the tools snapshot.
`--dry-run` plans from disposable snapshots and leaves the build output
directory untouched.

The containing `supla-device` checkout supplies Git objects by default
with a bundled toolkit. Use `SUPLA_DEVICE_PATH` or `--supla-device-dir`
to select another checkout. The library is exported at the manifest's
`supla_device_commit`, which can differ from the tools revision even in the
same repository. Fetch the pinned commit if it is missing locally.

The build prints its automatically allocated temporary workspace path.
Set `OUT` to that path for the commands below and keep the workspace until
scanning, assessment and packaging have finished. Use `--output-dir` to
select a different workspace. The build checks for existing versioned ZIPs
under `firmware/` before invoking the compiler.

The pinned build copies raw files from the three verified commits and their recorded
submodule commits into the build output directory. Initialize the submodules
before running it. Ignored or untracked working files, such as a local
`managed_components` directory, are outside the snapshot. Tracked symbolic
links are rejected so the build cannot inherit a local link target. Git
archive attributes do not affect the copied files.

After compilation, the toolkit checks that ESP-IDF selected the SUPLA
component from the exported dependency before running `esp-idf-sbom create`
on the actual `build/project_description.json`. Set `--sbom-tool` to choose an installed
executable. A generator failure or invalid SPDX tag/value output fails the
release command. The toolkit removes the generator's command line from the
SPDX header before hashing it.
Both pinned firmware ZIP variants produced by `package` include `sbom.spdx`,
`release-evidence.json`, and the final `sdkconfig` in `SHA256SUMS`.
The evidence records the board's SUPLA SHA and version, build provenance,
and hashes for the application, bootloader, binary partition table, initial
OTA data, ELF, configuration, lock, and SBOM.
`verify-package` checks that the evidence matches the package's source
provenance, firmware, configuration, and SBOM. Archive
`component-state/dependencies.lock` alongside the ZIP if present.
Pass `--pinned-release` to `verify-package` when a pinned package is expected.

Commit a resolved component lock in the producer project when Component
Manager dependencies are used. If no lock is supplied, archive the lock
produced by the first successful build so it can be reused later.
Bit-for-bit reproduction requires a separate comparison of independent builds.

### Board-local Data Act review

For boards using a Data Act firmware review, commit the exported review as
`docs/data-act/firmware-review.json` inside the board directory. Pinned builds
read the file from the producer snapshot and check the build profile, SDK pin,
and the reviewed Git contents for the board and any declared extra paths. The
review file itself is excluded so adding it can preserve the reviewed contents.
A stale or invalid file stops build planning. Boards without the file retain
the normal pinned build workflow. The review is self-contained and CI needs only
the producer commit and its usual build dependencies.

## Build, scan and package in one command

```sh
supla-idf build abc_board --profile release --pinned-release --package -j4
```

This command saves `cve-report.json` in the build workspace. If the scan
completes and the report requires no assessment, it writes and verifies
both final ZIPs in `firmware/`. If the report requires assessment, the command
exits with an error before creating ZIPs. It keeps the build outputs, SBOM,
release evidence and CVE report, and prints the exact `cve-assess` and
`package` commands to resume from that workspace.

Add `--cve-report-only` to create and verify pilot ZIPs after a completed scan,
including when the report requires assessment:

```sh
supla-idf build abc_board --profile release --pinned-release --package --cve-report-only -j4
```

A scan failure blocks both final and pilot ZIPs. The combined build command
never starts the interactive assessment. Use the separate scan command below
if you need to choose a local vulnerability database or a different timeout.

## Vulnerability review before packaging

Run the scan against the candidate's SBOM and release evidence. These files
are in the build output root. Preserve the JSON even when the scan finds CVEs.

```sh
scan_status=0
"$TOOLS_DIR/bin/supla-idf" cve-check "$OUT/sbom.spdx" \
  --release-evidence "$OUT/release-evidence.json" \
  > "$OUT/cve-report.json" || scan_status=$?
```

Codes 0 and 1 indicate a completed scan, with 1 indicating confirmed scanner
matches. Code 2 indicates a failure. Stop and rerun the scan after a failure.
The report's `status` describes confirmed scanner matches.
`review_required` also accounts for potential or scanner-excluded CVEs and
skipped packages. An exit code of 0 can still require review.
The report records the scan date, scanner version, data source, and SHA-256
of the SBOM and release evidence. The release evidence identifies the firmware.
Run the scan against current vulnerability data after compilation and before
handing off the firmware. The firmware team checks scan freshness and, when
using a local mirror, checks when it was last synced. The scan date records
when the scan ran. Packaging and verification check the report's connection
to the build and its decisions without imposing a maximum age.

Packaging requires this report and checks its package names and versions
against the SBOM. Confirmed, potential, and scanner-excluded CVEs all require
an explicit decision. A skipped package requires a coverage review. The
gate applies regardless of CVSS score. The firmware team records its own
assessment and hands it over with the SBOM and the scan report. The device
manufacturer can use this evidence in its assessment of the entire device.
Pinned handoff requires unique package name/version pairs because the
scanner report identifies packages by those fields.

Review the report in the terminal:

```sh
"$TOOLS_DIR/bin/supla-idf" cve-assess "$OUT"
```

Select an item by its number. For packages with coverage gaps, select a
group such as `2,4-6` only when the same review and reasoning applies to
each selected package. The command shows the selected packages and saves
one decision per package using the shared reason. For each CVE, select
`not_affected`, `affected`, or `pending`, then enter the reason. Use
`not_affected` only with evidence for the specific build. Use `m` to
record a CVE found outside the scan and `l` to list decisions again.

The command writes `cve-assessment.json` in the build output and saves
after each decision. Use `q` to finish, or run the command again to resume
review of the same report. A new scan requires an assessment for that
report. Preserve the previous assessment separately before starting a
review for a new report in the same directory.

Exit status 0 means the report and assessment pass the review gate.
Status 1 means that pending or affected items still block packaging.
Status 2 indicates an input or write error. After fixing an affected CVE,
build and scan the new candidate.

Pinned packaging also requires a matching entry in the board's
`CHANGELOG.md` from the producer snapshot. Use a heading such as
`## 26.11 v4 (2026-11-29)`. Its Markdown body becomes `description` in
[`updates.json`](packaging.md#firmware-update-metadata) in both ZIP variants.
For products with an OTA identity, pinned builds verify that the firmware
sets the same normal numeric version as the pinned SUPLA library.

```sh
"$TOOLS_DIR/bin/supla-idf" package abc_board --profile release --pinned-release \
  --project-dir "$PROJECT_DIR" --build-output-dir "$OUT"
```

Both ZIP variants are written to `firmware/` by default. The package version
is resolved from the build workspace snapshots. Both variants include the
scan report and any supplied assessment, covered by `SHA256SUMS`.
`verify-package --pinned-release` enforces the same gate.
Use assessment reasons suitable for the handoff. The shared build-and-package
and matrix scripts require the direct CLI for pinned releases.

### Pilot packages with the CVE report only

To test packaging before reviewing scan results, run the same package command
with `--cve-report-only`. The build still needs a completed scan report that
matches its SBOM and release evidence. The toolkit includes that report and
skips the assessment. The changelog is required in this mode as well. Both
ZIP filenames contain `_cve-report-only`.

Check a pilot ZIP with `verify-package "$PILOT_ZIP"`. It verifies the build,
report, and checksums and displays a pilot warning. For manufacturer handoff,
package the assessed build without `--cve-report-only` and use
`verify-package --pinned-release`, which rejects pilot ZIPs.

The scanner defaults to the NVD API. Use `--local-db` to use a previously
synced NVD mirror without refreshing it. Pass `--sbom-tool` to select the
scanner executable. Rescan an archived SPDX independently when new information
becomes available.
The scan times out after 3600 seconds by default. Use `--timeout SECONDS` to
adjust the limit. Scanner options are controlled by the toolkit command.
The scan considers every package listed in the application build's SBOM,
including any bootloader components listed there and packages outside the
application's dependency graph. Components found only in the separate
bootloader build are outside that inventory.
`skipped_packages` lists packages the scanner marked as skipped.

Pinned packaging uses the recorded manifest and producer files such as the
partition CSV and README from the build snapshot. See
[package provenance](packaging.md#version-and-provenance).
