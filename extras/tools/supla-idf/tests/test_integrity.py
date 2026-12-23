import io
import json
import tempfile
import unittest
import pytest
from pathlib import Path

from supla_tools.cli import main
from supla_tools.integrity import IntegrityError, check_integrity
from supla_tools.manifest import Manifest


class IntegrityTests(unittest.TestCase):
    def _manifest(self, *, encrypted: bool = False, version_file: str | None = None) -> Manifest:
        return Manifest.from_dict(
            {
                "format_version": 1,
                "repository": "fixture",
                "toolkit": {"version": "test"},
                "supla_device": {"ref": "local"},
                "idf": {"version": "6.0.2"},
                "defaults": {
                    "profiles": ["debug", "release"],
                    "flash_encryption": encrypted,
                    "sdkconfig": {"defaults": ["sdkconfig.defaults"], "production": []},
                    "partitions": "partitions.csv",
                    "version_file": version_file,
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

    def _project(self, root: Path, *, encrypted: bool = False) -> None:
        board = root / "board"
        main = board / "main"
        main.mkdir(parents=True)
        (board / "CMakeLists.txt").write_text(
            'set(SUPLA_IDF_TARGET "esp32")\nproject(fixture_board)\n',
            encoding="utf-8",
        )
        (main / "CMakeLists.txt").write_text(
            'idf_component_register(SRCS "main.cpp")\n', encoding="utf-8"
        )
        (main / "main.cpp").write_text("void app_main() {}\n", encoding="utf-8")
        (board / "sdkconfig.defaults").write_text("", encoding="utf-8")
        (board / "partitions.csv").write_text(
            "nvs,data,nvs,0x9000,16K,\n", encoding="utf-8"
        )
        if encrypted:
            (main / "certs").mkdir()
            (main / "certs/servercert.pem").write_text("placeholder", encoding="utf-8")

    @pytest.mark.integration
    def test_check_all_json_keeps_report_array_for_single_or_many_products(self):
        output = io.StringIO()
        status = main(
            [
                "integrity",
                "check-all",
                "--manifest",
                "examples/abc-supla-device/catalog/vendors/abc.json",
                "--project-dir",
                "examples/abc-supla-device",
                "--json",
            ],
            stdout=output,
            stderr=io.StringIO(),
        )
        value = json.loads(output.getvalue())
        self.assertEqual(status, 0)
        self.assertEqual(len(value["reports"]), 4)

    def test_missing_hooks_are_warnings_by_default_and_errors_in_strict_mode(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._project(root)
            manifest = self._manifest()
            report = check_integrity(manifest, "fixture_board", root)
            strict = check_integrity(manifest, "fixture_board", root, strict=True)

        self.assertTrue(report.ok)
        self.assertEqual(len(report.errors), 0)
        self.assertEqual(len(report.warnings), 2)
        self.assertFalse(strict.ok)
        self.assertTrue(any("security logger" in error for error in strict.errors))

    def test_plaintext_key_reference_is_always_an_error(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._project(root)
            (root / "board/main/CMakeLists.txt").write_text(
                "idf_component_register(EMBED_FILES certs/prvtkey.pem)\n",
                encoding="utf-8",
            )
            report = check_integrity(self._manifest(), "fixture_board", root)

        self.assertFalse(report.ok)
        self.assertTrue(any("plaintext" in error for error in report.errors))

    def test_invalid_board_version_is_reported(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._project(root)
            (root / "board/version.txt").write_text("BOARD_NEW_02\n")
            report = check_integrity(self._manifest(version_file="version.txt"), "fixture_board", root)
        self.assertTrue(any("invalid board version" in error for error in report.errors))

    def test_invalid_partition_is_reported(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._project(root)
            (root / "board/partitions.csv").write_text("broken\n", encoding="utf-8")
            report = check_integrity(self._manifest(), "fixture_board", root)

        self.assertFalse(report.ok)
        self.assertTrue(any("expected 5 or 6 fields" in error for error in report.errors))

    def test_manifest_target_mismatch_is_an_error(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._project(root)
            (root / "board/CMakeLists.txt").write_text(
                'set(SUPLA_IDF_TARGET "esp32c3")\nproject(fixture_board)\n',
                encoding="utf-8",
            )
            report = check_integrity(self._manifest(), "fixture_board", root)

        self.assertFalse(report.ok)
        self.assertTrue(any("manifest expects esp32" in error for error in report.errors))

    def test_encrypted_product_requires_shared_partition_layout(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._project(root, encrypted=True)
            report = check_integrity(self._manifest(encrypted=True), "fixture_board", root)
            strict = check_integrity(
                self._manifest(encrypted=True), "fixture_board", root, strict=True
            )

        self.assertFalse(report.ok)
        self.assertTrue(any("supla_dev_data" in error for error in report.errors))
        self.assertTrue(any("nvs_key" in error for error in report.errors))
        self.assertTrue(
            any(
                finding["code"] == "cmake.nvs_sec_provider_not_explicit"
                and finding["severity"] == "error"
                for finding in strict.details
            )
        )

    def test_unknown_product_and_missing_project_are_input_errors(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            with self.assertRaises(IntegrityError):
                check_integrity(self._manifest(), "unknown", root)
            with self.assertRaises(IntegrityError):
                check_integrity(self._manifest(), "fixture_board", root / "missing")


if __name__ == "__main__":
    unittest.main()
