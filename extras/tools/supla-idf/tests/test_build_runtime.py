"""Exercise actual subprocess concurrency and source isolation."""

import hashlib
import json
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

import pytest

from supla_tools.build import BuildError, plan_build, run_build
from supla_tools.build_runtime import (
    limited_environment, snapshot_git_commit, snapshot_sources, validate_board_review,
)
from supla_tools.package import PackageError, _archive_payload, _write_archive
from test_build import _manifest, _project


def test_board_review_tracks_committed_firmware_without_reviewing_its_own_file(tmp_path):
    producer = tmp_path / "producer"
    producer.mkdir()

    def git(*args):
        return subprocess.check_output(
            ["git", "-C", str(producer), "-c", "user.name=Fixture",
             "-c", "user.email=fixture@example.invalid", *args],
        )

    def commit():
        git("add", ".")
        git("commit", "--no-gpg-sign", "-qm", "Fixture")
        return git("rev-parse", "HEAD").decode().strip()

    git("init", "-q")
    board = producer / "board"
    board.mkdir()
    firmware = board / "main.cpp"
    firmware.write_text("reviewed source")
    reviewed = commit()
    entries = git("ls-tree", "-rz", "--full-tree", reviewed, "--", "board")
    review = board / "docs/data-act/firmware-review.json"
    review.parent.mkdir(parents=True)
    sdk = "a" * 40
    review.write_text(json.dumps({
        "version": 1,
        "board_path": "board",
        "build_variant": "release",
        "sdk_commit": sdk,
        "extra_firmware_paths": [],
        "firmware_tree_sha256": hashlib.sha256(entries).hexdigest(),
    }))
    producer_commit = commit()
    snapshot = tmp_path / "snapshot"
    snapshot_git_commit(producer, snapshot, producer_commit)
    validate_board_review(producer, producer_commit, snapshot, snapshot / "board", sdk, "release")
    with pytest.raises(ValueError, match="does not match SDK pin"):
        validate_board_review(producer, producer_commit, snapshot, snapshot / "board", "b" * 40, "release")
    firmware.write_text("changed source")
    producer_commit = commit()
    snapshot = tmp_path / "new-snapshot"
    snapshot_git_commit(producer, snapshot, producer_commit)
    with pytest.raises(ValueError, match="review is stale"):
        validate_board_review(producer, producer_commit, snapshot, snapshot / "board", sdk, "release")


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
            snapshot_sources(source, root / "copy")
            (root / "copy" / "linked").write_text("changed")
            self.assertEqual((source / "original").read_text(), "keep")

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
