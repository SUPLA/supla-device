"""Runtime isolation and build-tool concurrency controls."""

import hashlib
import json
from pathlib import Path, PurePosixPath
import os
import shutil
import subprocess
import sys
from typing import BinaryIO

from .command import CommandRunner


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


def validate_board_review(
    producer: Path, commit: str, snapshot: Path, board: Path, sdk_commit: str, profile: str,
) -> None:
    """Check optional Data Act review evidence carried in the producer snapshot."""
    board_path = board.relative_to(snapshot).as_posix()
    relative = f"{board_path}/docs/data-act/firmware-review.json"
    review_path = snapshot / relative
    if not review_path.exists():
        return
    try:
        review = json.loads(review_path.read_bytes())
    except (OSError, ValueError) as error:
        raise ValueError(f"{relative}: invalid Data Act review: {error}") from error
    if not isinstance(review, dict) or review.get("version") != 1:
        raise ValueError(f"{relative}: unsupported Data Act review format")
    if review.get("board_path") != board_path or review.get("build_variant") != profile:
        raise ValueError(f"{relative}: Data Act review is for a different board or build profile")
    if review.get("sdk_commit") != sdk_commit:
        raise ValueError(f"{relative}: Data Act review does not match SDK pin {sdk_commit}")
    extras = review.get("extra_firmware_paths")
    if not isinstance(extras, list) or any(
        not isinstance(path, str) or not PurePosixPath(path).parts
        or PurePosixPath(path).is_absolute() or ".." in PurePosixPath(path).parts
        or PurePosixPath(path).as_posix() != path or "\0" in path for path in extras
    ):
        raise ValueError(f"{relative}: invalid Data Act review paths")
    entries = subprocess.run(
        ["git", "--no-replace-objects", "--literal-pathspecs", "-C", str(producer),
         "ls-tree", "-rz", "--full-tree", commit, "--", board_path, *extras],
        capture_output=True, check=False,
    )
    if entries.returncode:
        raise ValueError(f"{relative}: cannot list the producer tree: {os.fsdecode(entries.stderr).strip()}")
    # Match the raw Git entries used by data-act, excluding the review itself.
    excluded = os.fsencode(relative)
    digest = hashlib.sha256()
    for entry in entries.stdout.split(b"\0"):
        if entry and entry.split(b"\t", 1)[1] != excluded:
            digest.update(entry + b"\0")
    if digest.hexdigest() != review.get("firmware_tree_sha256"):
        raise ValueError(f"{relative}: Data Act review is stale for producer commit {commit}")


def snapshot_sources(source: Path, destination: Path, *, private_file: Path | None = None) -> None:
    """Copy sources, dereferencing links so writes cannot follow them back."""
    shutil.copytree(
        source, destination, symlinks=False,
        ignore=lambda directory, names: {
            name for name in names
            if name == ".git" or name == "build" or name.startswith("build_")
            or (name == "firmware" and Path(directory) == source)
            or (private_file is not None and (Path(directory) / name).resolve() == private_file)
        },
    )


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
