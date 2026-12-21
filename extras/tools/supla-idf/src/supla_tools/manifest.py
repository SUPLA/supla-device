"""Manifest loading and validation for producer board overlays."""

from __future__ import annotations

from dataclasses import dataclass
import json
from pathlib import Path, PurePosixPath
import re
from typing import Any, Mapping


SUPPORTED_TARGETS = frozenset({"esp32", "esp32c2", "esp32c3", "esp32c6"})
SUPPORTED_PROFILES = frozenset({"debug", "release", "release_logs"})
_NAME_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9_.-]*$")


class ManifestError(ValueError):
    """Raised when a manifest is malformed or unsafe."""


def _ensure_keys(value: Mapping[str, Any], allowed: set[str], field: str) -> None:
    unknown = sorted(set(value) - allowed)
    if unknown:
        raise ManifestError(f"{field} contains unsupported fields: {', '.join(unknown)}")


def _relative_path(value: Any, field: str) -> str:
    if not isinstance(value, str) or not value:
        raise ManifestError(f"{field} must be a non-empty string")
    if "\\" in value:
        raise ManifestError(f"{field} must use forward slashes: {value}")
    path = PurePosixPath(value)
    if path.is_absolute() or ".." in path.parts:
        raise ManifestError(f"{field} must be a relative path inside the project: {value}")
    if value in (".", "./") or any(part == "" for part in path.parts):
        raise ManifestError(f"{field} is not a normalized relative path: {value}")
    if str(path) != value:
        raise ManifestError(f"{field} is not normalized: {value}")
    return value


def _name(value: Any, field: str) -> str:
    if not isinstance(value, str) or not _NAME_RE.fullmatch(value):
        raise ManifestError(f"{field} must match {_NAME_RE.pattern}: {value!r}")
    return value


def _string_list(value: Any, field: str) -> tuple[str, ...]:
    if not isinstance(value, list):
        raise ManifestError(f"{field} must be an array")
    result = tuple(_relative_path(item, f"{field}[]") for item in value)
    if len(set(result)) != len(result):
        raise ManifestError(f"{field} must not contain duplicates")
    return result


def _profiles(value: Any, field: str) -> tuple[str, ...]:
    if not isinstance(value, list) or not value:
        raise ManifestError(f"{field} must be a non-empty array")
    if any(not isinstance(item, str) for item in value):
        raise ManifestError(f"{field} must contain strings")
    result = tuple(value)
    unknown = sorted(set(result) - SUPPORTED_PROFILES)
    if unknown:
        raise ManifestError(f"{field} contains unsupported profiles: {', '.join(unknown)}")
    if len(set(result)) != len(result):
        raise ManifestError(f"{field} must not contain duplicates")
    return result


@dataclass(frozen=True)
class SdkconfigFiles:
    """Board-local sdkconfig input files."""

    defaults: tuple[str, ...]
    production: tuple[str, ...]
    production_omit_symbols: tuple[str, ...] = ()

    def to_dict(self) -> dict[str, list[str]]:
        return {
            "defaults": list(self.defaults),
            "production": list(self.production),
            "production_omit_symbols": list(self.production_omit_symbols),
        }


@dataclass(frozen=True)
class OtaIdentity:
    """Product identity used by the SUPLA firmware update service."""

    manufacturer_id: int
    product_id: int
    product_name: str

    @classmethod
    def from_dict(cls, value: Any, field: str) -> OtaIdentity:
        if not isinstance(value, Mapping):
            raise ManifestError(f"{field} must be an object")
        _ensure_keys(value, {"manufacturer_id", "product_id", "product_name"}, field)
        manufacturer_id = value.get("manufacturer_id")
        product_id = value.get("product_id")
        product_name = value.get("product_name")
        for key, number in (("manufacturer_id", manufacturer_id), ("product_id", product_id)):
            if type(number) is not int or not 0 <= number <= 32767:
                raise ManifestError(f"{field}.{key} must be an integer between 0 and 32767")
        if not isinstance(product_name, str) or not product_name.strip():
            raise ManifestError(f"{field}.product_name must be a non-empty string")
        return cls(manufacturer_id, product_id, product_name)

    def to_dict(self) -> dict[str, object]:
        return {
            "manufacturer_id": self.manufacturer_id,
            "product_id": self.product_id,
            "product_name": self.product_name,
        }


@dataclass(frozen=True)
class Product:
    """One product entry after applying manifest defaults."""

    name: str
    directory: str
    binary: str
    target: str
    profiles: tuple[str, ...]
    flash_encryption: bool
    sdkconfig: SdkconfigFiles
    partitions: str
    version_file: str | None
    extra_artifacts: tuple[str, ...]
    notes: str | None = None
    factory_inputs: tuple[tuple[str, str, str], ...] = ()
    certificate_bundle: bool = False
    supla_device_commit: str | None = None
    ota: OtaIdentity | None = None

    def to_dict(self) -> dict[str, object]:
        value: dict[str, object] = {
            "directory": self.directory,
            "binary": self.binary,
            "target": self.target,
            "profiles": list(self.profiles),
            "flash_encryption": self.flash_encryption,
            "sdkconfig": self.sdkconfig.to_dict(),
            "partitions": self.partitions,
            "version_file": self.version_file,
            "extra_artifacts": list(self.extra_artifacts),
            "certificate_bundle": self.certificate_bundle,
            "factory_inputs": {
                name: {"source": source, "partition": partition}
                for name, source, partition in self.factory_inputs
            },
        }
        if self.notes is not None:
            value["notes"] = self.notes
        if self.supla_device_commit is not None:
            value["supla_device_commit"] = self.supla_device_commit
        if self.ota is not None:
            value["ota"] = self.ota.to_dict()
        return value


@dataclass(frozen=True)
class Manifest:
    """Validated producer manifest."""

    format_version: int
    repository: str
    toolkit_version: str
    supla_device_ref: str
    idf_version: str
    products: dict[str, Product]
    source: Path | None = None
    package_artifacts: tuple[str, ...] = ()

    def to_dict(self) -> dict[str, object]:
        return {
            "format_version": self.format_version,
            "repository": self.repository,
            "toolkit": {"version": self.toolkit_version},
            "supla_device": {"ref": self.supla_device_ref},
            "idf": {"version": self.idf_version},
            **({"package_artifacts": list(self.package_artifacts)} if self.package_artifacts else {}),
            "products": {name: product.to_dict() for name, product in self.products.items()},
        }

    def validate_project(self, project_dir: Path | str) -> list[str]:
        """Validate all manifest-relative files against a project checkout."""

        root = Path(project_dir).expanduser().resolve()
        if not root.is_dir():
            return [f"project directory does not exist: {root}"]
        errors: list[str] = []
        for relative in self.package_artifacts:
            path = (root / relative).resolve()
            if not path.is_relative_to(root) or not path.is_file():
                errors.append(f"missing or out-of-project package artifact: {relative}")
        for product in self.products.values():
            board = root / product.directory
            if not board.is_dir():
                errors.append(f"{product.name}: board directory is missing: {product.directory}")
                continue
            if not (board / "CMakeLists.txt").is_file():
                errors.append(f"{product.name}: missing {product.directory}/CMakeLists.txt")
            required = list(product.sdkconfig.defaults) + list(product.sdkconfig.production)
            required.append(product.partitions)
            if product.version_file is not None:
                required.append(product.version_file)
            required.extend(product.extra_artifacts)
            for relative in required:
                if not (board / relative).is_file():
                    errors.append(f"{product.name}: missing {product.directory}/{relative}")
        return errors

    @classmethod
    def from_dict(cls, data: Mapping[str, Any], *, source: Path | None = None) -> "Manifest":
        """Parse and validate a decoded JSON object."""

        if not isinstance(data, Mapping):
            raise ManifestError("manifest root must be an object")
        format_version = data.get("format_version")
        if format_version != 1:
            raise ManifestError("format_version must be 1")
        repository = _name(data.get("repository"), "repository")

        _ensure_keys(
            data,
            {"format_version", "repository", "toolkit", "supla_device", "idf", "defaults", "products", "package_artifacts"},
            "manifest",
        )
        toolkit = data.get("toolkit")
        if not isinstance(toolkit, Mapping):
            raise ManifestError("toolkit must be an object")
        _ensure_keys(toolkit, {"version"}, "toolkit")
        toolkit_version = toolkit.get("version")
        if not isinstance(toolkit_version, str) or not toolkit_version:
            raise ManifestError("toolkit.version must be a non-empty string")

        supla_device = data.get("supla_device")
        if not isinstance(supla_device, Mapping):
            raise ManifestError("supla_device must be an object")
        _ensure_keys(supla_device, {"ref", "source"}, "supla_device")
        supla_device_ref = supla_device.get("ref")
        if not isinstance(supla_device_ref, str) or not supla_device_ref:
            raise ManifestError("supla_device.ref must be a non-empty string")

        idf = data.get("idf")
        if not isinstance(idf, Mapping):
            raise ManifestError("idf must be an object")
        _ensure_keys(idf, {"version"}, "idf")
        idf_version = idf.get("version")
        if not isinstance(idf_version, str) or not idf_version:
            raise ManifestError("idf.version must be a non-empty string")

        defaults = data.get("defaults", {})
        if not isinstance(defaults, Mapping):
            raise ManifestError("defaults must be an object")
        _ensure_keys(
            defaults,
            {"profiles", "flash_encryption", "sdkconfig", "partitions", "version_file", "extra_artifacts"},
            "defaults",
        )
        default_profiles = _profiles(defaults.get("profiles", ["debug", "release"]), "defaults.profiles")
        default_encryption = defaults.get("flash_encryption", True)
        if not isinstance(default_encryption, bool):
            raise ManifestError("defaults.flash_encryption must be boolean")
        default_sdkconfig = _sdkconfig(defaults.get("sdkconfig"), "defaults.sdkconfig")
        default_partitions = _relative_path(
            defaults.get("partitions", "partitions.csv"), "defaults.partitions"
        )
        default_version_file_value = defaults.get("version_file", "version.txt")
        default_version_file = (
            None
            if default_version_file_value is None
            else _relative_path(default_version_file_value, "defaults.version_file")
        )
        default_artifacts = _string_list(defaults.get("extra_artifacts", []), "defaults.extra_artifacts")
        package_artifacts = _string_list(data.get("package_artifacts", []), "package_artifacts")
        if len({PurePosixPath(path).name for path in package_artifacts}) != len(package_artifacts):
            raise ManifestError("package_artifacts must have unique filenames")

        raw_products = data.get("products")
        if not isinstance(raw_products, Mapping) or not raw_products:
            raise ManifestError("products must be a non-empty object")
        products: dict[str, Product] = {}
        for raw_name, raw_product in raw_products.items():
            name = _name(raw_name, "product name")
            if name in products:
                raise ManifestError(f"duplicate product: {name}")
            if not isinstance(raw_product, Mapping):
                raise ManifestError(f"product {name} must be an object")
            _ensure_keys(
                raw_product,
                {
                    "directory",
                    "binary",
                    "target",
                    "profiles",
                    "flash_encryption",
                    "sdkconfig",
                    "partitions",
                    "version_file",
                    "extra_artifacts",
                    "notes",
                    "factory_inputs",
                    "certificate_bundle",
                    "supla_device_commit",
                    "ota",
                },
                f"products.{name}",
            )
            directory = _relative_path(raw_product.get("directory"), f"products.{name}.directory")
            binary = _name(raw_product.get("binary"), f"products.{name}.binary")
            target = raw_product.get("target")
            if target not in SUPPORTED_TARGETS:
                raise ManifestError(f"products.{name}.target is unsupported: {target!r}")
            profiles = _profiles(raw_product.get("profiles", list(default_profiles)), f"products.{name}.profiles")
            encryption = raw_product.get("flash_encryption", default_encryption)
            if not isinstance(encryption, bool):
                raise ManifestError(f"products.{name}.flash_encryption must be boolean")
            sdkconfig = _sdkconfig(raw_product.get("sdkconfig"), f"products.{name}.sdkconfig", default_sdkconfig)
            partitions = _relative_path(
                raw_product.get("partitions", default_partitions), f"products.{name}.partitions"
            )
            version_value = raw_product.get("version_file", default_version_file)
            version_file = (
                None
                if version_value is None
                else _relative_path(version_value, f"products.{name}.version_file")
            )
            artifacts = _string_list(
                raw_product.get("extra_artifacts", list(default_artifacts)),
                f"products.{name}.extra_artifacts",
            )
            notes = raw_product.get("notes")
            certificate_bundle = raw_product.get("certificate_bundle", False)
            if not isinstance(certificate_bundle, bool):
                raise ManifestError(f"products.{name}.certificate_bundle must be boolean")
            factory_inputs = raw_product.get("factory_inputs", {})
            if not isinstance(factory_inputs, Mapping):
                raise ManifestError(f"products.{name}.factory_inputs must be an object")
            parsed_inputs = []
            for input_name, specification in factory_inputs.items():
                _name(input_name, "factory input name")
                if not isinstance(specification, Mapping):
                    raise ManifestError("factory input must be an object")
                _ensure_keys(specification, {"source", "partition"}, "factory input")
                parsed_inputs.append((
                    input_name,
                    _relative_path(specification.get("source"), "factory input source"),
                    _name(specification.get("partition"), "factory input partition"),
                ))
            if len({source for _, source, _ in parsed_inputs}) != len(parsed_inputs):
                raise ManifestError("factory input sources must be unique")
            if notes is not None and not isinstance(notes, str):
                raise ManifestError(f"products.{name}.notes must be a string")
            commit = raw_product.get("supla_device_commit")
            if commit is not None and (not isinstance(commit, str) or not re.fullmatch(r"[0-9a-f]{40}", commit)):
                raise ManifestError(f"products.{name}.supla_device_commit must be a full lowercase Git SHA")
            products[name] = Product(
                name=name,
                directory=directory,
                binary=binary,
                target=target,
                profiles=profiles,
                flash_encryption=encryption,
                sdkconfig=sdkconfig,
                partitions=partitions,
                version_file=version_file,
                extra_artifacts=artifacts,
                notes=notes,
                factory_inputs=tuple(parsed_inputs),
                certificate_bundle=certificate_bundle,
                supla_device_commit=commit,
                ota=OtaIdentity.from_dict(raw_product["ota"], f"products.{name}.ota")
                if "ota" in raw_product else None,
            )

        return cls(
            format_version=format_version,
            repository=repository,
            toolkit_version=toolkit_version,
            supla_device_ref=supla_device_ref,
            idf_version=idf_version,
            products=products,
            source=source,
            package_artifacts=package_artifacts,
        )


def _sdkconfig(
    value: Any,
    field: str,
    fallback: SdkconfigFiles | None = None,
) -> SdkconfigFiles:
    if value is None and fallback is not None:
        return fallback
    if not isinstance(value, Mapping):
        raise ManifestError(f"{field} must be an object")
    _ensure_keys(value, {"defaults", "production", "production_omit_symbols"}, field)
    defaults = _string_list(value.get("defaults", ["sdkconfig.defaults"]), f"{field}.defaults")
    production = _string_list(value.get("production", ["sdkconfig.prod"]), f"{field}.production")
    if not defaults:
        raise ManifestError(f"{field}.defaults must not be empty")
    omitted = value.get("production_omit_symbols", [])
    if (not isinstance(omitted, list)
            or any(not isinstance(symbol, str) or re.fullmatch(r"CONFIG_[A-Z0-9_]+", symbol) is None for symbol in omitted)
            or len(set(omitted)) != len(omitted)):
        raise ManifestError(f"{field}.production_omit_symbols must contain unique CONFIG_ symbols")
    return SdkconfigFiles(defaults=defaults, production=production, production_omit_symbols=tuple(omitted))


def load_manifest(path: Path | str) -> Manifest:
    """Load a UTF-8 JSON manifest from disk."""

    manifest_path = Path(path).expanduser().resolve()
    try:
        with manifest_path.open("r", encoding="utf-8") as stream:
            data = json.load(stream)
    except FileNotFoundError as error:
        raise ManifestError(f"manifest does not exist: {manifest_path}") from error
    except json.JSONDecodeError as error:
        raise ManifestError(f"invalid JSON in {manifest_path}: {error.msg}") from error
    return Manifest.from_dict(data, source=manifest_path)
