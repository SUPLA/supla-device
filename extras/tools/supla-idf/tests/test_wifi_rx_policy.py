"""The shared RX/BA decision applies after every producer/profile override."""

from pathlib import Path
import tempfile
import unittest

import pytest

from supla_tools.manifest import load_manifest
from supla_tools.sdkconfig import lint_plan, resolve_plan
from supla_tools.sdkconfig_normalize import normalize_plan
from supla_tools.sdkconfig_migration import MigrationPolicy, _classify
from test_sdkconfig import _manifest


ROOT = Path(__file__).resolve().parents[1]
EXPECTED_WIFI = {
    "CONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM": "6", "CONFIG_ESP_WIFI_RX_BA_WIN": "6",
    "CONFIG_ESP_WIFI_STATIC_RX_MGMT_BUFFER": "y", "CONFIG_ESP_WIFI_DYNAMIC_RX_MGMT_BUFFER": "n",
    "CONFIG_ESP_WIFI_RX_MGMT_BUF_NUM_DEF": "4", "CONFIG_ESP_WIFI_ESPNOW_MAX_ENCRYPT_NUM": "0",
}


class WifiRxPolicyTests(unittest.TestCase):
    def test_migration_comparator_records_the_named_policy_decision(self):
        for symbol, expected in EXPECTED_WIFI.items():
            classification, reason = _classify(
                symbol, "4", expected, target="esp32c3", profile="release",
                flash_encryption=True, idf_version="6.0.2", policy=MigrationPolicy(),
                legacy_commented=set(), renames={},
            )
            self.assertEqual(classification, "expected")
            self.assertIn("explicit shared Wi-Fi policy", reason)

    def test_legacy_board_and_production_values_cannot_override_shared_rx_policy(self):
        with tempfile.TemporaryDirectory() as temporary:
            project = Path(temporary)
            board = project / "board"
            board.mkdir()
            content = (
                "CONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM=4\nCONFIG_ESP_WIFI_RX_BA_WIN=12\n"
                "CONFIG_ESP32_WIFI_STATIC_RX_BUFFER_NUM=4\nCONFIG_ESP32_WIFI_RX_BA_WIN=12\n"
                "CONFIG_ESP_WIFI_STATIC_RX_MGMT_BUFFER=n\nCONFIG_ESP_WIFI_DYNAMIC_RX_MGMT_BUFFER=y\n"
                "CONFIG_ESP_WIFI_DYNAMIC_RX_MGMT_BUF=1\nCONFIG_ESP_WIFI_RX_MGMT_BUF_NUM_DEF=5\n"
                "CONFIG_ESP_WIFI_ESPNOW_MAX_ENCRYPT_NUM=7\n"
            )
            (board / "sdkconfig.defaults").write_text(content)
            (board / "sdkconfig.prod").write_text(content)
            manifest = _manifest()
            for profile in manifest.products["board"].profiles:
                plan = resolve_plan(manifest, "board", project, profile=profile)
                normalized = normalize_plan(plan).plan
                for symbol, expected in EXPECTED_WIFI.items():
                    self.assertEqual(plan.resolved[symbol], expected)
                    self.assertEqual(normalized.resolved[symbol], expected)
                    self.assertFalse(any(symbol in warning for warning in lint_plan(normalized).warnings))
                self.assertNotIn("CONFIG_ESP32_WIFI_STATIC_RX_BUFFER_NUM", normalized.resolved)
                self.assertNotIn("CONFIG_ESP32_WIFI_RX_BA_WIN", normalized.resolved)
                self.assertNotIn("CONFIG_ESP_WIFI_DYNAMIC_RX_MGMT_BUF", normalized.resolved)
            self.assertEqual((board / "sdkconfig.defaults").read_text(), content)

    @pytest.mark.integration
    def test_every_product_profile_resolves_to_six_rx_and_six_ba(self):
        products = profiles = 0
        for file in (ROOT / "examples/abc-supla-device/catalog/vendors").glob("*.json"):
            manifest = load_manifest(file)
            for name, product in manifest.products.items():
                products += 1
                for profile in product.profiles:
                    profiles += 1
                    plan = normalize_plan(resolve_plan(
                        manifest, name, ROOT / "examples" / manifest.repository, profile=profile,
                    )).plan
                    with self.subTest(product=name, profile=profile):
                        for symbol, expected in EXPECTED_WIFI.items():
                            self.assertEqual(plan.resolved[symbol], expected)
        self.assertEqual((products, profiles), (4, 12))
