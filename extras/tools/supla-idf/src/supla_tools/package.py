"""Firmware packaging and archive verification."""

from __future__ import annotations

from dataclasses import dataclass, replace
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import tempfile
from time import localtime, time
from typing import Callable, Mapping
from uuid import UUID
import zipfile

from .build_runtime import validate_board_review
from .manifest import Manifest, OtaIdentity, Product, load_manifest
from .ota_metadata import is_normal_ota_version, release_description
from .paths import (
    DATA_ACT_REPORTS, DEVICE_DATA_ARCHIVE, PathSafetyError, existing_directory, has_age_header,
    read_data_act_reports, read_device_data_archive,
    validate_output_directory,
)
from .release_review import CVE_ASSESSMENT, CVE_REPORT, review_requirements, validate_release_review
from .sbom import (
    SbomError, check_cves, cve_report_only_warning, generate_spdx, portable_spdx, scan_records,
    unassessed_cve_warning, validate_spdx,
)
from .sdkconfig import SdkconfigError, parse_sdkconfig
from .versioning import VersionError, VersionResolution, resolve_package_version
from .flash_contract import (
    FACTORY_PREFIX,
    PARTITION_TABLE_MEMBER,
    factory_partition_requirements,
    firmware_image_members,
    flash_args_text,
    json_bytes,
    offset_value,
    validate_contract,
)
from .validators import parse_binary_partition_table


class PackageError(ValueError):
    """Raised when package inputs are incomplete or unsafe."""


_VERSION_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._-]*$")
_GIT_SHA_RE = re.compile(r"[0-9a-f]{40}")
_RELEASE_MEMBERS = ("sbom.spdx", "release-evidence.json")
_REVIEW_MEMBERS = (CVE_REPORT, CVE_ASSESSMENT)
_SCAN_MEMBERS = {"sbom.spdx", CVE_REPORT}
_UPDATES_MEMBER = "updates.json"
_UPDATE_VERSION_RE = re.compile(r"([0-9][A-Za-z0-9.-]*)_(v[0-9]+)")
_EMAIL_ATOM = r"[a-z0-9!#$%&'*+/=?^_`{|}~-]+"
_EMAIL_DOMAIN_LABEL = r"[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?"
_OTA_EMAIL_RE = re.compile(rf"{_EMAIL_ATOM}(?:\.{_EMAIL_ATOM})*@{_EMAIL_DOMAIN_LABEL}(?:\.{_EMAIL_DOMAIN_LABEL})+")
_OTA_GUID_RE = re.compile(r"(?:[0-9a-f]{32}|[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12})")
# SUPLA getPlatformId() values, not ESP-IDF chip IDs.
_OTA_PLATFORM_IDS = {"esp32": 2, "esp32c2": 7, "esp32c3": 5, "esp32c6": 8}
CVE_REPORT_ONLY_WARNING = "CVE assessment was skipped. This package is for pilot use."
_AUTOMATIC_SCAN_TIMEOUT = 120


@dataclass(frozen=True)
class OtaPublication:
    beta: bool = False
    security: bool = False
    targets: tuple[dict[str, str], ...] = ()
    targets_source: Path | None = None


def _unique_target_fields(pairs: list[tuple[str, object]]) -> dict[str, object]:
    fields = dict(pairs)
    if len(fields) != len(pairs):
        raise PackageError("OTA targets contain duplicate JSON fields")
    return fields


def load_ota_publication(
    *, beta: bool = False, security: bool = False, targets_path: Path | None = None,
) -> OtaPublication:
    """Read the private recipients file and keep only hashes for packaging."""
    if targets_path is None:
        return OtaPublication(beta=beta, security=security)
    source = targets_path.expanduser().resolve()
    if not source.is_file():
        raise PackageError("OTA targets must be read from a regular JSON file")
    try:
        entries = json.loads(source.read_text(encoding="utf-8"), object_pairs_hook=_unique_target_fields)
    except (OSError, UnicodeDecodeError, json.JSONDecodeError) as error:
        raise PackageError("cannot read OTA targets as UTF-8 JSON") from error
    if not isinstance(entries, list) or not entries:
        raise PackageError("OTA targets must be a non-empty JSON array")

    targets = []
    for index, entry in enumerate(entries, start=1):
        if not isinstance(entry, dict) or not entry or entry.keys() - {"email", "guid"}:
            raise PackageError(f"OTA target #{index} must contain email, guid, or both")
        target = {}
        if "email" in entry:
            email = entry["email"]
            email = email.strip() if isinstance(email, str) else ""
            if not email.isascii() or not _OTA_EMAIL_RE.fullmatch(email.lower()):
                raise PackageError(f"OTA target #{index} has an invalid email")
            target["userEmailHash"] = hashlib.sha256(email.lower().encode("ascii")).hexdigest()
        if "guid" in entry:
            guid = entry["guid"]
            guid = guid.strip().lower() if isinstance(guid, str) else ""
            if not _OTA_GUID_RE.fullmatch(guid):
                raise PackageError(f"OTA target #{index} has an invalid GUID")
            target["guidHash"] = hashlib.sha256(UUID(guid).bytes).hexdigest()
        targets.append(target)
    return OtaPublication(beta=beta, security=security, targets=tuple(targets), targets_source=source)


@dataclass(frozen=True)
class PackageArtifact:
    """One source file and its archive member name."""

    source: Path
    member: str
    content: bytes | None = None
    source_mtime: float | None = None

    def to_dict(self) -> dict[str, str]:
        return {"source": str(self.source), "member": self.member}


@dataclass(frozen=True)
class PackagePlan:
    """Validated inputs and payloads for the two firmware archive variants."""

    product: str
    target: str
    profile: str
    package_version: str
    version_resolution: VersionResolution | None
    flash_encryption: bool
    project_dir: Path
    board_dir: Path
    build_dir: Path
    output_dir: Path
    artifacts: tuple[PackageArtifact, ...]
    artifacts_with_elf: tuple[PackageArtifact, ...]
    archive_path: Path
    archive_with_elf_path: Path
    info: Mapping[str, object]
    in_project_firmware: bool = False
    warnings: tuple[str, ...] = ()
    generate_scan: bool = False
    require_scan: bool = False

    def to_dict(self) -> dict[str, object]:
        return {
            "product": self.product,
            "target": self.target,
            "profile": self.profile,
            "package_version": self.package_version,
            "version_resolution": (
                None
                if self.version_resolution is None
                else self.version_resolution.to_dict()
            ),
            "flash_encryption": self.flash_encryption,
            "project_dir": str(self.project_dir),
            "board_dir": str(self.board_dir),
            "build_dir": str(self.build_dir),
            "output_dir": str(self.output_dir),
            "artifacts": [artifact.to_dict() for artifact in self.artifacts],
            "artifacts_with_elf": [
                artifact.to_dict() for artifact in self.artifacts_with_elf
            ],
            "archive": str(self.archive_path),
            "archive_with_elf": str(self.archive_with_elf_path),
            "info": dict(self.info),
            "warnings": list(self.warnings),
        }


@dataclass(frozen=True)
class PackageExecution:
    """Package plan and created archive paths."""

    plan: PackagePlan
    archives: tuple[Path, ...] = ()

    def to_dict(self) -> dict[str, object]:
        return {
            "ok": True,
            "plan": self.plan.to_dict(),
            "archives": [str(path) for path in self.archives],
        }


@dataclass(frozen=True)
class VerifyReport:
    """Archive verification result."""

    package: Path
    ok: bool
    errors: tuple[str, ...]
    warnings: tuple[str, ...]
    info: Mapping[str, object] | None = None

    def to_dict(self) -> dict[str, object]:
        return {
            "package": str(self.package),
            "ok": self.ok,
            "errors": list(self.errors),
            "warnings": list(self.warnings),
            "info": None if self.info is None else dict(self.info),
        }


def _safe_member(member: str) -> None:
    if not member or "\x00" in member or "\\" in member:
        raise PackageError(f"unsafe archive member: {member!r}")
    path = PurePosixPath(member)
    if (
        member in {".", ".."}
        or path.is_absolute()
        or ".." in path.parts
        or str(path) != member
    ):
        raise PackageError(f"unsafe archive member: {member!r}")


def _build_inputs(path: Path) -> tuple[Path, Path, dict[str, object]]:
    root = existing_directory(path, label="Build output directory")
    nested = root / "build"
    if nested.is_dir() and (
        (nested / "sdkconfig").is_file() or (root / "sdkconfig").is_file()
    ):
        return root, nested, _read_build_plan(root)
    plan = _read_build_plan(root)
    if not plan and root.name == "build":
        parent_plan = _read_build_plan(root.parent)
        if parent_plan.get("build_dir") == str(root):
            if (root / "sdkconfig").is_file() or (root.parent / "sdkconfig").is_file():
                return root.parent, root, parent_plan
    if (root / "sdkconfig").is_file():
        return root, root, plan
    raise PackageError(f"cannot find sdkconfig in build output: {root}")


def _read_build_plan(root: Path) -> dict[str, object]:
    metadata_path = root / "build-plan.json"
    try:
        metadata = json.loads(metadata_path.read_text(encoding="utf-8"))
    except FileNotFoundError:
        return {}
    except (OSError, UnicodeDecodeError, json.JSONDecodeError) as error:
        raise PackageError(f"cannot read build-plan.json: {error}") from error
    if not isinstance(metadata, dict):
        raise PackageError("build-plan.json must contain a JSON object")
    return metadata


def _pinned_manifest_path(build_root: Path, build_plan: Mapping[str, object]) -> Path | None:
    relative = build_plan.get("pinned_manifest")
    if build_plan.get("pinned_release") is not True or relative is None:
        return None
    if not isinstance(relative, str):
        raise PackageError("invalid pinned_manifest in build-plan.json")
    snapshot = (build_root / "source-checkout").resolve()
    path = (snapshot / relative).resolve()
    if Path(relative).is_absolute() or not path.is_relative_to(snapshot) or not path.is_file():
        raise PackageError(f"cannot find pinned manifest in the producer snapshot: {relative}")
    return path


def pinned_package_inputs(build_output_dir: Path) -> tuple[Path, Path] | None:
    """Find the original checkout and recorded manifest for a new pinned build."""
    root = build_output_dir.expanduser().resolve()
    metadata = _read_build_plan(root)
    if not metadata and root.name == "build":
        metadata = _read_build_plan(root.parent)
        if metadata.get("build_dir") == str(root):
            root = root.parent
        else:
            return None
    manifest_path = _pinned_manifest_path(root, metadata)
    if manifest_path is None:
        return None
    provenance = metadata.get("provenance")
    producer = provenance.get("producer") if isinstance(provenance, dict) else None
    directory = producer.get("directory") if isinstance(producer, dict) else None
    if not isinstance(directory, str) or not Path(directory).is_absolute():
        raise PackageError("missing producer directory in build-plan.json")
    return Path(directory), manifest_path


def _package_provenance(metadata: Mapping[str, object]) -> dict[str, object] | None:
    """Read build provenance while omitting checkout-specific absolute paths."""

    raw_provenance = metadata.get("provenance")
    if raw_provenance is None:
        return None
    if not isinstance(raw_provenance, Mapping):
        raise PackageError("build-plan.json provenance must be an object")

    result: dict[str, object] = {}
    for component in ("toolkit", "producer", "supla_device", "idf"):
        raw_component = raw_provenance.get(component)
        if raw_component is None:
            continue
        if not isinstance(raw_component, Mapping):
            raise PackageError(f"build-plan.json provenance.{component} must be an object")
        component_info: dict[str, object] = {}
        for field in ("version", "commit", "dirty", "expected_version"):
            if field not in raw_component:
                continue
            value = raw_component[field]
            if value is not None and not isinstance(value, (str, bool)):
                raise PackageError(
                    f"build-plan.json provenance.{component}.{field} has an invalid type"
                )
            component_info[field] = value
        raw_lock = raw_component.get("dependencies_lock")
        if raw_lock is not None:
            if not isinstance(raw_lock, Mapping):
                raise PackageError(
                    "build-plan.json provenance.producer.dependencies_lock must be an object"
                )
            lock_hash = raw_lock.get("sha256")
            if lock_hash is not None and not isinstance(lock_hash, str):
                raise PackageError(
                    "build-plan.json provenance.producer.dependencies_lock.sha256 "
                    "must be a string or null"
                )
            component_info["dependencies_lock"] = {"sha256": lock_hash}
        if component_info:
            result[component] = component_info
    return result or None


def _validate_release_evidence(
    payload: Mapping[str, bytes], info: Mapping[str, object],
) -> None:
    if any(member not in payload for member in _RELEASE_MEMBERS):
        raise PackageError("pinned release requires sbom.spdx and release-evidence.json")
    try:
        evidence = json.loads(payload["release-evidence.json"])
    except (UnicodeDecodeError, json.JSONDecodeError) as error:
        raise PackageError(f"invalid release-evidence.json: {error}") from error
    if not isinstance(evidence, dict):
        raise PackageError("release-evidence.json must be an object")
    for field in ("product", "profile", "target", "supla_device_commit", "supla_device_version", "idf_version"):
        if evidence.get(field) != info.get(field):
            raise PackageError(f"release-evidence.json {field} differs from package")
    if info.get("profile") not in ("release", "release_logs"):
        raise PackageError("pinned release requires release or release_logs")
    for field in ("supla_device_version", "idf_version"):
        value = evidence.get(field)
        if not isinstance(value, str) or not value.strip():
            raise PackageError(f"release-evidence.json requires {field}")
    provenance = info.get("provenance")
    if not isinstance(provenance, dict) or evidence.get("provenance") != provenance:
        raise PackageError("release-evidence.json provenance differs from package")
    for name in ("toolkit", "producer", "supla_device"):
        checkout = provenance.get(name)
        commit = checkout.get("commit") if isinstance(checkout, dict) else None
        if not isinstance(commit, str) or not _GIT_SHA_RE.fullmatch(commit) or checkout.get("dirty") is not False:
            raise PackageError(f"pinned release requires a clean {name} checkout with a full commit SHA")
    if provenance["supla_device"]["commit"] != evidence.get("supla_device_commit"):
        raise PackageError("release-evidence.json SUPLA commit differs from provenance")
    idf = provenance.get("idf")
    if not isinstance(idf, dict) or idf.get("expected_version") != evidence["idf_version"]:
        raise PackageError("release-evidence.json ESP-IDF version differs from provenance")
    binary = info.get("binary")
    if not isinstance(binary, str) or not binary:
        raise PackageError("pinned package requires an application binary name")
    images = firmware_image_members(binary)
    elf_member = f"{binary}.elf"
    digests = evidence.get("artifacts_sha256")
    if not isinstance(digests, dict) or set(digests) != {*images, elf_member} or any(
        not isinstance(digest, str) or not re.fullmatch(r"[0-9a-f]{64}", digest)
        for digest in digests.values()
    ):
        raise PackageError("release-evidence.json requires hashes for all build images and the ELF")
    checked_artifacts = (*images, elf_member) if elf_member in payload else images
    for member in checked_artifacts:
        if member not in payload or digests[member] != hashlib.sha256(payload[member]).hexdigest():
            raise PackageError(f"release-evidence.json checksum mismatch: {member}")
    for field, member in (
        ("sbom_sha256", "sbom.spdx"),
        ("sdkconfig_sha256", "sdkconfig"),
        ("firmware_sha256", f"{binary}.bin"),
    ):
        if member not in payload or evidence.get(field) != hashlib.sha256(payload[member]).hexdigest():
            raise PackageError(f"release-evidence.json checksum mismatch: {member}")
    sbom = payload["sbom.spdx"]
    try:
        packages = validate_spdx(sbom, unique_packages=True)
        if info.get("cve_report_only") is True:
            if CVE_ASSESSMENT in payload:
                raise PackageError("report-only package must omit the CVE assessment")
            review_requirements(payload, packages)
        else:
            validate_release_review(payload, packages)
    except SbomError as error:
        raise PackageError(str(error)) from error
    if portable_spdx(sbom) != sbom:
        raise PackageError("sbom.spdx contains a generator command line")


def _release_artifacts(
    root: Path, artifacts: list[PackageArtifact], elf: PackageArtifact, info: Mapping[str, object],
) -> list[PackageArtifact]:
    reserved = (*_RELEASE_MEMBERS, *_REVIEW_MEMBERS)
    if any(artifact.member in reserved for artifact in artifacts):
        raise PackageError("release evidence and CVE review member names are reserved in pinned packages")
    release = [PackageArtifact(_required_artifact(root, name), name) for name in _RELEASE_MEMBERS]
    review_members = (CVE_REPORT,) if info.get("cve_report_only") is True else _REVIEW_MEMBERS
    for name in review_members:
        path = root / name
        if path.exists() or path.is_symlink():
            source = _required_artifact(root, name)
            release.append(PackageArtifact(source, name, source.read_bytes(), source.stat().st_mtime))
    checked_members = (*reserved, "sdkconfig", *firmware_image_members(str(info["binary"])), elf.member)
    payload = {
        artifact.member: artifact.source.read_bytes() if artifact.content is None else artifact.content
        for artifact in (*artifacts, elf, *release) if artifact.member in checked_members
    }
    _validate_release_evidence(payload, info)
    return release


def _check_sdkconfig(
    path: Path,
    *,
    product: str,
    target: str,
    profile: str,
    flash_encryption: bool,
) -> None:
    try:
        assignments = parse_sdkconfig(path)
    except SdkconfigError as error:
        raise PackageError(str(error)) from error
    resolved = {assignment.symbol: assignment.value for assignment in assignments}
    expected_target = f'"{target}"'
    encryption_enabled = any(
        resolved.get(symbol) == "y"
        for symbol in ("CONFIG_SECURE_FLASH_ENC_ENABLED", "CONFIG_FLASH_ENCRYPTION_ENABLED")
    )
    if resolved.get("CONFIG_IDF_TARGET") != expected_target:
        raise PackageError(
            f"{product}: sdkconfig target is {resolved.get('CONFIG_IDF_TARGET')!r}, "
            f"expected {expected_target}"
        )
    if profile == "debug":
        if resolved.get("CONFIG_SUPLA_DEBUG_BUILD") != "y":
            raise PackageError("debug package requires CONFIG_SUPLA_DEBUG_BUILD=y")
        if encryption_enabled:
            raise PackageError("debug package must not enable flash encryption")
    else:
        if resolved.get("CONFIG_SUPLA_DEBUG_BUILD") != "n":
            raise PackageError("production package requires CONFIG_SUPLA_DEBUG_BUILD=n")
        expected_log_level = "5" if profile == "release_logs" else "0"
        if resolved.get("CONFIG_LOG_MAXIMUM_LEVEL") != expected_log_level:
            raise PackageError(
                f"{profile} package requires CONFIG_LOG_MAXIMUM_LEVEL={expected_log_level}"
            )
        if flash_encryption and resolved.get("CONFIG_SECURE_FLASH_ENC_ENABLED") != "y":
            raise PackageError(
                "encrypted product package requires CONFIG_SECURE_FLASH_ENC_ENABLED=y"
            )
        if not flash_encryption and resolved.get("CONFIG_SECURE_FLASH_ENC_ENABLED") == "y":
            raise PackageError("unencrypted product package must not enable flash encryption")


def _required_artifact(build_dir: Path, relative: str) -> Path:
    root = build_dir.resolve()
    path = (build_dir / relative).resolve()
    try:
        path.relative_to(root)
    except ValueError as error:
        raise PackageError(f"build artifact escapes build directory: {relative}") from error
    if not path.is_file():
        raise PackageError(f"required build artifact is missing: {path}")
    return path


def _required_board_artifact(board_dir: Path, relative: str) -> Path:
    root = board_dir.resolve()
    path = (board_dir / relative).resolve()
    try:
        path.relative_to(root)
    except ValueError as error:
        raise PackageError(f"board artifact escapes board directory: {relative}") from error
    if not path.is_file():
        raise PackageError(f"required board artifact is missing: {path}")
    return path


def _reject_plaintext_secret(relative: str) -> None:
    name = relative.lower()
    basename = PurePosixPath(name).name
    encrypted_age = name.endswith(".age")
    if (
        name.endswith((".key", ".key.pem"))
        or "prvtkey" in name
        or "private_key" in name
        or basename.startswith("private")
        or ("aes_key" in name and not encrypted_age)
    ):
        raise PackageError(f"refusing to package a plaintext private key: {relative}")


def firmware_output(project: Path) -> Path:
    output = project / "firmware"
    if output.is_symlink() or (output.exists() and not output.is_dir()):
        raise PackageError(f"firmware output must be a regular directory: {output}")
    return output


def package_archive_paths(
    output: Path, binary: str, version: str, profile: str, *, cve_report_only: bool = False,
) -> tuple[Path, Path]:
    if not _VERSION_RE.fullmatch(version):
        raise PackageError(f"package version contains unsupported characters: {version!r}")
    base = f"{binary}_{version}_{profile}"
    if cve_report_only:
        base += "_cve-report-only"
    return output / f"{base}.zip", output / f"{base}_with_elf.zip"


def check_archive_paths(archives: tuple[Path, Path]) -> None:
    for archive in archives:
        if archive.exists() or archive.is_symlink():
            raise PackageError(f"refusing to overwrite existing package: {archive}")


def plan_package(
    manifest: Manifest,
    product_name: str,
    project_dir: Path | str,
    build_output_dir: Path | str,
    output_dir: Path | str | None,
    package_version: str | None = None,
    *,
    profile: str = "release",
    supla_device_dir: Path | str | None = None,
    pinned_release: bool = False,
    cve_report_only: bool = False,
    include_scan: bool = False,
    ota_publication: OtaPublication = OtaPublication(),
) -> PackagePlan:
    """Validate build inputs and produce a package plan without writing files."""

    build_root, build_dir, build_plan = _build_inputs(Path(build_output_dir))
    pinned_build = build_plan.get("pinned_release") is True
    if pinned_release and not pinned_build:
        raise PackageError("--pinned-release requires a pinned build-plan.json")
    if cve_report_only and not pinned_build:
        raise PackageError("--cve-report-only requires a pinned build-plan.json")
    if include_scan and pinned_build:
        raise PackageError("--include-scan is for ordinary packages; pinned packaging already includes the scan")
    try:
        project = existing_directory(project_dir, label="Project directory")
        output = firmware_output(project) if output_dir is None else validate_output_directory(output_dir, project_dir=project)
    except PathSafetyError as error:
        raise PackageError(str(error)) from error
    shared_root = build_root / "source-checkout" if pinned_build else project
    pinned_manifest = _pinned_manifest_path(build_root, build_plan)
    shared_manifest = manifest
    if pinned_manifest is not None:
        manifest = shared_manifest = load_manifest(pinned_manifest)
    elif pinned_build and manifest.source is not None:
        try:
            relative_manifest = manifest.source.relative_to(project)
            shared_manifest = load_manifest(shared_root / relative_manifest)
        except ValueError as error:
            raise PackageError(f"cannot load pinned manifest for package artifacts: {error}") from error
    product = manifest.products.get(product_name)
    if product is None:
        raise PackageError(f"unknown product: {product_name}")
    if profile not in product.profiles:
        raise PackageError(f"product {product_name} does not support profile: {profile}")
    package_product = shared_manifest.products.get(product_name)
    if package_product is None:
        raise PackageError(f"product {product_name} is missing from the pinned manifest")
    version_resolution: VersionResolution | None = None
    automatic_version = package_version in {None, "auto"}
    version_dependency = build_root / "supla-device-checkout" if pinned_build else supla_device_dir
    captured = build_plan.get("ota_metadata")
    if "ota_metadata" in build_plan and not isinstance(captured, dict):
        raise PackageError("invalid OTA metadata in build-plan.json")
    if captured is not None and (
        build_plan.get("product"), build_plan.get("binary"), build_plan.get("target"), build_plan.get("profile")
    ) != (product_name, product.binary, product.target, profile):
        raise PackageError("OTA metadata belongs to a different build product or profile")
    try:
        if captured is None:
            source_version = resolve_package_version(
                shared_manifest, product_name, shared_root, supla_device_dir=version_dependency,
            )
        elif "version_resolution" in captured:
            source_version = VersionResolution.from_build_metadata(captured["version_resolution"])
        else:
            raise VersionError(str(captured.get("resolution_error", "build has no package version metadata")))
    except (VersionError, UnicodeDecodeError) as error:
        if automatic_version or pinned_build:
            raise PackageError(str(error)) from error
        source_version = None
    if automatic_version and source_version is not None:
        version_resolution = source_version
        package_version = source_version.package_version
    if not isinstance(package_version, str) or not _VERSION_RE.fullmatch(package_version):
        raise PackageError(
            f"package version contains unsupported characters: {package_version!r}"
        )
    board = (shared_root if pinned_manifest is not None else project) / product.directory
    if not board.is_dir():
        raise PackageError(f"board directory does not exist: {board}")
    artifact_board = shared_root / package_product.directory
    try:
        if pinned_build:
            assert source_version is not None
            validate_board_review(shared_root, artifact_board, source_version, profile)
        device_data_path, device_data = read_device_data_archive(artifact_board, product_name)
        data_act_reports = read_data_act_reports(artifact_board, product_name)
    except ValueError as error:
        raise PackageError(str(error)) from error
    sdkconfig_path = build_dir / "sdkconfig"
    if not sdkconfig_path.is_file():
        sdkconfig_path = build_root / "sdkconfig"
    _check_sdkconfig(
        sdkconfig_path,
        product=product_name,
        target=product.target,
        profile=profile,
        flash_encryption=product.flash_encryption,
    )

    artifacts = [
        PackageArtifact(_required_artifact(build_dir, member), member)
        for member in (*firmware_image_members(product.binary), "flash_args", "flasher_args.json")
    ]
    artifacts.append(PackageArtifact(sdkconfig_path, "sdkconfig"))
    elf = PackageArtifact(
        _required_artifact(build_dir, f"{product.binary}.elf"), f"{product.binary}.elf"
    )
    board_artifacts = [
        PackageArtifact(_required_board_artifact(board, product.partitions), product.partitions)
    ]
    warnings = []
    for relative in product.extra_artifacts:
        if relative == DEVICE_DATA_ARCHIVE or relative in data_act_reports:
            continue
        if not pinned_build and relative in _SCAN_MEMBERS:
            warnings.append(f"Ignoring manifest artifact {relative}: packaging generates it from the current build")
            continue
        _reject_plaintext_secret(relative)
        board_artifacts.append(PackageArtifact(_required_board_artifact(board, relative), relative))
    readme = board / "README.md"
    if readme.is_file():
        board_artifacts.append(
            PackageArtifact(_required_board_artifact(board, "README.md"), "README.md")
        )
    artifacts.extend(board_artifacts)
    shared_artifacts = [PackageArtifact(
        device_data_path, DEVICE_DATA_ARCHIVE, device_data, device_data_path.stat().st_mtime,
    )]
    shared_artifacts.extend(
        PackageArtifact(path, member, data, path.stat().st_mtime)
        for member, (path, data) in data_act_reports.items()
    )
    for relative in shared_manifest.package_artifacts:
        member = PurePosixPath(relative).name
        if not pinned_build and member in _SCAN_MEMBERS:
            warnings.append(f"Ignoring manifest artifact {relative}: packaging generates {member} from the current build")
            continue
        _reject_plaintext_secret(relative)
        source = _required_board_artifact(shared_root, relative)
        _reject_plaintext_secret(source.relative_to(shared_root.resolve()).as_posix())
        if member in {"SHA256SUMS", "package-info.json", elf.member, _UPDATES_MEMBER, *_RELEASE_MEMBERS, *_REVIEW_MEMBERS}:
            raise PackageError(f"reserved package artifact name: {member}")
        shared_artifacts.append(PackageArtifact(source, member))
    targets_source = ota_publication.targets_source
    if targets_source is not None:
        private_sources = {targets_source}
        if pinned_build and targets_source.is_relative_to(project):
            private_sources.add(shared_root / targets_source.relative_to(project))
        if any(artifact.source in private_sources for artifact in (*artifacts, elf, *shared_artifacts)):
            raise PackageError("the plaintext OTA targets file must be excluded from package artifacts")
    artifacts = _portable_artifacts(
        artifacts, elf, product, board, build_dir, build_plan, shared_artifacts=shared_artifacts,
    )
    artifacts.extend(shared_artifacts)
    try:
        ota = (
            package_product.ota if captured is None else
            None if captured.get("identity") is None else
            OtaIdentity.from_dict(captured["identity"], "build-plan OTA identity")
        )
    except ValueError as error:
        raise PackageError(str(error)) from error
    if pinned_build:
        expected_ota = package_product.ota
        if expected_ota is None:
            raise PackageError(f"{product_name}: set ota in the producer manifest and rebuild with supla-idf")
        if ota != expected_ota or captured is None or captured.get("validated_identity") != expected_ota.to_dict():
            raise PackageError("pinned build has no matching validated OTA identity; rebuild with supla-idf")
    version = build_version = description = None
    if source_version is not None:
        version = source_version.supla_version
        build_version = f"v{source_version.board_version_number}"
    elif match := _UPDATE_VERSION_RE.fullmatch(package_version):
        version, build_version = match.groups()
    changelog_board = shared_root / package_product.directory
    if captured is not None:
        if captured.get("changelog_error"):
            raise PackageError(str(captured["changelog_error"]))
        description = captured.get("description")
        missing_description = captured.get("description_warning") or "build has no OTA changelog entry"
    elif version is not None and (pinned_build or not build_plan):
        try:
            description, missing_description = release_description(changelog_board, version, build_version)
        except VersionError as error:
            raise PackageError(str(error)) from error
    else:
        missing_description = "build has no captured OTA changelog entry"
    if description is None:
        if pinned_build:
            raise PackageError(str(missing_description))
        if profile in {"release", "release_logs"}:
            warnings.append(str(missing_description))
    ota_version = version
    if version is not None and not is_normal_ota_version(version):
        message = f"expected a normal numeric OTA version, got {version}"
    elif ota is not None:
        if captured is None or version is None or captured.get("validated_version") != version:
            message = (
                captured.get("version_warning") if captured is not None else None
            ) or "build has no validated firmware OTA version; rebuild with supla-idf"
        elif captured.get("firmware_sha256") != hashlib.sha256(
            (build_dir / f"{product.binary}.bin").read_bytes()
        ).hexdigest():
            message = "firmware image differs from the build with the validated OTA version"
        else:
            message = None
    else:
        message = None
    if message:
        if pinned_build:
            raise PackageError(str(message))
        warnings.append(str(message))
        ota_version = None
    artifacts.append(PackageArtifact(
        build_root / "build-plan.json" if captured is not None else
        changelog_board / "CHANGELOG.md" if description is not None else shared_manifest.source or sdkconfig_path,
        _UPDATES_MEMBER,
        json_bytes({
            "schemaVersion": 1,
            "service": "https://updates.supla.org",
            "status": "configured" if ota is not None else "unconfigured",
            "manufacturerId": None if ota is None else ota.manufacturer_id,
            "productId": None if ota is None else ota.product_id,
            "productName": None if ota is None else ota.product_name,
            "platform": _OTA_PLATFORM_IDS[product.target],
            "version": ota_version,
            "buildVersion": build_version,
            "description": description,
            "target": product.target,
            "firmware": f"{product.binary}.bin",
            "packageVersion": package_version,
            "profile": profile,
            "isBeta": ota_publication.beta,
            "isSecurityUpdate": ota_publication.security,
            "targets": ota_publication.targets,
        }),
    ))
    identity: dict[str, object] = {
        "product": product_name, "binary": product.binary, "target": product.target, "profile": profile,
        "idf_version": manifest.idf_version, "provenance": _package_provenance(build_plan),
    }
    if pinned_build:
        if any(build_plan.get(field) != identity[field] for field in ("product", "binary", "target", "profile")):
            raise PackageError("pinned build plan does not match the selected product or profile")
        if product.supla_device_commit is None or build_plan.get("supla_device_commit") != product.supla_device_commit:
            raise PackageError("pinned build plan does not match the manifest's SUPLA commit")
        supla_version = build_plan.get("supla_device_version")
        if version != supla_version:
            raise PackageError("resolved SUPLA version does not match the pinned build's SUPLA version")
        identity.update(pinned_release=True, supla_device_commit=product.supla_device_commit,
                        supla_device_version=supla_version)
        if cve_report_only:
            identity["cve_report_only"] = True
        artifacts.extend(_release_artifacts(build_root, artifacts, elf, identity))
    all_artifacts = tuple(artifacts)
    with_elf = all_artifacts + (elf,)
    member_names = [artifact.member for artifact in all_artifacts]
    if len(set(member_names)) != len(member_names):
        raise PackageError("package artifact member names are duplicated")
    archive_path, archive_with_elf_path = package_archive_paths(
        output, product.binary, package_version, profile, cve_report_only=cve_report_only,
    )
    info: dict[str, object] = {
        **identity,
        "format_version": 1,
        "flash_contract_version": 1,
        "device_data_contract_version": 1,
        "data_act_contract_version": 1,
        "package_version": package_version,
        "version_mode": "auto" if version_resolution is not None else "explicit",
        "version_resolution": (
            None if version_resolution is None else {
                key: value for key, value in version_resolution.to_dict().items()
                if not key.endswith(("_dir", "_file"))
            }
        ),
        "flash_encryption": product.flash_encryption,
        "members": member_names,
        "members_with_elf": [artifact.member for artifact in with_elf],
        "manifest": None if manifest.source is None else manifest.source.name,
        "toolkit_version": manifest.toolkit_version,
        "supla_device_ref": manifest.supla_device_ref,
    }
    return PackagePlan(
        product=product_name,
        target=product.target,
        profile=profile,
        package_version=package_version,
        version_resolution=version_resolution,
        flash_encryption=product.flash_encryption,
        project_dir=project,
        board_dir=board,
        build_dir=build_dir,
        output_dir=output,
        artifacts=all_artifacts,
        artifacts_with_elf=with_elf,
        archive_path=archive_path,
        archive_with_elf_path=archive_with_elf_path,
        info=info,
        in_project_firmware=output_dir is None,
        warnings=tuple(warnings),
        generate_scan=not pinned_build,
        require_scan=include_scan,
    )


def _portable_artifacts(
    artifacts: list[PackageArtifact], elf: PackageArtifact, product: Product, board: Path, build_dir: Path,
    build_plan: Mapping[str, object], *, shared_artifacts: list[PackageArtifact],
) -> list[PackageArtifact]:
    """Resolve known build files and declare external inputs without reading secrets."""
    try:
        available = {artifact.source.resolve(): artifact.member for artifact in artifacts
                     if artifact.member not in {"flash_args", "flasher_args.json"}}
        execution_path = build_plan.get("execution_board_dir", build_plan.get("board_dir", str(board)))
        if not isinstance(execution_path, str):
            raise PackageError("build-plan.json board directory must be a path string")
        execution_board = Path(execution_path)
        for artifact in artifacts:
            try:
                relative = artifact.source.relative_to(board)
            except ValueError:
                continue
            available[(execution_board / relative).resolve()] = artifact.member
        declared_sources = {}
        declared_files = {}
        for name, source, _ in product.factory_inputs:
            for source_board in (board, execution_board):
                path = (source_board / source).resolve()
                declared_sources[path] = name
                try:
                    stat = path.stat()
                except FileNotFoundError:
                    continue
                declared_files[(stat.st_dev, stat.st_ino)] = name
        if declared_sources:
            for artifact in (*artifacts, *shared_artifacts, elf):
                stat = artifact.source.stat()
                name = declared_sources.get(artifact.source.resolve()) or declared_files.get((stat.st_dev, stat.st_ino))
                if name is not None:
                    raise PackageError(f"factory input {name} cannot be included as package artifact: {artifact.member}")
        requirements = factory_partition_requirements(
            parse_binary_partition_table((build_dir / PARTITION_TABLE_MEMBER).read_bytes())
            if product.factory_inputs else (),
            {name: partition for name, _, partition in product.factory_inputs},
        )
        flasher = json.loads((build_dir / "flasher_args.json").read_bytes())
        if not isinstance(flasher, dict) or not isinstance(flasher.get("flash_files"), dict) or not flasher["flash_files"]:
            raise PackageError("flasher_args.json flash_files must be a non-empty object")
        flash_files = {}
        seen_offsets = set()
        for raw_offset, raw_source in flasher["flash_files"].items():
            offset = offset_value(raw_offset)
            if offset in seen_offsets or not isinstance(raw_source, str):
                raise PackageError("duplicate flash offset or invalid source")
            seen_offsets.add(offset)
            source_path = (build_dir / raw_source).resolve()
            if raw_source.startswith(FACTORY_PREFIX) or source_path in declared_sources:
                name = raw_source.removeprefix(FACTORY_PREFIX) if raw_source.startswith(FACTORY_PREFIX) else declared_sources[source_path]
                if name not in requirements:
                    raise PackageError(f"undeclared factory input: {name}")
                if requirements[name]["offset"] != f"0x{offset:x}":
                    raise PackageError(f"factory input has wrong flash offset: {name}")
                member = FACTORY_PREFIX + name
            elif source_path in available:
                member = available[source_path]
                _reject_plaintext_secret(member)
            else:
                raise PackageError(f"undeclared external flash source: {raw_source}")
            flash_files[f"0x{offset:x}"] = member
        for name, requirement in requirements.items():
            requirement_offset = requirement["offset"]
            token = FACTORY_PREFIX + name
            if requirement_offset in flash_files and flash_files[requirement_offset] != token:
                raise PackageError(f"factory input offset conflicts with packaged image: {name}")
            flash_files[requirement_offset] = token
        portable = {
            "write_flash_args": flasher.get("write_flash_args"),
            "flash_files": flash_files,
            "extra_esptool_args": flasher.get("extra_esptool_args"),
        }
        generated = {
            "flasher_args.json": json_bytes(portable),
            "flash_args": flash_args_text(portable),
            "factory-inputs.json": json_bytes({"format_version": 1, "partitions": product.partitions, "inputs": requirements}),
        }
        if any(artifact.member == "factory-inputs.json" for artifact in artifacts):
            raise PackageError("factory-inputs.json is a reserved package member")
        result = [PackageArtifact(a.source, a.member, generated.get(a.member)) for a in artifacts]
        result.append(PackageArtifact(board / product.partitions, "factory-inputs.json", generated["factory-inputs.json"]))
        payload = {a.member: a.source.read_bytes() if a.content is None else a.content for a in result}
        validate_contract(payload, binary=product.binary, target=product.target)
        return result
    except (ValueError, TypeError, KeyError) as error:
        raise PackageError(str(error)) from error


def _prepare_output(output: Path) -> None:
    marker = output / ".supla-tools-owner"
    if output.exists() and not output.is_dir():
        raise PackageError(f"package output path is not a directory: {output}")
    if output.exists() and any(output.iterdir()) and not marker.is_file():
        raise PackageError(f"package output is not toolkit-owned and is not empty: {output}")
    output.mkdir(parents=True, exist_ok=True)
    if not marker.exists():
        marker.write_text("supla-idf-tools\n", encoding="utf-8")


def _archive_payload(
    artifacts: tuple[PackageArtifact, ...], info: Mapping[str, object]
) -> dict[str, bytes]:
    payload = {
        artifact.member: artifact.source.read_bytes() if artifact.content is None else artifact.content
        for artifact in artifacts
    }
    if info.get("flash_contract_version") == 1:
        try:
            validate_contract(payload, binary=info.get("binary"), target=info.get("target"))
        except ValueError as error:
            raise PackageError(str(error)) from error
    if info.get("pinned_release") is True:
        _validate_release_evidence(payload, info)
    checksums = {
        member: hashlib.sha256(data).hexdigest()
        for member, data in sorted(payload.items())
    }
    checksum_text = "".join(f"{digest}  {member}\n" for member, digest in checksums.items())
    package_info = dict(info)
    package_info["members"] = list(payload)
    package_info["sha256"] = checksums
    payload["SHA256SUMS"] = checksum_text.encode("utf-8")
    payload["package-info.json"] = (
        json.dumps(package_info, indent=2, sort_keys=True) + "\n"
    ).encode("utf-8")
    return payload


def _write_archive(
    path: Path, artifacts: tuple[PackageArtifact, ...], info: Mapping[str, object],
    timestamps: Mapping[str, tuple[int, ...]], packaged_at: tuple[int, ...],
) -> None:
    if path.exists() or path.is_symlink():
        raise PackageError(f"refusing to overwrite existing package: {path}")
    payload = _archive_payload(artifacts, info)
    try:
        destination = path.open("xb")
    except FileExistsError as error:
        raise PackageError(f"refusing to overwrite existing package: {path}") from error
    try:
        with destination, zipfile.ZipFile(destination, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
            for member in sorted(payload):
                _safe_member(member)
                entry = zipfile.ZipInfo(member, date_time=timestamps.get(member, packaged_at))
                entry.compress_type = zipfile.ZIP_DEFLATED
                entry.external_attr = 0o644 << 16
                archive.writestr(entry, payload[member])
    except BaseException:
        path.unlink(missing_ok=True)
        raise


def _generate_package_scan(plan: PackagePlan, tool: str) -> tuple[list[PackageArtifact], str | None]:
    description = plan.build_dir / "project_description.json"
    if not description.is_file():
        return [], "ZIP has no SBOM or CVE report: build did not produce project_description.json"
    executable = shutil.which(tool)
    if executable is None:
        return [], f"ZIP has no SBOM or CVE report: {tool} was not found"
    tool = str(Path(executable).resolve())
    with tempfile.TemporaryDirectory(prefix="supla-scan-") as directory:
        sbom_path = Path(directory) / "sbom.spdx"
        try:
            sbom = generate_spdx(
                description, sbom_path, tool=tool, environment=os.environ, timeout=_AUTOMATIC_SCAN_TIMEOUT,
            )
            local_paths = (plan.project_dir, plan.build_dir, Path(directory), Path(tool))
            if any(os.fsencode(path) in sbom for path in local_paths):
                raise SbomError("esp-idf-sbom output contains a local build or checkout path")
            sbom_path.write_bytes(sbom)
        except (SbomError, OSError) as error:
            return [], f"ZIP has no SBOM or CVE report: {error}"
        artifacts = [PackageArtifact(description, "sbom.spdx", sbom)]
        try:
            _, report = check_cves(sbom_path, tool=tool, local_db=False, timeout=_AUTOMATIC_SCAN_TIMEOUT)
        except (SbomError, OSError) as error:
            return artifacts, f"ZIP includes SBOM but no CVE report: {error}"
        artifacts.append(PackageArtifact(description, CVE_REPORT, json_bytes(report)))
        _, records = scan_records(report)
        return artifacts, unassessed_cve_warning(records)


def _with_automatic_scan(plan: PackagePlan, tool: str) -> PackagePlan:
    scan, warning = _generate_package_scan(plan, tool)
    if plan.require_scan and len(scan) != len(_SCAN_MEMBERS):
        raise PackageError(f"--include-scan requires fresh SBOM and CVE results. {warning}")
    artifacts = (*plan.artifacts, *scan)
    with_elf = (*artifacts, *plan.artifacts_with_elf[len(plan.artifacts):])
    return replace(
        plan,
        artifacts=artifacts,
        artifacts_with_elf=with_elf,
        info={**plan.info, "members": [item.member for item in artifacts],
              "members_with_elf": [item.member for item in with_elf]},
        warnings=(*plan.warnings, warning) if warning else plan.warnings,
    )


def run_package(
    plan: PackagePlan, *, dry_run: bool = False, scan_tool: str = "esp-idf-sbom",
    progress: Callable[[str], None] | None = None,
) -> PackageExecution:
    """Create both package variants, or return the plan without writing."""

    if dry_run:
        return PackageExecution(plan=plan)
    report_progress = progress or (lambda _: None)
    report_progress("checking package destinations")
    check_archive_paths((plan.archive_path, plan.archive_with_elf_path))
    if plan.generate_scan:
        report_progress("generating SBOM and scanning for CVEs")
        plan = _with_automatic_scan(plan, scan_tool)
    report_progress("preparing package files and checksums")
    packaged_at = localtime(time())[:6]
    timestamps = {}
    for artifact in plan.artifacts_with_elf:
        modified = artifact.source_mtime
        if artifact.content is None:
            modified = artifact.source.stat().st_mtime
        if modified is not None:
            date_time = localtime(modified)[:6]
            if 1980 <= date_time[0] <= 2107:
                timestamps[artifact.member] = date_time
    if plan.in_project_firmware:
        firmware_output(plan.project_dir).mkdir(exist_ok=True)
    else:
        _prepare_output(plan.output_dir)
    report_progress(f"writing {plan.archive_path.name}")
    _write_archive(plan.archive_path, plan.artifacts, plan.info, timestamps, packaged_at)
    try:
        report_progress(f"writing {plan.archive_with_elf_path.name}")
        _write_archive(plan.archive_with_elf_path, plan.artifacts_with_elf, plan.info, timestamps, packaged_at)
    except BaseException:
        plan.archive_path.unlink(missing_ok=True)
        raise
    return PackageExecution(plan=plan, archives=(plan.archive_path, plan.archive_with_elf_path))


def _verify_checksum_file(raw: bytes, payload: Mapping[str, bytes], errors: list[str]) -> None:
    try:
        lines = raw.decode("utf-8").splitlines()
    except UnicodeDecodeError:
        errors.append("SHA256SUMS is not UTF-8")
        return
    listed: dict[str, str] = {}
    for line in lines:
        parts = line.split("  ", 1)
        if len(parts) != 2 or not re.fullmatch(r"[0-9a-f]{64}", parts[0]):
            errors.append(f"invalid SHA256SUMS line: {line!r}")
            continue
        if parts[1] in listed:
            errors.append(f"duplicate SHA256SUMS entry: {parts[1]}")
            continue
        listed[parts[1]] = parts[0]
    for member, digest in listed.items():
        if member not in payload:
            errors.append(f"SHA256SUMS references missing member: {member}")
        elif hashlib.sha256(payload[member]).hexdigest() != digest:
            errors.append(f"checksum mismatch: {member}")
    for member in payload:
        if member not in listed:
            errors.append(f"member is missing from SHA256SUMS: {member}")


def verify_package(
    package_path: Path | str,
    *,
    product: str | None = None,
    profile: str | None = None,
    package_version: str | None = None,
    pinned_release: bool = False,
) -> VerifyReport:
    """Verify archive safety, metadata, required members, and checksums."""

    package = Path(package_path).expanduser().resolve()
    errors: list[str] = []
    warnings: list[str] = []
    info: dict[str, object] | None = None
    try:
        with zipfile.ZipFile(package, "r") as archive:
            entries = archive.infolist()
            names = [entry.filename for entry in entries]
            if len(set(names)) != len(names):
                errors.append("archive contains duplicate members")
            for entry in entries:
                name = entry.filename
                try:
                    _safe_member(name)
                except PackageError as error:
                    errors.append(str(error))
                if (entry.external_attr >> 16) & 0o170000 == 0o120000:
                    errors.append(f"archive contains a symbolic-link member: {name}")
            raw_members = {
                name: archive.read(name)
                for name in names
                if name not in {"SHA256SUMS", "package-info.json"}
            }
            if "package-info.json" not in names:
                errors.append("archive is missing package-info.json")
            else:
                try:
                    decoded = json.loads(archive.read("package-info.json"))
                    if not isinstance(decoded, dict) or decoded.get("format_version") != 1:
                        errors.append("package-info.json has unsupported format")
                    else:
                        info = decoded
                except (UnicodeDecodeError, json.JSONDecodeError) as error:
                    errors.append(f"invalid package-info.json: {error}")
            if "SHA256SUMS" not in names:
                errors.append("archive is missing SHA256SUMS")
            else:
                _verify_checksum_file(archive.read("SHA256SUMS"), raw_members, errors)
            if info is not None:
                marker = info.get("pinned_release")
                report_only = info.get("cve_report_only", False)
                if "pinned_release" in info and not isinstance(marker, bool):
                    errors.append("package-info.json pinned_release must be a boolean")
                if not isinstance(report_only, bool) or (report_only and marker is not True):
                    errors.append("package-info.json cve_report_only must be a boolean and requires a pinned build")
                if report_only is True:
                    if pinned_release:
                        errors.append("pinned release verification requires a completed CVE review")
                    else:
                        warning = CVE_REPORT_ONLY_WARNING
                        try:
                            report = json.loads(raw_members[CVE_REPORT])
                            _, records = scan_records(report)
                            warning = cve_report_only_warning(records)
                        except (KeyError, TypeError, ValueError, UnicodeDecodeError, SbomError):
                            pass
                        warnings.append(warning)
                if marker is True:
                    try:
                        _validate_release_evidence(raw_members, info)
                    except PackageError as error:
                        errors.append(str(error))
                elif pinned_release or "supla_device_commit" in info or "supla_device_version" in info:
                    errors.append("package-info.json requires pinned_release: true")
                if info.get("flash_contract_version") == 1 or "factory-inputs.json" in raw_members:
                    try:
                        requirements = validate_contract(raw_members, binary=info.get("binary"), target=info.get("target"))
                        if requirements:
                            warnings.append("factory inputs required: " + ", ".join(sorted(requirements)))
                    except ValueError as error:
                        errors.append(str(error))
                if "device_data_contract_version" in info:
                    version = info["device_data_contract_version"]
                    if type(version) is not int or version != 1:
                        errors.append("package-info.json has unsupported device_data_contract_version")
                    elif DEVICE_DATA_ARCHIVE not in raw_members:
                        errors.append(f"package is missing required device-data archive: {DEVICE_DATA_ARCHIVE}")
                    elif not has_age_header(raw_members[DEVICE_DATA_ARCHIVE]):
                        errors.append(f"invalid age header in device-data archive: {DEVICE_DATA_ARCHIVE}")
                if "data_act_contract_version" in info:
                    version = info["data_act_contract_version"]
                    if type(version) is not int or version != 1:
                        errors.append("package-info.json has unsupported data_act_contract_version")
                    else:
                        for member in DATA_ACT_REPORTS:
                            if not raw_members.get(member):
                                errors.append(f"package is missing or has an empty required Data Act report: {member}")
                required = info.get("members")
                if not isinstance(required, list) or any(
                    not isinstance(item, str) for item in required
                ):
                    errors.append("package-info.json members must be an array of strings")
                else:
                    if len(set(required)) != len(required):
                        errors.append("package-info.json members must not contain duplicates")
                    declared_members = set(required)
                    for member in required:
                        try:
                            _safe_member(member)
                        except PackageError as error:
                            errors.append(str(error))
                        if member not in names:
                            errors.append(f"package-info.json references missing member: {member}")
                    payload_members = set(raw_members)
                    if payload_members != declared_members:
                        missing = sorted(declared_members - payload_members)
                        extra = sorted(payload_members - declared_members)
                        if missing:
                            errors.append(
                                "package-info.json members are missing archive payloads: "
                                + ", ".join(missing)
                            )
                        if extra:
                            errors.append(
                                "archive contains payloads absent from package-info.json: "
                                + ", ".join(extra)
                            )
                    declared_sha = info.get("sha256")
                    if not isinstance(declared_sha, dict):
                        errors.append("package-info.json sha256 must be an object")
                    else:
                        if set(declared_sha) != payload_members:
                            errors.append(
                                "package-info.json sha256 keys do not match archive payloads"
                            )
                        for member, data in raw_members.items():
                            expected_digest = declared_sha.get(member)
                            actual_digest = hashlib.sha256(data).hexdigest()
                            if expected_digest != actual_digest:
                                errors.append(f"package-info.json checksum mismatch: {member}")
                if product is not None and info.get("product") != product:
                    errors.append(
                        f"package product is {info.get('product')!r}, expected {product!r}"
                    )
                provenance = info.get("provenance")
                if provenance is not None and not isinstance(provenance, dict):
                    errors.append("package-info.json provenance must be an object or null")
                if profile is not None and info.get("profile") != profile:
                    errors.append(
                        f"package profile is {info.get('profile')!r}, expected {profile!r}"
                    )
                if (
                    package_version is not None
                    and info.get("package_version") != package_version
                ):
                    errors.append(
                        "package version is "
                        f"{info.get('package_version')!r}, expected {package_version!r}"
                    )
    except (FileNotFoundError, IsADirectoryError):
        errors.append(f"package does not exist: {package}")
    except zipfile.BadZipFile:
        errors.append(f"invalid ZIP archive: {package}")
    return VerifyReport(package, not errors, tuple(errors), tuple(warnings), info)
