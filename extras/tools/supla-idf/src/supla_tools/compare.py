"""Compare legacy and shared-tool firmware artifacts."""

from __future__ import annotations

from dataclasses import dataclass
import fnmatch
import hashlib
from pathlib import Path, PurePosixPath
from typing import Iterable
import zipfile


class CompareError(ValueError):
    """Raised when an artifact comparison input cannot be inspected."""


@dataclass(frozen=True)
class ArtifactSummary:
    """Size and digest information for one logical artifact member."""

    size: int
    sha256: str

    def to_dict(self) -> dict[str, object]:
        return {"size": self.size, "sha256": self.sha256}


@dataclass(frozen=True)
class ArtifactDifference:
    """One missing or byte-different member in a comparison."""

    member: str
    status: str
    classification: str
    left: ArtifactSummary | None
    right: ArtifactSummary | None

    def to_dict(self) -> dict[str, object]:
        return {
            "member": self.member,
            "status": self.status,
            "classification": self.classification,
            "left": None if self.left is None else self.left.to_dict(),
            "right": None if self.right is None else self.right.to_dict(),
        }


@dataclass(frozen=True)
class CompareReport:
    """A deterministic artifact comparison report."""

    left: Path
    right: Path
    ignore: tuple[str, ...]
    identical: tuple[str, ...]
    differences: tuple[ArtifactDifference, ...]
    ignored: tuple[ArtifactDifference, ...]
    errors: tuple[str, ...] = ()

    @property
    def ok(self) -> bool:
        """Return true only when all non-ignored members match."""

        return not self.errors and not self.differences

    def to_dict(self) -> dict[str, object]:
        return {
            "ok": self.ok,
            "left": str(self.left),
            "right": str(self.right),
            "ignore": list(self.ignore),
            "summary": {
                "identical": len(self.identical),
                "different": len(self.differences),
                "ignored": len(self.ignored),
                "errors": len(self.errors),
            },
            "identical": list(self.identical),
            "differences": [item.to_dict() for item in self.differences],
            "ignored": [item.to_dict() for item in self.ignored],
            "errors": list(self.errors),
        }


@dataclass(frozen=True)
class ArtifactMember:
    """One inspected artifact member with its stable classification."""

    member: str
    classification: str
    summary: ArtifactSummary

    def to_dict(self) -> dict[str, object]:
        return {
            "member": self.member,
            "classification": self.classification,
            **self.summary.to_dict(),
        }


@dataclass(frozen=True)
class InspectionReport:
    """A deterministic inventory of one artifact directory or ZIP archive."""

    path: Path
    members: tuple[ArtifactMember, ...]
    errors: tuple[str, ...] = ()

    @property
    def ok(self) -> bool:
        """Return true when every member was inspected successfully."""

        return not self.errors

    def to_dict(self) -> dict[str, object]:
        by_classification: dict[str, int] = {}
        total_size = 0
        for member in self.members:
            by_classification[member.classification] = (
                by_classification.get(member.classification, 0) + 1
            )
            total_size += member.summary.size
        return {
            "ok": self.ok,
            "path": str(self.path),
            "summary": {
                "members": len(self.members),
                "bytes": total_size,
                "classifications": dict(sorted(by_classification.items())),
                "errors": len(self.errors),
            },
            "members": [member.to_dict() for member in self.members],
            "errors": list(self.errors),
        }


@dataclass(frozen=True)
class _Artifact:
    summary: ArtifactSummary
    data: bytes


def _safe_member(member: str) -> None:
    if not member or "\x00" in member or "\\" in member:
        raise CompareError(f"unsafe artifact member: {member!r}")
    path = PurePosixPath(member)
    if (
        member in {".", ".."}
        or path.is_absolute()
        or ".." in path.parts
        or str(path) != member
    ):
        raise CompareError(f"unsafe artifact member: {member!r}")


def _summary(data: bytes) -> ArtifactSummary:
    return ArtifactSummary(len(data), hashlib.sha256(data).hexdigest())


def _directory_artifacts(root: Path) -> dict[str, _Artifact]:
    result: dict[str, _Artifact] = {}
    for path in sorted(root.rglob("*")):
        if path.is_dir():
            if path.is_symlink():
                raise CompareError(f"symbolic-link directory is not comparable: {path}")
            continue
        if path.is_symlink():
            raise CompareError(f"symbolic-link artifact is not comparable: {path}")
        if not path.is_file():
            raise CompareError(f"unsupported directory entry: {path}")
        member = path.relative_to(root).as_posix()
        _safe_member(member)
        data = path.read_bytes()
        if member in result:
            raise CompareError(f"duplicate artifact member: {member}")
        result[member] = _Artifact(_summary(data), data)
    return result


def _zip_artifacts(path: Path) -> dict[str, _Artifact]:
    result: dict[str, _Artifact] = {}
    try:
        with zipfile.ZipFile(path, "r") as archive:
            for entry in archive.infolist():
                name = entry.filename
                is_directory = entry.is_dir() or name.endswith("/")
                checked_name = name[:-1] if is_directory else name
                _safe_member(checked_name)
                if is_directory:
                    continue
                mode = (entry.external_attr >> 16) & 0o170000
                if mode == 0o120000:
                    raise CompareError(f"symbolic-link artifact is not comparable: {name}")
                if name in result:
                    raise CompareError(f"duplicate artifact member: {name}")
                data = archive.read(entry)
                result[name] = _Artifact(_summary(data), data)
    except zipfile.BadZipFile as error:
        raise CompareError(f"invalid ZIP archive: {path}") from error
    except KeyError as error:
        raise CompareError(f"cannot read ZIP member in {path}: {error}") from error
    return result


def _load_artifacts(path: Path) -> dict[str, _Artifact]:
    if path.is_dir():
        return _directory_artifacts(path)
    if not path.is_file():
        raise CompareError(f"artifact input does not exist or is not a file/directory: {path}")
    if not zipfile.is_zipfile(path):
        raise CompareError(f"artifact input is not a ZIP archive or directory: {path}")
    return _zip_artifacts(path)


def _classification(member: str) -> str:
    path = PurePosixPath(member)
    name = path.name.lower()
    parts = {part.lower() for part in path.parts}
    if name == "sdkconfig":
        return "configuration"
    if name == "partitions.csv" or "partition_table" in parts:
        return "partition"
    if name in {"flash_args", "flasher_args.json"}:
        return "flash-layout"
    if name in {"package-info.json", "sha256sums", "build-info.txt"}:
        return "metadata"
    if name.endswith((".bin", ".elf")):
        return "firmware"
    return "other"


def inspect_artifacts(path: Path | str) -> InspectionReport:
    """Inspect one artifact directory or ZIP archive without modifying it."""

    artifact_path = Path(path).expanduser().resolve()
    artifacts = _load_artifacts(artifact_path)
    members = tuple(
        ArtifactMember(
            member=member,
            classification=_classification(member),
            summary=artifacts[member].summary,
        )
        for member in sorted(artifacts)
    )
    return InspectionReport(path=artifact_path, members=members)


def _matches(member: str, patterns: Iterable[str]) -> bool:
    return any(fnmatch.fnmatchcase(member, pattern) for pattern in patterns)


def compare_artifacts(
    left: Path | str,
    right: Path | str,
    *,
    ignore: Iterable[str] = (),
) -> CompareReport:
    """Compare a directory or ZIP archive against another one.

    Differences matching an explicit ``ignore`` glob are retained in the
    report as expected differences and do not make ``ok`` false.
    """

    left_path = Path(left).expanduser().resolve()
    right_path = Path(right).expanduser().resolve()
    patterns = tuple(str(pattern) for pattern in ignore)
    left_artifacts = _load_artifacts(left_path)
    right_artifacts = _load_artifacts(right_path)
    identical: list[str] = []
    differences: list[ArtifactDifference] = []
    ignored: list[ArtifactDifference] = []
    for member in sorted(set(left_artifacts) | set(right_artifacts)):
        left_item = left_artifacts.get(member)
        right_item = right_artifacts.get(member)
        if (
            left_item is not None
            and right_item is not None
            and left_item.summary == right_item.summary
        ):
            identical.append(member)
            continue
        difference = ArtifactDifference(
            member=member,
            status=(
                "missing_left"
                if left_item is None
                else "missing_right"
                if right_item is None
                else "different"
            ),
            classification=_classification(member),
            left=None if left_item is None else left_item.summary,
            right=None if right_item is None else right_item.summary,
        )
        (ignored if _matches(member, patterns) else differences).append(difference)
    return CompareReport(
        left=left_path,
        right=right_path,
        ignore=patterns,
        identical=tuple(identical),
        differences=tuple(differences),
        ignored=tuple(ignored),
    )
