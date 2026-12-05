"""Plan and run ESP-IDF NVS partition generation without fixed offsets."""

from __future__ import annotations

from dataclasses import dataclass
import os
from pathlib import Path
import sys
from typing import IO, Mapping

from .command import CommandResult, CommandRunner
from .paths import PathSafetyError, existing_directory, validate_output_directory
from .validators import PartitionEntry, ValidationError, parse_partition_table


class NvsError(ValueError):
    """Raised when NVS generation inputs are incomplete or unsafe."""


@dataclass(frozen=True)
class NvsPlan:
    """Validated inputs for one NVS partition generator invocation."""

    input_csv: Path
    partition_table: Path
    partition_name: str
    partition_offset: int
    partition_size: int
    output: Path
    idf_path: Path
    generator: Path
    nvs_version: int
    command: tuple[str, ...]

    def to_dict(self) -> dict[str, object]:
        return {
            "input_csv": str(self.input_csv),
            "partition_table": str(self.partition_table),
            "partition_name": self.partition_name,
            "partition_offset": self.partition_offset,
            "partition_size": self.partition_size,
            "output": str(self.output),
            "idf_path": str(self.idf_path),
            "generator": str(self.generator),
            "nvs_version": self.nvs_version,
            "command": list(self.command),
        }


@dataclass(frozen=True)
class NvsExecution:
    """NVS plan and generator process result."""

    plan: NvsPlan
    result: CommandResult

    def to_dict(self) -> dict[str, object]:
        return {
            "ok": self.result.returncode == 0,
            "dry_run": not self.result.executed,
            "plan": self.plan.to_dict(),
            "result": self.result.to_dict(),
            "output_exists": self.plan.output.is_file(),
            "output_size": self.plan.output.stat().st_size
            if self.plan.output.is_file()
            else None,
        }


def _input_file(path: Path | str, label: str) -> Path:
    resolved = Path(path).expanduser().resolve()
    if not resolved.is_file():
        raise NvsError(f"{label} does not exist: {resolved}")
    return resolved


def _output_file(path: Path | str, *, project_dir: Path | str | None = None) -> Path:
    requested = Path(path).expanduser()
    # Check the path before resolving it so a dangling symlink cannot bypass
    # the no-overwrite rule.
    if requested.exists() or requested.is_symlink():
        resolved = requested.resolve()
        raise NvsError(f"refusing to overwrite existing NVS output: {resolved}")
    resolved = requested.resolve()
    if resolved.name in {"", ".", ".."}:
        raise NvsError(f"NVS output must be a file: {resolved}")
    try:
        validate_output_directory(resolved.parent, project_dir=project_dir)
    except PathSafetyError as error:
        raise NvsError(str(error)) from error
    return resolved


def _idf_generator(
    idf_path: Path | str | None,
    environment: Mapping[str, str],
) -> tuple[Path, Path]:
    candidate: Path | str | None = idf_path
    if candidate is None:
        candidate = environment.get("IDF_PATH")
    if candidate is None:
        raise NvsError("IDF_PATH is required; pass --idf-path")
    try:
        root = existing_directory(candidate, label="ESP-IDF directory")
    except PathSafetyError as error:
        raise NvsError(str(error)) from error
    generator = root / "components/nvs_flash/nvs_partition_generator/nvs_partition_gen.py"
    if not generator.is_file():
        raise NvsError(f"NVS generator does not exist: {generator}")
    return root, generator


def _partition(entries: tuple[PartitionEntry, ...], name: str) -> PartitionEntry:
    matches = [entry for entry in entries if entry.name == name]
    if not matches:
        raise NvsError(f"NVS partition does not exist: {name}")
    entry = matches[0]
    if entry.partition_type.lower() != "data" or entry.subtype.lower() != "nvs":
        raise NvsError(
            f"partition {name} is not an NVS data partition: "
            f"type={entry.partition_type}, subtype={entry.subtype}"
        )
    if entry.size % 4096:
        raise NvsError(f"NVS partition size is not a multiple of 4096: {entry.size}")
    return entry


def plan_nvs(
    input_csv: Path | str,
    partition_table: Path | str,
    output: Path | str,
    *,
    partition_name: str = "nvs",
    idf_path: Path | str | None = None,
    nvs_version: int = 2,
    project_dir: Path | str | None = None,
    environment: Mapping[str, str] | None = None,
    partition_entries: tuple[PartitionEntry, ...] | None = None,
) -> NvsPlan:
    """Resolve the selected partition size and build a generator command."""

    if nvs_version not in (1, 2):
        raise NvsError(f"unsupported NVS format version: {nvs_version}")
    source_csv = _input_file(input_csv, "NVS CSV input")
    table = _input_file(partition_table, "partition table")
    output_path = _output_file(output, project_dir=project_dir)
    if partition_entries is None:
        try:
            partition_entries = parse_partition_table(table)
        except ValidationError as error:
            raise NvsError(str(error)) from error
    selected = _partition(partition_entries, partition_name)
    values = dict(os.environ if environment is None else environment)
    idf_root, generator = _idf_generator(idf_path, values)
    command = (
        sys.executable,
        str(generator),
        "generate",
        "--version",
        str(nvs_version),
        str(source_csv),
        str(output_path),
        str(selected.size),
    )
    return NvsPlan(
        input_csv=source_csv,
        partition_table=table,
        partition_name=selected.name,
        partition_offset=selected.offset,
        partition_size=selected.size,
        output=output_path,
        idf_path=idf_root,
        generator=generator,
        nvs_version=nvs_version,
        command=command,
    )


def _prepare_output(plan: NvsPlan) -> None:
    if plan.output.exists() or plan.output.is_symlink():
        raise NvsError(f"refusing to overwrite existing NVS output: {plan.output}")
    plan.output.parent.mkdir(parents=True, exist_ok=True)


def run_nvs(
    plan: NvsPlan,
    *,
    dry_run: bool = False,
    runner: CommandRunner | None = None,
    environment: Mapping[str, str] | None = None,
    stream: bool = False,
    stdout_sink: IO[str] | None = None,
    stderr_sink: IO[str] | None = None,
) -> NvsExecution:
    """Run the ESP-IDF generator, or return a non-mutating dry-run result."""

    if dry_run:
        result = (runner or CommandRunner(dry_run=True)).run(
            plan.command,
            cwd=plan.input_csv.parent,
        )
        return NvsExecution(plan, result)
    _prepare_output(plan)
    process_environment = None if environment is None else dict(environment)
    result = (runner or CommandRunner()).run(
        plan.command,
        cwd=plan.input_csv.parent,
        env=process_environment,
        stream=stream,
        stdout_sink=stdout_sink,
        stderr_sink=stderr_sink,
    )
    if result.returncode == 0:
        if not plan.output.is_file():
            raise NvsError(f"NVS generator did not create output: {plan.output}")
        actual_size = plan.output.stat().st_size
        if actual_size != plan.partition_size:
            raise NvsError(
                f"NVS output size is {actual_size}, expected {plan.partition_size}"
            )
    return NvsExecution(plan, result)
