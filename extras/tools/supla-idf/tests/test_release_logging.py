"""Release logging must not enable SUPLA debug mode or legacy WARN overrides."""

from dataclasses import replace
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest


from supla_tools.manifest import Manifest, ManifestError
from supla_tools.sdkconfig import resolve_plan
from supla_tools.sdkconfig_normalize import normalize_plan
from test_sdkconfig import _manifest


ROOT = Path(__file__).resolve().parents[1]


class ReleaseLoggingTests(unittest.TestCase):
    def test_manifest_omissions_apply_only_to_production_and_remain_auditable(self):
        with tempfile.TemporaryDirectory() as temporary:
            project = Path(temporary)
            board = project / "board"
            board.mkdir()
            (board / "sdkconfig.defaults").write_text("CONFIG_LOG_MAXIMUM_LEVEL=5\n")
            production = board / "sdkconfig.prod"
            content = "CONFIG_LOG_MAXIMUM_LEVEL_WARN=y\nCONFIG_LOG_MAXIMUM_LEVEL=2\nCONFIG_FIXTURE=y\n"
            production.write_text(content)
            original = _manifest()
            product = original.products["board"]
            omitted = ("CONFIG_LOG_MAXIMUM_LEVEL_WARN", "CONFIG_LOG_MAXIMUM_LEVEL")
            manifest = replace(original, products={"board": replace(
                product, sdkconfig=replace(product.sdkconfig, production_omit_symbols=omitted)
            )})
            for profile, expected in (("debug", "5"), ("release", "0"), ("release_logs", "5")):
                raw = resolve_plan(manifest, "board", project, profile=profile)
                self.assertEqual(raw.resolved["CONFIG_LOG_MAXIMUM_LEVEL"], expected)
                result = normalize_plan(raw, project / "generated")
                self.assertEqual(result.plan.resolved["CONFIG_LOG_MAXIMUM_LEVEL"], expected)
                if profile != "debug":
                    self.assertEqual(result.plan.resolved["CONFIG_SUPLA_DEBUG_BUILD"], "n")
                    self.assertEqual(result.plan.resolved["CONFIG_FIXTURE"], "y")
                    self.assertEqual({change.symbol for change in result.changes}, set(omitted))
                if profile == "release_logs":
                    self.assertEqual(result.plan.resolved["CONFIG_LOG_DEFAULT_LEVEL_INFO"], "y")
            self.assertEqual(production.read_text(), content)

    def test_omission_names_are_exact_config_symbols(self):
        data = _manifest().to_dict()
        data["defaults"] = {"sdkconfig": {"defaults": ["sdkconfig.defaults"], "production": ["sdkconfig.prod"]}}
        for invalid in (["CONFIG_LOG_*"], ["CONFIG_X", "CONFIG_X"], "CONFIG_X", [None]):
            data["products"]["board"]["sdkconfig"]["production_omit_symbols"] = invalid
            with self.subTest(invalid=invalid), self.assertRaisesRegex(ManifestError, "unique CONFIG_"):
                Manifest.from_dict(data)

    @unittest.skipUnless(shutil.which("cmake") and shutil.which("cc"), "requires CMake and C compiler")
    def test_cmake_policy_affects_real_compilation_only_for_release_logs(self):
        environment = dict(os.environ, CCACHE_DISABLE="1")
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            (root / "main.c").write_text(
                '#ifdef SUPLA_DEBUG\n#error "release must not enable debug"\n#endif\n'
                '#ifndef SUPLA_DEVICE_ESP32\n#error "unrelated definitions must survive"\n#endif\n'
                'int main(void) {\n#ifdef SUPLA_DISABLE_LOGS\nreturn 1;\n#else\nreturn 0;\n#endif\n}\n'
            )
            (root / "CMakeLists.txt").write_text(
                'cmake_minimum_required(VERSION 3.19)\nproject(logging_probe C)\n'
                f'include("{ROOT}/cmake/release_logging.cmake")\n'
                'add_library(__idf_supla-device INTERFACE)\n'
                'set_property(TARGET __idf_supla-device PROPERTY COMPILE_DEFINITIONS "SUPLA_DISABLE_LOGS;SUPLA_DEVICE_ESP32")\n'
                'set_property(TARGET __idf_supla-device PROPERTY INTERFACE_COMPILE_DEFINITIONS "SUPLA_DISABLE_LOGS;SUPLA_DEVICE_ESP32")\n'
                'if(EXPLICIT_DISABLE)\n'
                'target_compile_definitions(__idf_supla-device INTERFACE SUPLA_DISABLE_LOGS=1)\n'
                'endif()\n'
                'add_executable(probe main.c)\ntarget_link_libraries(probe PRIVATE __idf_supla-device)\n'
            )
            for profile, explicit in (("release", False), ("release_logs", False), ("debug", False), ("release_logs", True)):
                build = root / (profile + ("-explicit" if explicit else ""))
                configure = subprocess.run(["cmake", "-S", str(root), "-B", str(build),
                                            f"-DSUPLA_BUILD_PROFILE={profile}",
                                            f"-DEXPLICIT_DISABLE={'ON' if explicit else 'OFF'}"], capture_output=True, text=True, env=environment)
                self.assertEqual(configure.returncode, 0, configure.stdout + configure.stderr)
                compile_result = subprocess.run(["cmake", "--build", str(build), "--parallel", "1"],
                                                capture_output=True, text=True, env=environment)
                self.assertEqual(compile_result.returncode, 0, compile_result.stdout + compile_result.stderr)
                self.assertEqual(subprocess.run([str(build / "probe")]).returncode,
                                 0 if profile == "release_logs" and not explicit else 1)
