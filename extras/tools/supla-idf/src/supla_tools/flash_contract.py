"""Portable package flash references and explicit station-supplied inputs."""

import json
from pathlib import Path, PurePosixPath
import re
from typing import Mapping, TypedDict

from .sdkconfig import parse_sdkconfig_text
from .validators import PartitionEntry, parse_binary_partition_table, validate_partition_entries

FACTORY_PREFIX = "factory-input:"
_NAME = re.compile(r"^[A-Za-z0-9][A-Za-z0-9_.-]*$")
PARTITION_TABLE_MEMBER = "partition_table/partition-table.bin"


def firmware_image_members(binary: str) -> tuple[str, ...]:
    """Names of the build-produced images packaged for flashing."""
    return ("bootloader/bootloader.bin", PARTITION_TABLE_MEMBER, "ota_data_initial.bin", f"{binary}.bin")


class FlashContractError(ValueError):
    """A package has unsafe or inconsistent flash references."""


class FactoryInputRequirement(TypedDict):
    partition: str
    offset: str
    max_size: int


def safe_member(value: object) -> str:
    if not isinstance(value, str) or not value or "\\" in value or "\x00" in value:
        raise FlashContractError(f"unsafe flash member: {value!r}")
    path = PurePosixPath(value)
    if path.is_absolute() or ".." in path.parts or str(path) != value or value == ".":
        raise FlashContractError(f"unsafe flash member: {value!r}")
    return value


def offset_value(value: object) -> int:
    if not isinstance(value, str) or re.fullmatch(r"(?:0[xX][0-9a-fA-F]+|[0-9]+)", value) is None:
        raise FlashContractError(f"invalid flash offset: {value!r}")
    number = int(value, 16 if value.lower().startswith("0x") else 10)
    if number % 0x1000:
        raise FlashContractError(f"unaligned flash offset: {value}")
    return number


def json_bytes(value: object) -> bytes:
    return (json.dumps(value, indent=2, sort_keys=True) + "\n").encode("utf-8")


def flash_args_text(flasher: Mapping) -> bytes:
    """Keep placeholders in raw esptool args so incomplete flashing fails."""
    import shlex
    lines = [shlex.join(flasher["write_flash_args"])]
    for offset, member in sorted(flasher["flash_files"].items(), key=lambda item: offset_value(item[0])):
        lines.append(shlex.join([offset, member]))
    return ("\n".join(lines) + "\n").encode("utf-8")


def factory_partition_requirements(
    entries: tuple[PartitionEntry, ...], names: Mapping[str, str],
) -> dict[str, FactoryInputRequirement]:
    """Derive the writable regions from the partition table that will be flashed."""
    partitions = {entry.name: entry for entry in entries}
    requirements: dict[str, FactoryInputRequirement] = {}
    for name, partition_name in names.items():
        entry = partitions.get(partition_name)
        if entry is None:
            raise FlashContractError(f"factory input {name}: partition is missing from binary table: {partition_name}")
        kind = entry.partition_type
        if kind != "data" and not (kind.startswith("0x") and 0x40 <= int(kind, 16) <= 0xFE):
            raise FlashContractError(f"factory input requires a data partition: {name}")
        requirements[name] = {
            "partition": partition_name, "offset": f"0x{entry.offset:x}", "max_size": entry.size,
        }
    return requirements


def _validate_image_positions(
    payload: Mapping[str, bytes], offsets: Mapping[str, int], application: str,
    entries: tuple[PartitionEntry, ...],
) -> None:
    config = {
        assignment.symbol: assignment.value
        for assignment in parse_sdkconfig_text(payload["sdkconfig"].decode("utf-8"), source=Path("sdkconfig"))
    }
    for member, symbol in (
        ("bootloader/bootloader.bin", "CONFIG_BOOTLOADER_OFFSET_IN_FLASH"),
        (PARTITION_TABLE_MEMBER, "CONFIG_PARTITION_TABLE_OFFSET"),
    ):
        if symbol not in config:
            raise FlashContractError(f"sdkconfig lacks {symbol}")
        expected = offset_value(config[symbol])
        if offsets[member] != expected:
            raise FlashContractError(f"{member} must be flashed at {expected:#x} according to {symbol}")
    address = offsets[application]
    slot = next((entry for entry in entries if entry.partition_type == "app" and entry.offset == address), None)
    if slot is None:
        raise FlashContractError(f"{application} has no application partition at {address:#x}")
    if len(payload[application]) > slot.size:
        raise FlashContractError(f"{application} exceeds application partition {slot.name} at {address:#x}")


def validate_contract(
    payload: Mapping[str, bytes], *, binary: object, target: object = None,
) -> dict[str, FactoryInputRequirement]:
    """Validate requirements, package members, partition bounds and raw args."""
    try:
        specification = json.loads(payload["factory-inputs.json"])
        flasher = json.loads(payload["flasher_args.json"])
        if not isinstance(specification, dict) or specification.get("format_version") != 1:
            raise FlashContractError("unsupported factory-inputs.json format")
        if set(specification) != {"format_version", "partitions", "inputs"}:
            raise FlashContractError("unsupported factory-inputs.json fields")
        partitions_member = safe_member(specification["partitions"])
        if partitions_member not in payload:
            raise FlashContractError("partition CSV is missing from package")
        requirements = specification["inputs"]
        if not isinstance(requirements, dict):
            raise FlashContractError("factory inputs must be an object")
        if not isinstance(flasher, dict):
            raise FlashContractError("flasher_args.json must be an object")
        extra = flasher.get("extra_esptool_args")
        if not isinstance(extra, dict) or not isinstance(extra.get("chip"), str):
            raise FlashContractError("extra_esptool_args must declare the chip")
        if target is not None and extra["chip"] != target:
            raise FlashContractError("flash chip differs from package target")
        for key in ("chip", "before", "after"):
            value = extra.get(key)
            if value is not None and (not isinstance(value, str) or not value or value.startswith("-")):
                raise FlashContractError(f"invalid esptool {key}")
        if "stub" in extra and not isinstance(extra["stub"], bool):
            raise FlashContractError("esptool stub must be boolean")
        write_args = flasher.get("write_flash_args")
        if not isinstance(write_args, list) or len(write_args) % 2 or any(not isinstance(x, str) for x in write_args):
            raise FlashContractError("invalid write_flash_args")
        seen_options = set()
        for option, value in zip(write_args[::2], write_args[1::2]):
            if option not in {"--flash-mode", "--flash-size", "--flash-freq"} or option in seen_options or not value or value.startswith("-"):
                raise FlashContractError("unsupported or invalid write_flash_args")
            seen_options.add(option)
        flash_files = flasher.get("flash_files")
        if not isinstance(flash_files, dict) or not flash_files:
            raise FlashContractError("flash_files must be a non-empty object")
        if not isinstance(binary, str) or _NAME.fullmatch(binary) is None:
            raise FlashContractError("package must declare the application binary")
        application = safe_member(f"{binary}.bin")
        required_images = {application, "bootloader/bootloader.bin", PARTITION_TABLE_MEMBER}
        entries = parse_binary_partition_table(payload[PARTITION_TABLE_MEMBER])
        report = validate_partition_entries(Path(PARTITION_TABLE_MEMBER), entries)
        if report.errors:
            raise FlashContractError("; ".join(report.errors))
        declarations = {}
        for name, requirement in requirements.items():
            if not isinstance(name, str) or _NAME.fullmatch(name) is None or name in {".", ".."}:
                raise FlashContractError("invalid factory input name")
            if not isinstance(requirement, dict) or set(requirement) != {"partition", "offset", "max_size"}:
                raise FlashContractError(f"invalid factory input: {name}")
            if not isinstance(requirement["partition"], str):
                raise FlashContractError(f"invalid factory partition name: {name}")
            declarations[name] = requirement["partition"]
        expected = factory_partition_requirements(entries, declarations)
        tokens = {}
        for name, requirement in requirements.items():
            offset = offset_value(requirement["offset"])
            size = requirement["max_size"]
            if (type(size) is not int or size != expected[name]["max_size"]
                    or offset != offset_value(expected[name]["offset"])):
                raise FlashContractError(f"factory input differs from binary partition table: {name}")
            tokens[FACTORY_PREFIX + name] = (offset, size)
        regions = []
        used_tokens = set()
        offsets: dict[str, int] = {}
        for raw_offset, member in flash_files.items():
            offset = offset_value(raw_offset)
            if not isinstance(member, str) or member in offsets:
                raise FlashContractError("duplicate or invalid flash member")
            offsets[member] = offset
            if member.startswith(FACTORY_PREFIX):
                if member not in tokens or tokens[member][0] != offset:
                    raise FlashContractError(f"undeclared or misplaced factory input: {member}")
                size = tokens[member][1]
                used_tokens.add(member)
            else:
                safe_member(member)
                if member not in payload:
                    raise FlashContractError(f"missing flash member: {member}")
                size = len(payload[member])
                if size == 0:
                    raise FlashContractError(f"empty flash member: {member}")
            regions.append((offset, offset + size))
        if set(tokens) != used_tokens:
            raise FlashContractError("factory inputs are missing from flash_files")
        if missing := required_images - offsets.keys():
            raise FlashContractError("required images missing from flash_files: " + ", ".join(sorted(missing)))
        _validate_image_positions(payload, offsets, application, entries)
        regions.sort()
        if any(a[1] > b[0] for a, b in zip(regions, regions[1:])):
            raise FlashContractError("flash images or factory partition reservations overlap")
        if payload.get("flash_args") != flash_args_text(flasher):
            raise FlashContractError("flash_args differs from flasher_args.json")
        return requirements
    except (KeyError, TypeError, UnicodeDecodeError, json.JSONDecodeError) as error:
        raise FlashContractError(f"invalid flash contract: {error}") from error
