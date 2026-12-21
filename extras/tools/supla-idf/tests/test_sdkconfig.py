import tempfile
import unittest
from pathlib import Path

from supla_tools.manifest import Manifest
from supla_tools.sdkconfig import (
    SdkconfigError,
    explain_symbol,
    lint_plan,
    parse_sdkconfig,
    resolve_plan,
)


ROOT = Path(__file__).resolve().parents[1]


def _manifest(*, encryption=True, production="sdkconfig.prod"):
    return Manifest.from_dict(
        {
            "format_version": 1,
            "repository": "fixture",
            "toolkit": {"version": "0.1.0-dev"},
            "supla_device": {"ref": "local"},
            "idf": {"version": "6.0.2"},
            "defaults": {
                "profiles": ["debug", "release", "release_logs"],
                "flash_encryption": encryption,
                "sdkconfig": {"defaults": ["sdkconfig.defaults"], "production": [production]},
                "partitions": "partitions.csv",
                "version_file": None,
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


class SdkconfigTests(unittest.TestCase):
    def test_parser_reads_set_and_unset_symbols(self):
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary) / "defaults"
            path.write_text(
                "# comment\nCONFIG_ALPHA=y\n# CONFIG_BETA is not set\nCONFIG_TEXT=\"hello\"\n",
                encoding="utf-8",
            )
            assignments = parse_sdkconfig(path)

        self.assertEqual([(item.symbol, item.value) for item in assignments], [
            ("CONFIG_ALPHA", "y"),
            ("CONFIG_BETA", "n"),
            ("CONFIG_TEXT", '"hello"'),
        ])

    def test_parser_rejects_non_comment_non_assignment(self):
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary) / "defaults"
            path.write_text("CONFIG_BROKEN\n", encoding="utf-8")
            with self.assertRaises(SdkconfigError):
                parse_sdkconfig(path)

    def test_release_layer_order_and_final_values(self):
        manifest = _manifest()
        with tempfile.TemporaryDirectory() as temporary:
            project = Path(temporary)
            board = project / "board"
            board.mkdir()
            (board / "sdkconfig.defaults").write_text("CONFIG_FIXTURE=debug\n", encoding="utf-8")
            (board / "sdkconfig.prod").write_text("CONFIG_FIXTURE=production\n", encoding="utf-8")
            plan = resolve_plan(manifest, "board", project, profile="release")

        self.assertEqual(
            [layer.name for layer in plan.layers],
            [
                "common",
                "target:esp32",
                "board-defaults:sdkconfig.defaults",
                "profile:release",
                "feature:flash-encryption",
                "board-production:sdkconfig.prod",
                "policy:event-loop",
                "policy:tls",
                "policy:tls-hardware-mpi",
                "policy:wifi-rx",
            ],
        )
        self.assertEqual(plan.resolved["CONFIG_SUPLA_DEBUG_BUILD"], "n")
        self.assertEqual(plan.resolved["CONFIG_FIXTURE"], "production")
        self.assertEqual(explain_symbol(plan, "CONFIG_FIXTURE")[-1].value, "production")

    def test_debug_and_non_encrypted_release_do_not_add_production_feature(self):
        manifest = _manifest(encryption=False)
        with tempfile.TemporaryDirectory() as temporary:
            project = Path(temporary)
            board = project / "board"
            board.mkdir()
            (board / "sdkconfig.defaults").write_text("CONFIG_FIXTURE=debug\n", encoding="utf-8")
            (board / "sdkconfig.prod").write_text("CONFIG_FIXTURE=production\n", encoding="utf-8")
            debug_plan = resolve_plan(manifest, "board", project, profile="debug")
            release_plan = resolve_plan(manifest, "board", project, profile="release")

        self.assertNotIn("feature:flash-encryption", [layer.name for layer in release_plan.layers])
        self.assertNotIn("board-production:sdkconfig.prod", [layer.name for layer in debug_plan.layers])
        self.assertEqual(lint_plan(release_plan).errors, ())

    def test_c3_target_defaults_are_risc_v(self):
        assignments = parse_sdkconfig(ROOT / "sdkconfig" / "targets" / "esp32c3.defaults")
        values = {item.symbol: item.value for item in assignments}
        self.assertEqual(values["CONFIG_IDF_TARGET_ARCH"], '"riscv"')
        self.assertEqual(values["CONFIG_IDF_TARGET"], '"esp32c3"')
        self.assertIn("CONFIG_IDF_TARGET_ARCH_RISCV", values)

    def test_raw_srpc_logs_are_only_allowed_in_debug(self):
        manifest = _manifest(encryption=False)
        with tempfile.TemporaryDirectory() as temporary:
            project = Path(temporary)
            board = project / "board"
            board.mkdir()
            (board / "sdkconfig.defaults").write_text(
                "CONFIG_SUPLA_INSECURE_SRPC_RAW_LOG=y\n", encoding="utf-8"
            )
            (board / "sdkconfig.prod").write_text("", encoding="utf-8")
            for profile in ("debug", "release", "release_logs"):
                with self.subTest(profile=profile):
                    plan = resolve_plan(manifest, "board", project, profile=profile)
                    self.assertEqual(plan.resolved["CONFIG_SUPLA_INSECURE_SRPC_RAW_LOG"], "y")
                    errors = lint_plan(plan).errors
                    if profile == "debug":
                        self.assertEqual(errors, ())
                    else:
                        self.assertEqual(errors, (
                            "production profile must disable CONFIG_SUPLA_INSECURE_SRPC_RAW_LOG",
                        ))

    def test_lint_reports_duplicate_within_one_layer_but_allows_expected_override(self):
        manifest = _manifest()
        with tempfile.TemporaryDirectory() as temporary:
            project = Path(temporary)
            board = project / "board"
            board.mkdir()
            (board / "sdkconfig.defaults").write_text(
                "CONFIG_FIXTURE=one\nCONFIG_FIXTURE=two\n", encoding="utf-8"
            )
            (board / "sdkconfig.prod").write_text("CONFIG_FIXTURE=production\n", encoding="utf-8")
            plan = resolve_plan(manifest, "board", project, profile="release")
            report = lint_plan(plan)

        self.assertFalse(report.ok)
        self.assertTrue(any("duplicate assignment" in error for error in report.errors))
        self.assertTrue(any("CONFIG_SUPLA_DEBUG_BUILD" in info for info in report.infos))

    def test_lint_rejects_target_architecture_mismatch(self):
        manifest = _manifest()
        with tempfile.TemporaryDirectory() as temporary:
            project = Path(temporary)
            board = project / "board"
            board.mkdir()
            (board / "sdkconfig.defaults").write_text(
                'CONFIG_IDF_TARGET_ARCH="riscv"\n', encoding="utf-8"
            )
            (board / "sdkconfig.prod").write_text("CONFIG_FIXTURE=production\n", encoding="utf-8")
            plan = resolve_plan(manifest, "board", project, profile="release")
            report = lint_plan(plan)

        self.assertFalse(report.ok)
        self.assertTrue(any("CONFIG_IDF_TARGET_ARCH" in error for error in report.errors))

    def test_missing_production_file_is_reported_only_for_production_profile(self):
        manifest = _manifest()
        with tempfile.TemporaryDirectory() as temporary:
            project = Path(temporary)
            board = project / "board"
            board.mkdir()
            (board / "sdkconfig.defaults").write_text("CONFIG_FIXTURE=y\n", encoding="utf-8")
            with self.assertRaises(SdkconfigError):
                resolve_plan(manifest, "board", project, profile="release")
            self.assertEqual(resolve_plan(manifest, "board", project, profile="debug").profile, "debug")


if __name__ == "__main__":
    unittest.main()
