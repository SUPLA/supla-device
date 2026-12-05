import tempfile
import unittest
from pathlib import Path

from supla_tools.manifest import Manifest
from supla_tools.sdkconfig import lint_plan, resolve_plan
from supla_tools.sdkconfig_normalize import normalize_plan, write_generated_layers


ROOT = Path(__file__).resolve().parents[1]


def _manifest() -> Manifest:
    return Manifest.from_dict(
        {
            "format_version": 1,
            "repository": "fixture",
            "toolkit": {"version": "0.1.0-dev"},
            "supla_device": {"ref": "local"},
            "idf": {"version": "6.0.2"},
            "defaults": {
                "profiles": ["debug", "release"],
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
                    "binary": "fixture",
                    "target": "esp32c3",
                }
            },
        }
    )


class SdkconfigNormalizeTests(unittest.TestCase):
    def test_removes_obvious_legacy_assignments_and_keeps_last_duplicate(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            toolkit = root / "sdkconfig"
            (toolkit / "targets").mkdir(parents=True)
            (toolkit / "profiles").mkdir(parents=True)
            (toolkit / "features").mkdir(parents=True)
            (toolkit / "features/tls.defaults").touch()
            (toolkit / "features/tls-hardware-mpi.defaults").touch()
            (toolkit / "features/event-loop.defaults").touch()
            (toolkit / "features/wifi-rx.defaults").write_text(
                "CONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM=6\nCONFIG_ESP_WIFI_RX_BA_WIN=6\n", encoding="utf-8"
            )
            (toolkit / "common.defaults").write_text("CONFIG_IDF_CMAKE=y\n", encoding="utf-8")
            (toolkit / "common.prod.defaults").write_text(
                "CONFIG_SUPLA_DEBUG_BUILD=n\n", encoding="utf-8"
            )
            (toolkit / "profiles" / "debug.defaults").write_text(
                "CONFIG_SUPLA_DEBUG_BUILD=y\n", encoding="utf-8"
            )
            (toolkit / "targets" / "esp32c3.defaults").write_text(
                'CONFIG_IDF_TARGET_ARCH_RISCV=y\n'
                'CONFIG_IDF_TARGET_ARCH="riscv"\n'
                'CONFIG_IDF_TARGET="esp32c3"\n'
                'CONFIG_IDF_TARGET_ESP32C3=y\n',
                encoding="utf-8",
            )
            board = root / "project" / "board"
            board.mkdir(parents=True)
            (board / "sdkconfig.defaults").write_text(
                'CONFIG_IDF_TARGET="esp32"\n'
                "CONFIG_IDF_TARGET_ARCH_XTENSA=y\n"
                "CONFIG_MBEDTLS_BIGNUM_C=y\n"
                "CONFIG_FIXTURE=first\n"
                "CONFIG_FIXTURE=last\n",
                encoding="utf-8",
            )
            (board / "sdkconfig.prod").write_text(
                "CONFIG_IDF_CMAKE=y\nCONFIG_FIXTURE=production\nCONFIG_FIXTURE=production-final\n",
                encoding="utf-8",
            )
            plan = resolve_plan(
                _manifest(),
                "board",
                root / "project",
                profile="release",
                toolkit_dir=toolkit,
            )
            normalized = normalize_plan(plan)

        self.assertFalse(lint_plan(plan).ok)
        self.assertTrue(lint_plan(normalized.plan).ok)
        values = normalized.plan.resolved
        self.assertEqual(values["CONFIG_IDF_TARGET"], '"esp32c3"')
        self.assertEqual(values["CONFIG_FIXTURE"], "production-final")
        self.assertGreaterEqual(len(normalized.changes), 6)
        self.assertTrue(any("BIGNUM" in item.reason for item in normalized.changes))
        self.assertTrue(any("duplicate assignment" in item.reason for item in normalized.changes))

    def test_generated_layers_are_external_and_reproducible(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project = root / "project" / "board"
            project.mkdir(parents=True)
            (project / "sdkconfig.defaults").write_text(
                'CONFIG_IDF_TARGET="esp32"\nCONFIG_FIXTURE=y\n', encoding="utf-8"
            )
            (project / "sdkconfig.prod").write_text("CONFIG_FIXTURE=n\n", encoding="utf-8")
            toolkit = ROOT / "sdkconfig"
            plan = resolve_plan(
                _manifest(),
                "board",
                root / "project",
                profile="release",
                toolkit_dir=toolkit,
            )
            output = root / "output" / "sdkconfig-normalized"
            normalized = normalize_plan(plan, output)
            write_generated_layers(normalized.generated_layers)
            first = [layer.path.read_text(encoding="utf-8") for layer in normalized.generated_layers]
            write_generated_layers(normalized.generated_layers)
            second = [layer.path.read_text(encoding="utf-8") for layer in normalized.generated_layers]
            generated_files_exist = all(path.is_file() for path in output.iterdir())

        self.assertEqual(first, second)
        self.assertTrue(generated_files_exist)
        self.assertIn("CONFIG_FIXTURE=y", first[0])
        self.assertNotIn('CONFIG_IDF_TARGET="esp32"', first[0])


if __name__ == "__main__":
    unittest.main()
