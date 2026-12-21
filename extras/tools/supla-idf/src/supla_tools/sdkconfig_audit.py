"""Audit the shared target-specific ESP-IDF sdkconfig layers.

The audit is intentionally independent of a producer checkout.  Target
identity and ESP-IDF compatibility belong to the toolkit; board repositories
are allowed to contain historical defaults that are handled by the migration
normalizer used by the build workflow.
"""

from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path

from .manifest import SUPPORTED_TARGETS
from .sdkconfig import Assignment, SdkconfigError, parse_sdkconfig


_ARCHITECTURES = {
    "esp32": "xtensa",
    "esp32c2": "riscv",
    "esp32c3": "riscv",
    "esp32c6": "riscv",
}
_ARCH_SYMBOLS = {
    "xtensa": "CONFIG_IDF_TARGET_ARCH_XTENSA",
    "riscv": "CONFIG_IDF_TARGET_ARCH_RISCV",
}
_TARGET_FAMILY_SYMBOLS = {
    target: f"CONFIG_IDF_TARGET_{target.upper()}" for target in SUPPORTED_TARGETS
}
_DERIVED_SYMBOLS = frozenset({"CONFIG_IDF_FIRMWARE_CHIP_ID"})
_PROFILE_SYMBOLS = frozenset({"CONFIG_SUPLA_DISABLE_LOGS"})


@dataclass(frozen=True)
class TargetAuditFinding:
    """One deterministic target-layer audit finding."""

    severity: str
    code: str
    target: str | None
    path: str
    line: int | None
    symbol: str | None
    message: str

    def to_dict(self) -> dict[str, object]:
        return {
            "severity": self.severity,
            "code": self.code,
            "target": self.target,
            "path": self.path,
            "line": self.line,
            "symbol": self.symbol,
            "message": self.message,
        }


@dataclass(frozen=True)
class SdkconfigTargetAuditReport:
    """Result of auditing every shared target layer."""

    toolkit_dir: str
    targets: tuple[str, ...]
    files: tuple[str, ...]
    findings: tuple[TargetAuditFinding, ...]

    @property
    def ok(self) -> bool:
        return not any(item.severity == "error" for item in self.findings)

    @property
    def summary(self) -> dict[str, int]:
        result = {"targets": len(self.targets), "files": len(self.files), "errors": 0, "warnings": 0}
        for finding in self.findings:
            if finding.severity == "error":
                result["errors"] += 1
            elif finding.severity == "warning":
                result["warnings"] += 1
        return result

    def to_dict(self) -> dict[str, object]:
        return {
            "ok": self.ok,
            "toolkit_dir": self.toolkit_dir,
            "targets": list(self.targets),
            "files": list(self.files),
            "summary": self.summary,
            "findings": [item.to_dict() for item in self.findings],
        }


def _toolkit_root(toolkit_dir: Path | str | None) -> Path:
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
    root: Path,
    severity: str,
    code: str,
    target: str | None,
    path: Path,
    line: int | None = None,
    symbol: str | None = None,
    message: str,
) -> TargetAuditFinding:
    return TargetAuditFinding(
        severity=severity,
        code=code,
        target=target,
        path=_relative(path, root),
        line=line,
        symbol=symbol,
        message=message,
    )


def _latest(assignments: tuple[Assignment, ...]) -> dict[str, Assignment]:
    result: dict[str, Assignment] = {}
    for assignment in assignments:
        result[assignment.symbol] = assignment
    return result


def _audit_layer(
    *,
    root: Path,
    target: str,
    path: Path,
    common_symbols: set[str],
) -> list[TargetAuditFinding]:
    findings: list[TargetAuditFinding] = []
    try:
        assignments = parse_sdkconfig(path)
    except (SdkconfigError, OSError) as error:
        return [
            _finding(
                root=root,
                severity="error",
                code="target.parse",
                target=target,
                path=path,
                message=str(error),
            )
        ]

    seen: set[str] = set()
    for assignment in assignments:
        if assignment.symbol in seen:
            findings.append(
                _finding(
                    root=root,
                    severity="error",
                    code="target.duplicate",
                    target=target,
                    path=path,
                    line=assignment.line,
                    symbol=assignment.symbol,
                    message=f"duplicate assignment for {assignment.symbol}",
                )
            )
        seen.add(assignment.symbol)

    values = _latest(assignments)

    expected_values = {
        "CONFIG_IDF_TARGET": f'"{target}"',
        "CONFIG_IDF_TARGET_ARCH": f'"{_ARCHITECTURES[target]}"',
        _ARCH_SYMBOLS[_ARCHITECTURES[target]]: "y",
        _TARGET_FAMILY_SYMBOLS[target]: "y",
    }
    for symbol, expected in expected_values.items():
        assignment = values.get(symbol)
        if assignment is None:
            findings.append(
                _finding(
                    root=root,
                    severity="error",
                    code="target.required",
                    target=target,
                    path=path,
                    symbol=symbol,
                    message=f"missing canonical assignment {symbol}={expected}",
                )
            )
        elif assignment.value != expected:
            findings.append(
                _finding(
                    root=root,
                    severity="error",
                    code="target.value",
                    target=target,
                    path=path,
                    line=assignment.line,
                    symbol=symbol,
                    message=f"{symbol}={assignment.value}, expected {expected}",
                )
            )

    for architecture, symbol in _ARCH_SYMBOLS.items():
        assignment = values.get(symbol)
        if architecture != _ARCHITECTURES[target] and assignment is not None and assignment.value == "y":
            findings.append(
                _finding(
                    root=root,
                    severity="error",
                    code="target.architecture_leak",
                    target=target,
                    path=path,
                    line=assignment.line,
                    symbol=symbol,
                    message=f"{symbol}=y is incompatible with target {target}",
                )
            )
    for other_target, symbol in _TARGET_FAMILY_SYMBOLS.items():
        if other_target == target:
            continue
        assignment = values.get(symbol)
        if assignment is not None and assignment.value == "y":
            findings.append(
                _finding(
                    root=root,
                    severity="error",
                    code="target.family_leak",
                    target=target,
                    path=path,
                    line=assignment.line,
                    symbol=symbol,
                    message=f"{symbol}=y belongs to target {other_target}",
                )
            )

    for assignment in assignments:
        symbol = assignment.symbol
        if symbol in common_symbols:
            findings.append(
                _finding(
                    root=root,
                    severity="error",
                    code="target.duplicate_common",
                    target=target,
                    path=path,
                    line=assignment.line,
                    symbol=symbol,
                    message=f"{symbol} is owned by sdkconfig/common.defaults; keep it out of target layers",
                )
            )
        if symbol in _PROFILE_SYMBOLS:
            findings.append(
                _finding(
                    root=root,
                    severity="error",
                    code="target.profile_symbol",
                    target=target,
                    path=path,
                    line=assignment.line,
                    symbol=symbol,
                    message=f"{symbol} belongs to a profile layer, not a target layer",
                )
            )
        if symbol in _DERIVED_SYMBOLS:
            findings.append(
                _finding(
                    root=root,
                    severity="error",
                    code="target.derived_symbol",
                    target=target,
                    path=path,
                    line=assignment.line,
                    symbol=symbol,
                    message=f"{symbol} is derived by ESP-IDF from IDF_TARGET and must not be copied into target defaults",
                )
            )
        if symbol.startswith("CONFIG_ESP32_XTAL_FREQ"):
            findings.append(
                _finding(
                    root=root,
                    severity="error",
                    code="target.legacy_xtal_alias",
                    target=target,
                    path=path,
                    line=assignment.line,
                    symbol=symbol,
                    message=f"{symbol} is an ESP32 compatibility alias; use the canonical CONFIG_XTAL_FREQ* symbol",
                )
            )
        if symbol == "CONFIG_ESP32_WIFI_STATIC_RX_BUFFER_NUM":
            findings.append(
                _finding(
                    root=root,
                    severity="error",
                    code="target.legacy_wifi_alias",
                    target=target,
                    path=path,
                    line=assignment.line,
                    symbol=symbol,
                    message="use canonical CONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM",
                )
            )

    if target == "esp32c2":
        xtal_choice = values.get("CONFIG_XTAL_FREQ_26")
        xtal_value = values.get("CONFIG_XTAL_FREQ")
        if xtal_choice is None or xtal_choice.value != "y":
            findings.append(
                _finding(
                    root=root,
                    severity="error",
                    code="target.c2_xtal_choice",
                    target=target,
                    path=path,
                    line=None if xtal_choice is None else xtal_choice.line,
                    symbol="CONFIG_XTAL_FREQ_26",
                    message="ESP32-C2 shared defaults must explicitly select the 26 MHz crystal",
                )
            )
        if xtal_value is None or xtal_value.value != "26":
            findings.append(
                _finding(
                    root=root,
                    severity="error",
                    code="target.c2_xtal_value",
                    target=target,
                    path=path,
                    line=None if xtal_value is None else xtal_value.line,
                    symbol="CONFIG_XTAL_FREQ",
                    message="ESP32-C2 shared defaults must resolve CONFIG_XTAL_FREQ=26",
                )
            )

    return findings


def _audit_auxiliary_layer(
    *,
    root: Path,
    target: str,
    path: Path,
    common_symbols: set[str],
) -> list[TargetAuditFinding]:
    """Audit an optional target production layer without target identity rules."""

    try:
        assignments = parse_sdkconfig(path)
    except (SdkconfigError, OSError) as error:
        return [
            _finding(
                root=root,
                severity="error",
                code="target.parse",
                target=target,
                path=path,
                message=str(error),
            )
        ]
    findings: list[TargetAuditFinding] = []
    seen: set[str] = set()
    for assignment in assignments:
        symbol = assignment.symbol
        if symbol in seen:
            findings.append(
                _finding(
                    root=root,
                    severity="error",
                    code="target.duplicate",
                    target=target,
                    path=path,
                    line=assignment.line,
                    symbol=symbol,
                    message=f"duplicate assignment for {symbol}",
                )
            )
        seen.add(symbol)
        if symbol in common_symbols or symbol in _PROFILE_SYMBOLS or symbol in _DERIVED_SYMBOLS:
            findings.append(
                _finding(
                    root=root,
                    severity="error",
                    code="target.ownership",
                    target=target,
                    path=path,
                    line=assignment.line,
                    symbol=symbol,
                    message=f"{symbol} is not allowed in a target production layer",
                )
            )
        if symbol.startswith("CONFIG_ESP32_XTAL_FREQ"):
            findings.append(
                _finding(
                    root=root,
                    severity="error",
                    code="target.legacy_xtal_alias",
                    target=target,
                    path=path,
                    line=assignment.line,
                    symbol=symbol,
                    message=f"{symbol} is an ESP32 compatibility alias; use the canonical CONFIG_XTAL_FREQ* symbol",
                )
            )
        if symbol == "CONFIG_ESP32_WIFI_STATIC_RX_BUFFER_NUM":
            findings.append(
                _finding(
                    root=root,
                    severity="error",
                    code="target.legacy_wifi_alias",
                    target=target,
                    path=path,
                    line=assignment.line,
                    symbol=symbol,
                    message="use canonical CONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM",
                )
            )
    return findings


def audit_target_layers(toolkit_dir: Path | str | None = None) -> SdkconfigTargetAuditReport:
    """Audit all shared target defaults without reading producer checkouts."""

    root = _toolkit_root(toolkit_dir)
    sdkconfig_root = root / "sdkconfig"
    targets_root = sdkconfig_root / "targets"
    target_names = tuple(sorted(SUPPORTED_TARGETS))
    findings: list[TargetAuditFinding] = []
    files: list[str] = []

    common_path = sdkconfig_root / "common.defaults"
    try:
        common_symbols = {item.symbol for item in parse_sdkconfig(common_path)}
    except (SdkconfigError, OSError) as error:
        common_symbols = set()
        findings.append(
            _finding(
                root=root,
                severity="error",
                code="common.parse",
                target=None,
                path=common_path,
                message=str(error),
            )
        )

    for target in target_names:
        path = targets_root / f"{target}.defaults"
        files.append(_relative(path, root))
        if not path.is_file():
            findings.append(
                _finding(
                    root=root,
                    severity="error",
                    code="target.missing",
                    target=target,
                    path=path,
                    message=f"shared target defaults do not exist: {path}",
                )
            )
        else:
            findings.extend(
                _audit_layer(
                    root=root,
                    target=target,
                    path=path,
                    common_symbols=common_symbols,
                )
            )
        production_path = targets_root / f"{target}.prod.defaults"
        if production_path.is_file():
            files.append(_relative(production_path, root))
            findings.extend(
                _audit_auxiliary_layer(
                    root=root,
                    target=target,
                    path=production_path,
                    common_symbols=common_symbols,
                )
            )

    if targets_root.is_dir():
        for path in sorted(targets_root.glob("*.defaults")):
            if path.name.endswith(".prod.defaults"):
                continue
            if path.name not in {f"{target}.defaults" for target in target_names}:
                findings.append(
                    _finding(
                        root=root,
                        severity="error",
                        code="target.unexpected_file",
                        target=None,
                        path=path,
                        message="target defaults file is not listed in the supported target contract",
                    )
                )

    findings.sort(
        key=lambda item: (
            item.path,
            -1 if item.line is None else item.line,
            item.code,
            "" if item.symbol is None else item.symbol,
        )
    )
    return SdkconfigTargetAuditReport(
        toolkit_dir=_relative(root, Path.cwd().resolve())
        if root != Path.cwd().resolve()
        else ".",
        targets=target_names,
        files=tuple(files),
        findings=tuple(findings),
    )
