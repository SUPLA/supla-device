"""Plan and run cpplint over producer board sources."""

from __future__ import annotations

from dataclasses import dataclass
import os
from pathlib import Path
from typing import IO, Iterable, Mapping

from .command import CommandResult, CommandRunner
from .manifest import Manifest


class CppLintError(ValueError):
    """Raised when a C/C++ lint input is missing or unsafe."""


DEFAULT_FILTERS = ("-build/include_subdir",)
_SOURCE_SUFFIXES = frozenset({".c", ".cpp", ".h", ".hpp"})
_SKIPPED_PARTS = frozenset({".git", ".cache", "build", "managed_components"})


@dataclass(frozen=True)
class CppLintTarget:
    """One board and its shell-free cpplint command."""

    label: str
    board: Path
    files: tuple[Path, ...]
    command: tuple[str, ...]

    def to_dict(self) -> dict[str, object]:
        return {
            "label": self.label,
            "board": str(self.board),
            "files": [str(path) for path in self.files],
            "command": list(self.command),
        }


@dataclass(frozen=True)
class CppLintPlan:
    """Validated cpplint invocations for one producer checkout."""

    project_dir: Path
    product: str | None
    cpplint: str
    filters: tuple[str, ...]
    targets: tuple[CppLintTarget, ...]

    def to_dict(self) -> dict[str, object]:
        return {
            "project_dir": str(self.project_dir),
            "product": self.product,
            "cpplint": self.cpplint,
            "filters": list(self.filters),
            "targets": [target.to_dict() for target in self.targets],
        }


@dataclass(frozen=True)
class CppLintTargetResult:
    """Result of one cpplint invocation."""

    target: CppLintTarget
    result: CommandResult

    def to_dict(self) -> dict[str, object]:
        return {
            "label": self.target.label,
            "board": str(self.target.board),
            "files": [str(path) for path in self.target.files],
            "result": self.result.to_dict(),
        }


@dataclass(frozen=True)
class CppLintReport:
    """Machine-readable cpplint report."""

    plan: CppLintPlan
    results: tuple[CppLintTargetResult, ...]

    @property
    def ok(self) -> bool:
        """Return true when every board invocation succeeded."""

        return all(item.result.returncode == 0 for item in self.results)

    def to_dict(self) -> dict[str, object]:
        return {
            "ok": self.ok,
            "plan": self.plan.to_dict(),
            "results": [item.to_dict() for item in self.results],
            "boards": len(self.results),
            "files": sum(len(item.target.files) for item in self.results),
        }


def _project_root(project_dir: Path | str) -> Path:
    root = Path(project_dir).expanduser().resolve()
    if not root.is_dir():
        raise CppLintError(f"project directory does not exist: {root}")
    return root


def _inside(root: Path, path: Path, *, label: str) -> Path:
    resolved = path.resolve()
    try:
        resolved.relative_to(root)
    except ValueError as error:
        raise CppLintError(f"{label} escapes project directory: {path}") from error
    return resolved


def _source_files(main_dir: Path) -> tuple[Path, ...]:
    if main_dir.is_symlink():
        raise CppLintError(f"symbolic-link main directory is not lintable: {main_dir}")
    main_root = main_dir.resolve()
    files: list[Path] = []
    for path in sorted(main_dir.rglob("*")):
        if path.is_symlink():
            raise CppLintError(f"symbolic links are not lintable sources: {path}")
        if path.is_file() and path.suffix.lower() in _SOURCE_SUFFIXES:
            resolved = path.resolve()
            try:
                resolved.relative_to(main_root)
            except ValueError as error:
                raise CppLintError(
                    f"source escapes board main directory: {path}"
                ) from error
            files.append(resolved)
    return tuple(files)


def _target(
    root: Path,
    board: Path,
    label: str,
    *,
    cpplint: str,
    filters: tuple[str, ...],
) -> CppLintTarget:
    board_path = _inside(root, board, label="board directory")
    if not board_path.is_dir():
        raise CppLintError(f"board directory does not exist: {board_path}")
    main_dir = board_path / "main"
    if main_dir.is_symlink():
        raise CppLintError(f"symbolic-link main directory is not lintable: {main_dir}")
    if not main_dir.is_dir():
        raise CppLintError(f"board has no main directory: {label}")
    files = _source_files(main_dir)
    command = [cpplint, f"--root={root}"]
    if filters:
        command.append(f"--filter={','.join(filters)}")
    command.extend(("--quiet", *(str(path) for path in files)))
    return CppLintTarget(label, board_path, files, tuple(command))


def _manifest_targets(
    root: Path,
    manifest: Manifest,
    product: str | None,
    *,
    cpplint: str,
    filters: tuple[str, ...],
) -> tuple[CppLintTarget, ...]:
    names = (product,) if product is not None else tuple(sorted(manifest.products))
    targets: list[CppLintTarget] = []
    for name in names:
        selected = manifest.products.get(name)
        if selected is None:
            raise CppLintError(f"unknown product: {name}")
        targets.append(
            _target(
                root,
                root / selected.directory,
                name,
                cpplint=cpplint,
                filters=filters,
            )
        )
    return tuple(targets)


def _discovered_targets(
    root: Path,
    *,
    cpplint: str,
    filters: tuple[str, ...],
) -> tuple[CppLintTarget, ...]:
    boards: set[Path] = set()
    for current, directories, _ in os.walk(root, topdown=True, followlinks=False):
        current_path = Path(current)
        relative = current_path.relative_to(root)
        if any(part in _SKIPPED_PARTS or part == "board_template" for part in relative.parts):
            directories[:] = []
            continue
        directories[:] = [
            name
            for name in directories
            if name not in _SKIPPED_PARTS
            and name != "board_template"
            and not (current_path / name).is_symlink()
        ]
        directories.sort()
        if current_path.name == "main":
            boards.add(current_path.parent)
            directories[:] = []
    targets: list[CppLintTarget] = []
    for board in sorted(boards):
        label = board.relative_to(root).as_posix()
        target = _target(
            root,
            board,
            label,
            cpplint=cpplint,
            filters=filters,
        )
        if target.files:
            targets.append(target)
    return tuple(targets)


def plan_cpp_lint(
    project_dir: Path | str,
    *,
    manifest: Manifest | None = None,
    product: str | None = None,
    cpplint: str = "cpplint",
    filters: Iterable[str] = DEFAULT_FILTERS,
) -> CppLintPlan:
    """Collect regular C/C++ files and build one command per board.

    A manifest limits linting to its products; without a manifest the project
    is scanned for board ``main`` directories.  Source checkout files are only
    read and passed to cpplint; no generated output is created.
    """

    if not isinstance(cpplint, str) or not cpplint or "\x00" in cpplint:
        raise CppLintError("cpplint command must be a non-empty string")
    selected_filters = tuple(str(value) for value in filters)
    if any(not value or "\x00" in value for value in selected_filters):
        raise CppLintError("cpplint filters must be non-empty strings")
    if product is not None and manifest is None:
        raise CppLintError("--manifest is required when selecting a product")
    root = _project_root(project_dir)
    targets = (
        _manifest_targets(
            root,
            manifest,
            product,
            cpplint=cpplint,
            filters=selected_filters,
        )
        if manifest is not None
        else _discovered_targets(root, cpplint=cpplint, filters=selected_filters)
    )
    return CppLintPlan(root, product, cpplint, selected_filters, targets)


def run_cpp_lint(
    plan: CppLintPlan,
    *,
    dry_run: bool = False,
    runner: CommandRunner | None = None,
    environment: Mapping[str, str] | None = None,
    stream: bool = False,
    stdout_sink: IO[str] | None = None,
    stderr_sink: IO[str] | None = None,
) -> CppLintReport:
    """Run each planned cpplint command and preserve its output."""

    command_runner = runner or CommandRunner(dry_run=dry_run)
    results: list[CppLintTargetResult] = []
    for target in plan.targets:
        if stream and stdout_sink is not None:
            stdout_sink.write(f"[cpp-lint] {target.label}\n")
            stdout_sink.flush()
        result = command_runner.run(
            target.command,
            cwd=plan.project_dir,
            env=environment,
            stream=stream,
            stdout_sink=stdout_sink,
            stderr_sink=stderr_sink,
        )
        results.append(CppLintTargetResult(target, result))
    return CppLintReport(plan, tuple(results))
