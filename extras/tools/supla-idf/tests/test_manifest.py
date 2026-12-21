import copy
import json
import tempfile
import unittest
from pathlib import Path

from supla_tools.manifest import Manifest, ManifestError, load_manifest


ROOT = Path(__file__).resolve().parents[1]


class ManifestTests(unittest.TestCase):
    def test_example_catalog_validates_all_supported_targets(self):
        project = ROOT / "examples/abc-supla-device"
        manifest = load_manifest(project / "catalog/vendors/abc.json")
        self.assertEqual(manifest.validate_project(project), [])
        self.assertEqual({board.target for board in manifest.products.values()},
                         {"esp32", "esp32c2", "esp32c3", "esp32c6"})

    def test_rejects_unsafe_and_unknown_fields(self):
        base = {
            "format_version": 1,
            "repository": "example",
            "toolkit": {"version": "0.1"},
            "supla_device": {"ref": "local"},
            "idf": {"version": "6.0.2"},
            "products": {
                "board": {
                    "directory": "board",
                    "binary": "board",
                    "target": "esp32",
                }
            },
        }
        unsafe = copy.deepcopy(base)
        unsafe["products"]["board"]["directory"] = "../outside"
        with self.assertRaises(ManifestError):
            Manifest.from_dict(unsafe)

        unknown = copy.deepcopy(base)
        unknown["unexpected"] = True
        with self.assertRaises(ManifestError):
            Manifest.from_dict(unknown)

    def test_rejects_unknown_target_and_duplicate_profiles(self):
        base = {
            "format_version": 1,
            "repository": "example",
            "toolkit": {"version": "0.1"},
            "supla_device": {"ref": "local"},
            "idf": {"version": "6.0.2"},
            "defaults": {
                "profiles": ["debug", "release"],
                "flash_encryption": True,
                "sdkconfig": {"defaults": ["sdkconfig.defaults"], "production": []},
                "partitions": "partitions.csv",
                "version_file": None,
                "extra_artifacts": [],
            },
            "products": {
                "board": {
                    "directory": "board",
                    "binary": "board",
                    "target": "esp32",
                }
            },
        }
        unknown_target = copy.deepcopy(base)
        unknown_target["products"]["board"]["target"] = "esp32s3"
        with self.assertRaises(ManifestError):
            Manifest.from_dict(unknown_target)

        duplicate_profiles = copy.deepcopy(base)
        duplicate_profiles["products"]["board"]["profiles"] = ["debug", "debug"]
        with self.assertRaises(ManifestError):
            Manifest.from_dict(duplicate_profiles)

    def test_project_validation_reports_missing_files(self):
        with tempfile.TemporaryDirectory() as temporary:
            project = Path(temporary)
            board = project / "board"
            board.mkdir()
            (board / "CMakeLists.txt").write_text("", encoding="utf-8")
            manifest = load_manifest(ROOT / "examples/abc-supla-device/catalog/vendors/abc.json")
            errors = manifest.validate_project(project)

        self.assertTrue(any("board directory is missing" in error for error in errors))

    def test_schema_and_example_are_valid_json(self):
        for path in (
            ROOT / "schemas" / "supla-tools-v1.schema.json",
            ROOT / "examples/abc-supla-device/catalog/vendors/abc.json",
        ):
            with self.subTest(path=path):
                with path.open(encoding="utf-8") as stream:
                    value = json.load(stream)
                self.assertIsInstance(value, dict)


if __name__ == "__main__":
    unittest.main()
