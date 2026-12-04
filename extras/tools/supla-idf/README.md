# SUPLA ESP-IDF toolkit

Shared configuration layers, build orchestration, packaging, and factory
planning for external ESP-IDF projects. Each project owns its own manifests
under `catalog/vendors/`.

Run `supla-idf help` for common workflows or `supla-idf help build` and
`supla-idf help package` for profiles, options and examples.

Terminal output shows warnings in orange and errors in red. On POSIX, live
builds also preserve ESP-IDF's terminal colors. Set `NO_COLOR=1` for plain
output. JSON output and captured build metadata stay plain.

## Quick start

In a `supla-device` checkout, add `extras/tools/supla-idf/bin` to `PATH`:

```sh
export PATH="$SUPLA_DEVICE_CHECKOUT/extras/tools/supla-idf/bin:$PATH"
```

Set `SUPLA_DEVICE_CHECKOUT` to that checkout's absolute path. The bundled
toolkit uses the containing checkout as the default library. Set
`SUPLA_DEVICE_PATH` or pass `--supla-device-dir` to select another worktree.
For a standalone toolkit checkout, add its `bin` directory to `PATH` and set
`SUPLA_DEVICE_PATH` to your library checkout.

Activate the producer's ESP-IDF environment. From a board directory, run:

```sh
supla-idf debug -j4
supla-idf monitor
```

From the producer project, build and package a manifest product:

```sh
supla-idf build abc_board --profile release --package
```

For Bash completion, add the following line to `~/.bashrc` after the toolkit's
`PATH` entry, or run it directly for the current shell:

```bash
source <(supla-idf completion bash)
```

## Explore the toolkit

From the toolkit checkout, copy the synthetic example to a user-selected
directory outside the checkout. Set `TOOLS_DIR` to this checkout and
`PROJECT_DIR` to the copied project. Run from the project:

```sh
cd "$PROJECT_DIR"
"$TOOLS_DIR/bin/supla-idf" list
"$TOOLS_DIR/bin/supla-idf" manifest validate
"$TOOLS_DIR/bin/supla-idf" sdkconfig audit-devices --require-manifests
"$TOOLS_DIR/bin/supla-idf" sdkconfig plan abc_board --profile release
```

- [Builds and local debug](docs/build.md) and [project manifests](docs/manifests.md)
- [Firmware packaging and OTA metadata](docs/packaging.md) and [pinned releases](docs/pinned-release.md)
- [ESP-IDF configuration](docs/sdkconfig.md) and [project checks](docs/checks.md)
- [CI builds](docs/ci.md) and [artifact comparison](docs/compare.md)
- [Factory planning](docs/factory.md), [product documentation](docs/product-docs.md) and [architecture](docs/architecture.md)

The example and tests use synthetic inputs. From the toolkit checkout, run
the tests with:

```sh
PYTHONPATH=src pytest -q --integration
```

## License

The toolkit is licensed under the [GNU General Public License, version 2 or
later](LICENSES/GPL-2.0-or-later.txt) (`GPL-2.0-or-later`). File licensing
metadata is declared in [REUSE.toml](REUSE.toml). Run `reuse lint` with a
version of REUSE that supports `REUSE.toml` to validate it.
