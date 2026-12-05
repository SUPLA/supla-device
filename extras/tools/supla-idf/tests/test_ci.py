from pathlib import Path
import subprocess
import unittest


SCRIPT = Path(__file__).resolve().parents[1] / "ci" / "build-package.sh"
MATRIX_SCRIPT = Path(__file__).resolve().parents[1] / "ci" / "run-matrix.sh"
COMPATIBILITY_MATRIX_SCRIPT = (
    Path(__file__).resolve().parents[1] / "ci" / "run-compatibility-matrix.sh"
)


class CiScriptTests(unittest.TestCase):
    def test_pinned_handoff_requires_separate_commands(self):
        for script in (SCRIPT, MATRIX_SCRIPT):
            with self.subTest(script=script):
                result = subprocess.run(
                    [str(script), "--pinned-release"], capture_output=True, text=True, check=False,
                )
                self.assertEqual(result.returncode, 2)
                self.assertIn("separate build, cve-check, and package", result.stderr)
                self.assertEqual(result.stdout, "")

    def test_help_is_available_without_checkouts(self):
        result = subprocess.run(
            [str(SCRIPT), "--help"], capture_output=True, text=True, check=False
        )

        self.assertEqual(result.returncode, 0)
        self.assertIn("--expected-tools-commit", result.stdout)
        self.assertIn("--expected-idf-commit", result.stdout)
        self.assertIn("never clones, fetches, modifies, or cleans", result.stdout)

    def test_missing_required_arguments_fails_before_path_operations(self):
        result = subprocess.run(
            [str(SCRIPT), "--product", "fixture"],
            capture_output=True,
            text=True,
            check=False,
        )

        self.assertEqual(result.returncode, 2)
        self.assertIn("--manifest is required", result.stderr)

    def test_matrix_help_is_available_without_checkouts(self):
        result = subprocess.run(
            [str(MATRIX_SCRIPT), "--help"], capture_output=True, text=True, check=False
        )

        self.assertEqual(result.returncode, 0)
        self.assertIn("--product NAME", result.stdout)
        self.assertIn("--continue-on-error", result.stdout)
        self.assertIn("once per product", result.stdout)

    def test_matrix_missing_required_arguments_fails_before_path_operations(self):
        result = subprocess.run(
            [str(MATRIX_SCRIPT), "--manifest", "fixture.json"],
            capture_output=True,
            text=True,
            check=False,
        )

        self.assertEqual(result.returncode, 2)
        self.assertIn("--project-dir is required", result.stderr)

    def test_compatibility_matrix_help_is_available_without_checkouts(self):
        result = subprocess.run(
            [str(COMPATIBILITY_MATRIX_SCRIPT), "--help"],
            capture_output=True,
            text=True,
            check=False,
        )

        self.assertEqual(result.returncode, 0)
        self.assertIn("compatibility compare", result.stdout)
        self.assertIn("--legacy-script", result.stdout)
        self.assertIn("--continue-on-error", result.stdout)
        self.assertIn("--build-jobs COUNT", result.stdout)
        self.assertIn("--cleanup", result.stdout)

    def test_compatibility_matrix_missing_required_arguments_fails_before_path_operations(self):
        result = subprocess.run(
            [str(COMPATIBILITY_MATRIX_SCRIPT), "--manifest", "fixture.json"],
            capture_output=True,
            text=True,
            check=False,
        )

        self.assertEqual(result.returncode, 2)
        self.assertIn("--project-dir is required", result.stderr)

    def test_compatibility_matrix_rejects_more_than_six_compiler_workers(self):
        result = subprocess.run(
            [
                str(COMPATIBILITY_MATRIX_SCRIPT),
                "--manifest",
                "fixture.json",
                "--project-dir",
                "fixture",
                "--supla-device-dir",
                "fixture",
                "--output-root",
                "compatibility-invalid-workers",
                "--jobs",
                "2",
                "--build-jobs",
                "4",
            ],
            capture_output=True,
            text=True,
            check=False,
        )

        self.assertEqual(result.returncode, 2)
        self.assertIn("global compiler limit of 6", result.stderr)


if __name__ == "__main__":
    unittest.main()
