import hashlib
import io
import json
import os
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

import pytest

from fakes import track_project, write_required_board_artifacts
from supla_tools.build import BuildError, plan_build, plan_pinned_build, run_build
from supla_tools.cli import main
from supla_tools.development import _verify_device_data, plan_local_debug
from supla_tools.manifest import Manifest


SPDX_FIXTURE = Path(__file__).with_name("fixtures") / "abc.spdx"


def test_debug_and_monitor_share_the_native_build_directory(tmp_path, monkeypatch):
    project = tmp_path / "project"
    project.mkdir()
    _project(project)
    board = project / "board"
    sdkconfig = board / "sdkconfig"
    sdkconfig.write_text("CONFIG_LOCAL_SETTING=y\n")
    catalog = project / "catalog/vendors"
    catalog.mkdir(parents=True)
    manifest = _manifest().to_dict()
    manifest["defaults"] = {"sdkconfig": {"defaults": ["sdkconfig.defaults"]}}
    manifest["products"]["board"]["flash_encryption"] = False
    (catalog / "abc.json").write_text(json.dumps(manifest))
    tools = tmp_path / "sdk/tools"
    tools.mkdir(parents=True)
    idf = tools / "idf.py"
    idf.write_text(
        "#!/usr/bin/env python3\n"
        "import os, sys\n"
        "from pathlib import Path\n"
        "args = sys.argv[1:]\n"
        "if args == ['--version']:\n"
        "    print('ESP-IDF v6.0.2')\n"
        "    sys.exit(0)\n"
        "assert Path.cwd().name == 'board'\n"
        "build = Path.cwd() / 'build'\n"
        "if args[-1] == 'monitor':\n"
        "    assert args == ['--port', 'fixture-port', 'monitor']\n"
        "    assert (build / 'fixture.elf').is_file()\n"
        "    sys.exit(0)\n"
        "assert args[args.index('-B') + 1] == str(build)\n"
        "assert Path(os.environ['SDKCONFIG']) == Path.cwd() / 'sdkconfig'\n"
        "assert os.environ['SUPLA_BUILD_PROFILE'] == 'debug'\n"
        "(build / 'selected-toolchain.json').write_text(__import__('json').dumps({\n"
        "    name: os.environ.get(name) for name in ('SUPLA_DEVICE_PATH', 'IDF_PATH', 'CMAKE_BUILD_PARALLEL_LEVEL')\n"
        "}))\n"
        "(build / 'fixture.elf').touch()\n"
        "(build / 'project_description.json').write_text('{}')\n"
    )
    idf.chmod(0o755)
    monkeypatch.setenv("IDF_PATH", str(tools.parent))
    monkeypatch.setenv("PATH", str(tools) + os.pathsep + os.environ.get("PATH", ""))
    monkeypatch.setenv("SUPLA_DEVICE_PATH", str(project))
    monkeypatch.chdir(board)
    errors = io.StringIO()
    assert main(["monitor"], stderr=errors) == 2
    assert "build this board first" in errors.getvalue()
    output = io.StringIO()
    assert main(["debug", "--json"], stdout=output, stderr=io.StringIO()) == 0
    assert Path(json.loads(output.getvalue())["plan"]["build_dir"]) == board / "build"
    generated = board / "build/.supla-tools"
    override = generated / "cmake-overrides/sdkconfig.cmake"
    defaults = next((generated / "sdkconfig-normalized").glob("*.defaults"))
    times = [path.stat().st_mtime_ns for path in (override, defaults)]
    (board / "build/incremental-object").touch()
    assert main(["debug"], stdout=io.StringIO(), stderr=io.StringIO()) == 0
    assert [path.stat().st_mtime_ns for path in (override, defaults)] == times
    assert (board / "build/incremental-object").exists()
    assert sdkconfig.read_text() == "CONFIG_LOCAL_SETTING=y\n"
    assert main(["monitor", "-p", "fixture-port"]) == 0

    alternate_supla = tmp_path / "alternate-supla"
    alternate_supla.mkdir()
    alternate_idf = tmp_path / "alternate-idf"
    (alternate_idf / "tools").mkdir(parents=True)
    shutil.copy2(idf, alternate_idf / "tools/idf.py")
    options = [
        "debug", "-j4", "--supla-device-dir", str(alternate_supla), "--idf-path", str(alternate_idf), "--json",
    ]
    output = io.StringIO()
    assert main([*options, "--dry-run"], stdout=output, stderr=io.StringIO()) == 0
    planned = json.loads(output.getvalue())
    assert planned["result"]["executed"] is False
    assert planned["plan"]["environment"]["SUPLA_DEVICE_PATH"] == str(alternate_supla)
    assert override.stat().st_mtime_ns == times[0]
    output = io.StringIO()
    assert main(options, stdout=output, stderr=io.StringIO()) == 0
    assert json.loads(output.getvalue())["result"]["args"][0] == str(alternate_idf / "tools/idf.py")
    assert json.loads((board / "build/selected-toolchain.json").read_text()) == {
        "SUPLA_DEVICE_PATH": str(alternate_supla),
        "IDF_PATH": str(alternate_idf),
        "CMAKE_BUILD_PARALLEL_LEVEL": "4",
    }
    assert str(alternate_supla) in override.read_text()
    assert (board / "build/incremental-object").exists()


def test_native_cmake_uses_the_local_debug_plan(tmp_path, monkeypatch):
    cmake = shutil.which("cmake")
    if cmake is None:
        pytest.skip("CMake is not available")
    _project(tmp_path)
    board = tmp_path / "board"
    catalog = tmp_path / "catalog/vendors"
    catalog.mkdir(parents=True)
    manifest = _manifest().to_dict()
    manifest["defaults"] = {"sdkconfig": {"defaults": ["sdkconfig.defaults"]}}
    manifest["products"]["board"].update(
        flash_encryption=False, target="esp32c3", certificate_bundle=True,
    )
    (catalog / "abc.json").write_text(json.dumps(manifest))
    (board / "sdkconfig.defaults").write_text('CONFIG_IDF_TARGET="esp32"\nCONFIG_FIXTURE=y\n')
    sdk = tmp_path / "sdk/tools"
    sdk.mkdir(parents=True)
    (sdk / "idf.py").touch()
    monkeypatch.setenv("IDF_PATH", str(sdk.parent))
    monkeypatch.setenv("SUPLA_DEVICE_PATH", str(tmp_path))
    monkeypatch.chdir(board)

    hook = Path(__file__).resolve().parents[1] / "cmake/native_debug.cmake"
    (board / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.22)\n"
        f'include("{hook.as_posix()}")\n'
        'file(WRITE "${CMAKE_BINARY_DIR}/settings"\n'
        '    "${IDF_TARGET}\\n${SUPLA_BUILD_PROFILE}\\n${SUPLA_CERTIFICATE_BUNDLE}\\n'
        '${SDKCONFIG_DEFAULTS}\\n$ENV{SUPLA_DEVICE_PATH}\\n")\n'
        "function(idf_build_set_property)\nendfunction()\n"
        "project(fixture NONE)\n"
    )
    build = tmp_path / "native-build"
    plan = plan_local_debug(build)
    result = subprocess.run(
        [cmake, "-S", str(board), "-B", str(build), f"-DPYTHON={sys.executable}"],
        capture_output=True, text=True, check=False,
    )
    assert result.returncode == 0, result.stdout + result.stderr
    assert (build / "settings").read_text().splitlines() == [
        "esp32c3", "debug", "ON", ";".join(map(str, plan.sdkconfig_defaults)), str(tmp_path),
    ]
    assert plan.normalization_layers[0].path.read_text() == plan.normalization_layers[0].content
    assert not any(line.startswith("CONFIG_IDF_TARGET=") for line in plan.normalization_layers[0].content.splitlines())
    assert not (board / "sdkconfig").exists()

    external = tmp_path / "external.cmake"
    external.touch()
    isolated = tmp_path / "isolated-build"
    result = subprocess.run(
        [cmake, "-S", str(board), "-B", str(isolated),
         f"-DCMAKE_PROJECT_INCLUDE_BEFORE={external}", "-DSUPLA_BUILD_PROFILE=release"],
        capture_output=True, text=True, check=False,
    )
    assert result.returncode == 0, result.stdout + result.stderr
    assert (isolated / "settings").read_text().splitlines()[1] == "release"
    assert not (isolated / ".supla-tools").exists()


@pytest.mark.parametrize("source", ["main/certs/aes_key_devdata.bin", "factory/test.bin"])
def test_debug_requires_decrypted_device_data_before_generating(tmp_path, monkeypatch, source):
    _project(tmp_path)
    board = tmp_path / "board"
    catalog = tmp_path / "catalog/vendors"
    catalog.mkdir(parents=True)
    manifest = _manifest().to_dict()
    manifest["defaults"] = {"sdkconfig": {"defaults": ["sdkconfig.defaults"]}}
    board_config = manifest["products"]["board"]
    if source.startswith("factory/"):
        board_config["factory_inputs"] = {"device-data": {"source": source, "partition": "test_data"}}
    (catalog / "abc.json").write_text(json.dumps(manifest))
    image = board / source
    image.parent.mkdir(parents=True, exist_ok=True)
    archive = image.with_suffix(".bin.age")
    archive.write_bytes(b"age-encryption.org/v1\nsynthetic")
    monkeypatch.chdir(board)

    for file_contents, message in [(None, str(archive)), (b"", "missing or empty"),
                                   (archive.read_bytes(), "still contains an age archive")]:
        if file_contents is not None:
            image.write_bytes(file_contents)
        errors = io.StringIO()
        assert main(["debug"], stdout=io.StringIO(), stderr=errors) == 2
        assert message in errors.getvalue()
        assert not (board / "build").exists()
        assert not (board / "sdkconfig").exists()


def test_debug_device_data_must_be_flashed_once_at_the_partition_offset(tmp_path):
    build = tmp_path / "build"
    partitions = build / "partition_table"
    partitions.mkdir(parents=True)
    (partitions / "partition-table.bin").write_bytes(
        struct.pack("<HBBII16sI", 0x50AA, 0x56, 0, 0x310000, 0x2000, b"test_data", 1)
        + b"\xff" * 32
    )
    image = tmp_path / "test.bin"
    image.write_bytes(b"\x00" * 48)
    args = build / "flasher_args.json"

    args.write_text(json.dumps({"flash_files": {"0x310000": "../test.bin", "0x10000": "app.bin"}}))
    assert _verify_device_data(build, image, "test_data") == 0x310000

    for files in ({}, {"0x321000": "../test.bin"},
                  {"0x310000": "../test.bin", "0x0310000": "other.bin"}):
        args.write_text(json.dumps({"flash_files": files}))
        with pytest.raises(BuildError, match="exactly once"):
            _verify_device_data(build, image, "test_data")


def test_dev_data_cli_checks_live_layout_before_operating(tmp_path, monkeypatch):
    _project(tmp_path)
    board = tmp_path / "board"
    catalog = tmp_path / "catalog/vendors"
    catalog.mkdir(parents=True)
    manifest = _manifest().to_dict()
    manifest["defaults"] = {"sdkconfig": {"defaults": ["sdkconfig.defaults"]}}
    manifest["products"]["board"]["factory_inputs"] = {
        "device-data": {"source": "fixture.bin", "partition": "test_data"},
    }
    (catalog / "abc.json").write_text(json.dumps(manifest))
    partitions = board / "build/partition_table"
    partitions.mkdir(parents=True)
    (partitions / "partition-table.bin").write_bytes(
        struct.pack("<HBBII16sI", 0x50AA, 0x56, 0, 0x310000, 0x2000, b"test_data", 1)
        + b"\xff" * 32
    )
    (board / "build/flasher_args.json").write_text(
        json.dumps({"flash_files": {"0x9000": "partition_table/partition-table.bin"}})
    )
    idf = tmp_path / "idf"
    parttool = idf / "components/partition_table/parttool.py"
    parttool.parent.mkdir(parents=True)
    parttool.touch()
    monkeypatch.setenv("IDF_PATH", str(idf))
    monkeypatch.setenv("ESPPORT", "fixture-port")
    monkeypatch.chdir(board)

    calls = []
    live = "probe log\n0x310000 0x2000 False\n"

    def run(args, **kwargs):
        assert kwargs["cwd"] == board
        calls.append(args)
        return subprocess.CompletedProcess(args, 0, stdout=live)

    monkeypatch.setattr("supla_tools.development.subprocess.run", run)
    assert main(["dev-data-erase"]) == 0
    assert calls[0][1:8] == [
        str(parttool), "--esptool-args", "chip=esp32", "--port", "fixture-port",
        "--partition-table-offset", "0x9000",
    ]
    assert calls[0][8:11] == ["get_partition_info", "--partition-name", "test_data"]
    assert calls[1][1:] == [
        "-m", "esptool", "--chip", "esp32", "--port", "fixture-port", "erase-region", "0x310000", "0x2000",
    ]

    calls.clear()
    errors = io.StringIO()
    assert main(["dev-data-flash"], stderr=errors) == 2
    assert "decrypted device data" in errors.getvalue()
    assert not calls

    image = board / "fixture.bin"
    image.write_bytes(b"\0" * 48)
    assert main(["dev-data-flash", "-p", "other-port"]) == 0
    assert calls[-1][5:] == ["--port", "other-port", "write-flash", "0x310000", str(image)]

    calls.clear()
    live = "0x320000 0x2000 False\n"
    errors = io.StringIO()
    assert main(["dev-data-erase"], stderr=errors) == 2
    assert "does not match the local build" in errors.getvalue()
    assert len(calls) == 1


def _manifest(*, version_file: str | None = None) -> Manifest:
    return Manifest.from_dict(
        {
            "format_version": 1,
            "repository": "fixture",
            "toolkit": {"version": "0.1.0-dev"},
            "supla_device": {"ref": "local"},
            "idf": {"version": "6.0.2"},
            "defaults": {
                "profiles": ["debug", "release"],
                "flash_encryption": True,
                "sdkconfig": {"defaults": ["sdkconfig.defaults"], "production": ["sdkconfig.prod"]},
                "partitions": "partitions.csv",
                "version_file": version_file,
                "extra_artifacts": [],
            },
            "products": {
                "board": {
                    "directory": "board",
                    "binary": "fixture",
                    "target": "esp32",
                }
            },
        }
    )


def _project(root: Path) -> None:
    board = root / "board"
    board.mkdir()
    (board / "sdkconfig.defaults").write_text("CONFIG_FIXTURE=y\n", encoding="utf-8")
    (board / "sdkconfig.prod").write_text("CONFIG_FIXTURE=n\n", encoding="utf-8")
    write_required_board_artifacts(board)


def test_build_rejects_unrecognized_board_build_before_compiling(tmp_path):
    _project(tmp_path)
    (tmp_path / "board/version.txt").write_text("BOARD_NEW_02\n")
    with pytest.raises(BuildError, match="invalid board version"):
        plan_build(_manifest(version_file="version.txt"), "board", tmp_path, tmp_path / "out", dry_run=True)


def test_build_requires_device_data_archive(tmp_path):
    _project(tmp_path)
    (tmp_path / "board/main/certs/aes_key_devdata.bin.age").unlink()
    output = tmp_path.parent / f"{tmp_path.name}-output"
    with pytest.raises(BuildError, match=r"board: required device-data archive is missing: .*\.bin\.age"):
        plan_build(_manifest(), "board", tmp_path, output, supla_device_dir=tmp_path)
    assert not output.exists()


def test_build_requires_data_act_in_both_languages(tmp_path):
    _project(tmp_path)
    report = tmp_path / "board/docs/data-act/data-act_en.csv"
    report.unlink()
    output = tmp_path.parent / f"{tmp_path.name}-output"
    with pytest.raises(BuildError, match=r"required Data Act report is missing: .*data-act_en\.csv"):
        plan_build(_manifest(), "board", tmp_path, output, profile="debug", supla_device_dir=tmp_path)
    assert not output.exists()


class BuildTests(unittest.TestCase):
    def test_dry_run_is_external_and_does_not_create_output(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project = root / "project"
            project.mkdir()
            _project(project)
            dependency = root / "supla-device"
            dependency.mkdir()
            output = root / "output"
            plan = plan_build(
                _manifest(),
                "board",
                project,
                output,
                supla_device_dir=dependency,
                dry_run=True,
                environment={},
            )
            execution = run_build(plan, dry_run=True)

        self.assertFalse(output.exists())
        self.assertFalse(execution.result.executed)
        self.assertIn("SDKCONFIG=", " ".join(execution.result.args))
        self.assertIn("SUPLA_BUILD_PROFILE=debug", execution.result.args)

    def test_real_run_uses_fake_idf_and_writes_metadata(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project = root / "project"
            project.mkdir()
            _project(project)
            lock = project / "board" / "dependencies.lock"
            lock.write_text("fixture lock\n", encoding="utf-8")
            track_project(project)
            dependency = root / "supla-device"
            dependency.mkdir()
            idf = root / "esp-idf"
            script = idf / "tools" / "idf.py"
            script.parent.mkdir(parents=True)
            script.write_text(
                "#!/usr/bin/env python3\n"
                "from pathlib import Path\n"
                "import sys\n"
                "if '--version' in sys.argv: print('ESP-IDF v6.0.2'); sys.exit(0)\n"
                "args = sys.argv[1:]\n"
                "(Path.cwd() / 'managed_components').mkdir(exist_ok=True)\n"
                "build = Path(args[args.index('-B') + 1])\n"
                "build.mkdir(parents=True, exist_ok=True)\n"
                "(build / 'fake-idf-ran').write_text('ok', encoding='utf-8')\n"
                "print('fake idf')\n",
                encoding="utf-8",
            )
            script.chmod(script.stat().st_mode | stat.S_IXUSR)
            output = root / "output"
            plan = plan_build(
                _manifest(),
                "board",
                project,
                output,
                supla_device_dir=dependency,
                idf_path=idf,
                profile="release",
                dry_run=False,
                environment={},
            )
            stdout = io.StringIO()
            stderr = io.StringIO()
            execution = run_build(
                plan,
                environment={},
                stream=True,
                stdout_sink=stdout,
                stderr_sink=stderr,
            )
            normalization_files_exist = all(
                layer.path.is_file() for layer in plan.normalization_layers
            )
            cmake_override = plan.cmake_project_include_before
            cmake_override_exists = cmake_override is not None and cmake_override.is_file()
            cmake_override_content = (
                cmake_override.read_text(encoding="utf-8")
                if cmake_override is not None
                else ""
            )
            dependencies_lock = plan.dependencies_lock_path
            dependencies_lock_exists = (
                dependencies_lock is not None and dependencies_lock.is_file()
            )
            dependencies_lock_content = (
                dependencies_lock.read_text(encoding="utf-8")
                if dependencies_lock is not None and dependencies_lock.is_file()
                else ""
            )
            plan_metadata = json.loads((output / "build-plan.json").read_text(encoding="utf-8"))
            result_metadata = json.loads((output / "build-result.json").read_text(encoding="utf-8"))
            owner_marker_exists = (output / ".supla-tools-owner").is_file()
            fake_idf_marker_exists = (output / "build" / "fake-idf-ran").is_file()
            self.assertFalse((project / "board" / "managed_components").exists())
            self.assertTrue((output / "source-checkout" / "board" / "managed_components").is_dir())

        self.assertEqual(execution.result.returncode, 0)
        self.assertTrue(owner_marker_exists)
        self.assertTrue(fake_idf_marker_exists)
        self.assertTrue(execution.result.streamed)
        self.assertEqual(stdout.getvalue(), "fake idf\n")
        self.assertEqual(stderr.getvalue(), "")
        self.assertTrue(normalization_files_exist)
        self.assertTrue(cmake_override_exists)
        self.assertIn('set(IDF_TARGET "esp32")', cmake_override_content)
        self.assertIn("SDKCONFIG_DEFAULTS", cmake_override_content)
        self.assertIn("DEPENDENCIES_LOCK", cmake_override_content)
        self.assertTrue(dependencies_lock_exists)
        self.assertEqual(dependencies_lock_content, "fixture lock\n")
        for name in ("SUPLA_BOARD_DEFAULTS", "SUPLA_BOARD_PRODUCTION_DEFAULTS",
                     "SUPLA_CERTIFICATE_BUNDLE", "SUPLA_TOOLS_PATH"):
            self.assertIn(name, plan.environment)
            self.assertFalse(any(arg.startswith(f"{name}=") for arg in plan.command))
        self.assertTrue(any("CMAKE_PROJECT_INCLUDE_BEFORE=" in arg for arg in plan.command))
        self.assertEqual(plan_metadata["profile"], "release")
        self.assertEqual(len(plan_metadata["sdkconfig_normalization"]), 2)
        self.assertEqual(
            plan_metadata["cmake_project_include_before"],
            str(cmake_override),
        )
        self.assertEqual(plan_metadata["dependencies_lock_path"], str(dependencies_lock))
        self.assertEqual(plan_metadata["provenance"]["toolkit"]["version"], "0.1.0-dev")
        self.assertIsNone(plan_metadata["provenance"]["producer"]["commit"])
        self.assertEqual(
            plan_metadata["provenance"]["producer"]["dependencies_lock"]["sha256"],
            hashlib.sha256(b"fixture lock\n").hexdigest(),
        )
        self.assertEqual(result_metadata["result"]["stdout"].strip(), "fake idf")

    def test_isolated_build_skips_lock_linked_outside_project(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project = root / "project"
            project.mkdir()
            _project(project)
            private = root / "private"
            private.write_text("private data")
            (project / "board/dependencies.lock").symlink_to(private)
            track_project(project)
            script = root / "idf/tools/idf.py"
            script.parent.mkdir(parents=True)
            script.write_text("#!/usr/bin/env python3\nprint('ESP-IDF v6.0.2')\n")
            script.chmod(0o755)
            plan = plan_build(
                _manifest(), "board", project, root / "output",
                supla_device_dir=project, idf_path=script.parent.parent,
            )
            execution = run_build(plan)
            self.assertEqual(execution.result.returncode, 0)
            self.assertFalse(plan.dependencies_lock_path.exists())
            self.assertIsNone(execution.provenance["producer"]["dependencies_lock"]["sha256"])

    def test_existing_unowned_output_is_not_overwritten(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project = root / "project"
            project.mkdir()
            _project(project)
            dependency = root / "supla-device"
            dependency.mkdir()
            output = root / "output"
            output.mkdir()
            (output / "user-file").write_text("keep", encoding="utf-8")
            plan = plan_build(
                _manifest(),
                "board",
                project,
                output,
                supla_device_dir=dependency,
                dry_run=True,
                environment={},
            )
            with self.assertRaises(BuildError):
                run_build(plan)


if __name__ == "__main__":
    unittest.main()


def test_release_evidence_uses_the_built_image_and_lock():
    from supla_tools.build import _write_release_evidence

    with tempfile.TemporaryDirectory() as temporary:
        root = Path(temporary)
        project = root / "project"
        project.mkdir()
        _project(project)
        plan = plan_build(_manifest(), "board", project, root / "out", profile="release",
                          supla_device_dir=project, dry_run=True)
        plan.build_dir.mkdir(parents=True)
        plan.sdkconfig_path.write_text("CONFIG_FIXTURE=y\n")
        (plan.build_dir / "fixture.bin").write_bytes(b"firmware")
        companions = ("bootloader/bootloader.bin", "partition_table/partition-table.bin",
                      "ota_data_initial.bin", "fixture.elf")
        for name in companions:
            artifact = plan.build_dir / name
            artifact.parent.mkdir(parents=True, exist_ok=True)
            artifact.write_bytes(name.encode())
        component = project / "extras/esp-idf/supla-device"
        component.mkdir(parents=True)
        (component / "CMakeLists.txt").touch()
        description = plan.build_dir / "project_description.json"
        lock = plan.dependencies_lock_path
        assert lock is not None
        lock.parent.mkdir()
        lock.write_bytes(b"resolved lock")
        sbom = root / "esp-idf-sbom"
        data = SPDX_FIXTURE.read_bytes()
        sbom.write_text(
            "#!/usr/bin/env python3\n"
            "from pathlib import Path\n"
            "import os\n"
            "import sys\n"
            "assert sys.argv[1:3] == ['create', '-o']\n"
            "assert 'build_component_paths' in Path(sys.argv[4]).read_text()\n"
            "assert os.environ['SBOM_CREATE_FORMAT'] == 'spdx-tag-value'\n"
            "assert 'SBOM_CREATE_REM_SUBMODULES' not in os.environ\n"
            "header = f'# Fixture generator\\n# Generated by esp-idf-sbom 1.0.1 with {sys.argv}\\n'\n"
            "leak = os.environ.get('FIXTURE_LEAK', '')\n"
            f"Path(sys.argv[3]).write_bytes(header.encode() + {data!r} + leak.encode())\n"
        )
        sbom.chmod(0o755)
        for names, paths in (
            (["main"], [str(project)]),
            (["supla-device"], [str(root / "other/extras/esp-idf/supla-device")]),
        ):
            description.write_text(json.dumps({"build_components": names, "build_component_paths": paths}))
            with unittest.TestCase().assertRaisesRegex(BuildError, "did not select supla-device from the pinned snapshot"):
                _write_release_evidence(plan, {}, "0.0.1", str(sbom), {})
            assert not (plan.output_dir / "sbom.spdx").exists()
            assert not (plan.output_dir / "release-evidence.json").exists()
        description.write_text(json.dumps({
            "build_components": ["main", "supla-device"],
            "build_component_paths": [str(project), str(component)],
        }))
        with unittest.TestCase().assertRaisesRegex(BuildError, "line breaks"):
            _write_release_evidence(plan, {}, "0.0.1", str(sbom) + "\n", {})
        with unittest.TestCase().assertRaisesRegex(BuildError, "local build or checkout path"):
            _write_release_evidence(plan, {}, "0.0.1", str(sbom),
                                    {"FIXTURE_LEAK": f"# {plan.output_dir}/metadata\n"})
        (plan.output_dir / "sbom.spdx").unlink()
        _write_release_evidence(plan, {}, "0.0.1", str(sbom), {
            "SBOM_CREATE_FORMAT": "cyclonedx-json", "SBOM_CREATE_REM_SUBMODULES": "1",
        })
        evidence = json.loads((plan.output_dir / "release-evidence.json").read_text())
        portable = b"# Fixture generator\n# Generated by esp-idf-sbom 1.0.1\n" + data
        assert (plan.output_dir / "sbom.spdx").read_bytes() == portable
        assert evidence["sbom_sha256"] == hashlib.sha256(portable).hexdigest()
        assert evidence["firmware_sha256"] == hashlib.sha256(b"firmware").hexdigest()
        assert evidence["artifacts_sha256"] == {
            "fixture.bin": evidence["firmware_sha256"],
            **{name: hashlib.sha256(name.encode()).hexdigest() for name in companions},
        }
        assert evidence["dependencies_lock_sha256"] == hashlib.sha256(b"resolved lock").hexdigest()
        assert evidence["supla_device_version"] == "0.0.1"


@pytest.mark.parametrize("embedded_toolkit", [False, True])
def test_pinned_release_uses_raw_committed_inputs(embedded_toolkit: bool, monkeypatch):
    from functools import partial
    import shlex
    import zipfile

    from supla_tools.package import verify_package

    def commit(directory: Path) -> str:
        def git(*args: str) -> str:
            return subprocess.check_output(
                ["git", "-C", str(directory), "-c", "commit.gpgsign=false", "-c", "user.name=Fixture",
                 "-c", "user.email=fixture@example.invalid", *args], text=True,
            ).strip()

        git("init", "-q")
        git("add", ".")
        git("commit", "-qm", "Synthetic build inputs")
        return git("rev-parse", "HEAD")

    with tempfile.TemporaryDirectory() as temporary:
        root = Path(temporary)
        dependency = root / "supla"
        component = dependency / "extras/esp-idf/supla-device"
        component.mkdir(parents=True)
        (component / "CMakeLists.txt").touch()
        (dependency / "src/supla").mkdir(parents=True)
        (dependency / "src/supla/version.h").write_text('#define SUPLA_SHORT_VERSION "0.0.1"\n')
        (dependency / ".gitignore").write_text("local.c\n")
        sha = commit(dependency)
        version_header = dependency / "src/supla/version.h"
        version_header.write_text('#define SUPLA_SHORT_VERSION "0.0.2"\n')
        toolkit = dependency / "extras/tools/supla-idf" if embedded_toolkit else root / "tools"
        toolkit.mkdir(parents=True)
        source = Path(__file__).resolve().parents[1]
        for name in ("sdkconfig", "cmake"):
            shutil.copytree(source / name, toolkit / name)
        toolkit_sha = None if embedded_toolkit else commit(toolkit)
        current_sha = commit(dependency)
        if embedded_toolkit:
            toolkit_sha = current_sha
        assert current_sha != sha
        version_header.write_text('#define SUPLA_SHORT_VERSION "0.0.3"\n')
        (component / "local.c").write_text("untracked dependency source")
        project = root / "producer"
        project.mkdir()
        _project(project)
        (project / ".gitignore").write_text("managed_components/\n")
        (project / "board/dependencies.lock").write_text("pinned lock\n")
        (project / "board/revision.txt").write_text("$Format:%H$\n")
        (project / "board/version.txt").write_text("fixture_sw_v3\n")
        (project / "board/partitions.csv").write_text("ota_0,app,ota_0,0x10000,1M,\n")
        source_file = project / "board/main.cpp"
        registration = (
            'void app_main() { SuplaDevice.setSwVersion("0.0.1" ""); '
            'SuplaDevice.setManufacturerId(121); SuplaDevice.setProductId(0x1C8u); '
            'SuplaDevice.setName("ABC " "Switch"); }\n'
        )
        source_file.write_text(registration)
        data = _manifest().to_dict()
        data["defaults"] = {"sdkconfig": {"defaults": ["sdkconfig.defaults"], "production": ["sdkconfig.prod"]}}
        data["products"]["board"]["supla_device_commit"] = sha
        data["products"]["board"]["version_file"] = "version.txt"
        data["products"]["board"]["ota"] = {
            "manufacturer_id": 121, "product_id": 456, "product_name": "ABC Switch",
        }
        manifest_path = project / "catalog/vendors/fixture.json"
        manifest_path.parent.mkdir(parents=True)
        manifest_path.write_text(json.dumps(data))
        (project / "board/CHANGELOG.md").write_text("## 0.0.1 v3\n\nCommitted release notes.\n")
        device_data_member = "main/certs/aes_key_devdata.bin.age"
        device_data_archive = project / "board" / device_data_member
        committed_device_data = device_data_archive.read_bytes()
        data_act_member = "docs/data-act/data-act_en.csv"
        data_act_report = project / "board" / data_act_member
        committed_data_act = data_act_report.read_bytes()
        board_review = data_act_report.with_name("firmware-review.json")
        board_review.write_text(json.dumps({
            "version": 1, "board_path": "board", "build_variant": "release",
            "firmware_version": "0.0.1 v3", "firmware_commit": "a" * 40, "sdk_commit": "b" * 40,
        }))
        producer_sha = commit(project)
        device_data_archive.unlink()
        data_act_report.unlink()
        data["products"]["board"]["supla_device_commit"] = current_sha
        manifest_path.write_text(json.dumps(data))
        subprocess.run(["git", "-C", str(project), "add", str(manifest_path)], check=True)
        (project / "board/dependencies.lock").write_text("local lock\n")
        (project / "board/version.txt").write_text("fixture_sw_v4\n")
        (project / "board/CHANGELOG.md").write_text("Uncommitted release notes.\n")
        (project / "board/sdkconfig.defaults").unlink()
        (project / "board/untracked.c").touch()
        (manifest_path.parent / "untracked.json").write_text("invalid local manifest")
        (project / ".git/info/attributes").write_text(
            "board/dependencies.lock export-ignore\nboard/revision.txt export-subst\n"
        )
        (project / "board/managed_components").mkdir()
        idf = root / "idf/tools/idf.py"
        idf.parent.mkdir(parents=True)
        idf.write_text(
            "#!/usr/bin/env python3\n"
            "from pathlib import Path\n"
            "import json, os, struct, sys\n"
            "if '--version' in sys.argv: print('ESP-IDF v6.0.2'); sys.exit()\n"
            "if '-E' in sys.argv: print(Path(sys.argv[1]).read_text()); sys.exit()\n"
            "out = Path(sys.argv[sys.argv.index('-B') + 1])\n"
            "assert Path.cwd() == out.parent / 'source-checkout/board'\n"
            "assert not Path('managed_components').exists()\n"
            "assert not Path('untracked.c').exists()\n"
            "assert Path('sdkconfig.defaults').is_file()\n"
            "assert (out.parent / 'component-state/dependencies.lock').read_text() == 'pinned lock\\n'\n"
            "assert Path('revision.txt').read_text() == '$Format:%H$\\n'\n"
            "component = Path(os.environ['SUPLA_DEVICE_PATH']) / 'extras/esp-idf/supla-device'\n"
            "assert component == out.parent / 'supla-device-checkout/extras/esp-idf/supla-device'\n"
            "assert not (component / 'local.c').exists()\n"
            "assert Path(os.environ['SUPLA_TOOLS_PATH']) == out.parent / 'toolkit-checkout'\n"
            "out.mkdir()\n"
            "(out / 'fixture.bin').write_bytes(struct.pack('<B31xI12x32s', 0xE9, 0xABCD5432, "
            "Path('version.txt').read_bytes().strip()))\n"
            "for name in ('bootloader/bootloader.bin', 'partition_table/partition-table.bin', "
            "'ota_data_initial.bin', 'fixture.elf'):\n"
            "  artifact = out / name\n"
            "  artifact.parent.mkdir(parents=True, exist_ok=True)\n"
            "  artifact.write_bytes(b'fixture')\n"
            "(out / 'partition_table/partition-table.bin').write_bytes("
            "struct.pack('<HBBII16sI', 0x50AA, 0, 0x10, 0x10000, 0x100000, b'ota_0', 0) + b'\\xff' * 32)\n"
            "(out / 'flash_args').touch()\n"
            "(out / 'flasher_args.json').write_text(json.dumps({"
            "'write_flash_args': ['--flash-mode', 'dio'], 'extra_esptool_args': {'chip': 'esp32'}, "
            "'flash_files': {'0x0': 'bootloader/bootloader.bin', '0x8000': 'partition_table/partition-table.bin', "
            "'0xd000': 'ota_data_initial.bin', '0x10000': 'fixture.bin'}}))\n"
            "Path(os.environ['SDKCONFIG']).write_text("
            "'CONFIG_IDF_TARGET=\"esp32\"\\nCONFIG_BOOTLOADER_OFFSET_IN_FLASH=0x0\\n'"
            "'CONFIG_PARTITION_TABLE_OFFSET=0x8000\\nCONFIG_SUPLA_DEBUG_BUILD=n\\n'"
            "'CONFIG_LOG_MAXIMUM_LEVEL=0\\nCONFIG_SECURE_FLASH_ENC_ENABLED=y\\n')\n"
            "(out / 'project_description.json').write_text(json.dumps({\n"
            "  'build_components': ['supla-device'], 'build_component_paths': [str(component)],\n"
            "}))\n"
            "source = str(Path.cwd() / 'main.cpp')\n"
            "(out / 'compile_commands.json').write_text(json.dumps([{'directory': str(out), 'file': source, "
            "'arguments': [sys.argv[0], '-c', source, '-o', 'main.o']}]))\n"
        )
        idf.chmod(0o755)
        sbom = root / "esp-idf-sbom"
        scan_response = root / "scan-response.json"
        sbom.write_text(
            "#!/usr/bin/env python3\n"
            "from pathlib import Path\n"
            "import json, sys\n"
            f"spdx = Path({str(SPDX_FIXTURE)!r}).read_bytes()\n"
            "if sys.argv[1] == 'create': Path(sys.argv[3]).write_bytes(spdx); sys.exit(0)\n"
            "assert sys.argv[1:] == ['--no-progress', 'check', '--format', 'json', '--check-all-packages', '-']\n"
            "assert sys.stdin.buffer.read() == spdx\n"
            f"response = json.loads(Path({str(scan_response)!r}).read_text())\n"
            "print(json.dumps(response['report']))\n"
            "sys.exit(response['exit'])\n"
        )
        sbom.chmod(0o755)
        output = root / "out"
        monkeypatch.setattr("supla_tools.cli.plan_pinned_build", partial(plan_pinned_build, toolkit_root=toolkit))
        monkeypatch.chdir(project / "board")
        monkeypatch.delenv("SUPLA_DEVICE_PATH", raising=False)
        command = [
            "build", "board", "--profile", "release", "--pinned-release", "-j4",
            "--output-dir", str(output), "--idf-path", str(idf.parent.parent), "--sbom-tool", str(sbom),
        ]
        if not embedded_toolkit:
            command += ["--supla-device-dir", str(dependency)]
        dry_log = io.StringIO()
        assert main(
            [*command, "--package", "--cve-report-only", "--dry-run", "--json"],
            stdout=dry_log, stderr=io.StringIO(),
        ) == 0
        assert json.loads(dry_log.getvalue())["plan"]["supla_device_commit"] == sha
        assert not output.exists()
        stdout, stderr = io.StringIO(), io.StringIO()
        assert main(command, stdout=stdout, stderr=stderr) == 0, stdout.getvalue() + stderr.getvalue()
        assert f"Producer HEAD: {producer_sha}" in stdout.getvalue()
        assert "Using only committed HEAD files." in stdout.getvalue()
        evidence = json.loads((output / "release-evidence.json").read_text())
        assert evidence["supla_device_commit"] == sha
        assert evidence["supla_device_version"] == "0.0.1"
        assert evidence["provenance"]["supla_device"] == {"commit": sha, "dirty": False}
        assert evidence["provenance"]["toolkit"] == {
            "version": _manifest().toolkit_version, "commit": toolkit_sha, "dirty": False,
        }
        assert sorted(path.name for path in (output / "toolkit-checkout").iterdir()) == ["cmake", "sdkconfig"]
        assert subprocess.check_output(["git", "-C", str(dependency), "rev-parse", "HEAD"], text=True).strip() == current_sha
        assert version_header.read_text() == '#define SUPLA_SHORT_VERSION "0.0.3"\n'
        lock_hash = hashlib.sha256(b"pinned lock\n").hexdigest()
        assert evidence["provenance"]["producer"] == {
            "commit": producer_sha, "dirty": False, "dependencies_lock": {"sha256": lock_hash},
        }
        assert evidence["dependencies_lock_sha256"] == lock_hash
        metadata = json.loads((output / "build-plan.json").read_text())
        assert metadata["supla_device_commit"] == sha
        assert metadata["build_jobs"] == 4
        assert metadata["ota_metadata"]["validated_version"] == "0.0.1"
        assert metadata["ota_metadata"]["version_resolution"]["board_version_number"] == 3
        assert metadata["ota_metadata"]["description"] == "Committed release notes."
        assert (project / "board/dependencies.lock").read_text() == "local lock\n"

        if not embedded_toolkit:
            for label, vulnerable, scan_status, pilot, expected in (
                ("pilot", "YES", 1, True, 0),
                ("final", "NO", 0, False, 0),
                ("assessment", "MAYBE", 0, False, 2),
                ("failed-final", "NO", 2, False, 2),
                ("failed-pilot", "NO", 2, True, 2),
            ):
                record = {"pkg_name": "abc", "pkg_version": "1", "vulnerable": vulnerable}
                if vulnerable != "NO":
                    record["cve_id"] = "CVE-2026-0010"
                scan_response.write_text(json.dumps({"exit": scan_status, "report": {
                    "tool": {"version": "fixture"}, "date": "2026-01-01", "database": "fixture",
                    "records": [record], "cves_summary": {"total_cves_count": int(vulnerable == "YES")},
                }}))
                saved = root / f"saved {label}"
                package_command = [*command, "--package", "--version", label, "--ota-beta", "--json"]
                package_command[package_command.index("--output-dir") + 1] = str(saved)
                if pilot:
                    package_command.append("--cve-report-only")
                result, errors = io.StringIO(), io.StringIO()
                status = main(package_command, stdin=io.StringIO(), stdout=result, stderr=errors)
                assert status == expected, (label, result.getvalue(), errors.getvalue())
                assert (saved / "build/fixture.bin").is_file()
                assert (saved / "sbom.spdx").is_file()
                assert (saved / "release-evidence.json").is_file()
                report = saved / "cve-report.json"
                archives = list((project / "firmware").glob(f"fixture_{label}_*.zip"))
                if scan_status == 2:
                    assert "scanner status disagrees with report" in result.getvalue()
                    assert not report.exists()
                    assert not archives
                    continue
                assert report.is_file()
                metadata = json.loads(result.getvalue())
                if expected == 2:
                    assert not archives
                    assess, package = map(shlex.split, metadata["resume_commands"])
                    assert assess == ["supla-idf", "cve-assess", str(saved)]
                    assert package == [
                        "supla-idf", "package", "board", "--pinned-release", "--profile", "release",
                        "--project-dir", str(project), "--build-output-dir", str(saved),
                        "--version", label, "--ota-beta",
                    ]
                    assert json.loads(report.read_bytes())["review_required"]
                    assessment = saved / "cve-assessment.json"
                    assert not assessment.exists()
                    assessment.write_text(json.dumps({
                        "report_sha256": hashlib.sha256(report.read_bytes()).hexdigest(),
                        "reviewer": "Fixture",
                        "decisions": [{
                            "package": "abc", "version": "1", "cve": record["cve_id"],
                            "status": "not_affected", "reason": "Fixture assessment",
                        }],
                    }))
                    resumed = io.StringIO()
                    assert main([*package[1:], "--json"], stdout=resumed, stderr=errors) == 0, errors.getvalue()
                    final_archives = json.loads(resumed.getvalue())["archives"]
                    assert len(final_archives) == 2
                    assert all(verify_package(path, pinned_release=True).ok for path in final_archives)
                    continue
                assert len(archives) == 2
                for archive in archives:
                    assert verify_package(archive, pinned_release=not pilot).ok
                    with zipfile.ZipFile(archive) as payload:
                        assert payload.read(device_data_member) == committed_device_data
                        assert payload.read(data_act_member) == committed_data_act
                        assert payload.read("cve-report.json") == report.read_bytes()
                        assert payload.read("sbom.spdx") == (saved / "sbom.spdx").read_bytes()
                        assert "release-evidence.json" in payload.namelist()
                        assert bool(json.loads(payload.read("package-info.json")).get("cve_report_only")) == pilot

        options = dict(project_dir=project, profile="release", supla_device_dir=dependency,
                       idf_path=idf.parent.parent, toolkit_root=toolkit)

        device_data_archive.write_bytes(committed_device_data)
        data_act_report.write_bytes(committed_data_act)
        source_file.write_text('void app_main() { SuplaDevice.setSwVersion("0.0.1-poc1"); }\n')
        data["products"]["board"]["supla_device_commit"] = sha
        manifest_path.write_text(json.dumps(data))
        (manifest_path.parent / "untracked.json").unlink()
        subprocess.run(
            ["git", "-C", str(project), "restore", "board/sdkconfig.defaults", "board/dependencies.lock",
             "board/version.txt"],
            check=True,
        )
        (project / "board/untracked.c").unlink()
        commit(project)
        rejected = plan_pinned_build("board", root / "rejected", **options)
        with pytest.raises(BuildError, match="does not set a normal, literal OTA version"):
            run_build(rejected, sbom_tool=str(sbom))
        assert not (rejected.output_dir / "release-evidence.json").exists()

        board_version = project / "board/version.txt"
        board_version.write_text("fixture_sw_v4\n")
        commit(project)
        with pytest.raises(BuildError, match="expected Data Act firmware version 0.0.1 v4, found '0.0.1 v3'"):
            plan_pinned_build("board", root / "stale-data-act", **options)
        board_version.write_text("fixture_sw_v3\n")

        review_contents = board_review.read_text()
        board_review.unlink()
        commit(project)
        with pytest.raises(BuildError, match="missing Data Act review for 0.0.1 v3"):
            plan_pinned_build("board", root / "missing-data-act", **options)
        board_review.write_text(review_contents)

        source_file.write_text(registration.replace('setName("ABC " "Switch")', 'setName("Other")'))
        commit(project)
        rejected = plan_pinned_build("board", root / "incorrect-ota-name", **options)
        with pytest.raises(BuildError, match="OTA identity mismatch for product_name"):
            run_build(rejected, sbom_tool=str(sbom))
        assert not (rejected.output_dir / "release-evidence.json").exists()

        ota = data["products"]["board"].pop("ota")
        manifest_path.write_text(json.dumps(data))
        commit(project)
        with pytest.raises(BuildError, match="set ota in the producer HEAD manifest"):
            plan_pinned_build("board", root / "missing-ota", **options)
        data["products"]["board"]["ota"] = ota

        data["products"]["board"]["supla_device_commit"] = "a" * 40
        manifest_path.write_text(json.dumps(data))
        commit(project)
        with pytest.raises(BuildError, match=f"commit {'a' * 40} is unavailable"):
            plan_pinned_build("board", root / "unavailable-sdk", **options)

        del data["products"]["board"]["supla_device_commit"]
        manifest_path.write_text(json.dumps(data))
        commit(project)
        with pytest.raises(BuildError, match="set supla_device_commit in the producer HEAD manifest"):
            plan_pinned_build("board", root / "missing-pin", **options)

        subprocess.run(["git", "-C", str(project), "rm", str(manifest_path)], check=True, capture_output=True)
        no_manifest_sha = commit(project)
        manifest_path.parent.mkdir(parents=True, exist_ok=True)
        manifest_path.write_text(json.dumps(data))
        errors = io.StringIO()
        command[command.index("--output-dir") + 1] = str(root / "missing-manifest")
        assert main(command, stdout=io.StringIO(), stderr=errors) == 2
        assert f"producer HEAD {no_manifest_sha}: no manifests found" in errors.getvalue()

        (toolkit / "local-change.txt").touch()
        with pytest.raises(BuildError, match="requires a clean toolkit checkout"):
            plan_pinned_build("board", root / "dirty-toolkit", **options)
