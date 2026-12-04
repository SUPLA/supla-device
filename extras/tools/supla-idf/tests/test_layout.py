import hashlib
import io
import json
import tempfile
import unittest
from pathlib import Path

from supla_tools.cli import main
from supla_tools.layout import LayoutError, plan_device_layout
from supla_tools.manifest import Manifest
from test_package import _partition_image



class DeviceLayoutPlanTests(unittest.TestCase):
    def _fixture(self, root: Path) -> tuple[Manifest, Path]:
        project = root / "producer"
        board = project / "fixture-board"
        board.mkdir(parents=True)
        (board / "CMakeLists.txt").write_text("idf_component_register(SRCS main.cpp)\n", encoding="utf-8")
        (board / "sdkconfig.defaults").write_text("CONFIG_IDF_TARGET=\"esp32c3\"\n", encoding="utf-8")
        (board / "partitions.csv").write_text(
            "# Name, Type, SubType, Offset, Size, Flags\n"
            "nvs,data,nvs,0x9000,16K,\n"
            "otadata,data,ota,0xd000,8K,\n"
            "factory,app,factory,,1M,\n",
            encoding="utf-8",
        )
        manifest = Manifest.from_dict(
            {
                "format_version": 1,
                "repository": "fixture",
                "toolkit": {"version": "0.1.0-dev"},
                "supla_device": {"ref": "fixture"},
                "idf": {"version": "6.0.2"},
                "defaults": {
                    "profiles": ["debug"],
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
        return manifest, project

    def _package(self, root: Path) -> Path:
        package = root / "package"
        package.mkdir()
        files = {
            "bootloader/bootloader.bin": b"boot",
            "partition_table/partition-table.bin": _partition_image(
                (1, 2, 0x9000, 0x4000, b"nvs", 0),
                (1, 0, 0xD000, 0x2000, b"otadata", 0),
                (0, 0, 0x10000, 0x100000, b"factory", 0),
            ),
            "ota_data_initial.bin": b"ota",
            "fixture.bin": b"application",
        }
        for relative, content in files.items():
            path = package / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(content)
        (package / "package-info.json").write_text(
            json.dumps(
                {
                    "format_version": 1,
                    "product": "fixture",
                    "target": "esp32c3",
                    "package_version": "1.0.0",
                }
            ),
            encoding="utf-8",
        )
        (package / "flasher_args.json").write_text(
            json.dumps(
                {
                    "write_flash_args": ["--flash-mode", "dio"],
                    "flash_files": {
                        "0x0": "bootloader/bootloader.bin",
                        "0x8000": "partition_table/partition-table.bin",
                        "0xd000": "ota_data_initial.bin",
                        "0x10000": "fixture.bin",
                    },
                    "extra_esptool_args": {"chip": "esp32c3", "stub": False},
                }
            ),
            encoding="utf-8",
        )
        sums = []
        for relative in sorted(files):
            sums.append(f"{hashlib.sha256(files[relative]).hexdigest()}  {relative}")
        (package / "SHA256SUMS").write_text("\n".join(sums) + "\n", encoding="utf-8")
        return package

    def test_plan_contains_validated_partitions_and_nvs_rows(self):
        with tempfile.TemporaryDirectory() as temporary:
            manifest, project = self._fixture(Path(temporary))
            plan = plan_device_layout(
                manifest, "fixture", project, flash_size=4 * 1024 * 1024
            )

        self.assertTrue(plan.ok, plan.partitions.errors)
        self.assertEqual(plan.partitions.details[-1]["offset"], 0x10000)
        self.assertEqual(len(plan.nvs_partitions), 1)
        self.assertEqual(plan.nvs_partitions[0].size, 16 * 1024)
        self.assertIsNone(plan.nvs_plan)
        self.assertIsNone(plan.flash_plan)

    def test_invalid_flash_bound_is_reported_without_exception(self):
        with tempfile.TemporaryDirectory() as temporary:
            manifest, project = self._fixture(Path(temporary))
            plan = plan_device_layout(manifest, "fixture", project, flash_size=0x10000)

        self.assertFalse(plan.ok)
        self.assertTrue(any("exceeds flash size" in error for error in plan.partitions.errors))

    def test_nvs_and_flash_are_plans_only(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            manifest, project = self._fixture(root)
            values = root / "values.csv"
            values.write_text("key,type,encoding,value\n", encoding="utf-8")
            idf_path = root / "esp-idf"
            generator = idf_path / "components/nvs_flash/nvs_partition_generator/nvs_partition_gen.py"
            generator.parent.mkdir(parents=True)
            generator.write_text("# fixture generator\n", encoding="utf-8")
            package = self._package(root)
            csv = project / "fixture-board/partitions.csv"
            csv.write_text(csv.read_text().replace("0x9000,16K", "0xa000,8K"))
            output = root / "generated" / "nvs.bin"

            plan = plan_device_layout(
                manifest,
                "fixture",
                project,
                nvs_input=values,
                nvs_output=output,
                idf_path=idf_path,
                package_dir=package,
                port="/dev/ttyUSB0",
            )

        self.assertTrue(plan.ok)
        self.assertEqual(plan.nvs_plan.partition_size, 16 * 1024)
        self.assertEqual(plan.nvs_plan.partition_offset, 0x9000)
        self.assertEqual(plan.nvs_plan.partition_table, package / "partition_table/partition-table.bin")
        self.assertEqual(plan.flash_plan.product, "fixture")
        self.assertIn("/dev/ttyUSB0", plan.flash_plan.command)
        self.assertFalse(output.exists())

    def test_nvs_paths_must_be_supplied_as_a_pair(self):
        with tempfile.TemporaryDirectory() as temporary:
            manifest, project = self._fixture(Path(temporary))
            with self.assertRaisesRegex(LayoutError, "supplied together"):
                plan_device_layout(manifest, "fixture", project, nvs_input=Path(temporary) / "values.csv")

    def test_cli_json_is_a_single_layout_document(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            manifest, project = self._fixture(root)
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
                            "profiles": ["debug"],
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
                ),
                encoding="utf-8",
            )
            output = io.StringIO()
            status = main(
                [
                    "layout",
                    "plan",
                    "fixture",
                    "--manifest",
                    str(manifest_path),
                    "--project-dir",
                    str(project),
                    "--flash-size",
                    "4M",
                    "--json",
                ],
                stdout=output,
                stderr=io.StringIO(),
            )
            value = json.loads(output.getvalue())

        self.assertEqual(status, 0)
        self.assertTrue(value["ok"])
        self.assertEqual(value["nvs"]["partitions"][0]["name"], "nvs")
        self.assertEqual(value["flash_plan"], None)


if __name__ == "__main__":
    unittest.main()
