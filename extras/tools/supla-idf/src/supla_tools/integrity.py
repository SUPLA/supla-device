"""Read-only source and partition integrity checks for producer boards."""

from __future__ import annotations

from dataclasses import dataclass
import re
from pathlib import Path

from .manifest import Manifest, Product
from .paths import PathSafetyError, existing_directory
from .versioning import VersionError, read_board_version
from .validators import PartitionEntry, ValidationError, parse_partition_table


class IntegrityError(ValueError):
    """Raised when an integrity check cannot inspect its inputs."""


@dataclass(frozen=True)
class IntegrityReport:
    """Machine-readable findings for one manifest product."""

    product: str
    target: Path
    ok: bool
    errors: tuple[str, ...] = ()
    warnings: tuple[str, ...] = ()
    details: tuple[dict[str, object], ...] = ()

    def to_dict(self) -> dict[str, object]:
        return {
            "product": self.product,
            "target": str(self.target),
            "ok": self.ok,
            "errors": list(self.errors),
            "warnings": list(self.warnings),
            "details": list(self.details),
        }


_SOURCE_SUFFIXES = frozenset({".c", ".cc", ".cpp", ".h", ".hh", ".hpp"})
_LAYOUT_PARTITIONS = ("supla_dev_data", "nvs_key", "supla_sslog")
_TARGET_RE = re.compile(
    r"set\s*\(\s*SUPLA_IDF_TARGET\s+\"?([A-Za-z0-9_.+-]+)\"?\s*\)",
    re.IGNORECASE,
)
_PROJECT_RE = re.compile(r"project\s*\(\s*([A-Za-z0-9_.+-]+)", re.IGNORECASE)
_PLAINTEXT_KEY_RE = re.compile(r"prvtkey\.pem(?!\.enc)", re.IGNORECASE)


def _add_finding(
    details: list[dict[str, object]],
    errors: list[str],
    warnings: list[str],
    *,
    severity: str,
    code: str,
    message: str,
    path: Path | None = None,
) -> None:
    finding: dict[str, object] = {
        "severity": severity,
        "code": code,
        "message": message,
    }
    if path is not None:
        finding["path"] = str(path)
    details.append(finding)
    if severity == "error":
        errors.append(message)
    elif severity == "warning":
        warnings.append(message)


def _board_path(root: Path, product: Product) -> Path:
    candidate = root / product.directory
    resolved = candidate.resolve()
    try:
        resolved.relative_to(root)
    except ValueError as error:
        raise IntegrityError(
            f"product directory escapes project checkout: {product.directory}"
        ) from error
    return resolved


def _read_source(main_dir: Path) -> str:
    chunks: list[str] = []
    for path in sorted(main_dir.rglob("*")):
        if path.is_file() and path.suffix.lower() in _SOURCE_SUFFIXES:
            try:
                chunks.append(path.read_text(encoding="utf-8"))
            except (OSError, UnicodeDecodeError):
                continue
    return "\n".join(chunks)


def _embedded(cmake: str, directive: str, relative: str) -> bool:
    pattern = rf"\b{directive}\b(?:(?!\)).)*?{re.escape(relative)}"
    return re.search(pattern, cmake, re.IGNORECASE | re.DOTALL) is not None


def _severity(strict: bool) -> str:
    return "error" if strict else "warning"


def check_integrity(
    manifest: Manifest,
    product_name: str,
    project_dir: Path | str,
    *,
    strict: bool = False,
) -> IntegrityReport:
    """Inspect one producer board without writing files or reading secrets."""

    try:
        root = existing_directory(project_dir, label="Project directory")
    except PathSafetyError as error:
        raise IntegrityError(str(error)) from error
    product = manifest.products.get(product_name)
    if product is None:
        raise IntegrityError(f"unknown product: {product_name}")
    board = _board_path(root, product)
    errors: list[str] = []
    warnings: list[str] = []
    details: list[dict[str, object]] = []

    if not board.is_dir():
        _add_finding(
            details,
            errors,
            warnings,
            severity="error",
            code="board.missing",
            message=f"board directory is missing: {board}",
            path=board,
        )
        return IntegrityReport(
            product_name,
            board,
            False,
            tuple(errors),
            tuple(warnings),
            tuple(details),
        )

    board_cmake = board / "CMakeLists.txt"
    main_dir = board / "main"
    main_cmake = main_dir / "CMakeLists.txt"
    required_files = {
        "board.cmake": board_cmake,
        "main.cmake": main_cmake,
        "partitions": board / product.partitions,
    }
    required_files.update(
        {
            f"sdkconfig.defaults[{index}]": board / path
            for index, path in enumerate(product.sdkconfig.defaults)
        }
    )
    required_files.update(
        {
            f"sdkconfig.production[{index}]": board / path
            for index, path in enumerate(product.sdkconfig.production)
        }
    )
    if product.version_file is not None:
        required_files["version_file"] = board / product.version_file
    required_files.update(
        {
            f"extra_artifacts[{index}]": board / path
            for index, path in enumerate(product.extra_artifacts)
        }
    )
    for label, path in required_files.items():
        if not path.is_file():
            _add_finding(
                details,
                errors,
                warnings,
                severity="error",
                code="file.missing",
                message=f"{label} is missing: {path}",
                path=path,
            )

    if product.version_file is not None and required_files["version_file"].is_file():
        try:
            read_board_version(board, product.version_file)
        except VersionError as error:
            _add_finding(
                details, errors, warnings, severity="error", code="version.invalid",
                message=str(error), path=required_files["version_file"],
            )

    board_cmake_text = ""
    main_cmake_text = ""
    if board_cmake.is_file():
        try:
            board_cmake_text = board_cmake.read_text(encoding="utf-8")
        except (OSError, UnicodeDecodeError) as error:
            _add_finding(
                details,
                errors,
                warnings,
                severity="error",
                code="file.unreadable",
                message=f"cannot read board CMakeLists.txt: {error}",
                path=board_cmake,
            )
    if main_cmake.is_file():
        try:
            main_cmake_text = main_cmake.read_text(encoding="utf-8")
        except (OSError, UnicodeDecodeError) as error:
            _add_finding(
                details,
                errors,
                warnings,
                severity="error",
                code="file.unreadable",
                message=f"cannot read main CMakeLists.txt: {error}",
                path=main_cmake,
            )

    target_match = _TARGET_RE.search(board_cmake_text)
    if target_match is None:
        _add_finding(
            details,
            errors,
            warnings,
            severity=_severity(strict),
            code="cmake.target_missing",
            message=f"SUPLA_IDF_TARGET is missing: {board_cmake}",
            path=board_cmake,
        )
    elif target_match.group(1) != product.target:
        _add_finding(
            details,
            errors,
            warnings,
            severity="error",
            code="cmake.target_mismatch",
            message=(
                f"SUPLA_IDF_TARGET is {target_match.group(1)}, "
                f"manifest expects {product.target}"
            ),
            path=board_cmake,
        )
    project_match = _PROJECT_RE.search(board_cmake_text)
    if project_match is not None and project_match.group(1) != product.binary:
        _add_finding(
            details,
            errors,
            warnings,
            severity="warning",
            code="cmake.project_mismatch",
            message=(
                f"CMake project is {project_match.group(1)}, "
                f"manifest binary is {product.binary}"
            ),
            path=board_cmake,
        )

    source_text = _read_source(main_dir) if main_dir.is_dir() else ""
    server_cert = main_dir / "certs/servercert.pem"
    private_key = main_dir / "certs/prvtkey.pem.enc"
    certificate_severity = "error" if product.flash_encryption else "warning"
    if server_cert.is_file() != private_key.is_file():
        _add_finding(
            details,
            errors,
            warnings,
            severity=certificate_severity,
            code="certificates.incomplete",
            message="servercert.pem and prvtkey.pem.enc must be present together",
            path=main_dir / "certs",
        )
    elif server_cert.is_file() and private_key.is_file():
        if not _embedded(main_cmake_text, "EMBED_TXTFILES", "certs/servercert.pem"):
            _add_finding(
                details,
                errors,
                warnings,
                severity=certificate_severity,
                code="cmake.server_certificate_not_embedded",
                message="main CMakeLists.txt does not embed certs/servercert.pem",
                path=main_cmake,
            )
        if not _embedded(main_cmake_text, "EMBED_FILES", "certs/prvtkey.pem.enc"):
            _add_finding(
                details,
                errors,
                warnings,
                severity=certificate_severity,
                code="cmake.private_key_not_embedded",
                message="main CMakeLists.txt does not embed certs/prvtkey.pem.enc",
                path=main_cmake,
            )
        if "setServerCertificate" not in source_text:
            _add_finding(
                details,
                errors,
                warnings,
                severity=certificate_severity,
                code="source.server_certificate_hook_missing",
                message="source does not call setServerCertificate",
                path=main_dir,
            )
    elif product.flash_encryption:
        _add_finding(
            details,
            errors,
            warnings,
            severity="error",
            code="certificates.missing",
            message="encrypted product has no complete certificate set",
            path=main_dir / "certs",
        )

    if _PLAINTEXT_KEY_RE.search(main_cmake_text) or _PLAINTEXT_KEY_RE.search(source_text):
        _add_finding(
            details,
            errors,
            warnings,
            severity="error",
            code="security.plaintext_key_reference",
            message="source or CMake references plaintext prvtkey.pem",
            path=main_dir,
        )

    for hook, label in (
        ("setAutomaticFirmwareUpdateSupported", "automatic firmware update support"),
        ("setSecurityLogger", "security logger"),
    ):
        if hook not in source_text:
            _add_finding(
                details,
                errors,
                warnings,
                severity=_severity(strict),
                code=f"source.{hook}",
                message=f"source does not configure {label}",
                path=main_dir,
            )

    partition_path = board / product.partitions
    entries: tuple[PartitionEntry, ...] = ()
    if partition_path.is_file():
        try:
            entries = parse_partition_table(partition_path)
        except ValidationError as error:
            _add_finding(
                details,
                errors,
                warnings,
                severity="error",
                code="partitions.invalid",
                message=str(error),
                path=partition_path,
            )
    if product.flash_encryption and entries:
        by_name = {entry.name: entry for entry in entries}
        for name in _LAYOUT_PARTITIONS:
            if name not in by_name:
                _add_finding(
                    details,
                    errors,
                    warnings,
                    severity="error",
                    code=f"partitions.missing_{name}",
                    message=f"encrypted product is missing partition {name}",
                    path=partition_path,
                )
        nvs_key = by_name.get("nvs_key")
        if nvs_key is not None and (
            nvs_key.partition_type.lower() != "data"
            or nvs_key.subtype.lower() != "nvs_keys"
        ):
            _add_finding(
                details,
                errors,
                warnings,
                severity="error",
                code="partitions.nvs_key_type",
                message="nvs_key must use data,nvs_keys",
                path=partition_path,
            )
        if "nvs_sec_provider" not in board_cmake_text:
            _add_finding(
                details,
                errors,
                warnings,
                severity=_severity(strict),
                code="cmake.nvs_sec_provider_not_explicit",
                message="board CMakeLists.txt does not explicitly list nvs_sec_provider",
                path=board_cmake,
            )

    return IntegrityReport(
        product_name,
        board,
        not errors,
        tuple(errors),
        tuple(warnings),
        tuple(details),
    )


def check_integrity_all(
    manifest: Manifest,
    project_dir: Path | str,
    *,
    strict: bool = False,
) -> tuple[IntegrityReport, ...]:
    """Run the same checks for every product in sorted name order."""

    return tuple(
        check_integrity(manifest, name, project_dir, strict=strict)
        for name in sorted(manifest.products)
    )
