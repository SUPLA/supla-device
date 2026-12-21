"""Build and monitor a board using ESP-IDF's local project workspace."""

from __future__ import annotations

from dataclasses import replace
import json
import os
from pathlib import Path
import subprocess
import sys
from typing import TextIO

from .build import BuildError, BuildExecution, BuildPlan, _idf_command, plan_build, run_build
from .flash_contract import PARTITION_TABLE_MEMBER, offset_value
from .manifest import Product, load_manifest
from .project import product_from_directory
from .validators import PartitionEntry, parse_binary_partition_table


def _device_data_binding(product: Product) -> tuple[str, str]:
    return next(
        ((source, partition) for name, source, partition in product.factory_inputs if name == "device-data"),
        ("main/certs/aes_key_devdata.bin", "supla_dev_data"),
    )


def _device_data(board: Path, product: Product) -> tuple[Path, str]:
    source, partition = _device_data_binding(product)
    image = (board / source).resolve()
    if not image.is_relative_to(board):
        raise BuildError(f"device-data image must be inside the board directory: {source}")
    archive = board / f"{source}.age"
    if not image.is_file() or not image.stat().st_size:
        hint = f"Decrypt {archive} to {board / source} first." if archive.is_file() else (
            f"Prepare the decrypted image at {board / source} before building."
        )
        raise BuildError(f"{product.name}: missing or empty decrypted device data. {hint}")
    try:
        with image.open("rb") as binary:
            header = binary.read(40)
    except OSError as error:
        raise BuildError(f"{product.name}: cannot read device data: {image}") from error
    if header.startswith((b"age-encryption.org/v1", b"-----BEGIN AGE ENCRYPTED FILE-----")):
        raise BuildError(f"{product.name}: {image} still contains an age archive. Provide the decrypted image there.")
    if any(char in str(image) for char in ('\n', '\r', ';', '"')) or "]==]" in str(image):
        raise BuildError("decrypted device data path contains unsupported flash argument characters")
    return image, partition


def _device_data_partition(build: Path, partition: str) -> PartitionEntry:
    entries = parse_binary_partition_table((build / PARTITION_TABLE_MEMBER).read_bytes())
    for entry in entries:
        if entry.name == partition:
            return entry
    raise BuildError(f"missing partition {partition} in the local build")


def _verify_device_data(build: Path, image: Path, partition: str) -> int:
    try:
        entry = _device_data_partition(build, partition)
        if not 0 < image.stat().st_size <= entry.size:
            raise ValueError(f"decrypted image does not fit in {partition}")
        files = json.loads((build / "flasher_args.json").read_bytes())["flash_files"]
        if not isinstance(files, dict):
            raise ValueError("flash_files must be an object")
        mappings = [(offset_value(offset), (build / source).resolve()) for offset, source in files.items()]
        relevant = [(offset, path) for offset, path in mappings if offset == entry.offset or path == image]
        if relevant != [(entry.offset, image)]:
            raise ValueError(f"flash target must map decrypted device data exactly once to {partition} at 0x{entry.offset:x}")
    except (KeyError, OSError, TypeError, ValueError) as error:
        raise BuildError(f"invalid debug device-data flash mapping for {partition}: {error}") from error
    return entry.offset


def provision_device_data(*, erase: bool, port: str | None) -> int:
    port = port or os.environ.get("ESPPORT")
    if not port:
        raise BuildError("select the serial port with --port or ESPPORT")
    project, manifest, name = product_from_directory(Path.cwd().resolve())
    product = load_manifest(manifest).products[name]
    board = (project / product.directory).resolve()
    build = board / "build"
    _, partition = _device_data_binding(product)
    image = None if erase else _device_data(board, product)[0]

    if not (build / PARTITION_TABLE_MEMBER).is_file() or not (build / "flasher_args.json").is_file():
        raise BuildError("no local ESP-IDF flash layout; run supla-idf debug first")
    entry = _device_data_partition(build, partition)
    if (entry.partition_type in {"app", "bootloader", "partition_table"}
            or "readonly" in entry.flags or entry.offset % 4096 or entry.size % 4096):
        raise BuildError(f"{partition}: expected a writable, sector-aligned data partition")
    if image is not None and image.stat().st_size > entry.size:
        raise BuildError(f"decrypted image does not fit in {partition}")
    flasher = json.loads((build / "flasher_args.json").read_bytes())
    mappings = flasher.get("flash_files") if isinstance(flasher, dict) else None
    if not isinstance(mappings, dict):
        raise BuildError("missing flash_files in the local flash layout")
    table_offsets = [offset_value(offset) for offset, file in mappings.items() if file == PARTITION_TABLE_MEMBER]
    if len(table_offsets) != 1 or not 0 < table_offsets[0] < entry.offset:
        raise BuildError("invalid partition-table offset in the local flash layout")

    idf = os.environ.get("IDF_PATH")
    if not idf:
        raise BuildError("activate ESP-IDF before working with device data")
    parttool = Path(idf) / "components/partition_table/parttool.py"
    if not parttool.is_file():
        raise BuildError(f"ESP-IDF partition tool not found: {parttool}")
    python_env = os.environ.get("IDF_PYTHON_ENV_PATH")
    python = str(Path(python_env) / "bin/python") if python_env else sys.executable
    probe = [
        python, str(parttool), "--esptool-args", f"chip={product.target}", "--port", port,
        "--partition-table-offset", hex(table_offsets[0]), "get_partition_info",
        "--partition-name", partition, "--info", "offset", "size", "readonly",
    ]
    try:
        result = subprocess.run(probe, cwd=board, check=False, stdout=subprocess.PIPE, text=True)
        if result.returncode:
            raise BuildError(f"could not read the device partition table (exit {result.returncode})\n{result.stdout.strip()}")
        live = result.stdout.rstrip().splitlines()
        if not live or live[-1].split() != [hex(entry.offset), hex(entry.size), "False"]:
            raise BuildError(f"the device's writable {partition} partition does not match the local build")
        command = [python, "-m", "esptool", "--chip", product.target, "--port", port]
        if image is None:
            command.extend(("erase-region", hex(entry.offset), hex(entry.size)))
        else:
            command.extend(("write-flash", hex(entry.offset), str(image)))
        return subprocess.run(command, cwd=board, check=False).returncode
    except KeyboardInterrupt:
        return 130


def plan_local_debug(
    build_dir: Path | None = None, *, supla_device_dir: Path | None = None,
    idf_path: Path | None = None, dry_run: bool = False,
) -> BuildPlan:
    project, manifest, product = product_from_directory(Path.cwd().resolve())
    selected = load_manifest(manifest)
    config = selected.products[product]
    board = (project / config.directory).resolve()
    device_data = _device_data(board, config) if config.flash_encryption else None
    plan = plan_build(
        selected, product, project, (build_dir or board / "build") / ".supla-tools",
        supla_device_dir=supla_device_dir, idf_path=idf_path, dry_run=dry_run, local_debug=True,
    )
    return replace(plan, debug_device_data=device_data)


def debug(
    *, stdout: TextIO, stderr: TextIO, terminal: bool = True, build_jobs: int = 6,
    supla_device_dir: Path | None = None, idf_path: Path | None = None, dry_run: bool = False,
) -> BuildExecution:
    plan = plan_local_debug(supla_device_dir=supla_device_dir, idf_path=idf_path, dry_run=dry_run)
    if dry_run:
        return run_build(plan, dry_run=True)
    stdout.write(f"Building {plan.product} (debug) in {plan.build_dir}\n")
    stdout.flush()
    execution = run_build(
        plan, isolate=False, stream=True, terminal=terminal, build_jobs=build_jobs,
        stdout_sink=stdout, stderr_sink=stderr,
    )
    if plan.debug_device_data is not None and execution.result.returncode == 0:
        image, partition = plan.debug_device_data
        offset = _verify_device_data(plan.build_dir, image, partition)
        stdout.write(f"Device data mapped to {partition} at 0x{offset:x} for idf.py flash\n")
    return execution


def monitor(*, port: str | None) -> int:
    project, manifest, product = product_from_directory(Path.cwd().resolve())
    selected = load_manifest(manifest).products[product]
    board = project / selected.directory
    build = board / "build"
    if not (build / f"{selected.binary}.elf").is_file() or not (build / "project_description.json").is_file():
        raise BuildError("no ELF and ESP-IDF build description; build this board first")
    command = [_idf_command(None, os.environ, required=True)]
    if port is not None:
        command.extend(("--port", port))
    command.append("monitor")
    try:
        return subprocess.run(command, cwd=board, check=False).returncode
    except KeyboardInterrupt:
        return 130
