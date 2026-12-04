# Project manifests

Each producer owns its manifest files under `catalog/vendors/` in its own
checkout. See the [schema](../schemas/supla-tools-v1.schema.json) and the
[synthetic project](../examples/abc-supla-device/catalog/vendors/abc.json).

From a producer checkout or any of its subdirectories, run the toolkit via
its executable path:

```sh
"$TOOLS_DIR/bin/supla-idf" manifest validate
"$TOOLS_DIR/bin/supla-idf" show abc_board
"$TOOLS_DIR/bin/supla-idf" sdkconfig plan abc_board --profile release
```

Discovery walks up to the nearest `catalog/vendors`, stopping at the current
Git checkout boundary when one exists. It never searches sibling checkouts.
`--project-dir DIR` selects a project explicitly. `--manifest FILE` selects
one file and `--manifest-dir DIR` replaces the default catalog directory.
Those two manifest options are mutually exclusive. Relative CLI paths are
interpreted from the invocation directory.

A named product must occur in exactly one candidate manifest. For commands
that expect one manifest and have no product selector, use `--manifest` when
several candidates exist. An empty catalog or ambiguous match is an input
error. An explicit manifest in a standard catalog identifies its owning project
unless `--project-dir` overrides it.

A product's directory is relative to the project. Its sdkconfig, partitions,
version and artifact paths are relative to that product directory. The
manifest's repository identifier is independent of the checkout directory name.
Common target and profile layers are supplied by the toolkit.

## SUPLA firmware update identity

Set `ota` on a product to record the identity that its firmware registers:

```json
"ota": {
  "manufacturer_id": 121,
  "product_id": 456,
  "product_name": "ABC Board"
}
```

Use the values passed to the firmware's manufacturer, product, and name
registration methods. Numeric zero is valid when the product registers that
value. The toolkit derives the platform ID from the product's ESP-IDF target.
See [package update metadata](packaging.md#firmware-update-metadata).

See [portable flash inputs](packaging.md#portable-flash-inputs) for factory
data bindings and shared package artifacts.
