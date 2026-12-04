"""Compose a read-only product partition, NVS, and flash layout plan."""

from __future__ import annotations

from dataclasses import dataclass
import hashlib
from pathlib import Path
from typing import Mapping

from .factory import FactoryError, FlashPlan, plan_flash
from .flash_contract import PARTITION_TABLE_MEMBER
from .manifest import Manifest
from .nvs import NvsError, NvsPlan, plan_nvs
from .paths import PathSafetyError, existing_directory
from .validators import (
    PartitionEntry,
    ValidationError,
    ValidationReport,
    parse_binary_partition_table,
    parse_partition_table,
    validate_partition_entries,
    validate_partitions,
)


class LayoutError(ValueError):
    """Raised when a product layout plan cannot be assembled safely."""


@dataclass(frozen=True)
class DeviceLayoutPlan:
    """A product-scoped, non-mutating view of all flash-related inputs."""

    product: str
    target: str
    project_dir: Path
    board_dir: Path
    partition_table: Path
    flash_size: int | None
    partitions: ValidationReport
    nvs_partitions: tuple[PartitionEntry, ...]
    nvs_plan: NvsPlan | None = None
    flash_plan: FlashPlan | None = None

    @property
    def ok(self) -> bool:
        """Return whether every selected layout input passed validation."""

        return self.partitions.ok

    def to_dict(self) -> dict[str, object]:
        """Return stable JSON data for CI and factory audit records."""

        return {
            "ok": self.ok,
            "product": self.product,
            "target": self.target,
            "project_dir": str(self.project_dir),
            "board_dir": str(self.board_dir),
            "partition_table": str(self.partition_table),
            "flash_size": self.flash_size,
            "partitions": self.partitions.to_dict(),
            "nvs": {
                "partitions": [entry.to_dict() for entry in self.nvs_partitions],
                "plan": None if self.nvs_plan is None else self.nvs_plan.to_dict(),
            },
            "flash_plan": None if self.flash_plan is None else self.flash_plan.to_dict(),
        }


def _board_path(project: Path, relative: str, product: str) -> Path:
    """Resolve a manifest path while keeping it inside the board directory."""

    board = (project / relative).resolve()
    try:
        board.relative_to(project)
    except ValueError as error:
        raise LayoutError(f"{product}: board path escapes project directory: {relative}") from error
    if not board.is_dir():
        raise LayoutError(f"{product}: board directory does not exist: {board}")
    return board


def _partition_path(board: Path, relative: str, product: str) -> Path:
    path = (board / relative).resolve()
    try:
        path.relative_to(board)
    except ValueError as error:
        raise LayoutError(
            f"{product}: partition path escapes board directory: {relative}"
        ) from error
    if not path.is_file():
        raise LayoutError(f"{product}: partition table does not exist: {path}")
    return path


def _csv_entries(table: Path) -> tuple[PartitionEntry, ...]:

    try:
        return parse_partition_table(table)
    except ValidationError:
        # The validation report already contains the user-facing parse error.
        # Returning no NVS rows keeps the layout report inspectable instead of
        # replacing it with a second exception.
        return ()


def plan_device_layout(
    manifest: Manifest,
    product_name: str,
    project_dir: Path | str,
    *,
    flash_size: int | None = None,
    nvs_input: Path | str | None = None,
    nvs_output: Path | str | None = None,
    nvs_partition_name: str = "nvs",
    idf_path: Path | str | None = None,
    nvs_version: int = 2,
    package_dir: Path | str | None = None,
    port: str | None = None,
    chip: str | None = None,
    esptool: str = "esptool",
    before: str | None = None,
    after: str | None = None,
    write_command: str = "write-flash",
    factory_input_dir: Path | str | None = None,
    factory_inputs: Mapping[str, str] | None = None,
) -> DeviceLayoutPlan:
    """Build a product layout plan without generating files or touching hardware.

    The partition table is always validated.  NVS generation and factory
    flashing are represented as plans only when their explicit inputs are
    supplied.  A package plan must identify the same product and target as the
    selected manifest entry.
    """

    product = manifest.products.get(product_name)
    if product is None:
        raise LayoutError(f"unknown product: {product_name}")
    try:
        project = existing_directory(project_dir, label="Project directory")
    except PathSafetyError as error:
        raise LayoutError(str(error)) from error
    board = _board_path(project, product.directory, product_name)
    if (nvs_input is None) != (nvs_output is None):
        raise LayoutError("--nvs-input and --nvs-output must be supplied together")

    flash_plan: FlashPlan | None = None
    if package_dir is None and (factory_input_dir is not None or factory_inputs):
        raise LayoutError("factory inputs require --package-dir")
    if package_dir is not None:
        try:
            flash_plan = plan_flash(
                package_dir,
                port=port,
                chip=chip,
                esptool=esptool,
                before=before,
                after=after,
                write_command=write_command,
                factory_input_dir=factory_input_dir,
                factory_inputs=factory_inputs,
            )
        except (FactoryError, OSError) as error:
            raise LayoutError(str(error)) from error
        if flash_plan.product != product_name:
            raise LayoutError(
                f"flash package product {flash_plan.product} differs from selected product {product_name}"
            )
        if flash_plan.target != product.target:
            raise LayoutError(
                f"flash package target {flash_plan.target} differs from manifest target {product.target}"
            )
        table_image = next((image for image in flash_plan.images if image.member == PARTITION_TABLE_MEMBER), None)
        if table_image is None:
            raise LayoutError("flash package has no binary partition table in its flash plan")
        table = table_image.source
        try:
            content = table.read_bytes()
            if hashlib.sha256(content).hexdigest() != table_image.sha256:
                raise LayoutError("partition table checksum changed after flash plan verification")
            entries = parse_binary_partition_table(content)
        except (ValidationError, OSError) as error:
            raise LayoutError(str(error)) from error
        report = validate_partition_entries(table, entries, flash_size=flash_size)
    else:
        table = _partition_path(board, product.partitions, product_name)
        report = validate_partitions(table, flash_size=flash_size)
        entries = _csv_entries(table) if report.details else ()

    nvs_plan: NvsPlan | None = None
    if nvs_input is not None and nvs_output is not None:
        try:
            nvs_plan = plan_nvs(
                nvs_input,
                table,
                nvs_output,
                partition_name=nvs_partition_name,
                idf_path=idf_path,
                nvs_version=nvs_version,
                project_dir=project,
                partition_entries=entries if flash_plan is not None else None,
            )
        except (NvsError, OSError) as error:
            raise LayoutError(str(error)) from error

    return DeviceLayoutPlan(
        product=product_name,
        target=product.target,
        project_dir=project,
        board_dir=board,
        partition_table=table,
        flash_size=flash_size,
        partitions=report,
        nvs_partitions=tuple(
            entry for entry in entries if entry.partition_type.lower() == "data" and entry.subtype.lower() == "nvs"
        ),
        nvs_plan=nvs_plan,
        flash_plan=flash_plan,
    )
