import io
import json
import tempfile
import unittest
from pathlib import Path

from supla_tools.cli import main
from supla_tools.documentation import (
    DocumentationError,
    generate_product_documentation,
    write_documentation,
)
from supla_tools.manifest import Manifest



def _fixture_manifest() -> Manifest:
    return Manifest.from_dict(
        {
            "format_version": 1,
            "repository": "fixture-producer",
            "toolkit": {"version": "0.1.0-dev"},
            "supla_device": {"ref": "fixture"},
            "idf": {"version": "6.0.2"},
            "defaults": {
                "profiles": ["debug", "release"],
                "flash_encryption": True,
                "sdkconfig": {
                    "defaults": ["sdkconfig.defaults"],
                    "production": ["sdkconfig.prod"],
                },
                "partitions": "partitions.csv",
                "version_file": "version.txt",
                "extra_artifacts": [],
            },
            "products": {
                "fixture_board": {
                    "directory": "fixture-board",
                    "binary": "fixture_board",
                    "target": "esp32c2",
                    "notes": "A board-specific note.",
                }
            },
        }
    )


def _fixture_project(root: Path) -> Path:
    board = root / "fixture-board"
    board.mkdir(parents=True)
    (board / "partitions.csv").write_text(
        "nvs,data,nvs,0x9000,16K,encrypted\n"
        "otadata,data,ota,0xd000,8K,\n"
        "ota_0,app,ota_0,,1M,\n"
        "ota_1,app,ota_1,,1M,\n",
        encoding="utf-8",
    )
    return root


class DocumentationTests(unittest.TestCase):
    def test_generates_manifest_contract_and_partition_table(self):
        with tempfile.TemporaryDirectory() as temporary:
            project = _fixture_project(Path(temporary))
            report = generate_product_documentation(
                _fixture_manifest(),
                "fixture_board",
                project_dir=project,
            )

        self.assertEqual(report.partition_count, 4)
        self.assertEqual(report.ota_partition_count, 2)
        self.assertIn("# fixture-producer — fixture_board", report.markdown)
        self.assertIn("| ESP-IDF version | `6.0.2` |", report.markdown)
        self.assertIn("`0x10000`", report.markdown)
        self.assertIn("supla-idf package fixture_board", report.markdown)
        self.assertIn("Factory FEK/eFuse operations", report.markdown)
        self.assertNotIn("esptool.py", report.markdown)
        self.assertNotIn(str(project), report.markdown)

        value = report.to_dict()
        self.assertEqual(value["partition_count"], 4)
        self.assertEqual(len(value["partition_entries"]), 4)

    def test_manifest_only_document_marks_missing_partition_details(self):
        report = generate_product_documentation(_fixture_manifest(), "fixture_board")

        self.assertEqual(report.partition_entries, ())
        self.assertEqual(report.ota_partition_count, 0)
        self.assertIn("Supply `--project-dir`", report.markdown)

    def test_documentation_can_include_resolved_package_version(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project = _fixture_project(root / "producer")
            board = project / "fixture-board"
            (board / "version.txt").write_text("fixture_board_v07\n", encoding="utf-8")
            supla = root / "supla-device" / "src" / "supla"
            supla.mkdir(parents=True)
            (supla / "version.h").write_text(
                '#define SUPLA_SHORT_VERSION "26.09.01"\n', encoding="utf-8"
            )
            report = generate_product_documentation(
                _fixture_manifest(),
                "fixture_board",
                project_dir=project,
                supla_device_dir=supla.parents[1],
            )

        self.assertIsNotNone(report.version_resolution)
        self.assertEqual(report.version_resolution.package_version, "26.09.01_v7")
        self.assertIn("| Package version | `26.09.01_v7` |", report.markdown)
        self.assertEqual(
            report.to_dict()["version_resolution"]["board_version_raw"],
            "fixture_board_v07",
        )

    def test_cli_writes_external_output_and_requires_overwrite(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = _fixture_project(Path(temporary) / "producer")
            manifest_path = Path(temporary) / "manifest.json"
            manifest_data = _fixture_manifest().to_dict()
            manifest_data["defaults"] = {
                "profiles": ["debug", "release"],
                "flash_encryption": True,
                "sdkconfig": {
                    "defaults": ["sdkconfig.defaults"],
                    "production": ["sdkconfig.prod"],
                },
                "partitions": "partitions.csv",
                "version_file": "version.txt",
                "extra_artifacts": [],
            }
            manifest_path.write_text(
                json.dumps(manifest_data), encoding="utf-8"
            )
            output_path = Path(temporary) / "generated" / "fixture.md"
            first_output = io.StringIO()
            status = main(
                [
                    "docs",
                    "generate",
                    "fixture_board",
                    "--manifest",
                    str(manifest_path),
                    "--project-dir",
                    str(root),
                    "--output",
                    str(output_path),
                    "--json",
                ],
                stdout=first_output,
                stderr=io.StringIO(),
            )
            first_report = json.loads(first_output.getvalue())
            self.assertEqual(status, 0)
            self.assertTrue(output_path.is_file())
            self.assertEqual(first_report["output"], str(output_path.resolve()))
            self.assertEqual(first_report["ota_partition_count"], 2)

            second_errors = io.StringIO()
            status = main(
                [
                    "docs",
                    "generate",
                    "fixture_board",
                    "--manifest",
                    str(manifest_path),
                    "--project-dir",
                    str(root),
                    "--output",
                    str(output_path),
                ],
                stdout=io.StringIO(),
                stderr=second_errors,
            )
            self.assertEqual(status, 2)
            self.assertIn("already exists", second_errors.getvalue())

            status = main(
                [
                    "docs",
                    "generate",
                    "fixture_board",
                    "--manifest",
                    str(manifest_path),
                    "--project-dir",
                    str(root),
                    "--output",
                    str(output_path),
                    "--overwrite",
                ],
                stdout=io.StringIO(),
                stderr=io.StringIO(),
            )
            self.assertEqual(status, 0)

    def test_output_inside_project_is_rejected(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = _fixture_project(Path(temporary) / "producer")
            report = generate_product_documentation(
                _fixture_manifest(), "fixture_board", project_dir=root
            )
            with self.assertRaisesRegex(DocumentationError, "outside the project"):
                write_documentation(
                    report,
                    root / "generated.md",
                    project_dir=root,
                )


if __name__ == "__main__":
    unittest.main()
