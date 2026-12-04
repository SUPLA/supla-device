"""Plan safe factory-station flashing from an extracted firmware package."""

from __future__ import annotations

from dataclasses import dataclass
import hashlib
import json
from pathlib import Path, PurePosixPath
import re
from typing import Mapping

from .paths import PathSafetyError, existing_directory
from .flash_contract import FACTORY_PREFIX, validate_contract


class FactoryError(ValueError):
    """Raised when a factory package cannot be converted into a flash plan."""


@dataclass(frozen=True)
class FlashImage:
    """One verified package member and its flash address."""

    offset: int
    member: str
    source: Path
    size: int
    sha256: str
    origin: str = "package"

    def to_dict(self) -> dict[str, object]:
        return {
            "offset": self.offset,
            "member": self.member,
            "source": str(self.source),
            "size": self.size,
            "sha256": self.sha256,
            "origin": self.origin,
        }


@dataclass(frozen=True)
class FlashPlan:
    """A validated, shell-free esptool command for a factory station."""

    package_dir: Path
    product: str
    target: str
    package_version: str
    chip: str
    port: str | None
    esptool: str
    before: str
    after: str
    stub: bool
    write_command: str
    write_flash_args: tuple[str, ...]
    images: tuple[FlashImage, ...]
    command: tuple[str, ...]

    def to_dict(self) -> dict[str, object]:
        return {
            "package_dir": str(self.package_dir),
            "product": self.product,
            "target": self.target,
            "package_version": self.package_version,
            "chip": self.chip,
            "port": self.port,
            "esptool": self.esptool,
            "before": self.before,
            "after": self.after,
            "stub": self.stub,
            "write_command": self.write_command,
            "write_flash_args": list(self.write_flash_args),
            "images": [image.to_dict() for image in self.images],
            "command": list(self.command),
            "checksums_verified": True,
            "ready": True,
            "factory_input_digests_are_observations": True,
        }


_SHA256_RE = re.compile(r"^[0-9a-fA-F]{64}$")
_OFFSET_RE = re.compile(r"^(?:0[xX][0-9a-fA-F]+|[0-9]+)$")
_WRITE_OPTIONS = frozenset({"--flash-mode", "--flash-size", "--flash-freq"})
_WRITE_COMMANDS = frozenset({"write-flash", "write_flash"})


def _safe_member(root: Path, member: str) -> Path:
    if not isinstance(member, str) or not member or "\x00" in member or "\\" in member:
        raise FactoryError(f"unsafe flash package member: {member!r}")
    path = PurePosixPath(member)
    if path.is_absolute() or ".." in path.parts or str(path) != member:
        raise FactoryError(f"unsafe flash package member: {member!r}")
    raw_source = root / Path(*path.parts)
    if raw_source.is_symlink():
        raise FactoryError(f"flash package member must not be a symbolic link: {member}")
    source = raw_source.resolve()
    try:
        source.relative_to(root)
    except ValueError as error:
        raise FactoryError(f"flash package member escapes package: {member}") from error
    if not source.is_file():
        raise FactoryError(f"flash package member is missing: {member}")
    return source


def _read_json(path: Path) -> Mapping[str, object]:
    try:
        value = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, UnicodeDecodeError, json.JSONDecodeError) as error:
        raise FactoryError(f"cannot read {path.name}: {error}") from error
    if not isinstance(value, Mapping):
        raise FactoryError(f"{path.name} must contain a JSON object")
    return value


def _read_checksums(root: Path) -> dict[str, str]:
    path = root / "SHA256SUMS"
    if not path.is_file():
        raise FactoryError(f"flash package checksum file is missing: {path}")
    checksums: dict[str, str] = {}
    try:
        lines = path.read_text(encoding="utf-8").splitlines()
    except (OSError, UnicodeDecodeError) as error:
        raise FactoryError(f"cannot read {path}: {error}") from error
    for line_number, line in enumerate(lines, 1):
        if not line.strip():
            continue
        fields = line.split(maxsplit=1)
        if len(fields) != 2 or not _SHA256_RE.fullmatch(fields[0]):
            raise FactoryError(f"line {line_number}: invalid SHA256SUMS entry")
        member = fields[1].removeprefix("*")
        _safe_member(root, member)
        if member in checksums:
            raise FactoryError(f"duplicate SHA256SUMS member: {member}")
        checksums[member] = fields[0].lower()
    return checksums


def _write_args(value: object) -> tuple[str, ...]:
    if not isinstance(value, list) or len(value) % 2:
        raise FactoryError("flasher_args.json write_flash_args must be option/value pairs")
    if any(not isinstance(item, str) for item in value):
        raise FactoryError("flasher_args.json write_flash_args must contain strings")
    args = tuple(value)
    options_seen: set[str] = set()
    for index in range(0, len(args), 2):
        option, argument = args[index : index + 2]
        if option not in _WRITE_OPTIONS:
            raise FactoryError(f"unsupported flash option in package: {option}")
        if option in options_seen:
            raise FactoryError(f"duplicate flash option in package: {option}")
        options_seen.add(option)
        if not argument or argument.startswith("-"):
            raise FactoryError(f"invalid value for flash option {option}: {argument!r}")
    return args


def _parse_images(
    root: Path,
    value: object,
    checksums: Mapping[str, str],
    factory_sources: Mapping[str, Path] | None = None,
) -> tuple[FlashImage, ...]:
    if not isinstance(value, Mapping) or not value:
        raise FactoryError("flasher_args.json flash_files must be a non-empty object")
    images: list[FlashImage] = []
    offsets: set[int] = set()
    members: set[str] = set()
    for offset_text, member in value.items():
        if not isinstance(offset_text, str) or _OFFSET_RE.fullmatch(offset_text) is None:
            raise FactoryError(f"invalid flash offset: {offset_text!r}")
        offset = int(offset_text, 0 if offset_text.lower().startswith("0x") else 10)
        if offset % 0x1000:
            raise FactoryError(f"flash offset is not 0x1000-aligned: {offset_text}")
        if offset in offsets:
            raise FactoryError(f"duplicate flash offset: {offset_text}")
        if not isinstance(member, str) or member in members:
            raise FactoryError(f"duplicate or invalid flash member: {member!r}")
        external = member.startswith(FACTORY_PREFIX)
        if external:
            source = (factory_sources or {}).get(member)
            if source is None:
                raise FactoryError(f"missing factory input: {member}")
        else:
            source = _safe_member(root, member)
        expected = checksums.get(member)
        if expected is None and not external:
            raise FactoryError(f"flash member is absent from SHA256SUMS: {member}")
        digest = hashlib.sha256(source.read_bytes()).hexdigest()
        if not external and digest != expected:
            raise FactoryError(f"SHA-256 mismatch for flash member: {member}")
        offsets.add(offset)
        members.add(member)
        images.append(FlashImage(offset, member, source, source.stat().st_size, digest,
                                 "factory-input" if external else "package"))
    images.sort(key=lambda image: image.offset)
    for previous, current in zip(images, images[1:]):
        if current.offset < previous.offset + previous.size:
            raise FactoryError(
                f"flash images overlap: {previous.member} and {current.member}"
            )
    return tuple(images)


def plan_flash(
    package_dir: Path | str,
    *,
    port: str | None = None,
    chip: str | None = None,
    esptool: str = "esptool",
    before: str | None = None,
    after: str | None = None,
    write_command: str = "write-flash",
    factory_input_dir: Path | str | None = None,
    factory_inputs: Mapping[str, str] | None = None,
) -> FlashPlan:
    """Validate an extracted package and return a non-executing flash plan."""

    if not isinstance(write_command, str) or write_command not in _WRITE_COMMANDS:
        raise FactoryError(f"unsupported esptool write command: {write_command}")
    if not isinstance(esptool, str) or not esptool:
        raise FactoryError("esptool command must not be empty")
    if port is not None and (
        not isinstance(port, str) or not port or port.startswith("-")
    ):
        raise FactoryError("serial port must be a non-option value")
    try:
        root = existing_directory(package_dir, label="Flash package directory")
    except PathSafetyError as error:
        raise FactoryError(str(error)) from error
    flasher_path = root / "flasher_args.json"
    info_path = root / "package-info.json"
    info = _read_json(info_path)
    checksums = _read_checksums(root)
    requirements = {}
    if info.get("flash_contract_version") == 1 or (root / "factory-inputs.json").exists():
        payload = {}
        for member, digest in checksums.items():
            raw = _safe_member(root, member).read_bytes()
            if hashlib.sha256(raw).hexdigest() != digest:
                raise FactoryError(f"SHA-256 mismatch for package member: {member}")
            payload[member] = raw
        try:
            requirements = validate_contract(payload, binary=info.get("binary"), target=info.get("target"))
        except ValueError as error:
            raise FactoryError(str(error)) from error
        flasher = json.loads(payload["flasher_args.json"])
    else:
        flasher = _read_json(flasher_path)
    supplied = dict(factory_inputs or {})
    unknown = set(supplied) - set(requirements)
    if unknown:
        raise FactoryError("unknown factory inputs: " + ", ".join(sorted(unknown)))
    missing = set(requirements) - set(supplied)
    if missing:
        raise FactoryError("missing factory inputs: " + ", ".join(sorted(missing)))
    factory_sources = {}
    if supplied:
        if factory_input_dir is None:
            raise FactoryError("--factory-input-dir is required for factory inputs")
        try:
            input_root = existing_directory(factory_input_dir, label="Factory input directory")
        except PathSafetyError as error:
            raise FactoryError(str(error)) from error
        for name, relative in supplied.items():
            source = _safe_member(input_root, relative)
            size = source.stat().st_size
            if size == 0 or size > requirements[name]["max_size"]:
                raise FactoryError(f"factory input {name} size must be between 1 and {requirements[name]['max_size']}")
            factory_sources[FACTORY_PREFIX + name] = source
    product = info.get("product")
    target = info.get("target")
    version = info.get("package_version")
    if not isinstance(product, str) or not product:
        raise FactoryError("package-info.json product is missing")
    if not isinstance(target, str) or not target:
        raise FactoryError("package-info.json target is missing")
    if not isinstance(version, str) or not version:
        raise FactoryError("package-info.json package_version is missing")
    extra = flasher.get("extra_esptool_args")
    if not isinstance(extra, Mapping):
        raise FactoryError("flasher_args.json extra_esptool_args is missing")
    package_chip = extra.get("chip")
    if package_chip is not None and (
        not isinstance(package_chip, str) or not package_chip
    ):
        raise FactoryError("package chip must be a non-empty string")
    if isinstance(package_chip, str) and package_chip != target:
        raise FactoryError(f"package chip {package_chip} differs from target {target}")
    if chip is not None and (
        not isinstance(chip, str) or not chip or chip.startswith("-")
    ):
        raise FactoryError("requested chip must be a non-option value")
    if chip and chip != (package_chip or target):
        raise FactoryError(
            f"requested chip {chip} differs from package chip {package_chip or target}"
        )
    selected_chip = chip or package_chip or target
    if selected_chip.startswith("-"):
        raise FactoryError("selected chip must be a non-option value")
    package_before = extra.get("before", "default-reset")
    package_after = extra.get("after", "hard-reset")
    selected_before = package_before if before is None else before
    selected_after = package_after if after is None else after
    if (
        not isinstance(selected_before, str)
        or not selected_before
        or selected_before.startswith("-")
    ):
        raise FactoryError("esptool before mode is invalid")
    if (
        not isinstance(selected_after, str)
        or not selected_after
        or selected_after.startswith("-")
    ):
        raise FactoryError("esptool after mode is invalid")
    stub_value = extra.get("stub", True)
    if not isinstance(stub_value, bool):
        raise FactoryError("esptool stub setting must be boolean")
    write_args = _write_args(flasher.get("write_flash_args"))
    images = _parse_images(root, flasher.get("flash_files"), checksums, factory_sources)
    command: list[str] = [esptool, "--chip", selected_chip]
    if port is not None:
        command.extend(("--port", port))
    command.extend(("--before", selected_before, "--after", selected_after))
    if not stub_value:
        command.append("--no-stub")
    command.extend((write_command, *write_args))
    for image in images:
        command.extend((f"0x{image.offset:x}", str(image.source)))
    return FlashPlan(
        package_dir=root,
        product=product,
        target=target,
        package_version=version,
        chip=selected_chip,
        port=port,
        esptool=esptool,
        before=selected_before,
        after=selected_after,
        stub=stub_value,
        write_command=write_command,
        write_flash_args=write_args,
        images=images,
        command=tuple(command),
    )
