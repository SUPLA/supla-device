"""Exercise manifest discovery from outside the toolkit checkout."""

import json
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import zipfile

import pytest

from fakes import track_project
from supla_tools.manifest import ManifestError
from supla_tools.project import product_from_directory, project_inputs, select_manifest
from test_package import _inputs


ROOT = Path(__file__).resolve().parents[1]
EXAMPLE = ROOT / "examples/abc-supla-device"
TOOL = ROOT / "bin/supla-idf"


def test_product_discovery_ignores_empty_git_directory_but_stops_at_git_root(tmp_path):
    project = tmp_path / "producer"
    shutil.copytree(EXAMPLE, project)
    board = project / "abc_board"
    (board / ".git").mkdir()

    assert product_from_directory(board) == (project, project / "catalog/vendors/abc.json", "abc_board")

    subprocess.run(["git", "init", "--quiet", str(board)], check=True)
    with pytest.raises(ManifestError, match="no product matches this directory"):
        product_from_directory(board)


def test_discovery_and_build_planning_from_an_external_project():
    with tempfile.TemporaryDirectory() as temporary:
        root = Path(temporary)
        project = root / "custom checkout"
        shutil.copytree(EXAMPLE, project)
        dependency = root / "dependency"
        dependency.mkdir()
        nested = project / "abc_board/main"
        (root / "neighbor-supla-device/catalog/vendors").mkdir(parents=True)
        (root / "neighbor-supla-device/catalog/vendors/broken.json").write_text("broken")
        result = subprocess.run([
            str(TOOL), "build", "abc_board", "--profile", "release", "--dry-run", "--json",
            "--supla-device-dir", str(dependency), "--output-dir", str(root / "out"),
        ], cwd=nested, capture_output=True, text=True)
        assert result.returncode == 0, result.stdout + result.stderr
        assert json.loads(result.stdout)["plan"]["project_dir"] == str(project)
        assert not (root / "out").exists()
        audit = subprocess.run([str(TOOL), "sdkconfig", "audit-devices", "--require-manifests", "--json"],
                               cwd=nested, capture_output=True, text=True)
        assert audit.returncode == 0, audit.stdout + audit.stderr
        assert json.loads(audit.stdout)["summary"]["products"] == 4


def test_external_project_build_package_and_verify_with_stub_idf():
    with tempfile.TemporaryDirectory() as temporary:
        root = Path(temporary)
        project = root / "abc checkout"
        shutil.copytree(EXAMPLE, project)
        _, fixture = _inputs(root)
        fixture = fixture / "build"
        (fixture / "fixture.bin").rename(fixture / "abc_board.bin")
        (fixture / "fixture.elf").rename(fixture / "abc_board.elf")
        flasher = fixture / "flasher_args.json"
        (fixture / "project_description.json").write_text("{}")
        flasher.write_text(flasher.read_text().replace("fixture.bin", "abc_board.bin"))
        config = fixture / "sdkconfig"
        config.write_text(config.read_text().replace("CONFIG_SECURE_FLASH_ENC_ENABLED=y\n", ""))
        idf = root / "idf/tools/idf.py"
        idf.parent.mkdir(parents=True)
        idf.write_text(
            "#!/usr/bin/env python3\n"
            "from pathlib import Path\n"
            "import json, os, shutil, struct, sys\n"
            "if '--version' in sys.argv: print('ESP-IDF v6.0.2'); sys.exit(0)\n"
            "if '-E' in sys.argv:\n"
            "    print(Path(sys.argv[1]).read_text()); sys.exit(0)\n"
            "out = Path(sys.argv[sys.argv.index('-B') + 1])\n"
            "shutil.copytree(os.environ['ABC_BUILD_FIXTURE'], out)\n"
            "(out / 'abc_board.bin').write_bytes(struct.pack('<B31xI12x32s', 0xE9, 0xABCD5432, "
            "Path('version.txt').read_bytes().strip()))\n"
            "source = str(Path.cwd() / 'main/main.c')\n"
            "(out / 'compile_commands.json').write_text(json.dumps([{'directory': str(out), 'file': source, "
            "'arguments': [sys.argv[0], '-c', source, '-o', 'main.o']}]))\n"
        )
        idf.chmod(0o755)
        dependency = root / "supla"
        version_file = dependency / "src/supla/version.h"
        version_file.parent.mkdir(parents=True)
        version_file.write_text('#define SUPLA_SHORT_VERSION "26.11"\n')
        board = project / "abc_board"
        source = board / "main/main.c"
        source.write_text('void app_main(void) { SuplaDevice.setSwVersion("26.11" ""); }\n')
        (board / "version.txt").write_text("abc_board_sw_v4\n")
        (board / "CHANGELOG.md").write_text("## 26.11 v4\n\n- Original changelog.\n")
        track_project(project)
        env = dict(os.environ, ABC_BUILD_FIXTURE=str(fixture), TMPDIR=str(root))
        scanner = root / "esp-idf-sbom"
        scanner.write_text(
            "#!/usr/bin/env python3\n"
            "from pathlib import Path\n"
            "import json, os, sys\n"
            "if sys.argv[1] == 'create':\n"
            f"    Path(sys.argv[3]).write_bytes({(ROOT / 'tests/fixtures/abc.spdx').read_bytes()!r})\n"
            "    sys.exit(0)\n"
            "assert sys.argv[2] == 'check' and sys.stdin.buffer.read()\n"
            "if os.environ.get('FIXTURE_SCAN_FAIL'): sys.exit(2)\n"
            "records = [dict(pkg_name='abc', pkg_version='1', cve_id=f'CVE-2026-{index:04}', "
            "vulnerable=status, cvss_base_severity=severity)\n"
            "    for index, (status, severity) in enumerate("
            "[('YES', 'HIGH'), ('YES', 'LOW'), ('YES', ''), ('MAYBE', 'CRITICAL')], 1)]\n"
            "print(json.dumps(dict(tool=dict(version='fixture'), date='today', database='fixture', "
            "records=records, cves_summary=dict(total_cves_count=3))))\n"
            "sys.exit(1)\n"
        )
        scanner.chmod(0o755)
        env["PATH"] = os.pathsep.join((str(root), env["PATH"]))

        def run(*args: str) -> dict:
            result = subprocess.run([str(TOOL), *args, "--json"], cwd=project / "abc_board",
                                    env=env, capture_output=True, text=True)
            assert result.returncode == 0, result.stdout + result.stderr
            return json.loads(result.stdout)

        build_args = ("build", "abc_board", "--profile", "release", "--supla-device-dir", str(dependency),
                      "--idf-path", str(idf.parent.parent), "--package", "--version", "test.1", "--build-jobs", "2")
        targets = project / "targets.json"
        (project / ".gitignore").write_text("targets.json\n")
        (board / "targets-link.json").symlink_to("../targets.json")
        targets.write_text("[]", encoding="utf-8")
        build_args += ("--ota-beta", "--ota-targets", str(targets))
        invalid = subprocess.run([str(TOOL), *build_args], cwd=project / "abc_board",
                                 env=env, capture_output=True, text=True)
        assert invalid.returncode == 2
        assert "non-empty JSON array" in invalid.stderr
        assert not list(root.glob("supla-idf-*"))
        targets.write_text('[{"email": "qa@example.com"}]', encoding="utf-8")
        firmware = project / "firmware"
        firmware.mkdir()
        previous = firmware / "previous-release.zip"
        previous.write_bytes(b"original")
        build = run(*build_args)
        output = Path(build["plan"]["output_dir"])
        assert output.parent == root
        assert not (output / "source-checkout/firmware").exists()
        assert not (output / "source-checkout/targets.json").exists()
        assert not (output / "source-checkout/abc_board/targets-link.json").exists()
        assert not (output / "source-checkout/abc_board/targets-link.json").is_symlink()
        archives = [Path(path) for path in build["package"]["archives"]]
        assert len(archives) == 2
        assert any(
            "3 matches (CRITICAL 0, HIGH 1, MEDIUM 0, LOW 1, NONE 0, UNKNOWN 1); potential matches 1" in warning
            for warning in build["package"]["plan"]["warnings"]
        )
        for archive in archives:
            assert archive.parent == project / "firmware"
            assert run("verify-package", str(archive))["ok"]
            with zipfile.ZipFile(archive) as package:
                report = json.loads(package.read("cve-report.json"))
                assert report["sbom_sha256"] == hashlib.sha256(package.read("sbom.spdx")).hexdigest()
                updates = json.loads(package.read("updates.json"))
                assert updates["version"] == "26.11"
                assert updates["description"] == "- Original changelog."
                assert updates["isBeta"] is True
                assert updates["isSecurityUpdate"] is False
                assert updates["targets"] == [
                    {"userEmailHash": "70a842432bd857c020c4ee849fe8921160e218e274ce0225b96d1ea9c939deee"},
                ]
        archives[0].unlink()
        result = subprocess.run([str(TOOL), *build_args], cwd=project / "abc_board",
                                env=env, capture_output=True, text=True)
        assert result.returncode == 2
        assert f"refusing to overwrite existing package: {archives[1]}" in result.stderr
        assert list(root.glob("supla-idf-*")) == [output]
        assert not archives[0].exists()
        assert previous.read_bytes() == b"original"

        (board / "CHANGELOG.md").write_text("## 26.12 v5\n\n- Current changelog.\n")
        (board / "version.txt").write_text("abc_board_sw_v5\n")
        version_file.write_text('#define SUPLA_SHORT_VERSION "26.12"\n')
        repack = run("package", "abc_board", "--build-output-dir", str(output),
                     "--output-dir", str(root / "repack"))
        with zipfile.ZipFile(repack["archives"][0]) as package:
            assert "cve-report.json" in package.namelist()
            updates = json.loads(package.read("updates.json"))
            assert updates["packageVersion"] == "26.11_v4"
            assert updates["version"] == "26.11"
            assert updates["description"] == "- Original changelog."

        source.write_text('void app_main(void) { SuplaDevice.setSwVersion("26.12-poc1"); }\n')
        env["FIXTURE_SCAN_FAIL"] = "1"
        invalid_version = run("build", "abc_board", "--profile", "release",
                              "--supla-device-dir", str(dependency), "--idf-path", str(idf.parent.parent),
                              "--package", "--version", "test.2")
        assert any("normal, literal OTA version" in warning for warning in invalid_version["warnings"])
        with zipfile.ZipFile(invalid_version["package"]["archives"][0]) as package:
            assert json.loads(package.read("updates.json"))["version"] is None
            assert "sbom.spdx" in package.namelist()
            assert "cve-report.json" not in package.namelist()
        assert any("no CVE report" in warning for warning in invalid_version["package"]["plan"]["warnings"])


def test_manifest_selection_by_product_with_an_external_catalog():
    with tempfile.TemporaryDirectory() as temporary:
        root = Path(temporary)
        catalog = root / "external catalog"
        project = root / "checkout"
        catalog.mkdir()
        project.mkdir()
        contents = json.loads((EXAMPLE / "catalog/vendors/abc.json").read_text())
        for name in ("abc_board", "abc_sensor"):
            manifest = dict(contents, products={name: contents["products"][name]})
            (catalog / f"{name}.json").write_text(json.dumps(manifest))
        selected_project, candidates = project_inputs(
            project_dir=Path("checkout"), manifest_dir=Path("external catalog"), cwd=root,
        )
        assert selected_project == project
        assert select_manifest(candidates, "abc_board") == catalog / "abc_board.json"
        with pytest.raises(ManifestError, match="multiple matching manifests"):
            select_manifest(candidates)
        with pytest.raises(ManifestError, match="unknown product"):
            select_manifest(candidates, "missing")
        shutil.copyfile(catalog / "abc_board.json", catalog / "duplicate.json")
        with pytest.raises(ManifestError, match="multiple matching manifests"):
            select_manifest(project_inputs(project_dir=project, manifest_dir=catalog)[1], "abc_board")
        with pytest.raises(ManifestError, match="mutually exclusive"):
            project_inputs(project_dir=project, manifest_dir=catalog, manifest=catalog / "abc_board.json")
