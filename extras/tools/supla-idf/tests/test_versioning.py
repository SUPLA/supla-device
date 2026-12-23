import io
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from supla_tools.cli import main
from supla_tools.manifest import Manifest
from supla_tools.versioning import VersionError, resolve_package_version


def _manifest_data() -> dict[str, object]:
    return {
        "format_version": 1,
        "repository": "fixture",
        "toolkit": {"version": "0.1.0-dev"},
        "supla_device": {"ref": "local"},
        "idf": {"version": "6.0.2"},
        "defaults": {
            "profiles": ["debug", "release"],
            "flash_encryption": False,
            "sdkconfig": {"defaults": ["sdkconfig.defaults"], "production": []},
            "partitions": "partitions.csv",
            "version_file": "version.txt",
            "extra_artifacts": [],
        },
        "products": {
            "board": {
                "directory": "board",
                "binary": "fixture",
                "target": "esp32",
            },
        },
    }


def _manifest() -> Manifest:
    return Manifest.from_dict(_manifest_data())


def _inputs(root: Path, board_value: str = "board_sw_v07") -> tuple[Path, Path]:
    project = root / "project"
    board = project / "board"
    board.mkdir(parents=True)
    (board / "version.txt").write_text(board_value + "\n", encoding="utf-8")
    supla = root / "supla-device" / "src" / "supla"
    supla.mkdir(parents=True)
    (supla / "version.h").write_text(
        '#define SUPLA_SHORT_VERSION "26.09.01"\n', encoding="utf-8"
    )
    return project, supla.parents[1]


class VersioningTests(unittest.TestCase):
    def test_resolves_shared_version_and_keeps_raw_value(self):
        with tempfile.TemporaryDirectory() as temporary:
            project, supla = _inputs(Path(temporary), "abc_board_sw_v07")
            resolution = resolve_package_version(
                _manifest(), "board", project, supla_device_dir=supla
            )

        self.assertEqual(resolution.package_version, "26.09.01_v7")
        self.assertEqual(resolution.board_version_raw, "abc_board_sw_v07")
        self.assertEqual(resolution.board_version_prefix, "abc_board_sw")
        self.assertEqual(resolution.board_version_number, 7)

    def test_resolves_legacy_sw_without_v_separator(self):
        with tempfile.TemporaryDirectory() as temporary:
            project, supla = _inputs(Path(temporary), "abc_board_sw_07")
            resolution = resolve_package_version(
                _manifest(), "board", project, supla_device_dir=supla
            )

        self.assertEqual(resolution.package_version, "26.09.01_v7")
        self.assertEqual(resolution.board_version_prefix, "abc_board_sw")
        self.assertEqual(resolution.board_version_number, 7)

    def test_supla_device_requires_explicit_location_even_with_a_neighbor_checkout(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project = root / "producer"
            board = project / "board"
            board.mkdir(parents=True)
            (board / "version.txt").write_text("board_v1\n", encoding="utf-8")
            supla = root / "supla-device" / "src" / "supla"
            supla.mkdir(parents=True)
            (supla / "version.h").write_text(
                '#define SUPLA_SHORT_VERSION "26.10"\n', encoding="utf-8"
            )
            with patch("supla_tools.versioning.bundled_supla_device", return_value=None):
                with self.assertRaisesRegex(VersionError, "SUPLA_DEVICE_PATH is required"):
                    resolve_package_version(_manifest(), "board", project, environment={})
            resolution = resolve_package_version(
                _manifest(), "board", project, environment={"SUPLA_DEVICE_PATH": str(root / "supla-device")}
            )

        self.assertEqual(resolution.package_version, "26.10_v1")

    def test_rejects_malformed_board_version(self):
        with tempfile.TemporaryDirectory() as temporary:
            project, supla = _inputs(Path(temporary))
            for value in ("abc_board_sw_release", "BOARD_NEW_02", "board_v 02",
                          "dev _v1", "dev\t_sw_1", "dev\u00a0_v1",
                          "board_v1\n2", "board\0_v1", "x" * 29 + "_v1"):
                with self.subTest(value=value), self.assertRaisesRegex(VersionError, "invalid board version"):
                    (project / "board/version.txt").write_text(value)
                    resolve_package_version(_manifest(), "board", project, supla_device_dir=supla)

    def test_cli_resolve_json_is_read_only(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, supla = _inputs(root, "board_sw_v03")
            before = (project / "board" / "version.txt").read_bytes()
            manifest_path = root / "manifest.json"
            manifest_path.write_text(
                json.dumps(_manifest_data()), encoding="utf-8"
            )
            output = io.StringIO()
            status = main(
                [
                    "version",
                    "resolve",
                    "board",
                    "--manifest",
                    str(manifest_path),
                    "--project-dir",
                    str(project),
                    "--supla-device-dir",
                    str(supla),
                    "--json",
                ],
                stdout=output,
                stderr=io.StringIO(),
            )

        value = json.loads(output.getvalue())
        self.assertEqual(status, 0)
        self.assertEqual(value["package_version"], "26.09.01_v3")
        self.assertEqual(before, b"board_sw_v03\n")


if __name__ == "__main__":
    unittest.main()
