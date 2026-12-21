import io
import json
import tempfile
import unittest
from pathlib import Path

from supla_tools.cli import main
from supla_tools.cpp_lint import CppLintError, plan_cpp_lint, run_cpp_lint
from supla_tools.manifest import Manifest



def _manifest_data() -> dict[str, object]:
    return {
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
            },
            "second_board": {
                "directory": "second-board",
                "binary": "second_board",
                "target": "esp32",
            },
        },
    }


def _fixture_project(root: Path) -> Path:
    for board_name in ("fixture-board", "second-board", "board_template"):
        main_dir = root / board_name / "main"
        main_dir.mkdir(parents=True)
        (main_dir / "source.cpp").write_text("int source() { return 0; }\n", encoding="utf-8")
        (main_dir / "header.h").write_text("#pragma once\n", encoding="utf-8")
    main_dir = root / "fixture-board" / "main"
    (main_dir / "source.c").write_text("int c_source(void) { return 0; }\n", encoding="utf-8")
    (main_dir / "header.hpp").write_text("#pragma once\n", encoding="utf-8")
    (main_dir / "ignored.txt").write_text("not a lint source\n", encoding="utf-8")
    (main_dir / "nested").mkdir()
    (main_dir / "nested" / "nested.cpp").write_text(
        "int nested() { return 0; }\n", encoding="utf-8"
    )
    return root


def _fake_cpplint(root: Path, *, status: int = 0) -> Path:
    executable = root / "fake-cpplint.py"
    executable.write_text(
        "#!/usr/bin/env python3\n"
        "import sys\n"
        "print('cpplint fixture output', flush=True)\n"
        f"raise SystemExit({status})\n",
        encoding="utf-8",
    )
    executable.chmod(0o755)
    return executable


class CppLintTests(unittest.TestCase):
    def test_discovery_collects_supported_regular_sources_and_skips_templates(self):
        with tempfile.TemporaryDirectory() as temporary:
            plan = plan_cpp_lint(_fixture_project(Path(temporary)))

        self.assertEqual(len(plan.targets), 2)
        self.assertEqual(
            [target.label for target in plan.targets], ["fixture-board", "second-board"]
        )
        names = [path.name for path in plan.targets[0].files]
        self.assertEqual(
            names, ["header.h", "header.hpp", "nested.cpp", "source.c", "source.cpp"]
        )
        self.assertIn("--filter=-build/include_subdir", plan.targets[0].command)
        self.assertNotIn("ignored.txt", " ".join(plan.targets[0].command))

    def test_manifest_limits_selected_product_or_all_catalog_products(self):
        manifest = Manifest.from_dict(_manifest_data())
        with tempfile.TemporaryDirectory() as temporary:
            project = _fixture_project(Path(temporary))
            selected = plan_cpp_lint(project, manifest=manifest, product="fixture_board")
            all_products = plan_cpp_lint(project, manifest=manifest)

        self.assertEqual([target.label for target in selected.targets], ["fixture_board"])
        self.assertEqual(
            [target.label for target in all_products.targets], ["fixture_board", "second_board"]
        )
        self.assertEqual(selected.product, "fixture_board")

    def test_run_streams_output_and_preserves_failure_status(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = _fixture_project(Path(temporary))
            executable = _fake_cpplint(root, status=4)
            plan = plan_cpp_lint(root, product=None, cpplint=str(executable))
            stdout = io.StringIO()
            report = run_cpp_lint(plan, stream=True, stdout_sink=stdout, stderr_sink=io.StringIO())

        self.assertFalse(report.ok)
        self.assertEqual({item.result.returncode for item in report.results}, {4})
        self.assertIn("[cpp-lint] fixture-board", stdout.getvalue())
        self.assertIn("cpplint fixture output", stdout.getvalue())

    def test_product_requires_manifest_and_dry_run_does_not_execute(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = _fixture_project(Path(temporary))
            with self.assertRaisesRegex(CppLintError, "manifest is required"):
                plan_cpp_lint(root, product="fixture_board")
            marker = root / "started"
            executable = root / "fake-cpplint.py"
            executable.write_text(
                "from pathlib import Path\n"
                f"Path({str(marker)!r}).write_text('started')\n",
                encoding="utf-8",
            )
            executable.chmod(0o755)
            report = run_cpp_lint(
                plan_cpp_lint(root, cpplint=str(executable)),
                dry_run=True,
            )

        self.assertTrue(report.ok)
        self.assertFalse(marker.exists())

    def test_cli_json_reports_lint_result(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = _fixture_project(Path(temporary) / "producer")
            executable = _fake_cpplint(Path(temporary), status=0)
            manifest_path = Path(temporary) / "manifest.json"
            manifest_path.write_text(json.dumps(_manifest_data()), encoding="utf-8")
            output = io.StringIO()
            status = main(
                [
                    "lint",
                    "cpp",
                    "fixture_board",
                    "--manifest",
                    str(manifest_path),
                    "--project-dir",
                    str(root),
                    "--cpplint",
                    str(executable),
                    "--json",
                ],
                stdout=output,
                stderr=io.StringIO(),
            )
            value = json.loads(output.getvalue())

        self.assertEqual(status, 0)
        self.assertTrue(value["ok"])
        self.assertEqual(value["files"], 5)
        self.assertEqual(value["results"][0]["result"]["returncode"], 0)

    def test_cli_returns_one_for_cpplint_failure(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = _fixture_project(Path(temporary) / "producer")
            executable = _fake_cpplint(Path(temporary), status=7)
            manifest_path = Path(temporary) / "manifest.json"
            manifest_path.write_text(json.dumps(_manifest_data()), encoding="utf-8")
            output = io.StringIO()
            status = main(
                [
                    "lint",
                    "cpp",
                    "fixture_board",
                    "--manifest",
                    str(manifest_path),
                    "--project-dir",
                    str(root),
                    "--cpplint",
                    str(executable),
                    "--json",
                ],
                stdout=output,
                stderr=io.StringIO(),
            )

        value = json.loads(output.getvalue())
        self.assertEqual(status, 1)
        self.assertFalse(value["ok"])
        self.assertEqual(value["results"][0]["result"]["returncode"], 7)


if __name__ == "__main__":
    unittest.main()
