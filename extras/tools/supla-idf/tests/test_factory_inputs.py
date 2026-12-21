"""End-to-end portable packaging with synthetic station inputs only."""

from dataclasses import replace
import hashlib
import io
import json
from pathlib import Path
import shutil
import tempfile
import unittest
import zipfile

from supla_tools.cli import main
from supla_tools.factory import FactoryError, plan_flash
from supla_tools.manifest import Manifest, ManifestError
from supla_tools.package import PackageError, plan_package, run_package, verify_package
from test_package import _inputs, _manifest, _partition_image


def _fixture(root):
    project, build = _inputs(root)
    board = project / "board"
    with (board / "partitions.csv").open("a") as stream:
        stream.write("device_data,0x56,0,0x110000,0x2000,encrypted\n")
    (build / "build/partition_table/partition-table.bin").write_bytes(
        _partition_image(
            (0, 0x10, 0x10000, 0x100000, b"ota_0", 0),
            (0x56, 0, 0x110000, 0x2000, b"device_data", 1),
        )
    )
    source = board / "main" / "certs" / "aes_key_devdata.bin"
    source.parent.mkdir(parents=True, exist_ok=True)
    source.write_bytes(b"SYNTHETIC SECRET DO NOT FLASH")
    raw = json.loads((build / "build" / "flasher_args.json").read_bytes())
    raw["flash_files"]["0x110000"] = str(source)
    (build / "build" / "flasher_args.json").write_text(json.dumps(raw))
    data = _manifest().to_dict()
    data["defaults"] = {"sdkconfig": {"defaults": ["sdkconfig.defaults"], "production": ["sdkconfig.prod"]}}
    data["products"]["board"]["factory_inputs"] = {
        "device-data": {"source": "main/certs/aes_key_devdata.bin", "partition": "device_data"}
    }
    return project, build, Manifest.from_dict(data)


class FactoryInputTests(unittest.TestCase):
    def test_relocated_package_survives_source_cleanup_and_requires_station_input(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build, manifest = _fixture(root)
            plan = plan_package(manifest, "board", project, build, root / "packages", "1")
            archives = run_package(plan).archives
            shutil.rmtree(project)
            shutil.rmtree(build)
            moved = root / "moved"
            with zipfile.ZipFile(archives[0]) as archive:
                archive.extractall(moved)
                for name in ("flash_args", "flasher_args.json", "factory-inputs.json"):
                    self.assertNotIn(str(root).encode(), archive.read(name))
                self.assertFalse(any("aes_key_devdata.bin" == Path(name).name for name in archive.namelist()))
                self.assertFalse(any(b"SYNTHETIC SECRET" in archive.read(name) for name in archive.namelist()))
            report = verify_package(archives[0])
            self.assertTrue(report.ok, report.errors)
            self.assertIn("device-data", " ".join(report.warnings))
            with self.assertRaisesRegex(FactoryError, "missing factory inputs: device-data"):
                plan_flash(moved)
            station = root / "station"
            station.mkdir()
            (station / "test.bin").write_bytes(b"SYNTHETIC STATION INPUT")
            flash_plan = plan_flash(moved, factory_input_dir=station, factory_inputs={"device-data": "test.bin"})
            external = [image for image in flash_plan.images if image.origin == "factory-input"]
            self.assertEqual(len(external), 1)
            self.assertEqual(external[0].offset, 0x110000)
            self.assertEqual(external[0].source, station / "test.bin")
            output = io.StringIO()
            status = main(["factory", "flash-plan", str(moved), "--factory-input-dir", str(station),
                           "--factory-input", "device-data=test.bin", "--json"], stdout=output)
            self.assertEqual(status, 0)
            self.assertTrue(json.loads(output.getvalue())["ready"])
            with self.assertRaisesRegex(FactoryError, "unknown factory inputs"):
                plan_flash(moved, factory_input_dir=station,
                           factory_inputs={"device-data": "test.bin", "typo": "test.bin"})
            for binding in ("../outside.bin", str(station / "test.bin")):
                with self.assertRaises(FactoryError):
                    plan_flash(moved, factory_input_dir=station, factory_inputs={"device-data": binding})
            (station / "linked.bin").symlink_to(station / "test.bin")
            with self.assertRaisesRegex(FactoryError, "symbolic link"):
                plan_flash(moved, factory_input_dir=station, factory_inputs={"device-data": "linked.bin"})
            (station / "test.bin").write_bytes(bytes(8193))
            with self.assertRaisesRegex(FactoryError, "size must be"):
                plan_flash(moved, factory_input_dir=station, factory_inputs={"device-data": "test.bin"})
            (station / "test.bin").write_bytes(b"")
            with self.assertRaisesRegex(FactoryError, "size must be"):
                plan_flash(moved, factory_input_dir=station, factory_inputs={"device-data": "test.bin"})

    def test_unknown_external_source_is_rejected(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build, _ = _fixture(root)
            with self.assertRaisesRegex(PackageError, "undeclared external flash source"):
                plan_package(_manifest(), "board", project, build, root / "packages", "1")

    def test_requirement_is_kept_when_idf_omits_optional_flash_target(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build, manifest = _fixture(root)
            path = build / "build" / "flasher_args.json"
            data = json.loads(path.read_bytes())
            del data["flash_files"]["0x110000"]
            path.write_text(json.dumps(data))
            plan = plan_package(manifest, "board", project, build, root / "packages", "1")
            package = run_package(plan).archives[0]
            with zipfile.ZipFile(package) as archive:
                flasher = json.loads(archive.read("flasher_args.json"))
                self.assertEqual(flasher["flash_files"]["0x110000"], "factory-input:device-data")

    def test_wrong_factory_offset_is_rejected(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build, manifest = _fixture(root)
            path = build / "build" / "flasher_args.json"
            data = json.loads(path.read_bytes())
            data["flash_files"]["0x111000"] = data["flash_files"].pop("0x110000")
            path.write_text(json.dumps(data))
            with self.assertRaisesRegex(PackageError, "wrong flash offset"):
                plan_package(manifest, "board", project, build, root / "packages", "1")

    def test_omitted_factory_image_uses_binary_table_even_after_csv_changes(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build, manifest = _fixture(root)
            flasher = build / "build/flasher_args.json"
            args = json.loads(flasher.read_bytes())
            del args["flash_files"]["0x110000"]
            flasher.write_text(json.dumps(args))
            csv = project / "board/partitions.csv"
            csv.write_text(csv.read_text().replace("0x110000", "0x111000"))
            plan = plan_package(manifest, "board", project, build, root / "packages", "1")
            with zipfile.ZipFile(run_package(plan).archives[0]) as archive:
                files = json.loads(archive.read("flasher_args.json"))["flash_files"]
                self.assertEqual(files["0x110000"], "factory-input:device-data")
                self.assertNotIn("0x111000", files)

    def test_factory_source_cannot_also_be_an_extra_artifact(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build, manifest = _fixture(root)
            board = project / "board"
            source = board / "main/certs/aes_key_devdata.bin"
            (board / "payload.bin").hardlink_to(source)
            (board / "data.bin").symlink_to(source)
            for name in ("payload.bin", "data.bin"):
                product = replace(manifest.products["board"], extra_artifacts=(name,))
                selected = replace(manifest, products={"board": product})
                with self.subTest(name=name), self.assertRaisesRegex(PackageError, "cannot be included"):
                    plan_package(selected, "board", project, build, root / "packages", "1")

    def test_layout_cli_forwards_factory_inputs_to_the_flash_plan(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build, manifest = _fixture(root)
            plan = plan_package(manifest, "board", project, build, root / "packages", "1")
            package = root / "extracted"
            with zipfile.ZipFile(run_package(plan).archives[0]) as archive:
                archive.extractall(package)
            station = root / "station"
            station.mkdir()
            (station / "prepared.bin").write_bytes(b"test")
            data = manifest.to_dict()
            data["defaults"] = {"sdkconfig": {"defaults": ["sdkconfig.defaults"], "production": ["sdkconfig.prod"]}}
            manifest_path = root / "manifest.json"
            manifest_path.write_text(json.dumps(data))
            output, errors = io.StringIO(), io.StringIO()
            code = main([
                "layout", "plan", "board", "--manifest", str(manifest_path), "--project-dir", str(project),
                "--package-dir", str(package), "--factory-input-dir", str(station),
                "--factory-input", "device-data=prepared.bin", "--json",
            ], stdout=output, stderr=errors)
            self.assertEqual(code, 0, output.getvalue() + errors.getvalue())
            images = json.loads(output.getvalue())["flash_plan"]["images"]
            self.assertTrue(any(image["origin"] == "factory-input" for image in images))

    def test_absolute_known_build_member_becomes_package_relative(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            path = build / "build" / "flasher_args.json"
            data = json.loads(path.read_bytes())
            data["flash_files"]["0x10000"] = str(build / "build" / "fixture.bin")
            path.write_text(json.dumps(data))
            plan = plan_package(_manifest(), "board", project, build, root / "packages", "1")
            archive = run_package(plan).archives[0]
            with zipfile.ZipFile(archive) as content:
                self.assertEqual(json.loads(content.read("flasher_args.json"))["flash_files"]["0x10000"], "fixture.bin")
                self.assertNotIn(str(root).encode(), content.read("package-info.json"))

    def test_verify_checks_contract_semantics_even_with_valid_recomputed_checksums(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build, manifest = _fixture(root)
            plan = plan_package(manifest, "board", project, build, root / "packages", "1")
            package = run_package(plan).archives[0]
            with zipfile.ZipFile(package) as archive:
                payload = {name: archive.read(name) for name in archive.namelist()}
            info = json.loads(payload.pop("package-info.json"))
            payload.pop("SHA256SUMS")
            descriptor = json.loads(payload["factory-inputs.json"])
            descriptor["inputs"]["device-data"]["max_size"] = 9000
            payload["factory-inputs.json"] = json.dumps(descriptor).encode()
            hashes = {name: hashlib.sha256(data).hexdigest() for name, data in payload.items()}
            info["sha256"] = hashes
            payload["package-info.json"] = json.dumps(info).encode()
            payload["SHA256SUMS"] = "".join(f"{digest}  {name}\n" for name, digest in hashes.items()).encode()
            changed = root / "changed.zip"
            with zipfile.ZipFile(changed, "w") as archive:
                for name, data in payload.items():
                    archive.writestr(name, data)
            report = verify_package(changed)
            self.assertFalse(report.ok)
            self.assertIn("differs from binary partition table", " ".join(report.errors))

    def test_manifest_rejects_unsafe_factory_source(self):
        data = _manifest().to_dict()
        data["defaults"] = {"sdkconfig": {"defaults": ["sdkconfig.defaults"], "production": ["sdkconfig.prod"]}}
        data["products"]["board"]["factory_inputs"] = {
            "device-data": {"source": "../outside", "partition": "device_data"}
        }
        with self.assertRaises(ManifestError):
            Manifest.from_dict(data)
