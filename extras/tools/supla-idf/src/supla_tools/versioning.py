"""Resolve package versions from SUPLA and board version sources."""

from __future__ import annotations

from dataclasses import dataclass
import os
from pathlib import Path
import re
from typing import Mapping

from .manifest import Manifest
from .paths import PathSafetyError, bundled_supla_device, existing_directory


class VersionError(ValueError):
    """Raised when a package version cannot be resolved safely."""


_BOARD_VERSION_RE = re.compile(r"^(.+)_v([0-9]+)$")
_BOARD_SW_VERSION_RE = re.compile(r"^(.+_sw)_([0-9]+)$")
_SUPLA_VERSION_RE = re.compile(r"^\s*#define\s+SUPLA_SHORT_VERSION\s+\"([^\"]+)\"")
_PACKAGE_VERSION_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._-]*$")


@dataclass(frozen=True)
class VersionResolution:
    """A package version and the source values used to produce it."""

    product: str
    package_version: str
    supla_version: str
    board_version_raw: str
    board_version_prefix: str
    board_version_number: int
    project_dir: Path
    board_dir: Path
    supla_device_dir: Path
    supla_version_file: Path
    board_version_file: Path

    @classmethod
    def from_build_metadata(cls, value: object) -> VersionResolution:
        if not isinstance(value, dict):
            raise VersionError("invalid version resolution in build-plan.json")
        try:
            return cls(
                **{name: value[name] for name in (
                    "product", "package_version", "supla_version", "board_version_raw",
                    "board_version_prefix", "board_version_number",
                )},
                **{name: Path(value[name]) for name in (
                    "project_dir", "board_dir", "supla_device_dir", "supla_version_file", "board_version_file",
                )},
            )
        except (KeyError, TypeError) as error:
            raise VersionError("invalid version resolution in build-plan.json") from error

    def to_dict(self) -> dict[str, object]:
        return {
            "product": self.product,
            "package_version": self.package_version,
            "supla_version": self.supla_version,
            "board_version_raw": self.board_version_raw,
            "board_version_prefix": self.board_version_prefix,
            "board_version_number": self.board_version_number,
            "project_dir": str(self.project_dir),
            "board_dir": str(self.board_dir),
            "supla_device_dir": str(self.supla_device_dir),
            "supla_version_file": str(self.supla_version_file),
            "board_version_file": str(self.board_version_file),
        }


def _inside(root: Path, relative: str, label: str) -> Path:
    root_resolved = root.resolve()
    path = (root / relative).resolve()
    try:
        path.relative_to(root_resolved)
    except ValueError as error:
        raise VersionError(f"{label} escapes its project directory: {relative}") from error
    if not path.is_file():
        raise VersionError(f"{label} does not exist: {path}")
    return path


def read_supla_version(path: Path) -> str:
    try:
        lines = path.read_text(encoding="utf-8").splitlines()
    except OSError as error:
        raise VersionError(f"cannot read SUPLA version file: {path}: {error}") from error
    for line in lines:
        match = _SUPLA_VERSION_RE.match(line)
        if match:
            version = match.group(1)
            if not _PACKAGE_VERSION_RE.fullmatch(version):
                raise VersionError(f"unsupported SUPLA version: {version!r}")
            return version
    raise VersionError(f"SUPLA_SHORT_VERSION was not found in {path}")


def read_board_version(board: Path, version_file: str) -> tuple[str, str, int]:
    """Read one build identifier that fits esp_app_desc_t.version including NUL."""
    path = _inside(board, version_file, "board version file")
    try:
        raw = path.read_text(encoding="utf-8").removesuffix("\n")
    except (OSError, UnicodeDecodeError) as error:
        raise VersionError(f"cannot read board version file: {path}: {error}") from error
    match = _BOARD_VERSION_RE.fullmatch(raw) or _BOARD_SW_VERSION_RE.fullmatch(raw)
    if not match or len(raw) >= 32 or any(not "!" <= char <= "~" for char in raw):
        raise VersionError(
            f"invalid board version in {path}: {raw!r}; expected <prefix>_vNN or "
            "<prefix>_sw_NN using up to 31 printable ASCII characters without whitespace"
        )
    prefix, digits = match.groups()
    return raw, prefix, int(digits, 10)


def _supla_device_path(
    supplied: Path | str | None,
    environment: Mapping[str, str],
) -> Path:
    candidate: Path | str | None = supplied
    if candidate is None:
        candidate = environment.get("SUPLA_DEVICE_PATH") or bundled_supla_device()
    if not candidate:
        raise VersionError("SUPLA_DEVICE_PATH is required; pass --supla-device-dir")
    try:
        return existing_directory(candidate, label="supla-device directory")
    except PathSafetyError as error:
        raise VersionError(str(error)) from error


def resolve_package_version(
    manifest: Manifest,
    product_name: str,
    project_dir: Path | str,
    *,
    supla_device_dir: Path | str | None = None,
    environment: Mapping[str, str] | None = None,
) -> VersionResolution:
    """Resolve ``SUPLA_SHORT_VERSION`` plus a normalized board ``_vNN`` suffix."""

    product = manifest.products.get(product_name)
    if product is None:
        raise VersionError(f"unknown product: {product_name}")
    try:
        project = existing_directory(project_dir, label="Project directory")
    except PathSafetyError as error:
        raise VersionError(str(error)) from error
    board = project / product.directory
    if not board.is_dir():
        raise VersionError(f"board directory does not exist: {board}")
    if product.version_file is None:
        raise VersionError(f"product {product_name} does not define a version_file")
    board_raw, board_prefix, board_number = read_board_version(board, product.version_file)
    values = dict(os.environ if environment is None else environment)
    supla_device = _supla_device_path(supla_device_dir, values)
    supla_version_file = _inside(
        supla_device / "src/supla", "version.h", "SUPLA version file"
    )
    supla_version = read_supla_version(supla_version_file)
    package_version = f"{supla_version}_v{board_number}"
    if not _PACKAGE_VERSION_RE.fullmatch(package_version):
        raise VersionError(f"unsupported resolved package version: {package_version!r}")
    return VersionResolution(
        product=product_name,
        package_version=package_version,
        supla_version=supla_version,
        board_version_raw=board_raw,
        board_version_prefix=board_prefix,
        board_version_number=board_number,
        project_dir=project,
        board_dir=board,
        supla_device_dir=supla_device,
        supla_version_file=supla_version_file,
        board_version_file=(board / product.version_file).resolve(),
    )
