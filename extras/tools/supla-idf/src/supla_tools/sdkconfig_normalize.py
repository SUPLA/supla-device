"""Create external, deterministic sdkconfig layers for legacy boards."""

from __future__ import annotations

from dataclasses import dataclass, replace
from pathlib import Path
import re

from .sdkconfig import Assignment, Layer, SdkconfigPlan


@dataclass(frozen=True)
class NormalizationChange:
    """One assignment removed from an external generated layer."""

    source: Path
    line: int
    symbol: str
    reason: str

    def to_dict(self) -> dict[str, object]:
        return {
            "source": str(self.source),
            "line": self.line,
            "symbol": self.symbol,
            "reason": self.reason,
        }


@dataclass(frozen=True)
class GeneratedLayer:
    """One normalized board layer and its generated content."""

    name: str
    source: Path
    path: Path
    content: str
    changes: tuple[NormalizationChange, ...]

    def to_dict(self) -> dict[str, object]:
        return {
            "name": self.name,
            "source": str(self.source),
            "path": str(self.path),
            "changes": [change.to_dict() for change in self.changes],
        }


@dataclass(frozen=True)
class NormalizationResult:
    """Normalized plan plus optional files to write before a build."""

    plan: SdkconfigPlan
    changes: tuple[NormalizationChange, ...]
    generated_layers: tuple[GeneratedLayer, ...]


def _drop_reason(symbol: str, target: str) -> str | None:
    if symbol == "CONFIG_IDF_TARGET":
        return f"manifest target {target} owns CONFIG_IDF_TARGET"
    if symbol in {
        "CONFIG_IDF_TARGET_ARCH",
        "CONFIG_IDF_TARGET_ARCH_XTENSA",
        "CONFIG_IDF_TARGET_ARCH_RISCV",
    }:
        return f"manifest target {target} owns target architecture"
    if symbol.startswith("CONFIG_IDF_TARGET_") or symbol == "CONFIG_IDF_FIRMWARE_CHIP_ID":
        return f"manifest target {target} owns derived target metadata"
    if symbol == "CONFIG_IDF_CMAKE":
        return "CONFIG_IDF_CMAKE is owned by the shared common layer"
    if symbol == "CONFIG_MBEDTLS_BIGNUM_C":
        return "CONFIG_MBEDTLS_BIGNUM_C was removed as a user option in ESP-IDF 6"
    if symbol == "CONFIG_MBEDTLS_DYNAMIC_FREE_CA_CERT":
        return "shared TLS policy disables the parent option for early CA cleanup"
    if symbol == "CONFIG_MBEDTLS_HARDWARE_MPI" and target == "esp32c2":
        return "ESP32-C2 does not support hardware MPI"
    if symbol == "CONFIG_SUPLA_DISABLE_LOGS":
        return "profile layers own CONFIG_SUPLA_DISABLE_LOGS"
    if symbol == "CONFIG_ESP_WIFI_DYNAMIC_RX_MGMT_BUF":
        return "Kconfig derives this value from the management-buffer type choice"
    if symbol in {"CONFIG_ESP32_WIFI_STATIC_RX_BUFFER_NUM", "CONFIG_ESP32_WIFI_RX_BA_WIN"}:
        return "the ESP32-prefixed Wi-Fi buffer symbol is an IDF compatibility alias"
    if symbol.startswith("CONFIG_ESP32_XTAL_FREQ"):
        return "the ESP32-prefixed crystal symbol is an IDF compatibility alias"
    return None


def _slug(value: str) -> str:
    result = re.sub(r"[^A-Za-z0-9_.-]+", "-", value).strip("-")
    return result or "board-layer"


def _rebuild_plan(plan: SdkconfigPlan, layers: tuple[Layer, ...]) -> SdkconfigPlan:
    resolved: dict[str, str] = {}
    occurrences: dict[str, list[Assignment]] = {}
    for layer in layers:
        for assignment in layer.assignments:
            resolved[assignment.symbol] = assignment.value
            occurrences.setdefault(assignment.symbol, []).append(assignment)
    return replace(
        plan,
        layers=layers,
        resolved=resolved,
        occurrences={symbol: tuple(values) for symbol, values in occurrences.items()},
    )


def normalize_plan(
    plan: SdkconfigPlan,
    output_dir: Path | str | None = None,
) -> NormalizationResult:
    """Normalize legacy board layers without touching their source files.

    Shared common, target, feature, and profile layers are kept intact. Board
    layers are copied to generated files when ``output_dir`` is supplied; the
    in-memory form is useful for auditing the effective normalized plan.
    Target metadata, known IDF aliases, obsolete options, and repeated
    assignments are removed. For duplicates, the last assignment is retained,
    matching the effective value used by ESP-IDF defaults processing.
    """

    output_root = None if output_dir is None else Path(output_dir).expanduser().resolve()
    layers: list[Layer] = []
    generated: list[GeneratedLayer] = []
    changes: list[NormalizationChange] = []

    for index, layer in enumerate(plan.layers):
        if not layer.name.startswith("board-"):
            layers.append(layer)
            continue

        kept: list[Assignment] = []
        layer_changes: list[NormalizationChange] = []
        for assignment in layer.assignments:
            reason = _drop_reason(assignment.symbol, plan.target)
            if layer.name.startswith("board-production:") and assignment.symbol in plan.production_omit_symbols:
                reason = "manifest explicitly omits this legacy production assignment"
            if reason is not None:
                layer_changes.append(
                    NormalizationChange(
                        source=assignment.source,
                        line=assignment.line,
                        symbol=assignment.symbol,
                        reason=reason,
                    )
                )
                continue
            kept.append(assignment)

        last_index: dict[str, int] = {}
        for assignment_index, assignment in enumerate(kept):
            last_index[assignment.symbol] = assignment_index
        deduplicated: list[Assignment] = []
        for assignment_index, assignment in enumerate(kept):
            if last_index[assignment.symbol] != assignment_index:
                layer_changes.append(
                    NormalizationChange(
                        source=assignment.source,
                        line=assignment.line,
                        symbol=assignment.symbol,
                        reason=(
                            "duplicate assignment removed; the last assignment "
                            "is retained"
                        ),
                    )
                )
                continue
            deduplicated.append(assignment)

        path = layer.path
        if output_root is not None:
            path = output_root / f"{index:02d}-{_slug(layer.name)}.defaults"
        normalized_assignments = tuple(
            Assignment(
                symbol=assignment.symbol,
                value=assignment.value,
                line=line,
                source=path,
            )
            for line, assignment in enumerate(deduplicated, start=1)
        )
        normalized_layer = Layer(layer.name, path, normalized_assignments)
        layers.append(normalized_layer)
        changes.extend(layer_changes)

        if output_root is not None:
            content_lines = [
                "# Generated by supla-idf external sdkconfig normalization.",
                f"# Source layer: {layer.name}",
            ]
            for assignment in normalized_assignments:
                if assignment.value == "n":
                    content_lines.append(f"# {assignment.symbol} is not set")
                else:
                    content_lines.append(f"{assignment.symbol}={assignment.value}")
            generated.append(
                GeneratedLayer(
                    name=layer.name,
                    source=layer.path,
                    path=path,
                    content="\n".join(content_lines) + "\n",
                    changes=tuple(layer_changes),
                )
            )

    return NormalizationResult(
        plan=_rebuild_plan(plan, tuple(layers)),
        changes=tuple(changes),
        generated_layers=tuple(generated),
    )


def write_generated_layers(layers: tuple[GeneratedLayer, ...]) -> None:
    """Write generated layers into a toolkit-owned build output directory."""

    for layer in layers:
        layer.path.parent.mkdir(parents=True, exist_ok=True)
        if layer.path.exists() and not layer.path.is_file():
            raise OSError(f"normalized sdkconfig path is not a regular file: {layer.path}")
        if not layer.path.is_file() or layer.path.read_text(encoding="utf-8") != layer.content:
            layer.path.write_text(layer.content, encoding="utf-8")
