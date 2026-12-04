import io
import json
import tempfile
import unittest
from pathlib import Path

from supla_tools.cli import main
from supla_tools.sdkconfig_audit import audit_target_layers


ROOT = Path(__file__).resolve().parents[1]


_TARGET_LAYERS = {
    "esp32": (
        'CONFIG_IDF_TARGET_ARCH_XTENSA=y\n'
        'CONFIG_IDF_TARGET_ARCH="xtensa"\n'
        'CONFIG_IDF_TARGET="esp32"\n'
        'CONFIG_IDF_TARGET_ESP32=y\n'
    ),
    "esp32c2": (
        'CONFIG_IDF_TARGET_ARCH_RISCV=y\n'
        'CONFIG_IDF_TARGET_ARCH="riscv"\n'
        'CONFIG_IDF_TARGET="esp32c2"\n'
        'CONFIG_IDF_TARGET_ESP32C2=y\n'
        'CONFIG_XTAL_FREQ_26=y\n'
        'CONFIG_XTAL_FREQ=26\n'
    ),
    "esp32c3": (
        'CONFIG_IDF_TARGET_ARCH_RISCV=y\n'
        'CONFIG_IDF_TARGET_ARCH="riscv"\n'
        'CONFIG_IDF_TARGET="esp32c3"\n'
        'CONFIG_IDF_TARGET_ESP32C3=y\n'
    ),
    "esp32c6": (
        'CONFIG_IDF_TARGET_ARCH_RISCV=y\n'
        'CONFIG_IDF_TARGET_ARCH="riscv"\n'
        'CONFIG_IDF_TARGET="esp32c6"\n'
        'CONFIG_IDF_TARGET_ESP32C6=y\n'
        'CONFIG_I2C_ISR_IRAM_SAFE=y\n'
    ),
}


def _write_layers(root: Path, *, c2_override: str = "") -> None:
    common = root / "sdkconfig" / "common.defaults"
    common.parent.mkdir(parents=True, exist_ok=True)
    common.write_text("CONFIG_IDF_CMAKE=y\n", encoding="utf-8")
    targets = common.parent / "targets"
    targets.mkdir(parents=True, exist_ok=True)
    for target, content in _TARGET_LAYERS.items():
        if target == "esp32c2":
            content += c2_override
        (targets / f"{target}.defaults").write_text(content, encoding="utf-8")


class SdkconfigAuditTests(unittest.TestCase):
    def test_repository_target_layers_pass_audit(self):
        report = audit_target_layers(ROOT)

        self.assertTrue(report.ok)
        self.assertEqual(report.summary, {"targets": 4, "files": 4, "errors": 0, "warnings": 0})
        self.assertEqual(report.findings, ())

    def test_audit_detects_aliases_and_wrong_layer_ownership(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            _write_layers(
                root,
                c2_override=(
                    "CONFIG_IDF_CMAKE=y\n"
                    "CONFIG_IDF_FIRMWARE_CHIP_ID=0x000C\n"
                    "CONFIG_ESP32_XTAL_FREQ_26=y\n"
                    "CONFIG_ESP32_XTAL_FREQ=26\n"
                ),
            )
            report = audit_target_layers(root)

        self.assertFalse(report.ok)
        codes = {finding.code for finding in report.findings}
        self.assertIn("target.duplicate_common", codes)
        self.assertIn("target.derived_symbol", codes)
        self.assertIn("target.legacy_xtal_alias", codes)

    def test_optional_target_production_layer_is_also_audited(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            _write_layers(root)
            production = root / "sdkconfig" / "targets" / "esp32c6.prod.defaults"
            production.write_text("CONFIG_IDF_FIRMWARE_CHIP_ID=0x000D\n", encoding="utf-8")
            report = audit_target_layers(root)

        self.assertFalse(report.ok)
        finding = next(item for item in report.findings if item.path.endswith("esp32c6.prod.defaults"))
        self.assertEqual(finding.code, "target.ownership")

    def test_cli_json_is_independent_of_a_producer_manifest(self):
        output = io.StringIO()

        status = main(["sdkconfig", "audit", "--json"], stdout=output, stderr=io.StringIO())

        value = json.loads(output.getvalue())
        self.assertEqual(status, 0)
        self.assertTrue(value["ok"])
        self.assertEqual(value["targets"], ["esp32", "esp32c2", "esp32c3", "esp32c6"])


if __name__ == "__main__":
    unittest.main()
