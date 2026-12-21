import io
import json
from pathlib import Path
import tempfile
import unittest

from supla_tools.checks import ChecksError, run_checks
from supla_tools.cli import main
from supla_tools.manifest import Manifest


def _manifest() -> Manifest:
    return Manifest.from_dict(
        {
            "format_version": 1,
            "repository": "fixture",
            "toolkit": {"version": "test"},
            "supla_device": {"ref": "local"},
            "idf": {"version": "6.0.2"},
            "defaults": {
                "profiles": ["debug", "release"],
                "flash_encryption": False,
                "sdkconfig": {"defaults": ["sdkconfig.defaults"], "production": []},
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


def _project(root: Path) -> None:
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


class ChecksTests(unittest.TestCase):
    def test_unified_report_combines_certificate_and_integrity_checks(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            _project(root)
            report = run_checks(_manifest(), root)

        self.assertTrue(report.ok)
        self.assertEqual(len(report.integrity), 1)
        self.assertFalse(report.cpp_lint)
        self.assertGreaterEqual(report.warning_count, 1)
        value = report.to_dict()
        self.assertEqual(value["summary"]["products"], 1)
        self.assertFalse(value["summary"]["cpp_lint"])

    def test_unified_report_can_plan_optional_cpp_lint(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            _project(root)
            report = run_checks(_manifest(), root, cpp_lint=True, dry_run=True)

        self.assertTrue(report.ok)
        self.assertIsNotNone(report.cpp_lint)
        self.assertEqual(report.cpp_lint.to_dict()["files"], 1)
        self.assertFalse(report.cpp_lint.results[0].result.executed)

    def test_selected_product_checks_only_its_board_certificates(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            _project(root)
            selected = root / "board/main"
            (selected / "certs").mkdir()
            (selected / "rsa_public_key.h").touch()
            scaffold = selected / "certs/scaffold_only.txt"
            scaffold.touch()
            other = root / "unrelated/main"
            (other / "certs").mkdir(parents=True)
            (other / "rsa_public_key.h").touch()
            (other / "certs/servercert.pem").write_text("invalid PEM", encoding="utf-8")

            manifest = _manifest()
            scoped = run_checks(manifest, root, product="fixture_board")
            all_boards = run_checks(manifest, root)
            scaffold.unlink()
            failed = run_checks(manifest, root, product="fixture_board")

        self.assertTrue(scoped.ok, scoped.certificates.errors)
        self.assertEqual(
            scoped.certificates.details, ({"board": "board", "status": "skipped-scaffold"},)
        )
        self.assertFalse(all_boards.ok)
        self.assertTrue(
            any("cannot parse certificate" in error for error in all_boards.certificates.errors)
        )
        self.assertFalse(failed.ok)
        self.assertTrue(
            any("missing main/certs/servercert.pem" in error for error in failed.certificates.errors)
        )
        self.assertEqual([detail["board"] for detail in failed.certificates.details], ["board"])

    def test_unknown_product_is_an_input_error(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            _project(root)
            with self.assertRaises(ChecksError):
                run_checks(_manifest(), root, product="missing")

    def test_cli_json_exposes_one_unified_report(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            _project(root)
            manifest_path = root / "manifest.json"
            manifest_path.write_text(
                json.dumps(
                    {
                        "format_version": 1,
                        "repository": "fixture",
                        "toolkit": {"version": "test"},
                        "supla_device": {"ref": "local"},
                        "idf": {"version": "6.0.2"},
                        "defaults": {
                            "profiles": ["debug", "release"],
                            "flash_encryption": False,
                            "sdkconfig": {
                                "defaults": ["sdkconfig.defaults"],
                                "production": [],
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
                    "check",
                    "--manifest",
                    str(manifest_path),
                    "--project-dir",
                    str(root),
                    "--json",
                ],
                stdout=output,
                stderr=io.StringIO(),
            )

        self.assertEqual(status, 0)
        value = json.loads(output.getvalue())
        self.assertTrue(value["ok"])
        self.assertEqual(len(value["integrity"]), 1)
        self.assertIsNone(value["cpp_lint"])


if __name__ == "__main__":
    unittest.main()
