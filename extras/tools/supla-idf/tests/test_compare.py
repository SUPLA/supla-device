import io
import json
from pathlib import Path
import tempfile
import unittest
import zipfile

from supla_tools.compare import CompareError, compare_artifacts, inspect_artifacts
from supla_tools.cli import main


def _directory_pair(root: Path) -> tuple[Path, Path]:
    left = root / "legacy"
    right = root / "shared"
    (left / "bootloader").mkdir(parents=True)
    (right / "bootloader").mkdir(parents=True)
    (left / "bootloader/bootloader.bin").write_bytes(b"same")
    (right / "bootloader/bootloader.bin").write_bytes(b"same")
    (left / "sdkconfig").write_text('CONFIG_IDF_TARGET="esp32"\n', encoding="utf-8")
    (right / "sdkconfig").write_text('CONFIG_IDF_TARGET="esp32c2"\n', encoding="utf-8")
    (left / "legacy.txt").write_text("legacy\n", encoding="utf-8")
    (right / "shared.txt").write_text("shared\n", encoding="utf-8")
    return left, right


class CompareTests(unittest.TestCase):
    def test_inspection_lists_members_and_classifications(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary) / "artifacts"
            (root / "partition_table").mkdir(parents=True)
            (root / "partition_table/partition-table.bin").write_bytes(b"partitions")
            (root / "firmware.bin").write_bytes(b"firmware")
            (root / "sdkconfig").write_text(
                'CONFIG_IDF_TARGET="esp32"\n', encoding="utf-8"
            )
            report = inspect_artifacts(root)

        self.assertTrue(report.ok)
        self.assertEqual(
            [(item.member, item.classification) for item in report.members],
            [
                ("firmware.bin", "firmware"),
                ("partition_table/partition-table.bin", "partition"),
                ("sdkconfig", "configuration"),
            ],
        )
        value = report.to_dict()
        self.assertEqual(value["summary"]["members"], 3)
        self.assertEqual(value["summary"]["bytes"], 44)
        self.assertEqual(value["summary"]["classifications"]["firmware"], 1)

    def test_inspection_cli_json_reports_digest(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary) / "artifacts"
            root.mkdir()
            (root / "firmware.bin").write_bytes(b"firmware")
            output = io.StringIO()
            status = main(["inspect", str(root), "--json"], stdout=output, stderr=io.StringIO())

        self.assertEqual(status, 0)
        value = json.loads(output.getvalue())
        self.assertTrue(value["ok"])
        self.assertEqual(value["members"][0]["member"], "firmware.bin")
        self.assertEqual(
            value["members"][0]["sha256"],
            "c3bf47ea1f4a4a605470313cacb3a44f4a461f68c6faeab07e737610cb5ac835",
        )

    def test_directory_comparison_classifies_identical_missing_and_configuration(self):
        with tempfile.TemporaryDirectory() as temporary:
            left, right = _directory_pair(Path(temporary))
            report = compare_artifacts(left, right)

        self.assertFalse(report.ok)
        self.assertEqual(report.identical, ("bootloader/bootloader.bin",))
        statuses = {(item.member, item.status, item.classification) for item in report.differences}
        self.assertIn(("sdkconfig", "different", "configuration"), statuses)
        self.assertIn(("legacy.txt", "missing_right", "other"), statuses)
        self.assertIn(("shared.txt", "missing_left", "other"), statuses)

    def test_ignore_glob_turns_expected_difference_into_ignored(self):
        with tempfile.TemporaryDirectory() as temporary:
            left, right = _directory_pair(Path(temporary))
            report = compare_artifacts(left, right, ignore=("*.txt", "sdkconfig"))

        self.assertTrue(report.ok)
        self.assertEqual(len(report.differences), 0)
        self.assertEqual(
            {(item.member, item.status) for item in report.ignored},
            {
                ("legacy.txt", "missing_right"),
                ("sdkconfig", "different"),
                ("shared.txt", "missing_left"),
            },
        )

    def test_zip_comparison_uses_member_names(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            left = root / "legacy.zip"
            right = root / "shared.zip"
            for path, value in ((left, b"one"), (right, b"two")):
                with zipfile.ZipFile(path, "w") as archive:
                    archive.writestr("nested/", b"")
                    archive.writestr("firmware.bin", value)
                    archive.writestr("sdkconfig", b"CONFIG_IDF_TARGET=\"esp32\"\n")
            report = compare_artifacts(left, right)

        self.assertFalse(report.ok)
        self.assertEqual(report.differences[0].member, "firmware.bin")
        self.assertEqual(report.differences[0].classification, "firmware")
        self.assertIn("sdkconfig", report.identical)

    def test_rejects_invalid_input_and_unsafe_zip(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            with self.assertRaises(CompareError):
                compare_artifacts(root / "missing", root / "other")
            unsafe = root / "unsafe.zip"
            with zipfile.ZipFile(unsafe, "w") as archive:
                archive.writestr("../outside.bin", b"bad")
            with self.assertRaises(CompareError):
                compare_artifacts(unsafe, unsafe)

    def test_cli_json_reports_difference_status(self):
        with tempfile.TemporaryDirectory() as temporary:
            left, right = _directory_pair(Path(temporary))
            output = io.StringIO()
            status = main(
                ["compare", str(left), str(right), "--json"],
                stdout=output,
                stderr=io.StringIO(),
            )

        self.assertEqual(status, 1)
        value = json.loads(output.getvalue())
        self.assertFalse(value["ok"])
        self.assertEqual(value["summary"]["different"], 3)


if __name__ == "__main__":
    unittest.main()
