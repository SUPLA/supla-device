"""Resolve and inspect layered ESP-IDF sdkconfig defaults.

The resolver is deliberately a planning tool.  It never writes a board
checkout or invokes ESP-IDF; the resulting ordered files can be passed to
``SDKCONFIG_DEFAULTS`` by a board build.
"""

from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path
import re
from typing import Mapping

from .manifest import Manifest, SUPPORTED_PROFILES


CONFIG_SYMBOL_RE = re.compile(r"^CONFIG_[A-Z0-9_]+$")
_ASSIGNMENT_RE = re.compile(r"^(CONFIG_[A-Z0-9_]+)=(.*)$")
_UNSET_RE = re.compile(r"^#\s*(CONFIG_[A-Z0-9_]+)\s+is not set\s*$")


class SdkconfigError(ValueError):
    """Raised when sdkconfig layers cannot be resolved safely."""


@dataclass(frozen=True)
class Assignment:
    """One parsed Kconfig assignment."""

    symbol: str
    value: str
    line: int
    source: Path

    def to_dict(self) -> dict[str, object]:
        return {
            "symbol": self.symbol,
            "value": self.value,
            "line": self.line,
            "source": str(self.source),
        }


@dataclass(frozen=True)
class Layer:
    """An ordered input file and its assignments."""

    name: str
    path: Path
    assignments: tuple[Assignment, ...]

    def to_dict(self) -> dict[str, object]:
        return {
            "name": self.name,
            "path": str(self.path),
            "assignments": [assignment.to_dict() for assignment in self.assignments],
        }


@dataclass(frozen=True)
class SdkconfigPlan:
    """A reproducible sdkconfig layer plan and its final symbol values."""

    product: str
    target: str
    profile: str
    flash_encryption: bool
    layers: tuple[Layer, ...]
    resolved: Mapping[str, str]
    occurrences: Mapping[str, tuple[Assignment, ...]]
    production_omit_symbols: tuple[str, ...] = ()

    def to_dict(self) -> dict[str, object]:
        return {
            "product": self.product,
            "target": self.target,
            "profile": self.profile,
            "flash_encryption": self.flash_encryption,
            "production_omit_symbols": list(self.production_omit_symbols),
            "layers": [layer.to_dict() for layer in self.layers],
            "resolved": dict(sorted(self.resolved.items())),
            "overrides": {
                symbol: [assignment.to_dict() for assignment in values]
                for symbol, values in sorted(self.occurrences.items())
                if len(values) > 1
            },
        }


@dataclass(frozen=True)
class SdkconfigLint:
    """Lint findings for an sdkconfig plan."""

    errors: tuple[str, ...]
    warnings: tuple[str, ...]
    infos: tuple[str, ...] = ()

    @property
    def ok(self) -> bool:
        return not self.errors

    def to_dict(self) -> dict[str, object]:
        return {
            "ok": self.ok,
            "errors": list(self.errors),
            "warnings": list(self.warnings),
            "info": list(self.infos),
        }


def parse_sdkconfig(path: Path | str) -> tuple[Assignment, ...]:
    """Parse assignments from a Kconfig defaults file.

    Unsupported comments are ignored, while non-comment lines that look like
    malformed assignments are rejected.  Values are kept as text because
    ESP-IDF accepts strings, numbers, booleans and hexadecimal values.
    """

    source = Path(path).expanduser().resolve()
    try:
        content = source.read_text(encoding="utf-8")
    except FileNotFoundError as error:
        raise SdkconfigError(f"sdkconfig layer does not exist: {source}") from error
    return parse_sdkconfig_text(content, source=source)


def parse_sdkconfig_text(content: str, *, source: Path) -> tuple[Assignment, ...]:
    """Parse an in-memory configuration and keep its source in diagnostics."""
    assignments: list[Assignment] = []
    for line_number, raw_line in enumerate(content.splitlines(), start=1):
        line = raw_line.strip()
        if not line:
            continue
        unset = _UNSET_RE.fullmatch(line)
        if unset:
            assignments.append(Assignment(unset.group(1), "n", line_number, source))
            continue
        if line.startswith("#"):
            continue
        match = _ASSIGNMENT_RE.fullmatch(line)
        if match is None:
            raise SdkconfigError(f"{source}:{line_number}: unsupported sdkconfig line: {raw_line}")
        symbol, value = match.groups()
        if not CONFIG_SYMBOL_RE.fullmatch(symbol):
            raise SdkconfigError(f"{source}:{line_number}: invalid symbol: {symbol}")
        if not value:
            raise SdkconfigError(f"{source}:{line_number}: empty value for {symbol}")
        assignments.append(Assignment(symbol, value, line_number, source))
    return tuple(assignments)


def _toolkit_root() -> Path:
    return Path(__file__).resolve().parents[2]


def _required_path(path: Path, description: str) -> Path:
    if not path.is_file():
        raise SdkconfigError(f"{description} does not exist: {path}")
    return path


def _append_layer(layers: list[Layer], name: str, path: Path) -> None:
    path = _required_path(path, f"sdkconfig layer {name}")
    layers.append(Layer(name=name, path=path, assignments=parse_sdkconfig(path)))


def _production_profile_layer(profile: str, toolkit_config: Path) -> tuple[str, Path] | None:
    if profile == "debug":
        return "profile:debug", toolkit_config / "profiles" / "debug.defaults"
    if profile in {"release", "release_logs"}:
        return "profile:release", toolkit_config / "common.prod.defaults"
    return None


def resolve_plan(
    manifest: Manifest,
    product_name: str,
    project_dir: Path | str,
    *,
    profile: str = "debug",
    toolkit_dir: Path | str | None = None,
) -> SdkconfigPlan:
    """Resolve one product/profile into an ordered sdkconfig plan."""

    product = manifest.products.get(product_name)
    if product is None:
        raise SdkconfigError(f"unknown product: {product_name}")
    if profile not in SUPPORTED_PROFILES:
        raise SdkconfigError(f"unsupported profile: {profile}")
    if profile not in product.profiles:
        raise SdkconfigError(f"product {product_name} does not support profile: {profile}")
    project_root = Path(project_dir).expanduser().resolve()
    board_root = project_root / product.directory
    if not board_root.is_dir():
        raise SdkconfigError(f"board directory does not exist: {board_root}")
    toolkit_config = (
        Path(toolkit_dir).expanduser().resolve() if toolkit_dir is not None else _toolkit_root() / "sdkconfig"
    )
    layers: list[Layer] = []
    _append_layer(layers, "common", toolkit_config / "common.defaults")
    _append_layer(layers, f"target:{product.target}", toolkit_config / "targets" / f"{product.target}.defaults")
    for relative in product.sdkconfig.defaults:
        _append_layer(layers, f"board-defaults:{relative}", board_root / relative)

    profile_layer = _production_profile_layer(profile, toolkit_config)
    if profile_layer is None:
        raise SdkconfigError(f"unsupported profile: {profile}")
    _append_layer(layers, *profile_layer)

    if profile in {"release", "release_logs"}:
        if product.flash_encryption:
            _append_layer(layers, "feature:flash-encryption", toolkit_config / "features" / "flash-encryption.defaults")
        target_production = toolkit_config / "targets" / f"{product.target}.prod.defaults"
        if target_production.is_file():
            _append_layer(layers, f"target-production:{product.target}", target_production)
        for relative in product.sdkconfig.production:
            _append_layer(layers, f"board-production:{relative}", board_root / relative)
        if profile == "release_logs":
            _append_layer(layers, "profile:release-logs", toolkit_config / "profiles" / "release_logs.defaults")

    _append_layer(layers, "policy:event-loop", toolkit_config / "features" / "event-loop.defaults")
    _append_layer(layers, "policy:tls", toolkit_config / "features" / "tls.defaults")
    if product.target in {"esp32", "esp32c3", "esp32c6"}:
        _append_layer(layers, "policy:tls-hardware-mpi", toolkit_config / "features" / "tls-hardware-mpi.defaults")
    _append_layer(layers, "policy:wifi-rx", toolkit_config / "features" / "wifi-rx.defaults")

    if product.certificate_bundle:
        _append_layer(
            layers, "feature:certificate-bundle",
            toolkit_config / "features" / "certificate-bundle.defaults",
        )

    resolved: dict[str, str] = {}
    occurrences: dict[str, list[Assignment]] = {}
    for layer in layers:
        for assignment in layer.assignments:
            if layer.name.startswith("board-") and assignment.symbol == "CONFIG_ESP_WIFI_DYNAMIC_RX_MGMT_BUF":
                continue
            if (layer.name.startswith("board-production:")
                    and assignment.symbol in product.sdkconfig.production_omit_symbols):
                continue
            resolved[assignment.symbol] = assignment.value
            occurrences.setdefault(assignment.symbol, []).append(assignment)
    return SdkconfigPlan(
        product=product_name,
        target=product.target,
        profile=profile,
        flash_encryption=product.flash_encryption,
        layers=tuple(layers),
        resolved=resolved,
        occurrences={symbol: tuple(values) for symbol, values in occurrences.items()},
        production_omit_symbols=product.sdkconfig.production_omit_symbols,
    )


def lint_plan(plan: SdkconfigPlan) -> SdkconfigLint:
    """Check duplicate assignments and profile invariants.

    Cross-layer overrides are expected in ESP-IDF defaults and are reported as
    warnings with their final value.  Repeating a symbol inside one file is an
    error because it makes a source layer needlessly ambiguous.
    """

    errors: list[str] = []
    warnings: list[str] = []
    infos: list[str] = []
    for layer in plan.layers:
        seen: set[str] = set()
        for assignment in layer.assignments:
            if assignment.symbol in seen:
                errors.append(f"{layer.name}: duplicate assignment for {assignment.symbol} at line {assignment.line}")
            seen.add(assignment.symbol)
    for symbol, assignments in plan.occurrences.items():
        values = {assignment.value for assignment in assignments}
        if len(assignments) > 1:
            final = assignments[-1].value
            if len(values) > 1:
                message = f"{symbol}: overridden {len(assignments) - 1} time(s); final value is {final}"
                bundle_opt_in = (
                    symbol == "CONFIG_MBEDTLS_CERTIFICATE_BUNDLE" and final == "y"
                    and any(layer.name == "feature:certificate-bundle"
                            and layer.path == assignments[-1].source for layer in plan.layers)
                )
                shared_policy = any(
                    layer.name.startswith("policy:") and layer.path == assignments[-1].source
                    for layer in plan.layers
                )
                profile_logging = symbol.startswith("CONFIG_LOG_MAXIMUM_") and any(
                    layer.name.startswith("profile:") and layer.path == assignments[-1].source
                    for layer in plan.layers
                )
                if symbol in {
                    "CONFIG_SUPLA_DEBUG_BUILD",
                    "CONFIG_LOG_MAXIMUM_LEVEL",
                    "CONFIG_LOG_DEFAULT_LEVEL_NONE",
                } or bundle_opt_in or shared_policy or profile_logging:
                    infos.append(f"expected {message}")
                else:
                    warnings.append(message)
    target_value = plan.resolved.get("CONFIG_IDF_TARGET")
    if target_value is not None:
        expected = f'"{plan.target}"'
        if target_value != expected:
            errors.append(f"CONFIG_IDF_TARGET resolves to {target_value}, expected {expected}")
    expected_architecture = {
        "esp32": "xtensa",
        "esp32c2": "riscv",
        "esp32c3": "riscv",
        "esp32c6": "riscv",
    }[plan.target]
    architecture_value = plan.resolved.get("CONFIG_IDF_TARGET_ARCH")
    expected_architecture_value = f'"{expected_architecture}"'
    if architecture_value != expected_architecture_value:
        errors.append(
            "CONFIG_IDF_TARGET_ARCH resolves to "
            f"{architecture_value}, expected {expected_architecture_value} for {plan.target}"
        )
    architecture_symbols = {
        "xtensa": "CONFIG_IDF_TARGET_ARCH_XTENSA",
        "riscv": "CONFIG_IDF_TARGET_ARCH_RISCV",
    }
    for architecture, symbol in architecture_symbols.items():
        if architecture != expected_architecture and plan.resolved.get(symbol) == "y":
            errors.append(
                f"{symbol} resolves to y, expected it to be unset for {plan.target}"
            )
    if plan.profile in {"release", "release_logs"}:
        debug_value = plan.resolved.get("CONFIG_SUPLA_DEBUG_BUILD")
        if debug_value != "n":
            errors.append(f"production profile must resolve CONFIG_SUPLA_DEBUG_BUILD=n, got {debug_value!r}")
        if plan.resolved.get("CONFIG_SUPLA_INSECURE_SRPC_RAW_LOG") == "y":
            errors.append("production profile must disable CONFIG_SUPLA_INSECURE_SRPC_RAW_LOG")
    return SdkconfigLint(tuple(errors), tuple(warnings), tuple(infos))


def explain_symbol(plan: SdkconfigPlan, symbol: str) -> tuple[Assignment, ...]:
    """Return all assignments for a symbol in layer order."""

    if not CONFIG_SYMBOL_RE.fullmatch(symbol):
        raise SdkconfigError(f"invalid config symbol: {symbol}")
    return plan.occurrences.get(symbol, ())
