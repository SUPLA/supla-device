"""Runtime isolation and build-tool concurrency controls."""

import json
from pathlib import Path
import os
import shutil
import subprocess
import sys
from typing import BinaryIO

from .command import CommandRunner
from .versioning import VersionResolution


def git_checkout_info(path: Path | None) -> dict[str, object]:
    if path is None:
        return {"commit": None, "dirty": None}
    git = ["git", "-C", str(path)]
    runner = CommandRunner()
    revision = runner.run([*git, "rev-parse", "HEAD"])
    if revision.returncode != 0:
        return {"commit": None, "dirty": None}
    status = runner.run([*git, "status", "--porcelain", "--untracked-files=normal", "--", "."])
    return {
        "commit": revision.stdout.strip() or None,
        "dirty": bool(status.stdout.strip()) if status.returncode == 0 else None,
    }


def validate_board_review(snapshot: Path, board: Path, version: VersionResolution, profile: str) -> None:
    """Require a Data Act review covering the firmware version being released."""
    board_path = board.relative_to(snapshot).as_posix()
    relative = f"{board_path}/docs/data-act/firmware-review.json"
    expected = f"{version.supla_version} v{version.board_version_number}"
    try:
        review = json.loads((snapshot / relative).read_bytes())
    except FileNotFoundError as error:
        raise ValueError(f"{relative}: missing Data Act review for {expected}") from error
    except (OSError, ValueError) as error:
        raise ValueError(f"{relative}: invalid Data Act review: {error}") from error
    if not isinstance(review, dict) or review.get("version") != 1:
        raise ValueError(f"{relative}: unsupported Data Act review format")
    if review.get("board_path") != board_path or review.get("build_variant") != profile:
        raise ValueError(f"{relative}: Data Act review is for a different board or build profile")
    if review.get("firmware_version") != expected:
        found = review.get("firmware_version", "missing")
        raise ValueError(f"{relative}: expected Data Act firmware version {expected}, found {found!r}")


def snapshot_sources(source: Path, destination: Path, *, private_file: Path | None = None) -> None:
    """Copy current tracked files without retaining links into the worktree."""
    source = source.resolve()
    result = subprocess.run(
        ["git", "-C", str(source), "ls-files", "-z", "--cached", "--recurse-submodules", "--", "."],
        capture_output=True,
    )
    if result.returncode:
        raise OSError(f"Cannot list tracked Git files in {source}: {os.fsdecode(result.stderr).strip()}")

    tracked = set()
    for name in result.stdout.split(b"\0"):
        if not name:
            continue
        relative = Path(os.fsdecode(name))
        if relative.parts[0] == "firmware" or any(
            part == "build" or part.startswith("build_") for part in relative.parts[:-1]
        ):
            continue
        tracked.add(source / relative)
    if private_file is not None:
        tracked.discard(private_file.resolve())

    destination.mkdir(mode=0o700, parents=True)
    for path in tracked:
        # Only dereference links to files included in this snapshot.
        resolved = path.resolve()
        if resolved not in tracked or not resolved.is_file():
            continue
        target = destination / path.relative_to(source)
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(resolved, target)


def _write_git_blob(reader: BinaryIO, writer: BinaryIO, revision: bytes, target: Path) -> None:
    writer.write(revision + b"\n")
    writer.flush()
    header = reader.readline().split()
    if len(header) != 3 or header[:2] != [revision, b"blob"] or not header[2].isdigit():
        raise ValueError(f"cannot read tracked Git blob: {target}")
    target.parent.mkdir(parents=True, exist_ok=True)
    remaining = int(header[2])
    with target.open("xb") as output:
        while remaining:
            chunk = reader.read(min(remaining, 1024 * 1024))
            if not chunk:
                raise ValueError(f"truncated tracked Git blob: {target}")
            output.write(chunk)
            remaining -= len(chunk)
    if reader.read(1) != b"\n":
        raise ValueError(f"invalid Git blob terminator: {target}")


def snapshot_git_commit(
    source: Path, destination: Path, commit: str, *, allow_subdirectory: bool = False,
) -> None:
    """Materialize raw Git objects without worktree files or export attributes."""
    git_command = ("git", "--no-replace-objects", "-C", str(source))

    def git(*args: str) -> bytes:
        return subprocess.check_output((*git_command, *args), stderr=subprocess.PIPE)

    try:
        root = Path(os.fsdecode(git("rev-parse", "--show-toplevel").rstrip(b"\n"))).resolve()
        relative_source = source.resolve().relative_to(root)
        if relative_source.parts and not allow_subdirectory:
            raise ValueError(f"not a checkout root: {source}")
        tree = f"{commit}:{relative_source.as_posix()}" if relative_source.parts else commit
        entries = git("ls-tree", "-rz", "--full-tree", tree)
        destination.mkdir(parents=True, exist_ok=True)
        if any(destination.iterdir()):
            raise ValueError(f"snapshot directory is not empty: {destination}")
        files: list[tuple[Path, bytes, int]] = []
        submodules: list[tuple[Path, str]] = []
        for record in entries.split(b"\0"):
            if not record:
                continue
            metadata, name = record.split(b"\t", 1)
            mode, kind, revision = metadata.split()
            relative = Path(os.fsdecode(name))
            if relative.is_absolute() or ".." in relative.parts:
                raise ValueError(f"unsafe snapshot path: {relative}")
            if mode == b"160000" and kind == b"commit":
                submodules.append((relative, revision.decode("ascii")))
            elif mode in (b"100644", b"100755") and kind == b"blob":
                files.append((relative, revision, int(mode, 8) & 0o777))
            else:
                raise ValueError(f"unsupported tracked entry in pinned release: {relative}")
        timestamp = int(git("show", "-s", "--no-show-signature", "--no-notes", "--format=%ct", commit))
        with subprocess.Popen(
            (*git_command, "cat-file", "--batch"), stdin=subprocess.PIPE, stdout=subprocess.PIPE,
        ) as blobs:
            assert blobs.stdin is not None and blobs.stdout is not None
            for relative, revision, mode in files:
                target = destination / relative
                _write_git_blob(blobs.stdout, blobs.stdin, revision, target)
                target.chmod(mode)
                os.utime(target, (timestamp, timestamp))
            blobs.stdin.close()
            if blobs.wait():
                raise ValueError(f"cannot read Git blobs for {commit} from {source}")
        for relative, revision in submodules:
            snapshot_git_commit(source / relative, destination / relative, revision)
    except subprocess.CalledProcessError as error:
        detail = (error.stderr or b"").decode(errors="replace").strip()
        raise ValueError(f"cannot export Git commit {commit} from {source}: {detail}") from error


def limited_environment(root: Path, environment: dict[str, str], jobs: int) -> dict[str, str]:
    """Intercept direct Ninja/Make invocations and enforce explicit job limits."""
    if not 1 <= jobs <= 6:
        raise ValueError("build_jobs must be between 1 and 6")
    result = dict(environment)
    wrappers = root / "build-tools"
    wrappers.mkdir(parents=True, exist_ok=True)
    for name in ("ninja", "make", "gmake"):
        executable = shutil.which(name, path=environment.get("PATH", os.defpath))
        if executable is None:
            continue
        wrapper = wrappers / name
        wrapper.write_text(
            f"#!{sys.executable}\n"
            "import os, sys\n"
            "args = []\n"
            "skip = False\n"
            "for arg in sys.argv[1:]:\n"
            "    if skip:\n"
            "        skip = False\n"
            "        if arg.isdigit(): continue\n"
            "    if arg in ('-j', '--jobs'):\n"
            "        skip = True\n"
            "        continue\n"
            "    if arg.startswith('-j') or arg.startswith('--jobs='): continue\n"
            "    args.append(arg)\n"
            f"os.execv({executable!r}, [{executable!r}, '-j{jobs}', *args])\n",
            encoding="utf-8",
        )
        wrapper.chmod(0o755)
    result["PATH"] = str(wrappers) + os.pathsep + environment.get("PATH", os.defpath)
    result["CMAKE_BUILD_PARALLEL_LEVEL"] = str(jobs)
    return result
