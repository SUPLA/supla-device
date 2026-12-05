import tempfile
import unittest
from pathlib import Path

from supla_tools.paths import (
    PathSafetyError,
    validate_clean_target,
    validate_output_directory,
)


class PathSafetyTests(unittest.TestCase):
    def test_output_directory_can_be_outside_project(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project = root / "project"
            output = root / "output"
            project.mkdir()

            self.assertEqual(validate_output_directory(output, project_dir=project), output)

    def test_output_directory_cannot_be_inside_project(self):
        with tempfile.TemporaryDirectory() as temporary:
            project = Path(temporary) / "project"
            project.mkdir()

            with self.assertRaises(PathSafetyError):
                validate_output_directory(project / "build", project_dir=project)

    def test_root_and_home_are_rejected(self):
        with self.assertRaises(PathSafetyError):
            validate_output_directory("/")
        with self.assertRaises(PathSafetyError):
            validate_output_directory(Path.home() / "supla-output")

    def test_existing_file_is_not_an_output_directory(self):
        with tempfile.TemporaryDirectory() as temporary:
            output_file = Path(temporary) / "output"
            output_file.touch()

            with self.assertRaises(PathSafetyError):
                validate_output_directory(output_file)

    def test_cleanup_requires_toolkit_marker(self):
        with tempfile.TemporaryDirectory() as temporary:
            target = Path(temporary) / "build"
            target.mkdir()
            with self.assertRaises(PathSafetyError):
                validate_clean_target(target)

            (target / ".supla-tools-owner").write_text("owner\n", encoding="utf-8")
            self.assertEqual(validate_clean_target(target), target)


if __name__ == "__main__":
    unittest.main()
