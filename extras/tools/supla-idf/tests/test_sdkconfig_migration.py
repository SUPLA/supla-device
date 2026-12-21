import io
import json
import tempfile
import unittest
from pathlib import Path

from supla_tools.cli import main
from supla_tools.manifest import Manifest
from supla_tools.sdkconfig_migration import (
    MigrationPolicy,
    SdkconfigMigrationError,
    compare_product_sdkconfig,
)


def _manifest(*, encryption: bool = True) -> Manifest:
    return Manifest.from_dict(
        {
            "format_version": 1,
            "repository": "fixture",
            "toolkit": {"version": "fixture"},
            "supla_device": {"ref": "fixture"},
            "idf": {"version": "6.0.2"},
            "defaults": {
                "profiles": ["debug", "release", "release_logs"],
                "flash_encryption": encryption,
                "sdkconfig": {
                    "defaults": ["sdkconfig.defaults"],
                    "production": ["sdkconfig.prod"],
                },
                "partitions": "partitions.csv",
                "version_file": None,
                "extra_artifacts": [],
            },
            "products": {
                "fixture_board": {
                    "directory": "board",
                    "binary": "fixture_board",
                    "target": "esp32",
                }
            },
        }
    )


def _write(path: Path, content: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(content, encoding="utf-8")


def _fixture(root: Path, *, legacy_extra: str = "", tools_extra: str = "") -> tuple[Path, Path]:
    project = root / "producer"
    board = project / "board"
    legacy = project / "sdkconfigs"
    toolkit = root / "tools"
    shared = toolkit / "sdkconfig"
    _write(board / "sdkconfig.defaults", "CONFIG_BOARD=y\n" + legacy_extra)
    _write(board / "sdkconfig.prod", "CONFIG_PRODUCTION=y\n")
    _write(board / "partitions.csv", "# fixture\n")
    common = 'CONFIG_IDF_CMAKE=y\nCONFIG_COMMON=y\n'
    target = 'CONFIG_IDF_TARGET_ARCH_XTENSA=y\nCONFIG_IDF_TARGET_ARCH="xtensa"\nCONFIG_IDF_TARGET="esp32"\n'
    _write(legacy / "common.defaults", common)
    _write(legacy / "target_esp32.defaults", target)
    _write(legacy / "common.prod.defaults", "CONFIG_SUPLA_DEBUG_BUILD=n\n")
    _write(legacy / "debug.logs.defaults", "")
    _write(legacy / "release.logs.defaults", "")
    _write(legacy / "flash_encryption.prod.defaults", "CONFIG_SECURE_FLASH_ENC_ENABLED=y\n")
    _write(shared / "common.defaults", common)
    _write(shared / "features" / "wifi-rx.defaults", "")
    _write(shared / "features" / "tls.defaults", "")
    _write(shared / "features" / "tls-hardware-mpi.defaults", "")
    _write(shared / "features" / "event-loop.defaults", "")
    _write(shared / "targets" / "esp32.defaults", target)
    _write(shared / "common.prod.defaults", "CONFIG_SUPLA_DEBUG_BUILD=n\n")
    _write(shared / "features" / "flash-encryption.defaults", "CONFIG_SECURE_FLASH_ENC_ENABLED=y\n")
    _write(shared / "profiles" / "debug.defaults", tools_extra)
    _write(shared / "profiles" / "release_logs.defaults", "")
    return project, toolkit


class SdkconfigMigrationTests(unittest.TestCase):
    def test_debug_comparison_is_identical_and_has_stable_provenance(self):
        with tempfile.TemporaryDirectory() as temporary:
            project, toolkit = _fixture(Path(temporary))
            report = compare_product_sdkconfig(
                _manifest(),
                "fixture_board",
                project,
                toolkit_dir=toolkit,
            )

        self.assertTrue(report.ok)
        self.assertEqual(report.summary["different"], 0)
        self.assertFalse(report.application_build)
        self.assertEqual(report.provenance["idf"]["expected_version"], "6.0.2")
        self.assertTrue(all("/" not in layer.path[:1] for layer in report.legacy.layers))
        self.assertTrue(all("/" not in layer.path[:1] for layer in report.tools.layers))
        self.assertTrue(report.provenance["source_checkouts_modified"] is False)

    def test_release_layers_include_security_and_release_logs(self):
        with tempfile.TemporaryDirectory() as temporary:
            project, toolkit = _fixture(Path(temporary))
            report = compare_product_sdkconfig(
                _manifest(),
                "fixture_board",
                project,
                profile="release_logs",
                toolkit_dir=toolkit,
            )

        self.assertIn("feature:flash-encryption", [item.name for item in report.tools.layers])
        self.assertIn("profile:release-logs", [item.name for item in report.tools.layers])
        self.assertIn("CONFIG_SECURE_FLASH_ENC_ENABLED", report.identical)

    def test_idf_rename_aliases_are_compared_canonically(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, toolkit = _fixture(root)
            _write(
                project / "sdkconfigs" / "target_esp32.defaults",
                'CONFIG_IDF_TARGET_ARCH_XTENSA=y\nCONFIG_IDF_TARGET_ARCH="xtensa"\n'
                'CONFIG_IDF_TARGET="esp32"\nCONFIG_OLD_ALIAS=4\n',
            )
            _write(
                toolkit / "sdkconfig" / "targets" / "esp32.defaults",
                'CONFIG_IDF_TARGET_ARCH_XTENSA=y\nCONFIG_IDF_TARGET_ARCH="xtensa"\n'
                'CONFIG_IDF_TARGET="esp32"\nCONFIG_NEW_ALIAS=4\n',
            )
            idf = root / "esp-idf"
            _write(
                idf / "components" / "fixture" / "sdkconfig.rename",
                "CONFIG_OLD_ALIAS CONFIG_NEW_ALIAS\n",
            )
            report = compare_product_sdkconfig(
                _manifest(),
                "fixture_board",
                project,
                toolkit_dir=toolkit,
                idf_path=idf,
            )

        self.assertTrue(report.ok)
        self.assertNotIn(
            "CONFIG_OLD_ALIAS",
            {difference.symbol for difference in report.differences},
        )
        self.assertEqual(len(report.provenance["sdkconfig_renames"]), 1)

    def test_commented_legacy_value_matches_canonical_unset(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, toolkit = _fixture(root)
            _write(
                project / "sdkconfigs" / "target_esp32.defaults",
                'CONFIG_IDF_TARGET_ARCH_XTENSA=y\nCONFIG_IDF_TARGET_ARCH="xtensa"\n'
                'CONFIG_IDF_TARGET="esp32"\n#CONFIG_OPTION=1\n',
            )
            _write(
                toolkit / "sdkconfig" / "targets" / "esp32.defaults",
                'CONFIG_IDF_TARGET_ARCH_XTENSA=y\nCONFIG_IDF_TARGET_ARCH="xtensa"\n'
                'CONFIG_IDF_TARGET="esp32"\n# CONFIG_OPTION is not set\n',
            )
            report = compare_product_sdkconfig(
                _manifest(),
                "fixture_board",
                project,
                toolkit_dir=toolkit,
            )

        difference = next(item for item in report.differences if item.symbol == "CONFIG_OPTION")
        self.assertEqual(difference.classification, "expected")
        self.assertTrue(report.ok)

    def test_contract_difference_is_classified_as_legacy_bug(self):
        with tempfile.TemporaryDirectory() as temporary:
            project, toolkit = _fixture(Path(temporary))
            _write(
                project / "sdkconfigs" / "target_esp32.defaults",
                'CONFIG_IDF_TARGET_ARCH_XTENSA=y\nCONFIG_IDF_TARGET_ARCH="xtensa"\nCONFIG_IDF_TARGET="esp32c3"\n',
            )
            report = compare_product_sdkconfig(
                _manifest(),
                "fixture_board",
                project,
                toolkit_dir=toolkit,
            )

        difference = next(item for item in report.differences if item.symbol == "CONFIG_IDF_TARGET")
        self.assertEqual(difference.classification, "legacy_bug")
        self.assertEqual(difference.security_related, False)
        self.assertFalse(report.ok)

    def test_policy_can_justify_a_known_difference(self):
        with tempfile.TemporaryDirectory() as temporary:
            project, toolkit = _fixture(
                Path(temporary), legacy_extra="CONFIG_VENDOR_MODE=legacy\n", tools_extra="CONFIG_VENDOR_MODE=tools\n"
            )
            report = compare_product_sdkconfig(
                _manifest(),
                "fixture_board",
                project,
                toolkit_dir=toolkit,
                policy=MigrationPolicy(expected=("CONFIG_VENDOR_MODE",)),
            )

        self.assertTrue(report.ok)
        self.assertEqual(report.summary["expected"], 1)

    def test_obsolete_idf_symbol_is_toolkit_normalized(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, toolkit = _fixture(root)
            _write(
                project / "sdkconfigs" / "common.defaults",
                "CONFIG_IDF_CMAKE=y\nCONFIG_COMMON=y\nCONFIG_MBEDTLS_BIGNUM_C=y\n",
            )
            report = compare_product_sdkconfig(
                _manifest(),
                "fixture_board",
                project,
                toolkit_dir=toolkit,
            )

        difference = next(
            item for item in report.differences if item.symbol == "CONFIG_MBEDTLS_BIGNUM_C"
        )
        self.assertEqual(difference.classification, "normalized")
        self.assertTrue(report.ok)

    def test_unresolved_and_security_differences_are_separate(self):
        with tempfile.TemporaryDirectory() as temporary:
            project, toolkit = _fixture(Path(temporary))
            _write(
                project / "sdkconfigs" / "target_esp32.defaults",
                'CONFIG_IDF_TARGET_ARCH_XTENSA=y\nCONFIG_IDF_TARGET_ARCH="xtensa"\n'
                'CONFIG_IDF_TARGET="esp32"\nCONFIG_VENDOR_MODE=legacy\n',
            )
            _write(
                project / "board" / "sdkconfig.prod",
                "CONFIG_PRODUCTION=y\n",
            )
            _write(
                project / "sdkconfigs" / "target_esp32.prod.defaults",
                "CONFIG_SECURE_FLASH_ENC_ENABLED=n\n",
            )
            report = compare_product_sdkconfig(
                _manifest(),
                "fixture_board",
                project,
                profile="release",
                toolkit_dir=toolkit,
            )

        vendor = next(item for item in report.differences if item.symbol == "CONFIG_VENDOR_MODE")
        security = next(
            item for item in report.differences if item.symbol == "CONFIG_SECURE_FLASH_ENC_ENABLED"
        )
        self.assertEqual(vendor.classification, "unresolved")
        self.assertEqual(security.classification, "legacy_bug")
        self.assertEqual(report.summary["security_differences"], 1)

    def test_overlapping_classification_policy_is_rejected(self):
        with tempfile.TemporaryDirectory() as temporary:
            project, toolkit = _fixture(
                Path(temporary),
                legacy_extra="CONFIG_VENDOR_MODE=legacy\n",
                tools_extra="CONFIG_VENDOR_MODE=tools\n",
            )
            with self.assertRaisesRegex(SdkconfigMigrationError, "patterns overlap"):
                compare_product_sdkconfig(
                    _manifest(),
                    "fixture_board",
                    project,
                    toolkit_dir=toolkit,
                    policy=MigrationPolicy(
                        legacy_bug=("CONFIG_VENDOR_MODE",), tools_bug=("CONFIG_VENDOR_MODE",)
                    ),
                )

    def test_cli_compare_sdkconfig_json_and_input_error(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, toolkit = _fixture(root)
            manifest_path = root / "manifest.json"
            manifest_path.write_text(
                json.dumps(
                    {
                        "format_version": 1,
                        "repository": "fixture",
                        "toolkit": {"version": "fixture"},
                        "supla_device": {"ref": "fixture"},
                        "idf": {"version": "6.0.2"},
                        "defaults": {
                            "profiles": ["debug", "release", "release_logs"],
                            "flash_encryption": True,
                            "sdkconfig": {
                                "defaults": ["sdkconfig.defaults"],
                                "production": ["sdkconfig.prod"],
                            },
                            "partitions": "partitions.csv",
                            "version_file": None,
                            "extra_artifacts": [],
                        },
                        "products": {
                            "fixture_board": {
                                "directory": "board",
                                "binary": "fixture_board",
                                "target": "esp32",
                            }
                        },
                    }
                ),
                encoding="utf-8",
            )
            output = io.StringIO()
            status = main(
                [
                    "compare",
                    "sdkconfig",
                    "fixture_board",
                    "--manifest",
                    str(manifest_path),
                    "--project-dir",
                    str(project),
                    "--toolkit-dir",
                    str(toolkit),
                    "--json",
                ],
                stdout=output,
                stderr=io.StringIO(),
            )
            invalid = io.StringIO()
            invalid_status = main(
                [
                    "compare",
                    "sdkconfig",
                    "fixture_board",
                    "--manifest",
                    str(manifest_path),
                    "--project-dir",
                    str(root / "missing"),
                    "--toolkit-dir",
                    str(toolkit),
                    "--json",
                ],
                stdout=invalid,
                stderr=io.StringIO(),
            )

        self.assertEqual(status, 0)
        self.assertTrue(json.loads(output.getvalue())["ok"])
        self.assertEqual(invalid_status, 2)
        self.assertFalse(json.loads(invalid.getvalue())["ok"])


if __name__ == "__main__":
    unittest.main()
