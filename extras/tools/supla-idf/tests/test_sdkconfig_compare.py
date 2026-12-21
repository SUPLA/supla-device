import io
import json
from pathlib import Path
import tempfile
import unittest

from supla_tools.cli import main
from supla_tools.sdkconfig_compare import SdkconfigCompareError, compare_sdkconfigs



class SdkconfigCompareTests(unittest.TestCase):
    def _pair(self, root: Path) -> tuple[Path, Path]:
        left = root / "legacy.sdkconfig"
        right = root / "shared.sdkconfig"
        left.write_text(
            'CONFIG_IDF_TARGET="esp32"\n'
            "CONFIG_COMMON=y\n"
            "# CONFIG_LEGACY_ONLY is not set\n"
            "CONFIG_CHANGED=old\n",
            encoding="utf-8",
        )
        right.write_text(
            'CONFIG_IDF_TARGET="esp32c2"\n'
            "CONFIG_COMMON=y\n"
            "CONFIG_SHARED_ONLY=new\n"
            "CONFIG_CHANGED=new\n",
            encoding="utf-8",
        )
        return left, right

    def test_compare_reports_symbol_values_and_missing_symbols(self):
        with tempfile.TemporaryDirectory() as temporary:
            left, right = self._pair(Path(temporary))
            report = compare_sdkconfigs(left, right)

        self.assertFalse(report.ok)
        self.assertEqual(report.identical, ("CONFIG_COMMON",))
        self.assertEqual(
            [(item.symbol, item.status) for item in report.differences],
            [
                ("CONFIG_CHANGED", "different"),
                ("CONFIG_IDF_TARGET", "different"),
                ("CONFIG_LEGACY_ONLY", "missing_right"),
                ("CONFIG_SHARED_ONLY", "missing_left"),
            ],
        )

    def test_ignore_glob_makes_expected_differences_acceptable(self):
        with tempfile.TemporaryDirectory() as temporary:
            left, right = self._pair(Path(temporary))
            report = compare_sdkconfigs(
                left, right, ignore=("CONFIG_IDF_TARGET", "*_ONLY", "CONFIG_CHANGED")
            )

        self.assertTrue(report.ok)
        self.assertEqual(len(report.differences), 0)
        self.assertEqual(
            {item.symbol for item in report.ignored},
            {
                "CONFIG_CHANGED",
                "CONFIG_IDF_TARGET",
                "CONFIG_LEGACY_ONLY",
                "CONFIG_SHARED_ONLY",
            },
        )

    def test_identical_duplicate_assignments_compare_as_one_symbol(self):
        with tempfile.TemporaryDirectory() as temporary:
            left = Path(temporary) / "legacy.sdkconfig"
            right = Path(temporary) / "shared.sdkconfig"
            left.write_text(
                "CONFIG_RX_BUFFERS=6\nCONFIG_RX_BUFFERS=6\n"
                "# CONFIG_DISABLED is not set\nCONFIG_DISABLED=n\n",
                encoding="utf-8",
            )
            right.write_text(
                "CONFIG_RX_BUFFERS=6\n# CONFIG_DISABLED is not set\n",
                encoding="utf-8",
            )
            report = compare_sdkconfigs(left, right)

        self.assertTrue(report.ok)
        self.assertEqual(report.identical, ("CONFIG_DISABLED", "CONFIG_RX_BUFFERS"))

    def test_conflicting_duplicate_assignment_is_rejected(self):
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary) / "duplicate.sdkconfig"
            path.write_text("CONFIG_DUPLICATE=y\nCONFIG_DUPLICATE=n\n", encoding="utf-8")
            with self.assertRaisesRegex(SdkconfigCompareError, "duplicate assignment"):
                compare_sdkconfigs(path, path)

    def test_cli_json_and_invalid_input_statuses(self):
        with tempfile.TemporaryDirectory() as temporary:
            left, right = self._pair(Path(temporary))
            output = io.StringIO()
            status = main(
                ["sdkconfig", "compare", str(left), str(right), "--json"],
                stdout=output,
                stderr=io.StringIO(),
            )
            value = json.loads(output.getvalue())
            invalid_output = io.StringIO()
            invalid_status = main(
                ["sdkconfig", "compare", str(left), str(Path(temporary) / "missing"), "--json"],
                stdout=invalid_output,
                stderr=io.StringIO(),
            )

        self.assertEqual(status, 1)
        self.assertFalse(value["ok"])
        self.assertEqual(value["summary"]["different"], 4)
        self.assertEqual(invalid_status, 2)
        self.assertFalse(json.loads(invalid_output.getvalue())["ok"])


if __name__ == "__main__":
    unittest.main()
