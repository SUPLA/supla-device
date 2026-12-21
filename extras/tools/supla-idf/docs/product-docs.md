# Generate product documentation

The Markdown generator reads the same manifest as the build and package commands. It includes configuration, partition layout, package version when resolvable, and build examples. Use producer documentation for hardware installation details.

## Generate to stdout

```sh
bin/supla-idf docs generate abc_board \
  --manifest "$PROJECT_DIR/catalog/vendors/abc.json" \
  --project-dir "${PROJECT_DIR}" \
  --supla-device-dir "$SUPLA_DEVICE_PATH"
```

The default `text` output is Markdown. Use `--json` for a machine-readable
summary that also includes the generated Markdown:

```sh
bin/supla-idf docs generate abc_board \
  --manifest "$PROJECT_DIR/catalog/vendors/abc.json" \
  --project-dir "${PROJECT_DIR}" \
  --json
```

## Write an external document

The output path must be outside the producer checkout. Existing files are
protected by default; pass `--overwrite` only when replacing an intentional
generated copy.

```sh
DOC_ROOT=$(mktemp -d "${TMPDIR:-/tmp}/supla-docs.XXXXXX")
bin/supla-idf docs generate abc_board \
  --manifest "$PROJECT_DIR/catalog/vendors/abc.json" \
  --project-dir "${PROJECT_DIR}" \
  --output "$DOC_ROOT/abc_board.md"
```

The command prints the created path. The JSON result reports the partition and
OTA counts and the exact output path; it contains no absolute checkout paths in
the generated Markdown.
