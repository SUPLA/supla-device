# Validate projects

Use `supla-idf doctor` to check the build environment and `supla-idf check`
to check a producer catalog. These commands read the project without modifying it.

## Environment

```sh
supla-idf doctor --json
supla-idf doctor --check-cpp-lint
```

The default checks cover Python, `IDF_PATH`, `idf.py`, `SUPLA_DEVICE_PATH`,
Git and CMake. The second invocation also resolves cpplint.

## Unified command

Check every product in a manifest:

```sh
bin/supla-idf check \
  --manifest "$PROJECT_DIR/catalog/vendors/abc.json" \
  --project-dir "${PROJECT_DIR}" \
  --json > "$OUT/check.json"
```

The command runs certificate validation for the checkout and source-integrity
checks for every manifest product. Integrity checks cover board files, CMake
target identity, partition syntax, certificate embedding, plaintext-key
references, encrypted NVS layout, and advisory firmware/security hooks.
Warnings are retained in the report; `--strict` promotes advisory integrity
findings to errors.

Select one product to limit certificate and source-integrity checks to its board:

```sh
bin/supla-idf check abc_board \
  --manifest "$PROJECT_DIR/catalog/vendors/abc.json" \
  --project-dir "${PROJECT_DIR}" \
  --strict
```

The JSON shape has `certificates`, an `integrity` array, an optional
`cpp_lint` report, and a summary of products, errors, and warnings. Exit status
is `0` when all selected checks pass, `1` when a check reports a finding that
fails the selected policy, and `2` when inputs cannot be inspected.

## Optional C++ lint

The cpplint dependency remains opt-in because CI must provision and pin its
version explicitly:

```sh
bin/supla-idf check abc_board \
  --manifest "$PROJECT_DIR/catalog/vendors/abc.json" \
  --project-dir "${PROJECT_DIR}" \
  --cpp-lint --dry-run --json
```

`--cpp-lint` adds the existing manifest-scoped source collector and preserves
cpplint's exit status. `--dry-run` plans its commands without starting cpplint.
No check decrypts private keys, creates build output, or modifies a producer
checkout.

## Focused checks

Use `integrity check PRODUCT` or `integrity check-all` to check board sources
and partition definitions. Use `validate partitions FILE --flash-size 4M`
for a standalone partition CSV and `validate certificates --project-dir .`
for certificates. Use `lint cpp` to run cpplint independently.

The partition check resolves blank offsets and validates alignment, overlap
and optional flash bounds. Certificate checks cover the X.509 common name
and expiry, plus presence and size of the encrypted private-key file.
Use `--min-expiry YYYY-MM-DD` to override the default of `2034-01-01`.

## Manifest-scoped linting

Lint one product:

```sh
bin/supla-idf lint cpp abc_board \
  --manifest "$PROJECT_DIR/catalog/vendors/abc.json" \
  --project-dir "${PROJECT_DIR}"
```

Lint every product listed in a manifest:

```sh
bin/supla-idf lint cpp \
  --manifest "$PROJECT_DIR/catalog/vendors/abc.json" \
  --project-dir "${PROJECT_DIR}" \
  --format json > "$OUT/lint.json"
```

Selecting a product requires `--manifest`. A manifest-scoped run validates
that each selected board and its `main` directory exist. `board_template`,
build, cache, `managed_components`, and Git directories are not discovered by
an unscoped scan.

## Dry-run and filters

`--dry-run` prints the exact commands without starting cpplint or changing any
file:

```sh
bin/supla-idf lint cpp abc_board \
  --manifest "$PROJECT_DIR/catalog/vendors/abc.json" \
  --project-dir "${PROJECT_DIR}" \
  --dry-run
```

The default filter is `-build/include_subdir`, matching the producer scripts.
Pass `--filter` repeatedly to replace it:

```sh
bin/supla-idf lint cpp abc_board \
  --manifest "$PROJECT_DIR/catalog/vendors/abc.json" \
  --project-dir "${PROJECT_DIR}" \
  --filter=-build/include_subdir \
  --filter=-whitespace/line_length
```

Text mode prints a board marker and streams cpplint output while it runs. JSON
mode includes the plan, all board commands, captured output, and return codes.
The CLI returns `0`
only when every invocation succeeds, `1` when cpplint reports a failure, and
`2` for invalid inputs or a missing project/manifest.
