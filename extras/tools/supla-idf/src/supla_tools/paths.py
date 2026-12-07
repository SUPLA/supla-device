"""Path validation and cleanup safety rules."""

from __future__ import annotations

from pathlib import Path


DEVICE_DATA_ARCHIVE = "main/certs/aes_key_devdata.bin.age"
DATA_ACT_REPORTS = tuple(
    f"docs/data-act/data-act_{locale}.{extension}"
    for locale in ("pl", "en")
    for extension in ("ods", "xlsx", "csv")
)
_AGE_HEADERS = (b"age-encryption.org/v1", b"-----BEGIN AGE ENCRYPTED FILE-----")


class PathSafetyError(ValueError):
    """Raised when a path is outside the permitted operation scope."""


def has_age_header(data: bytes) -> bool:
    header, _, payload = data.partition(b"\n")
    return header.rstrip(b"\r") in _AGE_HEADERS and bool(payload)


def _read_board_file(board: Path, product: str, member: str, label: str) -> tuple[Path, bytes]:
    source = board / member
    try:
        path = source.resolve()
        if not path.is_relative_to(board.resolve()):
            raise PathSafetyError(f"{product}: {label} escapes the board directory: {source}")
        if not path.is_file():
            raise PathSafetyError(f"{product}: required {label} is missing: {source}")
        return path, path.read_bytes()
    except (OSError, RuntimeError) as error:
        raise PathSafetyError(f"{product}: cannot read {label}: {source}") from error


def read_device_data_archive(board: Path, product: str) -> tuple[Path, bytes]:
    """Read the board's required encrypted device-data archive."""
    path, data = _read_board_file(board, product, DEVICE_DATA_ARCHIVE, "device-data archive")
    if not has_age_header(data):
        raise PathSafetyError(f"{product}: invalid age header in device-data archive: {board / DEVICE_DATA_ARCHIVE}")
    return path, data


def read_data_act_reports(board: Path, product: str) -> dict[str, tuple[Path, bytes]]:
    """Read the required Data Act exports for both languages."""
    reports = {}
    for member in DATA_ACT_REPORTS:
        path, data = _read_board_file(board, product, member, "Data Act report")
        if not data:
            raise PathSafetyError(f"{product}: required Data Act report is empty: {board / member}")
        reports[member] = path, data
    return reports


def bundled_supla_device(toolkit: Path = Path(__file__).resolve().parents[2]) -> Path | None:
    if toolkit.parent.name != "tools" or toolkit.parent.parent.name != "extras":
        return None
    candidate = toolkit.parent.parent.parent
    return candidate if (candidate / "src/supla/version.h").is_file() else None


def existing_directory(path: Path | str, *, label: str = "Directory") -> Path:
    """Resolve an existing directory or raise a useful error."""

    resolved = Path(path).expanduser().resolve()
    if not resolved.is_dir():
        raise PathSafetyError(f"{label} does not exist or is not a directory: {resolved}")
    return resolved


def _is_within(path: Path, parent: Path) -> bool:
    try:
        path.relative_to(parent)
    except ValueError:
        return False
    return True


def validate_output_directory(
    path: Path | str,
    *,
    project_dir: Path | str | None = None,
) -> Path:
    """Validate a build/output directory without creating or deleting it.

    Output directories must not be the filesystem root, the user's home, or a
    producer source checkout (including a child of that checkout).
    """

    resolved = Path(path).expanduser().resolve()
    home = Path.home().resolve()
    if resolved == Path(resolved.anchor):
        raise PathSafetyError(f"Refusing filesystem root as output directory: {resolved}")
    if resolved == home or _is_within(resolved, home):
        raise PathSafetyError(f"Refusing home-directory output path: {resolved}")

    if project_dir is not None:
        project = existing_directory(project_dir, label="Project directory")
        if resolved == project or _is_within(resolved, project):
            raise PathSafetyError(
                f"Output directory must be outside the project checkout: {resolved}"
            )

    if resolved.exists() and not resolved.is_dir():
        raise PathSafetyError(f"Output path is not a directory: {resolved}")
    return resolved


def validate_clean_target(
    path: Path | str,
    *,
    ownership_marker: str = ".supla-tools-owner",
) -> Path:
    """Allow cleanup only for an existing toolkit-owned directory."""

    resolved = existing_directory(path, label="Cleanup target")
    home = Path.home().resolve()
    if resolved == Path(resolved.anchor) or resolved == home or _is_within(resolved, home):
        raise PathSafetyError(f"Refusing unsafe cleanup target: {resolved}")
    marker = resolved / ownership_marker
    if not marker.is_file():
        raise PathSafetyError(f"Cleanup target is not toolkit-owned: {resolved}")
    return resolved
