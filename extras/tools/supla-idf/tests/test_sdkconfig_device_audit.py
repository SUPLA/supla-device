import io
import json
import tempfile
import unittest
from pathlib import Path

from supla_tools.cli import main
from supla_tools.sdkconfig_device_audit import audit_devices


ROOT = Path(__file__).resolve().parents[1]


def _write_fixture(root: Path, *, target_assignment: str = 'CONFIG_IDF_TARGET="esp32c3"') -> None:
    toolkit_config = root / "sdkconfig"
    (toolkit_config / "targets").mkdir(parents=True)
    (toolkit_config / "profiles").mkdir(parents=True)
    (toolkit_config / "features").mkdir(parents=True)
    (toolkit_config / "features/tls.defaults").touch()
    (toolkit_config / "features/tls-hardware-mpi.defaults").touch()
    (toolkit_config / "features/event-loop.defaults").touch()
    (toolkit_config / "features/wifi-rx.defaults").write_text(
        "CONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM=6\nCONFIG_ESP_WIFI_RX_BA_WIN=6\n", encoding="utf-8"
    )
    (toolkit_config / "common.defaults").write_text(
        "CONFIG_IDF_CMAKE=y\nCONFIG_SUPLA_DEBUG_BUILD=y\n", encoding="utf-8"
    )
    (toolkit_config / "common.prod.defaults").write_text(
        "CONFIG_SUPLA_DEBUG_BUILD=n\n", encoding="utf-8"
    )
    (toolkit_config / "profiles" / "debug.defaults").write_text("", encoding="utf-8")
    (toolkit_config / "targets" / "esp32c3.defaults").write_text(
        'CONFIG_IDF_TARGET_ARCH_RISCV=y\n'
        'CONFIG_IDF_TARGET_ARCH="riscv"\n'
        f"{target_assignment}\n"
        "CONFIG_IDF_TARGET_ESP32C3=y\n",
        encoding="utf-8",
    )

    project = root / "demo-device" / "board"
    project.mkdir(parents=True)
    (project / "CMakeLists.txt").write_text("", encoding="utf-8")
    (project / "sdkconfig.defaults").write_text(
        "CONFIG_IDF_CMAKE=y\n"
        "CONFIG_IDF_TARGET_ARCH_XTENSA=y\n"
        "CONFIG_MBEDTLS_BIGNUM_C=y\n",
        encoding="utf-8",
    )
    (project / "sdkconfig.prod").write_text("CONFIG_FIXTURE=y\n", encoding="utf-8")
    (project / "partitions.csv").write_text("# Name, Type, SubType, Offset, Size\n", encoding="utf-8")

    catalog = root / "catalog" / "vendors"
    catalog.mkdir(parents=True)
    (catalog / "demo.json").write_text(
        json.dumps(
            {
                "format_version": 1,
                "repository": "demo-device",
                "toolkit": {"version": "0.1.0-dev"},
                "supla_device": {"ref": "local"},
                "idf": {"version": "6.0.2"},
                "defaults": {
                    "profiles": ["debug"],
                    "flash_encryption": False,
                    "sdkconfig": {
                        "defaults": ["sdkconfig.defaults"],
                        "production": ["sdkconfig.prod"],
                    },
                    "partitions": "partitions.csv",
                    "version_file": None,
                    "extra_artifacts": [],
                },
                "products": {
                    "board": {
                        "directory": "board",
                        "binary": "demo",
                        "target": "esp32c3",
                    }
                },
            }
        ),
        encoding="utf-8",
    )


class SdkconfigDeviceAuditTests(unittest.TestCase):
    def test_known_legacy_board_values_are_reported_as_external_normalization(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            _write_fixture(root)
            report = audit_devices(
                manifest_dir=root / "catalog" / "vendors",
                project_dir=root / "demo-device",
                toolkit_dir=root,
            )

        self.assertTrue(report.ok)
        codes = {finding.code for finding in report.findings}
        self.assertIn("device.architecture_normalized", codes)
        self.assertIn("device.common_symbol_normalized", codes)
        self.assertIn("device.obsolete_symbol_normalized", codes)

    def test_manifest_target_conflict_is_normalized_in_the_external_layer(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            _write_fixture(root)
            (root / "demo-device" / "board" / "sdkconfig.defaults").write_text(
                'CONFIG_IDF_TARGET="esp32"\n', encoding="utf-8"
            )
            report = audit_devices(
                manifest_dir=root / "catalog" / "vendors",
                project_dir=root / "demo-device",
                toolkit_dir=root,
            )

        self.assertTrue(report.ok)
        self.assertTrue(
            any(item.code == "device.target_metadata_normalized" for item in report.findings)
        )


if __name__ == "__main__":
    unittest.main()
