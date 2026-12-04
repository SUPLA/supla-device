"""Preserve each product's legacy CA-bundle availability explicitly."""

from dataclasses import replace
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


from supla_tools.manifest import Manifest, ManifestError
from supla_tools.sdkconfig import lint_plan, parse_sdkconfig, resolve_plan
from supla_tools.sdkconfig_normalize import normalize_plan
from test_sdkconfig import _manifest


ROOT = Path(__file__).resolve().parents[1]
class CertificateBundleTests(unittest.TestCase):
    @unittest.skipUnless(shutil.which("cmake"), "requires CMake")
    def test_direct_cmake_opt_in_uses_the_same_feature_layer(self):
        with tempfile.TemporaryDirectory() as temporary:
            for enabled in ("OFF", "ON"):
                result = subprocess.run([
                    "cmake", "-S", str(ROOT / "tests/fixtures/cmake_probe"),
                    "-B", str(Path(temporary) / enabled),
                    f"-DSUPLA_CERTIFICATE_BUNDLE={enabled}",
                ], capture_output=True, text=True)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertEqual("certificate-bundle.defaults" in result.stdout, enabled == "ON")
                layers = next(line.split(": ", 1)[1] for line in result.stdout.splitlines()
                              if line.startswith("-- SUPLA sdkconfig layers: "))
                values = {a.symbol: a.value for path in layers.split(";") for a in parse_sdkconfig(path)}
                self.assertEqual(values["CONFIG_MBEDTLS_CERTIFICATE_BUNDLE"], "y" if enabled == "ON" else "n")

    def test_opt_in_changes_only_bundle_symbols_in_every_profile(self):
        with tempfile.TemporaryDirectory() as temporary:
            project = Path(temporary)
            board = project / "board"
            board.mkdir()
            (board / "sdkconfig.defaults").write_text("CONFIG_FIXTURE=y\nCONFIG_MBEDTLS_CERTIFICATE_BUNDLE=y\n")
            (board / "sdkconfig.prod").write_text("CONFIG_FIXTURE=n\nCONFIG_MBEDTLS_CERTIFICATE_BUNDLE=y\n")
            disabled = _manifest()
            enabled = replace(disabled, products={
                "board": replace(disabled.products["board"], certificate_bundle=True)
            })
            for profile in disabled.products["board"].profiles:
                left = normalize_plan(resolve_plan(disabled, "board", project, profile=profile)).plan
                right = normalize_plan(resolve_plan(enabled, "board", project, profile=profile)).plan
                self.assertEqual(left.resolved["CONFIG_MBEDTLS_CERTIFICATE_BUNDLE"], "n")
                self.assertEqual(right.resolved["CONFIG_MBEDTLS_CERTIFICATE_BUNDLE"], "y")
                self.assertEqual(right.resolved["CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_DEFAULT_FULL"], "y")
                differences = {key for key in left.resolved.keys() | right.resolved.keys()
                               if left.resolved.get(key) != right.resolved.get(key)}
                self.assertEqual(differences, {
                    "CONFIG_MBEDTLS_CERTIFICATE_BUNDLE", "CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_DEFAULT_FULL"
                })
                self.assertEqual(right.layers[-1].name, "feature:certificate-bundle")
                lint = lint_plan(right)
                self.assertTrue(any("CONFIG_MBEDTLS_CERTIFICATE_BUNDLE:" in info for info in lint.infos))
                self.assertFalse(any("CONFIG_MBEDTLS_CERTIFICATE_BUNDLE:" in warning for warning in lint.warnings))

    def test_manifest_requires_boolean_opt_in(self):
        manifest = _manifest().to_dict()
        manifest["defaults"] = {"sdkconfig": {"defaults": ["sdkconfig.defaults"], "production": ["sdkconfig.prod"]}}
        for invalid in ("y", 1, None, []):
            manifest["products"]["board"]["certificate_bundle"] = invalid
            with self.subTest(value=invalid), self.assertRaisesRegex(ManifestError, "must be boolean"):
                Manifest.from_dict(manifest)
