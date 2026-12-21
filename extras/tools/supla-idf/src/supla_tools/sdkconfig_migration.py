"""Compare legacy and shared-tool sdkconfig defaults without building firmware.

The migration harness deliberately works from tracked defaults files.  It does
not invoke CMake or ``idf.py`` and never writes to a producer checkout.  This
makes it suitable for comparing clean temporary clones before the build
engine is exercised.
"""

from __future__ import annotations

from dataclasses import dataclass, replace
import fnmatch
import hashlib
import json
from pathlib import Path
import re
from typing import Iterable, Mapping

from .build_runtime import git_checkout_info
from .manifest import Manifest, SUPPORTED_TARGETS
from .sdkconfig import Assignment, SdkconfigError, parse_sdkconfig, resolve_plan


class SdkconfigMigrationError(ValueError):
    """Raised when a legacy/shared sdkconfig comparison cannot be prepared."""


_ARCHITECTURES = {
    "esp32": "xtensa",
    "esp32c2": "riscv",
    "esp32c3": "riscv",
    "esp32c6": "riscv",
}
_ARCHITECTURE_SYMBOLS = {
    "xtensa": "CONFIG_IDF_TARGET_ARCH_XTENSA",
    "riscv": "CONFIG_IDF_TARGET_ARCH_RISCV",
}

_SECURITY_PREFIXES = (
    "CONFIG_SECURE_",
    "CONFIG_NVS_SEC_",
    "CONFIG_FLASH_ENCRYPT",
)

_RENAME_LINE = re.compile(r"^(CONFIG_[A-Z0-9_]+)\s+(CONFIG_[A-Z0-9_]+)\s*$")
_COMMENTED_ASSIGNMENT = re.compile(r"^#\s*(CONFIG_[A-Z0-9_]+)=")


@dataclass(frozen=True)
class MigrationPolicy:
    """Explicit classification rules for known migration differences."""

    expected: tuple[str, ...] = ()
    normalized: tuple[str, ...] = ()
    legacy_bug: tuple[str, ...] = ()
    tools_bug: tuple[str, ...] = ()

    def to_dict(self) -> dict[str, list[str]]:
        return {
            "expected": list(self.expected),
            "normalized": list(self.normalized),
            "legacy_bug": list(self.legacy_bug),
            "tools_bug": list(self.tools_bug),
        }


@dataclass(frozen=True)
class SdkconfigLayerInfo:
    """One source layer and its stable digest."""

    name: str
    path: str
    sha256: str
    assignments: tuple[Assignment, ...]
    commented_assignments: tuple[str, ...] = ()

    def to_dict(self) -> dict[str, object]:
        return {
            "name": self.name,
            "path": self.path,
            "sha256": self.sha256,
            "assignments": len(self.assignments),
            "commented_assignments": list(self.commented_assignments),
        }


@dataclass(frozen=True)
class SdkconfigSide:
    """The effective values and inputs for one comparison side."""

    name: str
    layers: tuple[SdkconfigLayerInfo, ...]
    values: Mapping[str, str]
    commented_symbols: tuple[str, ...] = ()

    def to_dict(self) -> dict[str, object]:
        return {
            "name": self.name,
            "layers": [layer.to_dict() for layer in self.layers],
            "effective_symbols": len(self.values),
            "commented_symbols": list(self.commented_symbols),
        }


@dataclass(frozen=True)
class MigrationDifference:
    """One difference with an explicit migration classification."""

    symbol: str
    status: str
    legacy: str | None
    tools: str | None
    classification: str
    reason: str
    security_related: bool

    def to_dict(self) -> dict[str, object]:
        return {
            "symbol": self.symbol,
            "status": self.status,
            "legacy": self.legacy,
            "tools": self.tools,
            "classification": self.classification,
            "reason": self.reason,
            "security_related": self.security_related,
        }


@dataclass(frozen=True)
class SdkconfigMigrationReport:
    """Deterministic legacy/shared comparison output."""

    product: str
    target: str
    profile: str
    flash_encryption: bool
    legacy: SdkconfigSide
    tools: SdkconfigSide
    identical: tuple[str, ...]
    differences: tuple[MigrationDifference, ...]
    policy: MigrationPolicy
    provenance: Mapping[str, object]
    application_build: bool = False

    @property
    def ok(self) -> bool:
        """Return true when every difference is explicitly accepted."""

        return not any(item.classification not in {"expected", "normalized"} for item in self.differences)

    @property
    def summary(self) -> dict[str, int]:
        result = {
            "identical": len(self.identical),
            "different": len(self.differences),
            "expected": 0,
            "normalized": 0,
            "legacy_bug": 0,
            "tools_bug": 0,
            "unresolved": 0,
            "security_differences": 0,
        }
        for item in self.differences:
            result[item.classification] += 1
            if item.security_related:
                result["security_differences"] += 1
        return result

    def to_dict(self) -> dict[str, object]:
        return {
            "ok": self.ok,
            "product": self.product,
            "target": self.target,
            "profile": self.profile,
            "flash_encryption": self.flash_encryption,
            "mode": "defaults-only",
            "application_build": self.application_build,
            "legacy": self.legacy.to_dict(),
            "tools": self.tools.to_dict(),
            "summary": self.summary,
            "identical": list(self.identical),
            "differences": [item.to_dict() for item in self.differences],
            "security_differences": [
                item.to_dict() for item in self.differences if item.security_related
            ],
            "policy": self.policy.to_dict(),
            "provenance": dict(self.provenance),
        }


def _sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def _relative_source(path: Path, root: Path, *, prefix: str) -> str:
    try:
        relative = path.resolve().relative_to(root.resolve())
    except ValueError:
        return f"{prefix}:{path.name}"
    return f"{prefix}/{relative.as_posix()}"


def _layer(
    name: str,
    path: Path,
    *,
    root: Path,
    prefix: str,
    required: bool = True,
) -> SdkconfigLayerInfo | None:
    if not path.is_file():
        if required:
            raise SdkconfigMigrationError(f"sdkconfig layer does not exist: {path}")
        return None
    try:
        assignments = parse_sdkconfig(path)
    except (SdkconfigError, OSError) as error:
        raise SdkconfigMigrationError(str(error)) from error
    symbols: set[str] = set()
    for assignment in assignments:
        if assignment.symbol in symbols:
            raise SdkconfigMigrationError(
                f"{path}: duplicate assignment for {assignment.symbol} "
                f"at line {assignment.line}"
            )
        symbols.add(assignment.symbol)
    try:
        commented = tuple(
            sorted(
                {
                    match.group(1)
                    for raw_line in path.read_text(encoding="utf-8").splitlines()
                    if (match := _COMMENTED_ASSIGNMENT.match(raw_line.strip())) is not None
                }
            )
        )
    except OSError as error:
        raise SdkconfigMigrationError(str(error)) from error
    return SdkconfigLayerInfo(
        name=name,
        path=_relative_source(path, root, prefix=prefix),
        sha256=_sha256(path),
        assignments=assignments,
        commented_assignments=commented,
    )


def _effective(layers: Iterable[SdkconfigLayerInfo]) -> dict[str, str]:
    values: dict[str, str] = {}
    for layer in layers:
        for assignment in layer.assignments:
            values[assignment.symbol] = assignment.value
    return values


def _commented_symbols(layers: Iterable[SdkconfigLayerInfo]) -> tuple[str, ...]:
    return tuple(sorted({symbol for layer in layers for symbol in layer.commented_assignments}))


def _load_sdkconfig_renames(
    idf_path: Path | None,
    target: str,
) -> tuple[dict[str, str], tuple[dict[str, object], ...]]:
    """Load ESP-IDF sdkconfig rename aliases and stable file metadata."""

    if idf_path is None:
        return {}, ()
    components = idf_path / "components"
    if not components.is_dir():
        raise SdkconfigMigrationError(
            f"ESP-IDF components directory does not exist: {components}"
        )
    mapping: dict[str, str] = {}
    metadata: list[dict[str, object]] = []
    candidate_paths = sorted(
        path
        for path in components.rglob("sdkconfig.rename*")
        if path.is_file() and path.name in {"sdkconfig.rename", f"sdkconfig.rename.{target}"}
    )
    for path in candidate_paths:
        if not path.is_file():
            continue
        file_mapping: dict[str, str] = {}
        try:
            lines = path.read_text(encoding="utf-8").splitlines()
        except OSError as error:
            raise SdkconfigMigrationError(str(error)) from error
        for raw_line in lines:
            line = raw_line.split("#", 1)[0].strip()
            if not line:
                continue
            match = _RENAME_LINE.fullmatch(line)
            if match is None:
                continue
            old, new = match.groups()
            previous = file_mapping.get(old)
            if previous is not None and previous != new:
                raise SdkconfigMigrationError(
                    f"conflicting ESP-IDF sdkconfig rename in {path} for {old}: "
                    f"{previous} vs {new}"
                )
            previous = mapping.get(old)
            if previous is not None and previous != new and path.name == "sdkconfig.rename":
                raise SdkconfigMigrationError(
                    f"conflicting ESP-IDF sdkconfig rename for {old}: {previous} vs {new}"
                )
            mapping[old] = new
            file_mapping[old] = new
        if file_mapping:
            metadata.append(
                {
                    "path": f"idf/components/{path.relative_to(components).as_posix()}",
                    "sha256": _sha256(path),
                    "renames": dict(sorted(file_mapping.items())),
                }
            )
    return mapping, tuple(metadata)


def _canonical_symbol(symbol: str, renames: Mapping[str, str]) -> str:
    seen: set[str] = set()
    current = symbol
    while current in renames:
        if current in seen:
            raise SdkconfigMigrationError(f"cyclic ESP-IDF sdkconfig rename for {symbol}")
        seen.add(current)
        current = renames[current]
    return current


def _canonical_values(
    values: Mapping[str, str],
    renames: Mapping[str, str],
) -> dict[str, str]:
    result: dict[str, str] = {}
    for symbol, value in values.items():
        canonical = _canonical_symbol(symbol, renames)
        previous = result.get(canonical)
        if previous is not None and previous != value:
            raise SdkconfigMigrationError(
                f"sdkconfig rename produces conflicting values for {canonical}: "
                f"{previous} vs {value}"
            )
        result[canonical] = value
    return result


def _legacy_layers(
    manifest: Manifest,
    product_name: str,
    project_dir: Path,
    profile: str,
) -> tuple[SdkconfigLayerInfo, ...]:
    product = manifest.products.get(product_name)
    if product is None:
        raise SdkconfigMigrationError(f"unknown product: {product_name}")
    board = project_dir / product.directory
    legacy_config = project_dir / "sdkconfigs"
    if not legacy_config.is_dir():
        raise SdkconfigMigrationError(
            f"legacy sdkconfig directory does not exist: {legacy_config}"
        )
    layers: list[SdkconfigLayerInfo] = []

    def add(name: str, path: Path, *, required: bool = True) -> None:
        info = _layer(name, path, root=project_dir, prefix="legacy", required=required)
        if info is not None:
            layers.append(info)

    add("common", legacy_config / "common.defaults")
    add(f"target:{product.target}", legacy_config / f"target_{product.target}.defaults")
    for relative in product.sdkconfig.defaults:
        add(f"board-defaults:{relative}", board / relative)

    if profile == "debug":
        add("profile:debug", legacy_config / "debug.logs.defaults", required=False)
    elif profile in {"release", "release_logs"}:
        add("profile:release", legacy_config / "common.prod.defaults")
        if product.flash_encryption:
            add("feature:flash-encryption", legacy_config / "flash_encryption.prod.defaults")
        add(
            f"target-production:{product.target}",
            legacy_config / f"target_{product.target}.prod.defaults",
            required=False,
        )
        for relative in product.sdkconfig.production:
            add(f"board-production:{relative}", board / relative)
        if profile == "release_logs":
            add("profile:release-logs", legacy_config / "release.logs.defaults", required=False)
    else:
        raise SdkconfigMigrationError(f"unsupported profile: {profile}")
    return tuple(layers)


def _tools_side(
    manifest: Manifest,
    product_name: str,
    project_dir: Path,
    profile: str,
    toolkit_dir: Path,
    renames: Mapping[str, str],
) -> SdkconfigSide:
    try:
        plan = resolve_plan(
            manifest,
            product_name,
            project_dir,
            profile=profile,
            toolkit_dir=toolkit_dir,
        )
    except SdkconfigError as error:
        raise SdkconfigMigrationError(str(error)) from error
    layers: list[SdkconfigLayerInfo] = []
    for source in plan.layers:
        source_path = source.path.resolve()
        try:
            source_path.relative_to(toolkit_dir.parent.resolve())
            source_root = toolkit_dir.parent
            source_prefix = "tools"
        except ValueError:
            source_root = project_dir
            source_prefix = "producer"
        info = _layer(
            source.name,
            source_path,
            root=source_root,
            prefix=source_prefix,
        )
        if info is not None:
            if source.name.startswith("board-"):
                omitted = {"CONFIG_ESP32_WIFI_STATIC_RX_BUFFER_NUM", "CONFIG_ESP32_WIFI_RX_BA_WIN",
                           "CONFIG_ESP_WIFI_DYNAMIC_RX_MGMT_BUF"}
                if source.name.startswith("board-production:"):
                    omitted.update(manifest.products[product_name].sdkconfig.production_omit_symbols)
                info = replace(
                    info,
                    assignments=tuple(a for a in info.assignments if a.symbol not in omitted),
                    commented_assignments=tuple(s for s in info.commented_assignments if s not in omitted),
                )
            layers.append(info)
    return SdkconfigSide(
        "tools",
        tuple(layers),
        _canonical_values(_effective(layers), renames),
        _commented_symbols(layers),
    )


def _contract_values(target: str, profile: str, flash_encryption: bool) -> dict[str, str]:
    values = {
        "CONFIG_IDF_TARGET": f'"{target}"',
        "CONFIG_IDF_TARGET_ARCH": f'"{_ARCHITECTURES[target]}"',
        "CONFIG_SUPLA_DEBUG_BUILD": "y" if profile == "debug" else "n",
        "CONFIG_SECURE_FLASH_ENC_ENABLED": "y" if flash_encryption else "n",
    }
    return values


def _pattern_match(symbol: str, patterns: Iterable[str]) -> str | None:
    for pattern in patterns:
        if fnmatch.fnmatchcase(symbol, pattern):
            return pattern
    return None


def _classify(
    symbol: str,
    legacy_value: str | None,
    tools_value: str | None,
    *,
    target: str,
    profile: str,
    flash_encryption: bool,
    idf_version: str,
    policy: MigrationPolicy,
    legacy_commented: set[str],
    renames: Mapping[str, str],
    shared_policy: Mapping[str, str] | None = None,
) -> tuple[str, str]:
    matched = [
        ("expected", _pattern_match(symbol, policy.expected)),
        ("normalized", _pattern_match(symbol, policy.normalized)),
        ("legacy_bug", _pattern_match(symbol, policy.legacy_bug)),
        ("tools_bug", _pattern_match(symbol, policy.tools_bug)),
    ]
    selected = [(classification, pattern) for classification, pattern in matched if pattern]
    if len(selected) > 1:
        classifications = ", ".join(item[0] for item in selected)
        raise SdkconfigMigrationError(
            f"classification patterns overlap for {symbol}: {classifications}"
        )
    if selected:
        classification, pattern = selected[0]
        return classification, f"matched {classification} policy pattern {pattern}"
    if shared_policy is not None and symbol in shared_policy and tools_value == shared_policy[symbol]:
        return "expected", "explicit shared TLS or system event loop policy"
    if symbol in {"CONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM", "CONFIG_ESP_WIFI_RX_BA_WIN"} and tools_value == "6":
        return "expected", "explicit shared Wi-Fi policy: six static RX buffers and an RX BA window of six"
    if symbol == "CONFIG_ESP_WIFI_DYNAMIC_RX_MGMT_BUF" and tools_value is None:
        return "normalized", "Kconfig derives management-buffer mode from the explicit type choice"
    wifi_contract = {
        "CONFIG_ESP_WIFI_STATIC_RX_MGMT_BUFFER": "y",
        "CONFIG_ESP_WIFI_DYNAMIC_RX_MGMT_BUFFER": "n",
        "CONFIG_ESP_WIFI_RX_MGMT_BUF_NUM_DEF": "4",
        "CONFIG_ESP_WIFI_ESPNOW_MAX_ENCRYPT_NUM": "0",
    }
    if symbol in wifi_contract and tools_value == wifi_contract[symbol]:
        return "expected", "explicit shared Wi-Fi policy: four static management buffers and zero encrypted ESP-NOW peers"
    if symbol == "CONFIG_MBEDTLS_BIGNUM_C" and idf_version.startswith("6"):
        return (
            "normalized",
            "toolkit omits legacy CONFIG_MBEDTLS_BIGNUM_C because ESP-IDF 6 "
            "removed it as a TF-PSA-Crypto user option; producer sources remain unchanged",
        )
    if target == "esp32c2" and symbol.startswith(("CONFIG_ESP32_XTAL_FREQ", "CONFIG_XTAL_FREQ")):
        return (
            "tools_bug",
            "ESP32-C2 ESP-IDF Kconfig uses CONFIG_XTAL_FREQ; the shared layer "
            "contains the ESP32-prefixed variant or omits the canonical symbol",
        )
    if (
        symbol == "CONFIG_SUPLA_DISABLE_LOGS"
        and profile != "debug"
        and legacy_value == "n"
        and tools_value is None
    ):
        return (
            "expected",
            "release profiles set CONFIG_SUPLA_DEBUG_BUILD=n; "
            "SUPLA_DISABLE_LOGS depends on the debug build option",
        )
    if (
        symbol == "CONFIG_SUPLA_DISABLE_LOGS"
        and profile == "debug"
        and tools_value is None
        and legacy_value == "n"
    ):
        return "expected", "debug profile defaults SUPLA_DISABLE_LOGS to n"
    contract = _contract_values(target, profile, flash_encryption).get(symbol)
    if contract is not None:
        if tools_value == contract and legacy_value != contract:
            if symbol == "CONFIG_IDF_TARGET_ARCH":
                return "normalized", f"toolkit enforces the {symbol} contract ({contract})"
            return "legacy_bug", f"tools value matches the {symbol} contract ({contract})"
        if legacy_value == contract and tools_value != contract:
            return "tools_bug", f"legacy value matches the {symbol} contract ({contract})"
    if symbol == "CONFIG_IDF_FIRMWARE_CHIP_ID":
        expected_chip_id = {
            "esp32": "0x0000",
            "esp32c2": "0x000C",
            "esp32c3": "0x0005",
            "esp32c6": "0x000D",
        }[target]
        if legacy_value == expected_chip_id and tools_value != expected_chip_id:
            return (
                "normalized",
                "toolkit leaves CONFIG_IDF_FIRMWARE_CHIP_ID to ESP-IDF, which derives it from IDF_TARGET",
            )
    expected_arch_symbol = _ARCHITECTURE_SYMBOLS[_ARCHITECTURES[target]]
    if symbol in _ARCHITECTURE_SYMBOLS.values():
        if symbol == expected_arch_symbol and tools_value == "y" and legacy_value is None:
            return (
                "normalized",
                f"toolkit explicitly selects the canonical {symbol}=y value for {target}",
            )
        if symbol != expected_arch_symbol and legacy_value == "y" and tools_value is None:
            return (
                "normalized",
                f"toolkit removes the legacy {symbol}=y selection; {expected_arch_symbol}=y is canonical for {target}",
            )
    if legacy_value is None and tools_value == "n":
        aliases = [old for old, new in renames.items() if new == symbol]
        if symbol in legacy_commented or any(alias in legacy_commented for alias in aliases):
            return "expected", "legacy uses a commented assignment and tools uses canonical unset"
    return "unresolved", "no explicit justification or contract classification"


def _is_security_symbol(symbol: str) -> bool:
    return symbol.startswith(_SECURITY_PREFIXES)


def _provenance(
    *,
    project_dir: Path,
    toolkit_dir: Path,
    supla_device_dir: Path | None,
    idf_path: Path | None,
    manifest: Manifest,
    layers: tuple[SdkconfigLayerInfo, ...],
    tools_layers: tuple[SdkconfigLayerInfo, ...],
    dependencies_lock: Path | None,
    rename_metadata: tuple[dict[str, object], ...],
) -> dict[str, object]:
    result: dict[str, object] = {
        "commits": {
            "producer": git_checkout_info(project_dir),
            "toolkit": git_checkout_info(toolkit_dir),
            "supla_device": git_checkout_info(supla_device_dir),
            "idf": git_checkout_info(idf_path),
        },
        "idf": {
            "path_supplied": idf_path is not None,
            "expected_version": manifest.idf_version,
        },
        "input_hashes": {
            "legacy": {layer.path: layer.sha256 for layer in layers},
            "tools": {layer.path: layer.sha256 for layer in tools_layers},
        },
        "layer_order": {
            "legacy": [layer.name for layer in layers],
            "tools": [layer.name for layer in tools_layers],
        },
        "source_checkouts_modified": False,
        "sdkconfig_renames": list(rename_metadata),
    }
    if dependencies_lock is not None and dependencies_lock.is_file():
        result["dependencies_lock"] = {
            "path": _relative_source(
                dependencies_lock,
                project_dir,
                prefix="producer",
            ),
            "sha256": _sha256(dependencies_lock),
        }
    return result


def compare_product_sdkconfig(
    manifest: Manifest,
    product_name: str,
    project_dir: Path | str,
    *,
    profile: str = "debug",
    toolkit_dir: Path | str | None = None,
    supla_device_dir: Path | str | None = None,
    idf_path: Path | str | None = None,
    policy: MigrationPolicy | None = None,
) -> SdkconfigMigrationReport:
    """Compare legacy and shared defaults for one product/profile.

    ``project_dir`` should be a clean temporary clone of the producer
    repository.  The function only reads it and the toolkit checkout.
    """

    project = Path(project_dir).expanduser().resolve()
    if not project.is_dir():
        raise SdkconfigMigrationError(f"project directory does not exist: {project}")
    toolkit = (
        Path(toolkit_dir).expanduser().resolve()
        if toolkit_dir is not None
        else Path(__file__).resolve().parents[2]
    )
    product = manifest.products.get(product_name)
    if product is None:
        raise SdkconfigMigrationError(f"unknown product: {product_name}")
    if product.target not in SUPPORTED_TARGETS:
        raise SdkconfigMigrationError(f"unsupported product target: {product.target}")
    idf = None if idf_path is None else Path(idf_path).expanduser().resolve()
    renames, rename_metadata = _load_sdkconfig_renames(idf, product.target)
    legacy_layers = _legacy_layers(manifest, product_name, project, profile)
    tools_side = _tools_side(
        manifest,
        product_name,
        project,
        profile,
        toolkit / "sdkconfig",
        renames,
    )
    legacy_side = SdkconfigSide(
        "legacy",
        legacy_layers,
        _canonical_values(_effective(legacy_layers), renames),
        _commented_symbols(legacy_layers),
    )
    selected_policy = policy or MigrationPolicy()
    shared_policy = _canonical_values(
        _effective(layer for layer in tools_side.layers if layer.name in {
            "policy:tls", "policy:tls-hardware-mpi", "policy:event-loop",
        }),
        renames,
    )
    identical: list[str] = []
    differences: list[MigrationDifference] = []
    for symbol in sorted(set(legacy_side.values) | set(tools_side.values)):
        legacy_value = legacy_side.values.get(symbol)
        tools_value = tools_side.values.get(symbol)
        if legacy_value == tools_value and legacy_value is not None:
            identical.append(symbol)
            continue
        classification, reason = _classify(
            symbol,
            legacy_value,
            tools_value,
            target=product.target,
            profile=profile,
            flash_encryption=product.flash_encryption,
            idf_version=manifest.idf_version,
            policy=selected_policy,
            legacy_commented=set(legacy_side.commented_symbols),
            renames=renames,
            shared_policy=shared_policy,
        )
        differences.append(
            MigrationDifference(
                symbol=symbol,
                status=(
                    "missing_legacy"
                    if legacy_value is None
                    else "missing_tools"
                    if tools_value is None
                    else "different"
                ),
                legacy=legacy_value,
                tools=tools_value,
                classification=classification,
                reason=reason,
                security_related=_is_security_symbol(symbol),
            )
        )
    supla_device = (
        None
        if supla_device_dir is None
        else Path(supla_device_dir).expanduser().resolve()
    )
    return SdkconfigMigrationReport(
        product=product_name,
        target=product.target,
        profile=profile,
        flash_encryption=product.flash_encryption,
        legacy=legacy_side,
        tools=tools_side,
        identical=tuple(identical),
        differences=tuple(differences),
        policy=selected_policy,
        provenance=_provenance(
            project_dir=project,
            toolkit_dir=toolkit,
            supla_device_dir=supla_device,
            idf_path=idf,
            manifest=manifest,
            layers=legacy_layers,
            tools_layers=tools_side.layers,
            dependencies_lock=project / product.directory / "dependencies.lock",
            rename_metadata=rename_metadata,
        ),
    )


def dump_report(report: SdkconfigMigrationReport, path: Path | str) -> Path:
    """Write a report outside a producer checkout."""

    destination = Path(path).expanduser().resolve()
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_text(
        json.dumps(report.to_dict(), indent=2, sort_keys=True) + "\n",
        encoding="utf-8",
    )
    return destination
