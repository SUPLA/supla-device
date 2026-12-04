import tempfile
import unittest
from pathlib import Path

from supla_tools.doctor import run_doctor



class DoctorTests(unittest.TestCase):
    def test_reports_missing_environment(self):
        report = run_doctor(
            {
                "IDF_PATH": "/missing/idf",
                "SUPLA_DEVICE_PATH": "/missing/supla-device",
            },
            command_finder=lambda command: None,
        )

        self.assertFalse(report.ok)
        self.assertFalse(next(check for check in report.checks if check.name == "IDF_PATH").ok)
        self.assertFalse(next(check for check in report.checks if check.name == "idf.py").ok)

    def test_accepts_complete_fake_environment(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            idf = root / "esp-idf"
            supla = root / "supla-device"
            idf.mkdir()
            supla.mkdir()
            locations = {command: f"/fake/{command}" for command in ("idf.py", "git", "cmake")}
            report = run_doctor(
                {"IDF_PATH": str(idf), "SUPLA_DEVICE_PATH": str(supla)},
                command_finder=locations.get,
            )

        self.assertTrue(report.ok)
        self.assertEqual(len(report.checks), 6)

    def test_optional_cpp_lint_check_is_explicit(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            idf = root / "esp-idf"
            supla = root / "supla-device"
            idf.mkdir()
            supla.mkdir()
            locations = {
                command: f"/fake/{command}"
                for command in ("idf.py", "git", "cmake", "cpplint")
            }

            report = run_doctor(
                {"IDF_PATH": str(idf), "SUPLA_DEVICE_PATH": str(supla)},
                command_finder=locations.get,
                check_cpp_lint=True,
            )

        self.assertTrue(report.ok)
        cpplint = next(check for check in report.checks if check.name == "cpplint")
        self.assertTrue(cpplint.ok)
        self.assertEqual(len(report.checks), 7)

    def test_optional_cpp_lint_check_reports_missing_command(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            idf = root / "esp-idf"
            supla = root / "supla-device"
            idf.mkdir()
            supla.mkdir()
            report = run_doctor(
                {"IDF_PATH": str(idf), "SUPLA_DEVICE_PATH": str(supla)},
                command_finder=lambda command: (
                    None if command == "cpplint" else f"/fake/{command}"
                ),
                check_cpp_lint=True,
            )

        self.assertFalse(report.ok)
        cpplint = next(check for check in report.checks if check.name == "cpplint")
        self.assertFalse(cpplint.ok)


if __name__ == "__main__":
    unittest.main()
