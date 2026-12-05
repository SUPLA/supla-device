import hashlib
import io
import json
import tempfile
import unittest
from pathlib import Path

from supla_tools.cli import main
from supla_tools.factory import FactoryError, plan_flash



class FactoryPlanTests(unittest.TestCase):
    def _package(self, root: Path) -> Path:
        package = root / "package"
        package.mkdir()
        files = {
            "bootloader/bootloader.bin": b"bootloader",
            "partition_table/partition-table.bin": b"partition",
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
                    "package_version": "1.2.3",
                }
            ),
            encoding="utf-8",
        )
        (package / "flasher_args.json").write_text(
            json.dumps(
                {
                    "write_flash_args": [
                        "--flash-mode",
                        "dio",
                        "--flash-size",
                        "4MB",
                        "--flash-freq",
                        "40m",
                    ],
                    "flash_files": {
                        "0x8000": "partition_table/partition-table.bin",
                        "0xd000": "ota_data_initial.bin",
                        "0x0": "bootloader/bootloader.bin",
                        "0x10000": "fixture.bin",
                    },
                    "extra_esptool_args": {
                        "before": "default-reset",
                        "after": "hard-reset",
                        "stub": False,
                        "chip": "esp32c3",
                    },
                }
            ),
            encoding="utf-8",
        )
        sums = []
        for relative in sorted(files):
            digest = hashlib.sha256(files[relative]).hexdigest()
            sums.append(f"{digest}  {relative}")
        (package / "SHA256SUMS").write_text("\n".join(sums) + "\n", encoding="utf-8")
        return package

    def test_plan_verifies_checksums_and_builds_shell_free_command(self):
        with tempfile.TemporaryDirectory() as temporary:
            package = self._package(Path(temporary))
            plan = plan_flash(package, port="/dev/ttyUSB7")

        self.assertEqual(plan.product, "fixture")
        self.assertEqual([image.offset for image in plan.images], [0, 0x8000, 0xD000, 0x10000])
        self.assertIn("--no-stub", plan.command)
        self.assertEqual(plan.command[-2:], ("0x10000", str(plan.images[-1].source)))
        self.assertEqual(plan.to_dict()["checksums_verified"], True)

    def test_cli_json_is_plan_only(self):
        with tempfile.TemporaryDirectory() as temporary:
            package = self._package(Path(temporary))
            output = io.StringIO()
            status = main(
                [
                    "factory",
                    "flash-plan",
                    str(package),
                    "--port",
                    "/dev/ttyUSB7",
                    "--json",
                ],
                stdout=output,
                stderr=io.StringIO(),
            )
            value = json.loads(output.getvalue())

        self.assertEqual(status, 0)
        self.assertEqual(value["product"], "fixture")
        self.assertEqual(value["port"], "/dev/ttyUSB7")
        self.assertEqual(value["command"][0], "esptool")

    def test_tampered_image_is_rejected(self):
        with tempfile.TemporaryDirectory() as temporary:
            package = self._package(Path(temporary))
            (package / "fixture.bin").write_bytes(b"tampered")
            with self.assertRaisesRegex(FactoryError, "SHA-256 mismatch"):
                plan_flash(package)

    def test_chip_must_match_package_target(self):
        with tempfile.TemporaryDirectory() as temporary:
            package = self._package(Path(temporary))
            flasher_path = package / "flasher_args.json"
            flasher = json.loads(flasher_path.read_text(encoding="utf-8"))
            flasher["extra_esptool_args"]["chip"] = "esp32s3"
            flasher_path.write_text(json.dumps(flasher), encoding="utf-8")
            with self.assertRaisesRegex(FactoryError, "differs from target"):
                plan_flash(package)

            flasher["extra_esptool_args"]["chip"] = "esp32c3"
            flasher_path.write_text(json.dumps(flasher), encoding="utf-8")
            with self.assertRaisesRegex(FactoryError, "differs from package chip"):
                plan_flash(package, chip="esp32s3")

    def test_unsafe_package_path_and_option_are_rejected(self):
        with tempfile.TemporaryDirectory() as temporary:
            package = self._package(Path(temporary))
            flasher = json.loads((package / "flasher_args.json").read_text(encoding="utf-8"))
            flasher["flash_files"]["0x20000"] = "../outside.bin"
            (package / "flasher_args.json").write_text(json.dumps(flasher), encoding="utf-8")
            with self.assertRaises(FactoryError):
                plan_flash(package)

            flasher["flash_files"].pop("0x20000")
            flasher["write_flash_args"] = ["--port", "/dev/ttyUSB0"]
            (package / "flasher_args.json").write_text(json.dumps(flasher), encoding="utf-8")
            with self.assertRaisesRegex(FactoryError, "unsupported flash option"):
                plan_flash(package)

            flasher["write_flash_args"] = ["--flash-size", 4]
            (package / "flasher_args.json").write_text(json.dumps(flasher), encoding="utf-8")
            with self.assertRaisesRegex(FactoryError, "must contain strings"):
                plan_flash(package)


if __name__ == "__main__":
    unittest.main()
