"""Audit every device and profile against the shared sdkconfig plan.

This is the device-level companion to :mod:`sdkconfig_audit`.  It reads only
manifest-listed files from producer checkouts, discovers conventional boards
without manifests, and treats known historical assignments as normalization
findings instead of requesting source edits.
"""

from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path
import re

from .project import project_inputs
from .manifest import ManifestError, SUPPORTED_TARGETS, load_manifest
from .sdkconfig import Assignment, Layer, SdkconfigError, lint_plan, parse_sdkconfig, resolve_plan
from .sdkconfig_normalize import NormalizationChange, normalize_plan


_ARCHITECTURE_SYMBOLS = frozenset(
    {
        "CONFIG_IDF_TARGET_ARCH",
        "CONFIG_IDF_TARGET_ARCH_XTENSA",
        "CONFIG_IDF_TARGET_ARCH_RISCV",
    }
)
_TARGET_SYMBOLS = frozenset(
    {
        "CONFIG_IDF_TARGET",
        "CONFIG_IDF_FIRMWARE_CHIP_ID",
        "CONFIG_IDF_TARGET_ESP32",
        "CONFIG_IDF_TARGET_ESP32C2",
        "CONFIG_IDF_TARGET_ESP32C3",
        "CONFIG_IDF_TARGET_ESP32C6",
    }
)
_NORMALIZED_SYMBOLS = frozenset(
    {
        "CONFIG_IDF_CMAKE",
        "CONFIG_IDF_FIRMWARE_CHIP_ID",
        "CONFIG_MBEDTLS_BIGNUM_C",
        "CONFIG_SUPLA_DISABLE_LOGS",
        "CONFIG_ESP32_WIFI_STATIC_RX_BUFFER_NUM",
    }
)
_TARGET_RE = re.compile(r"^set\s*\(\s*SUPLA_IDF_TARGET\s+[\"']?([A-Za-z0-9]+)")


@dataclass(frozen=True)
class DeviceAuditFinding:
    """One product/profile finding."""

    severity: str
    code: str
    repository: str
    product: str | None
    profile: str | None
    path: str | None
    line: int | None
    symbol: str | None
    message: str

    def to_dict(self) -> dict[str, object]:
        return {
            "severity": self.severity,
            "code": self.code,
            "repository": self.repository,
            "product": self.product,
            "profile": self.profile,
            "path": self.path,
            "line": self.line,
            "symbol": self.symbol,
            "message": self.message,
        }


@dataclass(frozen=True)
class SdkconfigDeviceAuditReport:
    """Deterministic audit of all products and profiles in a manifest catalog."""

    toolkit_dir: str
    catalog_dir: str
    project_dir: str
    manifests: tuple[str, ...]
    products: int
    profiles: int
    unmanifested: int
    findings: tuple[DeviceAuditFinding, ...]

    @property
    def ok(self) -> bool:
        return not any(item.severity == "error" for item in self.findings)

    @property
    def summary(self) -> dict[str, int]:
        result = {
            "manifests": len(self.manifests),
            "products": self.products,
            "profiles": self.profiles,
            "unmanifested": self.unmanifested,
            "errors": 0,
            "warnings": 0,
            "normalized": 0,
        }
        for finding in self.findings:
            if finding.severity == "error":
                result["errors"] += 1
            elif finding.severity == "warning":
                result["warnings"] += 1
            elif finding.severity == "normalized":
                result["normalized"] += 1
        return result

    def to_dict(self) -> dict[str, object]:
        return {
            "ok": self.ok,
            "toolkit_dir": self.toolkit_dir,
            "catalog_dir": self.catalog_dir,
            "project_dir": self.project_dir,
            "manifests": list(self.manifests),
            "products": self.products,
            "profiles": self.profiles,
            "summary": self.summary,
            "findings": [item.to_dict() for item in self.findings],
        }


def _root(toolkit_dir: Path | str | None) -> Path:
    if toolkit_dir is not None:
        return Path(toolkit_dir).expanduser().resolve()
    return Path(__file__).resolve().parents[2]


def _relative(path: Path, root: Path) -> str:
    try:
        return path.relative_to(root).as_posix()
    except ValueError:
        return path.as_posix()


def _finding(
    *,
    severity: str,
    code: str,
    repository: str,
    product: str | None,
    profile: str | None,
    path: Path | None,
    root: Path,
    line: int | None = None,
    symbol: str | None = None,
    message: str,
) -> DeviceAuditFinding:
    return DeviceAuditFinding(
        severity=severity,
        code=code,
        repository=repository,
        product=product,
        profile=profile,
        path=None if path is None else _relative(path, root),
        line=line,
        symbol=symbol,
        message=message,
    )


def _board_layer_findings(
    *,
    layer: Layer,
    repository: str,
    product: str,
    profile: str | None,
    target: str,
    root: Path,
    normalize_target_mismatch: bool = False,
) -> list[DeviceAuditFinding]:
    findings: list[DeviceAuditFinding] = []
    for assignment in layer.assignments:
        symbol = assignment.symbol
        if symbol == "CONFIG_IDF_TARGET" and assignment.value != f'"{target}"':
            findings.append(
                _finding(
                    severity="normalized" if normalize_target_mismatch else "error",
                    code=(
                        "device.target_metadata_normalized"
                        if normalize_target_mismatch
                        else "device.target_mismatch"
                    ),
                    repository=repository,
                    product=product,
                    profile=profile,
                    path=assignment.source,
                    root=root,
                    line=assignment.line,
                    symbol=symbol,
                    message=(
                        f"normalize stale producer target {symbol}={assignment.value}; "
                        f"inferred target {target} is authoritative"
                        if normalize_target_mismatch
                        else f"producer board sets {symbol}={assignment.value}, manifest requires {target}"
                    ),
                )
            )
            continue
        if symbol in _ARCHITECTURE_SYMBOLS or symbol in _TARGET_SYMBOLS or symbol in _NORMALIZED_SYMBOLS:
            if symbol in _ARCHITECTURE_SYMBOLS:
                message = f"normalize producer architecture assignment {symbol}={assignment.value}; manifest target {target} owns architecture"
                code = "device.architecture_normalized"
            elif symbol in _TARGET_SYMBOLS:
                message = f"normalize producer target metadata {symbol}={assignment.value}; toolkit target contract is authoritative"
                code = "device.target_metadata_normalized"
            elif symbol == "CONFIG_MBEDTLS_BIGNUM_C":
                message = "remove obsolete CONFIG_MBEDTLS_BIGNUM_C from the effective IDF 6 input"
                code = "device.obsolete_symbol_normalized"
            elif symbol == "CONFIG_SUPLA_DISABLE_LOGS":
                message = "move profile-owned CONFIG_SUPLA_DISABLE_LOGS out of the producer board layer"
                code = "device.profile_symbol_normalized"
            elif symbol == "CONFIG_IDF_CMAKE":
                message = "remove duplicate CONFIG_IDF_CMAKE; it is owned by the shared common layer"
                code = "device.common_symbol_normalized"
            else:
                message = f"normalize legacy alias {symbol} in the external generated layer"
                code = "device.alias_normalized"
            findings.append(
                _finding(
                    severity="normalized",
                    code=code,
                    repository=repository,
                    product=product,
                    profile=profile,
                    path=assignment.source,
                    root=root,
                    line=assignment.line,
                    symbol=symbol,
                    message=message,
                )
            )
        elif symbol.startswith("CONFIG_ESP32_XTAL_FREQ"):
            findings.append(
                _finding(
                    severity="normalized",
                    code="device.alias_normalized",
                    repository=repository,
                    product=product,
                    profile=profile,
                    path=assignment.source,
                    root=root,
                    line=assignment.line,
                    symbol=symbol,
                    message=f"normalize legacy alias {symbol} in the external generated layer",
                )
            )
    return findings


def _lint_findings(
    *,
    errors: tuple[str, ...],
    warnings: tuple[str, ...],
    repository: str,
    product: str,
    profile: str,
    target: str,
    root: Path,
) -> list[DeviceAuditFinding]:
    findings: list[DeviceAuditFinding] = []
    for message in errors:
        if "CONFIG_IDF_TARGET_ARCH" in message and "expected" in message:
            findings.append(
                _finding(
                    severity="normalized",
                    code="device.architecture_normalized",
                    repository=repository,
                    product=product,
                    profile=profile,
                    path=None,
                    root=root,
                    symbol="CONFIG_IDF_TARGET_ARCH",
                    message=f"external target normalization will enforce the {target} architecture: {message}",
                )
            )
        else:
            findings.append(
                _finding(
                    severity="error",
                    code="device.plan_invariant",
                    repository=repository,
                    product=product,
                    profile=profile,
                    path=None,
                    root=root,
                    message=message,
                )
            )
    for message in warnings:
        findings.append(
            _finding(
                severity="warning",
                code="device.override_review",
                repository=repository,
                product=product,
                profile=profile,
                path=None,
                root=root,
                message=message,
            )
        )
    return findings


def _normalization_findings(
    *,
    changes: tuple[NormalizationChange, ...],
    repository: str,
    product: str,
    profile: str,
    root: Path,
) -> list[DeviceAuditFinding]:
    """Expose generated-layer changes without failing the device audit."""

    return [
        _finding(
            severity="normalized",
            code="device.duplicate_normalized",
            repository=repository,
            product=product,
            profile=profile,
            path=change.source,
            root=root,
            line=change.line,
            symbol=change.symbol,
            message=f"{change.symbol}: {change.reason}",
        )
        for change in changes
        if "duplicate assignment" in change.reason
    ]


def _latest(assignments: tuple[Assignment, ...]) -> dict[str, Assignment]:
    values: dict[str, Assignment] = {}
    for assignment in assignments:
        values[assignment.symbol] = assignment
    return values


def _cmake_target(path: Path) -> str | None:
    """Read an active SUPLA_IDF_TARGET assignment from a board CMake file."""

    try:
        lines = path.read_text(encoding="utf-8").splitlines()
    except OSError:
        return None
    for raw_line in lines:
        line = raw_line.strip()
        if not line or line.startswith("#"):
            continue
        match = _TARGET_RE.match(line)
        if match is not None:
            return match.group(1)
    return None


def _unmanifested_findings(
    *,
    repository: str,
    board: Path,
    root: Path,
    require_manifest: bool,
) -> list[DeviceAuditFinding]:
    """Audit a conventional ESP-IDF board that has no manifest entry yet."""

    findings = [
        _finding(
            severity="error" if require_manifest else "warning",
            code="device.manifest_missing",
            repository=repository,
            product=board.name,
            profile=None,
            path=board,
            root=root,
            message="ESP-IDF board is not represented by a manifest product; add it before shared CI",
        )
    ]
    defaults = board / "sdkconfig.defaults"
    try:
        assignments = parse_sdkconfig(defaults)
    except (SdkconfigError, OSError) as error:
        findings.append(
            _finding(
                severity="error",
                code="device.defaults_parse",
                repository=repository,
                product=board.name,
                profile=None,
                path=defaults,
                root=root,
                message=str(error),
            )
        )
        return findings

    values = _latest(assignments)
    default_target = values.get("CONFIG_IDF_TARGET")
    target_from_defaults: str | None = (
        default_target.value.strip('"')
        if default_target is not None
        else None
    )
    target_from_cmake: str | None = _cmake_target(board / "CMakeLists.txt")
    if target_from_defaults is not None and target_from_cmake is not None and target_from_defaults != target_from_cmake:
        findings.append(
            _finding(
                severity="error",
                code="device.target_source_conflict",
                repository=repository,
                product=board.name,
                profile=None,
                path=defaults,
                root=root,
                line=None if default_target is None else default_target.line,
                symbol="CONFIG_IDF_TARGET",
                message=f"sdkconfig.defaults selects {target_from_defaults}, CMake selects {target_from_cmake}",
            )
        )
    target: str | None = target_from_defaults or target_from_cmake
    if target is None or target not in SUPPORTED_TARGETS:
        findings.append(
            _finding(
                severity="warning",
                code="device.target_unknown",
                repository=repository,
                product=board.name,
                profile=None,
                path=defaults,
                root=root,
                line=None if default_target is None else default_target.line,
                symbol="CONFIG_IDF_TARGET",
                message="target is not declared in sdkconfig.defaults or active CMake; manifest decision is required",
            )
        )
        return findings
    assert target is not None

    findings.extend(
        _board_layer_findings(
            layer=Layer("discovered-board", defaults, assignments),
            repository=repository,
            product=board.name,
            profile=None,
            target=target,
            root=root,
            normalize_target_mismatch=target_from_defaults is not None,
        )
    )
    for production in sorted(board.glob("sdkconfig.prod*")):
        if not production.is_file():
            continue
        try:
            production_assignments = parse_sdkconfig(production)
        except (SdkconfigError, OSError) as error:
            findings.append(
                _finding(
                    severity="error",
                    code="device.production_parse",
                    repository=repository,
                    product=board.name,
                    profile=None,
                    path=production,
                    root=root,
                    message=str(error),
                )
            )
            continue
        findings.extend(
            _board_layer_findings(
                layer=Layer("discovered-production", production, production_assignments),
                repository=repository,
                product=board.name,
                profile=None,
                target=target,
                root=root,
                normalize_target_mismatch=target_from_defaults is not None,
            )
        )
    return findings


def audit_devices(
    *,
    manifest_dir: Path | str | None = None,
    manifest_path: Path | str | None = None,
    project_dir: Path | str | None = None,
    toolkit_dir: Path | str | None = None,
    require_manifests: bool = False,
) -> SdkconfigDeviceAuditReport:
    """Audit manifests and conventional boards in one explicitly selected project."""

    root = _root(toolkit_dir)
    try:
        project, paths = project_inputs(
            project_dir=Path(project_dir) if project_dir is not None else None,
            manifest=Path(manifest_path) if manifest_path is not None else None,
            manifest_dir=Path(manifest_dir) if manifest_dir is not None else None,
        )
        if project is None:
            raise ManifestError("project directory could not be inferred; use --project-dir")
    except (ManifestError, OSError) as error:
        return SdkconfigDeviceAuditReport(
            toolkit_dir=str(root), catalog_dir=str(manifest_dir or ""), project_dir=str(project_dir or ""),
            manifests=(), products=0, profiles=0, unmanifested=0,
            findings=(_finding(severity="error", code="project.inputs", repository="", product=None,
                               profile=None, path=None, root=root, message=str(error)),),
        )
    catalog = Path(manifest_dir).resolve() if manifest_dir is not None else (
        paths[0].parent if manifest_path is not None else project / "catalog/vendors"
    )
    findings: list[DeviceAuditFinding] = []
    manifests: list[str] = []
    product_count = 0
    profile_count = 0
    unmanifested_count = 0
    covered_boards: set[str] = set()
    if not paths:
        findings.append(
            _finding(
                severity="error",
                code="catalog.missing",
                repository="",
                product=None,
                profile=None,
                path=catalog,
                root=root,
                message=f"manifest catalog does not contain JSON files: {catalog}",
            )
        )
    for manifest_path in paths:
        manifests.append(_relative(manifest_path, root))
        try:
            manifest = load_manifest(manifest_path)
        except (ManifestError, OSError) as error:
            findings.append(
                _finding(
                    severity="error",
                    code="manifest.parse",
                    repository=manifest_path.stem,
                    product=None,
                    profile=None,
                    path=manifest_path,
                    root=root,
                    message=str(error),
                )
            )
            continue
        repository = manifest.repository
        for product in manifest.products.values():
            covered_boards.add(product.directory)
        product_count += len(manifest.products)
        for validation_error in manifest.validate_project(project):
            findings.append(
                _finding(
                    severity="error", code="manifest.project_file", repository=repository,
                    product=None, profile=None, path=project, root=root, message=validation_error,
                )
            )
        for product_name, product in sorted(manifest.products.items()):
            for profile in product.profiles:
                profile_count += 1
                try:
                    plan = resolve_plan(
                        manifest,
                        product_name,
                        project,
                        profile=profile,
                        toolkit_dir=root / "sdkconfig",
                    )
                except SdkconfigError as sdkconfig_error:
                    findings.append(
                        _finding(
                            severity="error",
                            code="device.plan",
                            repository=repository,
                            product=product_name,
                            profile=profile,
                            path=project / product.directory,
                            root=root,
                            message=str(sdkconfig_error),
                        )
                    )
                    continue
                raw_plan = plan
                normalization = normalize_plan(raw_plan)
                plan = normalization.plan
                lint = lint_plan(plan)
                findings.extend(
                    _lint_findings(
                        errors=lint.errors,
                        warnings=lint.warnings,
                        repository=repository,
                        product=product_name,
                        profile=profile,
                        target=product.target,
                        root=root,
                    )
                )
                findings.extend(
                    _normalization_findings(
                        changes=normalization.changes,
                        repository=repository,
                        product=product_name,
                        profile=profile,
                        root=root,
                    )
                )
                for layer in raw_plan.layers:
                    if layer.name.startswith("board-"):
                        findings.extend(
                            _board_layer_findings(
                                layer=layer,
                                repository=repository,
                                product=product_name,
                                profile=profile,
                                target=product.target,
                                root=root,
                                normalize_target_mismatch=True,
                            )
                        )
    
    repository = project.name
    for board in sorted(project.iterdir()):
        if (
            not board.is_dir()
            or board.name == "board_template"
            or board.name in covered_boards
            or not (board / "CMakeLists.txt").is_file()
            or not (board / "sdkconfig.defaults").is_file()
        ):
            continue
        unmanifested_count += 1
        findings.extend(
            _unmanifested_findings(
                repository=repository,
                board=board,
                root=root,
                require_manifest=require_manifests,
            )
        )

    findings.sort(
        key=lambda item: (
            item.repository,
            "" if item.product is None else item.product,
            "" if item.profile is None else item.profile,
            "" if item.path is None else item.path,
            -1 if item.line is None else item.line,
            item.code,
            "" if item.symbol is None else item.symbol,
        )
    )
    return SdkconfigDeviceAuditReport(
        toolkit_dir=_relative(root, Path.cwd().resolve())
        if root != Path.cwd().resolve()
        else ".",
        catalog_dir=_relative(catalog, root),
        project_dir=_relative(project, root),
        manifests=tuple(manifests),
        products=product_count,
        profiles=profile_count,
        unmanifested=unmanifested_count,
        findings=tuple(findings),
    )
