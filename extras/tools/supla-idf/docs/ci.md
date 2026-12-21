# CI build and packaging

Producer repositories own their CI workflows. Check out the producer and
`supla-device` at the revisions required by the job. The toolkit can run
from `supla-device/extras/tools/supla-idf`. Use a separate checkout if the
job needs a different tools revision or still uses the standalone toolkit.

## Standard build and package helper

This helper produces standard packages for build validation and comparison.
For firmware handoff with the mandatory CVE review, use the separate
[pinned release commands](pinned-release.md#vulnerability-review-before-packaging).
Pinning the checkouts in the examples below selects the input revisions.

`ci/build-package.sh` performs the shared sequence:

1. print the exact `HEAD` commits for the tools, producer and SDK paths, and
   persist them in build metadata for a real build;
2. optionally compare those commits, including ESP-IDF when it is a checkout,
   with expected full SHA-1 values;
3. validate the manifest;
4. run the unified source, certificate, and partition checks without reading
   private-key contents;
5. validate the selected sdkconfig profile;
6. resolve and print the automatic package version, or print the explicit
   release label;
7. run the isolated `supla-idf build` command with live text output;
8. create both package ZIP files;
9. verify both ZIP files.

The script only consumes already checked-out directories.  It does not clone,
fetch, clean, modify, or delete a checkout.  `--dry-run` stops before build
and package writes while still checking the manifests, profile, and version.

## Matrix runner

`ci/run-matrix.sh` discovers every product in the manifest and invokes the
single-product entry point once per product.  Each product receives an
independent output directory below `--output-root`; the default policy stops
on the first failure and returns a non-zero status.  Use
`--continue-on-error` when the CI job should collect all product failures:

```text
tools/ci/run-matrix.sh \
  --manifest "$PROJECT_DIR/catalog/vendors/abc.json" \
  --project-dir producer \
  --supla-device-dir supla-device \
  --output-root "$OUT" \
  --idf-path "$IDF_PATH" \
  --expected-tools-commit <tools-sha> \
  --expected-project-commit "$GITHUB_SHA" \
  --expected-supla-commit <supla-device-sha> \
  --continue-on-error
```

Repeat `--product NAME` to select a subset.  With no product option all
manifest products are run in sorted order.  `--dry-run` applies to every child
pipeline and creates no build, package, or producer-checkout files.

Example for a producer:

```text
tools/ci/build-package.sh \
  --product abc_board \
  --manifest "$PROJECT_DIR/catalog/vendors/abc.json" \
  --project-dir producer \
  --supla-device-dir supla-device \
  --output-root output/abc_board \
  --idf-path "$IDF_PATH" \
  --expected-tools-commit <tools-sha> \
  --expected-project-commit <producer-sha> \
  --expected-supla-commit <supla-device-sha> \
  --expected-idf-commit <idf-sha>
```

For a standard package, pass a version label explicitly when the workflow
has one. Otherwise the default `--version auto` uses the shared
convention described in [version and provenance](packaging.md#version-and-provenance).

## GitHub Actions checkout contract

The producer repository chooses the immutable refs. This example uses one
`supla-device` checkout for the toolkit and library. Set the repository
variables `SUPLA_DEVICE_REPOSITORY` and `SUPLA_DEVICE_SHA` to the SDK repository
and its full commit SHA.

```yaml
jobs:
  firmware:
    runs-on: ubuntu-24.04
    container: espressif/idf:v6.0.2
    steps:
      - uses: actions/checkout@v4
        with:
          path: producer
          ref: ${{ github.sha }}
      - uses: actions/checkout@v4
        with:
          repository: ${{ vars.SUPLA_DEVICE_REPOSITORY }}
          ref: ${{ vars.SUPLA_DEVICE_SHA }}
          path: supla-device
          submodules: recursive
      - name: Build and package
        env:
          SUPLA_DEVICE_SHA: ${{ vars.SUPLA_DEVICE_SHA }}
        run: |
          OUT="$(mktemp -d)"
          supla-device/extras/tools/supla-idf/ci/build-package.sh \
            --product abc_board \
            --manifest producer/catalog/vendors/abc.json \
            --project-dir producer \
            --supla-device-dir supla-device \
            --output-root "$OUT" \
            --idf-path "$IDF_PATH" \
            --expected-tools-commit "$SUPLA_DEVICE_SHA" \
            --expected-project-commit "$GITHUB_SHA" \
            --expected-supla-commit "$SUPLA_DEVICE_SHA"
```

Publish the verified ZIPs from `$OUT/package/` as build artifacts. The
`$OUT/build/` directory contains the producer source snapshot and local
diagnostic files.
Use the [pinned release guide](pinned-release.md) to produce a reviewed
handoff package.

Source linting is available as a separate host gate:

```text
tools/bin/supla-idf lint cpp \
  --manifest "$PROJECT_DIR/catalog/vendors/abc.json" \
  --project-dir producer
```

The workflow should provision and pin its cpplint version before making this
gate mandatory. The build-package entry point does not silently add that
external dependency.

See [build-backed comparisons](compare.md#compare-a-legacy-build-with-the-toolkit)
for the separate compatibility matrix.
