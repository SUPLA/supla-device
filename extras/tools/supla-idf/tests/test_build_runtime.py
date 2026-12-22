"""Exercise actual subprocess concurrency and source isolation."""

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from concurrent.futures import ThreadPoolExecutor
from threading import Barrier
from unittest.mock import patch

from fakes import track_project
from supla_tools.build import BuildError, _prepare_output, plan_build, run_build
from supla_tools.build_runtime import limited_environment, snapshot_sources
from supla_tools.package import PackageError, _archive_payload, _write_archive
from test_build import _manifest, _project


class RuntimeTests(unittest.TestCase):
    @unittest.skipUnless(shutil.which("ninja"), "requires Ninja")
    def test_real_ninja_concurrency_cannot_exceed_selected_limit(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            worker = root / "worker.py"
            worker.write_text(
                "import fcntl, json, time\n"
                "def update(delta):\n"
                "    with open('counter', 'a+') as f:\n"
                "        fcntl.flock(f, fcntl.LOCK_EX)\n"
                "        f.seek(0); raw = f.read()\n"
                "        active, peak = json.loads(raw) if raw else [0, 0]\n"
                "        active += delta\n"
                "        f.seek(0); f.truncate(); json.dump([active, max(peak, active)], f)\n"
                "update(1)\n"
                "time.sleep(0.1)\n"
                "update(-1)\n", encoding="utf-8",
            )
            (root / "build.ninja").write_text(
                f"rule task\n  command = {sys.executable} {worker}\n"
                + "".join(f"build task{i}: task\n" for i in range(8)), encoding="utf-8",
            )
            environment = limited_environment(root, dict(os.environ), 2)
            result = subprocess.run(["ninja", "-j99"], cwd=root, env=environment, capture_output=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual((root / "counter").read_text(), "[0, 2]")
            result = subprocess.run(["ninja", "-t", "restat", "build.ninja"], cwd=root,
                                    env=environment, capture_output=True)
            self.assertEqual(result.returncode, 0, result.stderr)

    def test_snapshot_does_not_retain_links_into_source(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            source = root / "source"
            source.mkdir()
            (source / "original").write_text("keep")
            (source / "linked").symlink_to(source / "original")
            track_project(source)
            snapshot_sources(source, root / "copy")
            self.assertEqual((root / "copy" / "linked").read_text(), "keep")
            (root / "copy" / "linked").write_text("changed")
            self.assertEqual((source / "original").read_text(), "keep")

    def test_snapshot_only_copies_tracked_non_private_files(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            source = root / "source"
            source.mkdir()
            with self.assertRaisesRegex(OSError, "Git"):
                snapshot_sources(source, root / "copy")
            (source / ".gitignore").write_text("*.bin\n")
            (source / "deleted").touch()
            (source / "main file.c").write_text("indexed")
            private = source / "targets.json"
            private.touch()
            (source / "linked-private").symlink_to(private)
            (source / "linked-secret").symlink_to("secret.bin")
            track_project(source)
            (source / "deleted").unlink()
            (source / "main file.c").write_text("edited")
            (source / "secret.bin").touch()
            (source / "untracked").touch()
            copy = root / "copy"
            snapshot_sources(source, copy, private_file=private)
            self.assertEqual({p.name for p in copy.iterdir()}, {".gitignore", "main file.c"})
            self.assertEqual((copy / "main file.c").read_text(), "edited")

    def test_only_new_output_directories_are_made_private(self):
        with tempfile.TemporaryDirectory() as temporary:
            output = Path(temporary) / "output"
            previous = os.umask(0o022)
            try:
                _prepare_output(output)
            finally:
                os.umask(previous)
            self.assertEqual(output.stat().st_mode & 0o777, 0o700)
            output.chmod(0o750)
            _prepare_output(output)
            self.assertEqual(output.stat().st_mode & 0o777, 0o750)

    def test_wrong_sdk_version_stops_before_build_or_output_creation(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project = root / "project"
            project.mkdir()
            _project(project)
            idf = root / "idf" / "tools"
            idf.mkdir(parents=True)
            script = idf / "idf.py"
            script.write_text(f"#!{sys.executable}\nprint('ESP-IDF v5.4.1')\n")
            script.chmod(0o755)
            plan = plan_build(_manifest(), "board", project, root / "output",
                              supla_device_dir=project, idf_path=idf.parent)
            with self.assertRaisesRegex(BuildError, "version mismatch"):
                run_build(plan)
            self.assertFalse((root / "output").exists())

    def test_two_concurrent_writers_cannot_overwrite_the_same_zip(self):
        barrier = Barrier(2)

        def payload(*args):
            value = _archive_payload(*args)
            barrier.wait(timeout=5)
            return value

        with tempfile.TemporaryDirectory() as temporary:
            destination = Path(temporary) / "release.zip"

            def write():
                try:
                    _write_archive(destination, (), {}, {}, (2026, 12, 3, 12, 0, 0))
                    return "created"
                except PackageError:
                    return "refused"

            with patch("supla_tools.package._archive_payload", side_effect=payload):
                with ThreadPoolExecutor(max_workers=2) as executor:
                    results = list(executor.map(lambda _: write(), range(2)))
            self.assertEqual(sorted(results), ["created", "refused"])
            import zipfile
            with zipfile.ZipFile(destination) as archive:
                self.assertIsNone(archive.testzip())

    def test_failed_zip_write_removes_only_its_incomplete_output(self):
        with tempfile.TemporaryDirectory() as temporary:
            destination = Path(temporary) / "release.zip"
            with patch("zipfile.ZipFile.writestr", side_effect=OSError("disk full")):
                with self.assertRaisesRegex(OSError, "disk full"):
                    _write_archive(destination, (), {}, {}, (2026, 12, 3, 12, 0, 0))
            self.assertFalse(destination.exists())
