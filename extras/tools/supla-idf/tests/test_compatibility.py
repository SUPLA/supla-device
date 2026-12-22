import io
import json
import stat
from pathlib import Path
import tempfile
import unittest

from fakes import track_project, write_required_board_artifacts
from supla_tools.cli import main
from supla_tools.command import CommandRunner
from supla_tools.compatibility import (
    _normalize_firmware,
    plan_compatibility,
    run_compatibility,
)
from supla_tools.manifest import Manifest



def _manifest() -> Manifest:
    return Manifest.from_dict(
        {
            "format_version": 1,
            "repository": "fixture",
            "toolkit": {"version": "0.1.0-dev"},
            "supla_device": {"ref": "fixture"},
            "idf": {"version": "6.0.2"},
            "defaults": {
                "profiles": ["release"],
                "flash_encryption": False,
                "sdkconfig": {"defaults": ["sdkconfig.defaults"], "production": []},
                "partitions": "partitions.csv",
                "version_file": None,
                "extra_artifacts": [],
            },
            "products": {
                "fixture": {
                    "directory": "fixture-board",
                    "binary": "fixture",
                    "target": "esp32c3",
                }
            },
        }
    )


def _project(root: Path) -> tuple[Path, Path, Path]:
    project = root / "producer"
    board = project / "fixture-board"
    board.mkdir(parents=True)
    write_required_board_artifacts(board)
    (board / "CMakeLists.txt").write_text(
        "idf_component_register(SRCS main.cpp)\n", encoding="utf-8"
    )
    (board / "sdkconfig.defaults").write_text(
        'CONFIG_IDF_TARGET="esp32c3"\n', encoding="utf-8"
    )
    (board / "partitions.csv").write_text(
        "nvs,data,nvs,0x9000,16K,\n"
        "factory,app,factory,,1M,\n",
        encoding="utf-8",
    )
    (board / "main.cpp").write_text("int main() { return 0; }\n", encoding="utf-8")
    build_script = project / "build.sh"
    build_script.write_text(
        "#!/usr/bin/env bash\n"
        "set -Eeuo pipefail\n"
        "product=\"$1\"\n"
        "profile=\"${2:-release}\"\n"
        "build=\"fixture-board/build_fixture_${profile}\"\n"
        "mkdir -p \"$build/bootloader\" \"$build/partition_table\"\n"
        "printf '%b' 'CONFIG_IDF_TARGET=\"esp32c3\"\\nCONFIG_FIXTURE=n\\n' > \"$build/sdkconfig\"\n"
        "printf '%b' 'firmware\\n' > \"$build/${product}.bin\"\n"
        "printf '%b' 'bootloader\\n' > \"$build/bootloader/bootloader.bin\"\n"
        "printf '%b' 'partition\\n' > \"$build/partition_table/partition-table.bin\"\n"
        "printf '%b' 'ota\\n' > \"$build/ota_data_initial.bin\"\n"
        "printf '%b' '--flash-mode dio\\n' > \"$build/flash_args\"\n"
        "printf '%b' '{\"flash_files\": {}}\\n' > \"$build/flasher_args.json\"\n",
        encoding="utf-8",
    )
    build_script.chmod(build_script.stat().st_mode | stat.S_IXUSR)
    track_project(project)
    supla = root / "supla-device"
    supla.mkdir()
    idf = root / "esp-idf"
    idf_script = idf / "tools" / "idf.py"
    idf_script.parent.mkdir(parents=True)
    idf_script.write_text(
        "#!/usr/bin/env python3\n"
        "from pathlib import Path\n"
        "import sys\n"
        "if '--version' in sys.argv: print('ESP-IDF v6.0.2'); sys.exit(0)\n"
        "args = sys.argv[1:]\n"
        "build = Path(args[args.index('-B') + 1])\n"
        "(Path.cwd() / 'generated-by-idf').write_text('toolkit build\\n', encoding='utf-8')\n"
        "build.mkdir(parents=True, exist_ok=True)\n"
        "files = {\n"
        "  'sdkconfig': b'CONFIG_IDF_TARGET=\"esp32c3\"\\nCONFIG_FIXTURE=n\\n',\n"
        "  'fixture.bin': b'firmware\\n',\n"
        "  'bootloader/bootloader.bin': b'bootloader\\n',\n"
        "  'partition_table/partition-table.bin': b'partition\\n',\n"
        "  'ota_data_initial.bin': b'ota\\n',\n"
        "  'flash_args': b'--flash-mode dio\\n',\n"
        "  'flasher_args.json': b'{\"flash_files\": {}}\\n',\n"
        "}\n"
        "for relative, data in files.items():\n"
        "  path = build / relative\n"
        "  path.parent.mkdir(parents=True, exist_ok=True)\n"
        "  path.write_bytes(data)\n",
        encoding="utf-8",
    )
    idf_script.chmod(idf_script.stat().st_mode | stat.S_IXUSR)
    return project, supla, idf


class CompatibilityTests(unittest.TestCase):
    def test_build_job_limit_is_passed_to_legacy_and_toolkit_commands(self):
        class RecordingRunner(CommandRunner):
            def __init__(self):
                super().__init__()
                self.environments = []

            def run(self, args, **kwargs):  # type: ignore[no-untyped-def]
                self.environments.append(kwargs.get("env"))
                return super().run(args, **kwargs)

        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, supla, idf = _project(root)
            plan = plan_compatibility(
                _manifest(), "fixture", project, supla, root / "output", idf_path=idf
            )
            runner = RecordingRunner()
            execution = run_compatibility(plan, runner=runner, build_jobs=4)

        self.assertTrue(execution.ok, execution.to_dict())
        command_environments = [env for env in runner.environments if env is not None]
        self.assertEqual(len(command_environments), 2)
        for environment in command_environments:
            self.assertIn("build-tools", environment["PATH"])
            self.assertEqual(environment["CMAKE_BUILD_PARALLEL_LEVEL"], "4")

    def test_esp_image_build_metadata_is_canonicalized_only_in_normalized_copy(self):
        legacy = bytearray(256)
        toolkit = bytearray(legacy)
        legacy[0] = toolkit[0] = 0xE9
        legacy[32:36] = toolkit[32:36] = b"\x32\x54\xcd\xab"
        legacy[32 + 80 : 32 + 112] = b"legacy timestamp".ljust(32, b" ")
        toolkit[32 + 80 : 32 + 112] = b"toolkit timestamp".ljust(32, b" ")
        legacy[32 + 144 : 32 + 176] = b"L" * 32
        toolkit[32 + 144 : 32 + 176] = b"T" * 32
        legacy[-33:] = b"L" * 33
        toolkit[-33:] = b"T" * 33

        self.assertNotEqual(bytes(legacy), bytes(toolkit))
        self.assertEqual(
            _normalize_firmware(bytes(legacy)), _normalize_firmware(bytes(toolkit))
        )

    def test_dry_run_plans_both_commands_without_writes(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, supla, idf = _project(root)
            output = root / "comparison"
            plan = plan_compatibility(
                _manifest(), "fixture", project, supla, output, idf_path=idf
            )
            execution = run_compatibility(plan, dry_run=True)

        self.assertFalse(output.exists())
        self.assertFalse(execution.legacy_result is None)
        self.assertFalse(execution.toolkit_result.result.executed)
        self.assertIsNone(execution.comparison)

    def test_real_run_snapshots_dirty_worktree_and_compares_artifacts(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, supla, idf = _project(root)
            (project / "fixture-board/main.cpp").write_text("// local edit")
            (project / "local-note.txt").write_text("keep this file\n", encoding="utf-8")
            output = root / "comparison"
            plan = plan_compatibility(
                _manifest(), "fixture", project, supla, output, idf_path=idf
            )
            execution = run_compatibility(plan)

            original_note = (project / "local-note.txt").read_text(encoding="utf-8")
            self.assertTrue(execution.ok, execution.to_dict())
            self.assertTrue(execution.builds_ok)
            self.assertEqual(len(execution.comparison.identical), 8)
            self.assertEqual(original_note, "keep this file\n")
            for checkout in ("legacy-checkout", "toolkit-checkout"):
                self.assertFalse((output / checkout / "local-note.txt").exists())
                self.assertEqual((output / checkout / "fixture-board/main.cpp").read_text(), "// local edit")
            self.assertFalse((project / "fixture-board" / "generated-by-idf").exists())
            self.assertTrue((output / "normalized" / "legacy" / "partitions.csv").is_file())

    def test_cleanup_keeps_comparison_artifacts_and_removes_build_trees(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, supla, idf = _project(root)
            output = root / "comparison"
            plan = plan_compatibility(
                _manifest(), "fixture", project, supla, output, idf_path=idf
            )
            execution = run_compatibility(plan, cleanup=True)

            self.assertTrue(execution.ok, execution.to_dict())
            self.assertTrue(execution.cleanup_requested)
            self.assertTrue(execution.cleanup_performed)
            self.assertFalse((output / "legacy-checkout").exists())
            self.assertFalse((output / "toolkit-checkout").exists())
            self.assertFalse((output / "toolkit-build" / "build").exists())
            self.assertTrue((output / "normalized" / "legacy" / "fixture.bin").is_file())
            self.assertTrue((output / "normalized" / "toolkit" / "fixture.bin").is_file())
            self.assertTrue((output / "artifacts" / "legacy" / "fixture.bin").is_file())
            self.assertTrue((output / "artifacts" / "toolkit" / "fixture.bin").is_file())
            self.assertTrue(
                (output / "artifacts" / "legacy" / "partitions.csv").is_file()
            )

    def test_cli_json_reports_builds_and_comparison(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, supla, idf = _project(root)
            manifest_path = root / "manifest.json"
            manifest_path.write_text(
                json.dumps(
                    {
                        "format_version": 1,
                        "repository": "fixture",
                        "toolkit": {"version": "0.1.0-dev"},
                        "supla_device": {"ref": "fixture"},
                        "idf": {"version": "6.0.2"},
                        "defaults": {
                            "profiles": ["release"],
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
                            "fixture": {
                                "directory": "fixture-board",
                                "binary": "fixture",
                                "target": "esp32c3",
                            }
                        },
                    }
                ),
                encoding="utf-8",
            )
            output = io.StringIO()
            status = main(
                [
                    "compatibility",
                    "compare",
                    "fixture",
                    "--manifest",
                    str(manifest_path),
                    "--project-dir",
                    str(project),
                    "--supla-device-dir",
                    str(supla),
                    "--output-root",
                    str(root / "cli-output"),
                    "--idf-path",
                    str(idf),
                    "--json",
                ],
                stdout=output,
                stderr=io.StringIO(),
            )
            value = json.loads(output.getvalue())

        self.assertEqual(status, 0)
        self.assertTrue(value["ok"])
        self.assertTrue(value["builds_ok"])
        self.assertEqual(value["build_jobs"], 6)
        self.assertEqual(value["comparison"]["summary"]["different"], 0)

    def test_build_jobs_are_capped_for_both_builds(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, supla, idf = _project(root)
            plan = plan_compatibility(
                _manifest(), "fixture", project, supla, root / "output", idf_path=idf
            )
            with self.assertRaisesRegex(
                ValueError, "build_jobs must be between 1 and 6"
            ):
                run_compatibility(plan, dry_run=True, build_jobs=7)


if __name__ == "__main__":
    unittest.main()
