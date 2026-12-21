from contextlib import redirect_stdout
import io
import json
import os
import sys
import tempfile
import unittest
import pytest
from pathlib import Path
from unittest.mock import patch

from supla_tools.cli import main
from supla_tools.package import VerifyReport


class CliTests(unittest.TestCase):
    def test_diagnostics_use_color_only_for_terminal_text(self):
        class Terminal(io.StringIO):
            def isatty(self):
                return True

        report = VerifyReport(Path("package.zip"), False, ("bad checksum",), ("pilot ZIP",))
        with patch("supla_tools.cli.verify_package", return_value=report):
            with patch.dict(os.environ, TERM="xterm", NO_COLOR=""):
                terminal, redirected, structured = Terminal(), io.StringIO(), Terminal()
                self.assertEqual(main(["verify-package", "package.zip"], stdout=terminal), 1)
                self.assertEqual(main(["verify-package", "package.zip"], stdout=redirected), 1)
                self.assertEqual(main(["verify-package", "package.zip", "--json"], stdout=structured), 1)
            self.assertIn("\x1b[38;5;208mWARNING: pilot ZIP\x1b[0m", terminal.getvalue())
            self.assertIn("\x1b[31mERROR: bad checksum\x1b[0m", terminal.getvalue())
            self.assertNotIn("\x1b", redirected.getvalue())
            self.assertEqual(json.loads(structured.getvalue())["errors"], ["bad checksum"])
            with patch.dict(os.environ, TERM="xterm", NO_COLOR="1"):
                terminal = Terminal()
                self.assertEqual(main(["verify-package", "package.zip"], stdout=terminal), 1)
                self.assertEqual(terminal.getvalue(), redirected.getvalue())

    def test_help_alias_matches_flag_for_root_and_nested_commands(self):
        for topic in ([], ["build"], ["package"], ["sdkconfig", "plan"]):
            with self.subTest(topic=topic):
                output, expected, errors = io.StringIO(), io.StringIO(), io.StringIO()
                with redirect_stdout(expected), self.assertRaises(SystemExit) as exited:
                    main([*topic, "--help"])
                self.assertEqual(exited.exception.code, 0)
                self.assertEqual(main(["help", *topic], stdout=output, stderr=errors), 0)
                self.assertEqual(output.getvalue(), expected.getvalue())
                self.assertEqual(errors.getvalue(), "")

    def test_help_reports_unknown_nested_topic(self):
        output, errors = io.StringIO(), io.StringIO()
        self.assertEqual(main(["help", "sdkconfig", "missing"], stdout=output, stderr=errors), 2)
        self.assertEqual(output.getvalue(), "")
        self.assertIn("supla-idf sdkconfig: unknown help topic 'missing'", errors.getvalue())

    def test_version_text(self):
        output = io.StringIO()

        status = main(["version"], stdout=output, stderr=io.StringIO())

        self.assertEqual(status, 0)
        self.assertEqual(output.getvalue(), "supla-idf 0.1.0-dev\n")

    def test_version_json(self):
        output = io.StringIO()

        status = main(["--format", "json", "version"], stdout=output, stderr=io.StringIO())

        self.assertEqual(status, 0)
        self.assertEqual(json.loads(output.getvalue())["tool"], "supla-idf")

    def test_dry_run_json_does_not_execute_command(self):
        with tempfile.TemporaryDirectory() as temporary:
            marker = Path(temporary) / "started"
            output = io.StringIO()
            status = main(
                [
                    "--json",
                    "run",
                    "--dry-run",
                    sys.executable,
                    "-c",
                    f"open({str(marker)!r}, 'w').close()",
                ],
                stdout=output,
                stderr=io.StringIO(),
            )

            value = json.loads(output.getvalue())
            self.assertEqual(status, 0)
            self.assertFalse(value["executed"])
            self.assertFalse(marker.exists())

    def test_run_requires_command(self):
        errors = io.StringIO()

        status = main(["run"], stdout=io.StringIO(), stderr=errors)

        self.assertEqual(status, 2)
        self.assertIn("requires a command", errors.getvalue())

    def test_run_rejects_missing_cwd(self):
        errors = io.StringIO()

        status = main(
            ["run", "--cwd", "/missing/supla-idf-cwd", "true"],
            stdout=io.StringIO(),
            stderr=errors,
        )

        self.assertEqual(status, 2)
        self.assertIn("Working directory does not exist", errors.getvalue())

    @pytest.mark.integration
    def test_manifest_validate_json(self):
        output = io.StringIO()

        status = main(
            [
                "manifest",
                "validate",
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
        self.assertTrue(value["ok"])
        self.assertEqual(value["products"], 4)

    @pytest.mark.integration
    def test_list_and_show_are_sorted_and_project_aware(self):
        listing = io.StringIO()
        status = main(
            [
                "list",
                "--manifest",
                "examples/abc-supla-device/catalog/vendors/abc.json",
                "--project-dir",
                "examples/abc-supla-device",
            ],
            stdout=listing,
            stderr=io.StringIO(),
        )
        lines = listing.getvalue().splitlines()
        self.assertEqual(status, 0)
        self.assertEqual(lines, [
            "PRODUCT      DIRECTORY    TARGET",
            "-----------  -----------  -------",
            "abc_board    abc_board    esp32",
            "abc_display  abc_display  esp32c3",
            "abc_sensor   abc_sensor   esp32c6",
            "abc_switch   abc_switch   esp32c2",
        ])

        shown = io.StringIO()
        status = main(
            [
                "show",
                "abc_sensor",
                "--manifest",
                "examples/abc-supla-device/catalog/vendors/abc.json",
                "--json",
            ],
            stdout=shown,
            stderr=io.StringIO(),
        )
        self.assertEqual(status, 0)
        self.assertEqual(json.loads(shown.getvalue())["target"], "esp32c6")

    @pytest.mark.integration
    def test_sdkconfig_plan_explain_and_lint(self):
        plan_output = io.StringIO()
        status = main(
            [
                "sdkconfig",
                "plan",
                "abc_board",
                "--manifest",
                "examples/abc-supla-device/catalog/vendors/abc.json",
                "--project-dir",
                "examples/abc-supla-device",
                "--profile",
                "release",
                "--json",
            ],
            stdout=plan_output,
            stderr=io.StringIO(),
        )
        plan = json.loads(plan_output.getvalue())
        self.assertEqual(status, 0)
        self.assertEqual(plan["layers"][0]["name"], "common")
        self.assertEqual(plan["layers"][-1]["name"], "policy:wifi-rx")
        self.assertEqual(plan["resolved"]["CONFIG_SUPLA_DEBUG_BUILD"], "n")

        explain_output = io.StringIO()
        status = main(
            [
                "sdkconfig",
                "explain",
                "abc_board",
                "CONFIG_SUPLA_DEBUG_BUILD",
                "--manifest",
                "examples/abc-supla-device/catalog/vendors/abc.json",
                "--project-dir",
                "examples/abc-supla-device",
                "--profile",
                "release",
                "--json",
            ],
            stdout=explain_output,
            stderr=io.StringIO(),
        )
        explanation = json.loads(explain_output.getvalue())
        self.assertEqual(status, 0)
        self.assertEqual(explanation["final_value"], "n")
        self.assertGreaterEqual(len(explanation["assignments"]), 2)

        lint_output = io.StringIO()
        status = main(
            [
                "sdkconfig",
                "lint",
                "abc_board",
                "--manifest",
                "examples/abc-supla-device/catalog/vendors/abc.json",
                "--project-dir",
                "examples/abc-supla-device",
                "--profile",
                "release",
                "--json",
            ],
            stdout=lint_output,
            stderr=io.StringIO(),
        )
        self.assertEqual(status, 0)
        self.assertTrue(json.loads(lint_output.getvalue())["ok"])
        lint_report = json.loads(lint_output.getvalue())
        self.assertEqual(lint_report["warnings"], [])
        self.assertTrue(any("CONFIG_SUPLA_DEBUG_BUILD" in info for info in lint_report["info"]))

    @pytest.mark.integration
    def test_build_dry_run_json_is_non_mutating(self):
        with tempfile.TemporaryDirectory() as temporary:
            output_dir = Path(temporary) / "build-output"
            output = io.StringIO()
            status = main(
                [
                    "build",
                    "abc_board",
                    "--manifest",
                    "examples/abc-supla-device/catalog/vendors/abc.json",
                    "--project-dir",
                    "examples/abc-supla-device",
                    "--output-dir",
                    str(output_dir),
                    "--supla-device-dir",
                    str(Path(temporary)),
                    "--dry-run",
                    "--json",
                ],
                stdout=output,
                stderr=io.StringIO(),
            )
            value = json.loads(output.getvalue())

        self.assertEqual(status, 0)
        self.assertFalse(value["result"]["executed"])
        self.assertFalse(output_dir.exists())
        self.assertEqual(value["plan"]["target"], "esp32")

    @pytest.mark.integration
    def test_package_and_verify_package_json(self):
        from test_package import _partition_image

        with tempfile.TemporaryDirectory() as temporary:
            build_root = Path(temporary) / "build-output" / "build"
            (build_root / "bootloader").mkdir(parents=True)
            (build_root / "partition_table").mkdir()
            for relative in (
                "bootloader/bootloader.bin",
                "partition_table/partition-table.bin",
                "ota_data_initial.bin",
                "abc_board.bin",
                "abc_board.elf",
                "flash_args",
            ):
                path = build_root / relative
                path.write_bytes(b"fixture")
            (build_root / "partition_table/partition-table.bin").write_bytes(
                _partition_image((0, 0x10, 0x10000, 0x100000, b"ota_0", 0))
            )
            (build_root / "flasher_args.json").write_text(json.dumps({
                "write_flash_args": ["--flash-mode", "dio"],
                "flash_files": {
                    "0x1000": "bootloader/bootloader.bin",
                    "0x8000": "partition_table/partition-table.bin",
                    "0xd000": "ota_data_initial.bin",
                    "0x10000": "abc_board.bin",
                },
                "extra_esptool_args": {"chip": "esp32"},
            }), encoding="utf-8")
            (build_root / "sdkconfig").write_text(
                'CONFIG_IDF_TARGET="esp32"\n'
                "CONFIG_BOOTLOADER_OFFSET_IN_FLASH=0x1000\n"
                "CONFIG_PARTITION_TABLE_OFFSET=0x8000\n"
                "CONFIG_SUPLA_DEBUG_BUILD=n\n"
                "CONFIG_LOG_MAXIMUM_LEVEL=0\n"
                "# CONFIG_SECURE_FLASH_ENC_ENABLED is not set\n",
                encoding="utf-8",
            )
            package_output = Path(temporary) / "packages"
            output = io.StringIO()
            status = main(
                [
                    "package",
                    "abc_board",
                    "--manifest",
                    "examples/abc-supla-device/catalog/vendors/abc.json",
                    "--project-dir",
                    "examples/abc-supla-device",
                    "--build-output-dir",
                    str(Path(temporary) / "build-output"),
                    "--output-dir",
                    str(package_output),
                    "--version",
                    "test.1",
                    "--profile",
                    "release",
                    "--json",
                ],
                stdout=output,
                stderr=io.StringIO(),
            )
            package_report = json.loads(output.getvalue())
            self.assertTrue(package_report["ok"])
            self.assertEqual(package_report["plan"]["info"]["version_mode"], "explicit")
            verify_output = io.StringIO()
            status_verify = main(
                ["verify-package", package_report["archives"][0], "--json"],
                stdout=verify_output,
                stderr=io.StringIO(),
            )

        self.assertEqual(status, 0)
        self.assertEqual(status_verify, 0)
        self.assertTrue(json.loads(verify_output.getvalue())["ok"])


if __name__ == "__main__":
    unittest.main()
