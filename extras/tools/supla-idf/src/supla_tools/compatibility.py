"""Build-backed comparison between a legacy producer script and the toolkit."""

from __future__ import annotations

from dataclasses import dataclass, replace
import os
from pathlib import Path
import shutil
from typing import IO, Iterable, Mapping

from .build import BuildError, BuildExecution, BuildPlan, plan_build, run_build, validate_idf_version
from .command import CommandResult, CommandRunner
from .build_runtime import limited_environment, snapshot_sources
from .compare import CompareError, CompareReport, compare_artifacts
from .manifest import Manifest
from .paths import PathSafetyError, existing_directory, validate_output_directory


class CompatibilityError(ValueError):
    """Raised when a build comparison cannot be prepared safely."""


MAX_BUILD_JOBS = 6


@dataclass(frozen=True)
class CompatibilityPlan:
    """All inputs and commands for one legacy/toolkit build comparison."""

    product: str
    profile: str
    manifest_path: Path | None
    project_dir: Path
    supla_device_dir: Path
    toolkit_dir: Path
    output_root: Path
    legacy_script: Path
    binary: str
    partition_relative: str
    legacy_clone_dir: Path
    toolkit_clone_dir: Path
    legacy_build_command: tuple[str, ...]
    toolkit_build: BuildPlan
    compare_left: Path
    compare_right: Path
    ignore: tuple[str, ...]
    firmware_normalization: str = "esp-image-build-metadata"

    def to_dict(self) -> dict[str, object]:
        return {
            "product": self.product,
            "profile": self.profile,
            "manifest": None if self.manifest_path is None else str(self.manifest_path),
            "project_dir": str(self.project_dir),
            "supla_device_dir": str(self.supla_device_dir),
            "toolkit_dir": str(self.toolkit_dir),
            "output_root": str(self.output_root),
            "legacy_script": str(self.legacy_script),
            "binary": self.binary,
            "partition": self.partition_relative,
            "legacy_clone_dir": str(self.legacy_clone_dir),
            "toolkit_clone_dir": str(self.toolkit_clone_dir),
            "legacy_build_command": list(self.legacy_build_command),
            "toolkit_build": self.toolkit_build.to_dict(),
            "compare_left": str(self.compare_left),
            "compare_right": str(self.compare_right),
            "ignore": list(self.ignore),
            "firmware_normalization": self.firmware_normalization,
        }


@dataclass(frozen=True)
class CompatibilityExecution:
    """Results of both builds and their normalized artifact comparison."""

    plan: CompatibilityPlan
    legacy_result: CommandResult | None
    toolkit_result: BuildExecution | None
    comparison: CompareReport | None
    errors: tuple[str, ...] = ()
    cleanup_requested: bool = False
    cleanup_performed: bool = False
    build_jobs: int = MAX_BUILD_JOBS

    @property
    def builds_ok(self) -> bool:
        return (
            self.legacy_result is not None
            and self.legacy_result.returncode == 0
            and self.toolkit_result is not None
            and self.toolkit_result.result.returncode == 0
        )

    @property
    def dry_run(self) -> bool:
        """Return true when both commands were planned but not executed."""

        return (
            self.legacy_result is not None
            and not self.legacy_result.executed
            and self.toolkit_result is not None
            and not self.toolkit_result.result.executed
        )

    @property
    def ok(self) -> bool:
        if self.dry_run:
            return not self.errors
        return (
            self.builds_ok
            and not self.errors
            and self.comparison is not None
            and self.comparison.ok
        )

    def to_dict(self) -> dict[str, object]:
        return {
            "ok": self.ok,
            "builds_ok": self.builds_ok,
            "dry_run": self.dry_run,
            "plan": self.plan.to_dict(),
            "legacy_result": (
                None if self.legacy_result is None else self.legacy_result.to_dict()
            ),
            "toolkit_result": (
                None if self.toolkit_result is None else self.toolkit_result.to_dict()
            ),
            "comparison": None if self.comparison is None else self.comparison.to_dict(),
            "errors": list(self.errors),
            "cleanup_requested": self.cleanup_requested,
            "cleanup_performed": self.cleanup_performed,
            "build_jobs": self.build_jobs,
        }


def _resolve_script(project: Path, script: Path | str | None) -> Path:
    candidate = project / "build.sh" if script is None else Path(script).expanduser()
    if not candidate.is_absolute():
        candidate = project / candidate
    resolved = candidate.resolve()
    try:
        resolved.relative_to(project)
    except ValueError as error:
        raise CompatibilityError(
            f"legacy build script must be inside the producer checkout: {resolved}"
        ) from error
    if not resolved.is_file():
        raise CompatibilityError(f"legacy build script does not exist: {resolved}")
    return resolved


def _prepare_output_root(path: Path) -> None:
    marker = path / ".supla-tools-owner"
    if path.exists() and not path.is_dir():
        raise CompatibilityError(f"comparison output path is not a directory: {path}")
    if path.exists() and any(path.iterdir()) and not marker.is_file():
        raise CompatibilityError(
            f"comparison output is not toolkit-owned and is not empty: {path}"
        )
    path.mkdir(mode=0o700, parents=True, exist_ok=True)
    if not marker.exists():
        marker.write_text("supla-idf-tools compatibility\n", encoding="utf-8")


def _snapshot_tree(source: Path, destination: Path, label: str) -> None:
    """Copy one producer tree while excluding generated build directories."""

    if destination.exists():
        raise CompatibilityError(
            f"refusing to overwrite {label} snapshot: {destination}"
        )

    try:
        snapshot_sources(source, destination)
    except OSError as error:
        if destination.exists():
            shutil.rmtree(destination)
        raise CompatibilityError(f"cannot create {label} snapshot: {error}") from error


def _snapshot(plan: CompatibilityPlan) -> None:
    """Create isolated source trees for both legacy and toolkit builds."""

    legacy_created = False
    toolkit_created = False
    try:
        _snapshot_tree(plan.project_dir, plan.legacy_clone_dir, "legacy")
        legacy_created = True
        _snapshot_tree(plan.project_dir, plan.toolkit_clone_dir, "toolkit")
        toolkit_created = True
    except CompatibilityError:
        if legacy_created and plan.legacy_clone_dir.exists():
            shutil.rmtree(plan.legacy_clone_dir)
        if toolkit_created and plan.toolkit_clone_dir.exists():
            shutil.rmtree(plan.toolkit_clone_dir)
        raise


def plan_compatibility(
    manifest: Manifest,
    product_name: str,
    project_dir: Path | str,
    supla_device_dir: Path | str,
    output_root: Path | str,
    *,
    profile: str = "release",
    idf_path: Path | str | None = None,
    legacy_script: Path | str | None = None,
    toolkit_dir: Path | str | None = None,
    ignore: Iterable[str] = (),
) -> CompatibilityPlan:
    """Plan isolated legacy and toolkit builds without writing any checkout."""

    if product_name not in manifest.products:
        raise CompatibilityError(f"unknown product: {product_name}")
    try:
        project = existing_directory(project_dir, label="Project directory")
        supla_device = existing_directory(supla_device_dir, label="supla-device directory")
        output = validate_output_directory(output_root, project_dir=project)
    except PathSafetyError as error:
        raise CompatibilityError(str(error)) from error
    toolkit = (
        Path(toolkit_dir).expanduser().resolve()
        if toolkit_dir is not None
        else Path(__file__).resolve().parents[2]
    )
    script = _resolve_script(project, legacy_script)
    product = manifest.products[product_name]
    clone = output / "legacy-checkout"
    toolkit_clone = output / "toolkit-checkout"
    compare_left = output / "normalized" / "legacy"
    compare_right = output / "normalized" / "toolkit"
    try:
        toolkit_build = plan_build(
            manifest,
            product_name,
            project,
            output / "toolkit-build",
            profile=profile,
            supla_device_dir=supla_device,
            idf_path=idf_path,
            toolkit_root=toolkit,
            dry_run=True,
        )
    except BuildError as error:
        raise CompatibilityError(str(error)) from error
    return CompatibilityPlan(
        product=product_name,
        profile=profile,
        manifest_path=manifest.source,
        project_dir=project,
        supla_device_dir=supla_device,
        toolkit_dir=toolkit,
        output_root=output,
        legacy_script=script,
        binary=product.binary,
        partition_relative=product.partitions,
        legacy_clone_dir=clone,
        toolkit_clone_dir=toolkit_clone,
        legacy_build_command=(
            "bash",
            str(clone / script.relative_to(project)),
            product_name,
            profile,
        ),
        toolkit_build=toolkit_build,
        compare_left=compare_left,
        compare_right=compare_right,
        ignore=tuple(str(value) for value in ignore),
    )


def _normalize_firmware(data: bytes) -> bytes:
    """Remove ESP-IDF build metadata while preserving image payload bytes.

    ESP-IDF embeds compile time, the ELF digest, and an image checksum in
    every image.  These values necessarily differ when legacy and toolkit
    builds run at different times or from different checkout paths.  The
    normalized copy is used only for the semantic comparison; raw build
    outputs remain available below each build directory.
    """

    if len(data) < 64 or data[0] != 0xE9:
        return data
    normalized = bytearray(data)
    if normalized[32] == 0x50:
        # esp_bootloader_desc_t: date_time starts at descriptor offset 40.
        normalized[32 + 40 : 32 + 64] = b"\0" * 24
    elif normalized[32:36] == b"\x32\x54\xcd\xab":
        # esp_app_desc_t: time/date at offset 80/96 and ELF SHA at 144.
        normalized[32 + 80 : 32 + 112] = b"\0" * 32
        normalized[32 + 144 : 32 + 176] = b"\0" * 32
    else:
        return data
    # The final checksum and validation SHA cover the metadata above.
    if len(normalized) >= 33:
        normalized[-33:] = b"\0" * 33
    return bytes(normalized)


def _copy_if_file(
    source: Path,
    destination: Path,
    logical: str,
    errors: list[str],
    *,
    normalize_firmware: bool = False,
) -> None:
    if not source.is_file():
        errors.append(f"missing {logical} artifact: {source}")
        return
    destination_path = destination / logical
    destination_path.parent.mkdir(parents=True, exist_ok=True)
    if normalize_firmware and source.suffix.lower() == ".bin":
        destination_path.write_bytes(_normalize_firmware(source.read_bytes()))
    else:
        shutil.copy2(source, destination_path)


def _normalize_artifacts(plan: CompatibilityPlan) -> tuple[CompareReport | None, tuple[str, ...]]:
    """Copy comparable members to stable names and compare them."""

    try:
        board_relative = plan.toolkit_build.board_dir.relative_to(
            plan.toolkit_clone_dir
        )
    except ValueError:
        board_relative = plan.toolkit_build.board_dir.relative_to(plan.project_dir)
    legacy_board = plan.legacy_clone_dir / board_relative
    legacy_candidates = sorted(legacy_board.rglob(f"{plan.binary}.bin"))
    if not legacy_candidates:
        return None, (
            f"legacy build did not produce {plan.binary}.bin below {legacy_board}",
        )
    legacy_build_dir = legacy_candidates[0].parent
    toolkit_build_dir = plan.toolkit_build.build_dir
    errors: list[str] = []
    if plan.compare_left.exists() or plan.compare_right.exists():
        raise CompatibilityError("refusing to overwrite normalized comparison artifacts")
    plan.compare_left.mkdir(parents=True, exist_ok=False)
    plan.compare_right.mkdir(parents=True, exist_ok=False)
    common = (
        (
            "sdkconfig",
            legacy_build_dir / "sdkconfig",
            _toolkit_sdkconfig_path(plan),
        ),
        (
            f"{plan.binary}.bin",
            legacy_build_dir / f"{plan.binary}.bin",
            toolkit_build_dir / f"{plan.binary}.bin",
        ),
        (
            "bootloader/bootloader.bin",
            legacy_build_dir / "bootloader/bootloader.bin",
            toolkit_build_dir / "bootloader/bootloader.bin",
        ),
        (
            "partition_table/partition-table.bin",
            legacy_build_dir / "partition_table/partition-table.bin",
            toolkit_build_dir / "partition_table/partition-table.bin",
        ),
        (
            "ota_data_initial.bin",
            legacy_build_dir / "ota_data_initial.bin",
            toolkit_build_dir / "ota_data_initial.bin",
        ),
        ("flash_args", legacy_build_dir / "flash_args", toolkit_build_dir / "flash_args"),
        (
            "flasher_args.json",
            legacy_build_dir / "flasher_args.json",
            toolkit_build_dir / "flasher_args.json",
        ),
    )
    for logical, legacy_source, toolkit_source in common:
        is_firmware = logical.endswith(".bin")
        _copy_if_file(
            legacy_source,
            plan.compare_left,
            logical,
            errors,
            normalize_firmware=is_firmware,
        )
        _copy_if_file(
            toolkit_source,
            plan.compare_right,
            logical,
            errors,
            normalize_firmware=is_firmware,
        )
    _copy_if_file(
        legacy_board / plan.partition_relative,
        plan.compare_left,
        "partitions.csv",
        errors,
    )
    _copy_if_file(
        plan.toolkit_build.board_dir / plan.partition_relative,
        plan.compare_right,
        "partitions.csv",
        errors,
    )
    try:
        report = compare_artifacts(plan.compare_left, plan.compare_right, ignore=plan.ignore)
    except CompareError as error:
        errors.append(str(error))
        report = None
    return report, tuple(errors)


def _preserve_raw_artifacts(
    plan: CompatibilityPlan,
    legacy_board: Path,
    legacy_build_dir: Path,
    toolkit_build_dir: Path,
) -> None:
    """Keep the raw comparison inputs before removing large build trees."""

    raw_root = plan.output_root / "artifacts"
    specifications = (
        (
            "sdkconfig",
            legacy_build_dir / "sdkconfig",
            toolkit_build_dir.parent / "sdkconfig",
        ),
        (
            f"{plan.binary}.bin",
            legacy_build_dir / f"{plan.binary}.bin",
            toolkit_build_dir / f"{plan.binary}.bin",
        ),
        (
            "bootloader/bootloader.bin",
            legacy_build_dir / "bootloader/bootloader.bin",
            toolkit_build_dir / "bootloader/bootloader.bin",
        ),
        (
            "partition_table/partition-table.bin",
            legacy_build_dir / "partition_table/partition-table.bin",
            toolkit_build_dir / "partition_table/partition-table.bin",
        ),
        (
            "ota_data_initial.bin",
            legacy_build_dir / "ota_data_initial.bin",
            toolkit_build_dir / "ota_data_initial.bin",
        ),
        ("flash_args", legacy_build_dir / "flash_args", toolkit_build_dir / "flash_args"),
        (
            "flasher_args.json",
            legacy_build_dir / "flasher_args.json",
            toolkit_build_dir / "flasher_args.json",
        ),
        (
            "partitions.csv",
            legacy_board / plan.partition_relative,
            plan.toolkit_build.board_dir / plan.partition_relative,
        ),
    )
    for side, index in (("legacy", 1), ("toolkit", 2)):
        for logical, legacy_source, toolkit_source in specifications:
            source = (legacy_source, toolkit_source)[index - 1]
            if not source.is_file():
                continue
            destination = raw_root / side / logical
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(source, destination)


def _cleanup_build_trees(plan: CompatibilityPlan) -> None:
    """Remove only output-owned snapshots and build directories."""

    for path in (
        plan.legacy_clone_dir,
        plan.toolkit_clone_dir,
        plan.toolkit_build.build_dir,
    ):
        if path.exists():
            shutil.rmtree(path)


def _toolkit_sdkconfig_path(plan: CompatibilityPlan) -> Path:
    """Return the final toolkit sdkconfig, accepting legacy idf.py layouts."""

    configured = plan.toolkit_build.sdkconfig_path
    if configured.is_file():
        return configured
    return plan.toolkit_build.build_dir / "sdkconfig"


def run_compatibility(
    plan: CompatibilityPlan,
    *,
    dry_run: bool = False,
    runner: CommandRunner | None = None,
    environment: Mapping[str, str] | None = None,
    stream: bool = False,
    stdout_sink: IO[str] | None = None,
    stderr_sink: IO[str] | None = None,
    cleanup: bool = False,
    build_jobs: int = MAX_BUILD_JOBS,
) -> CompatibilityExecution:
    """Run both builds in isolated locations and compare normalized outputs."""

    if not 1 <= build_jobs <= MAX_BUILD_JOBS:
        raise CompatibilityError(
            f"build_jobs must be between 1 and {MAX_BUILD_JOBS}: {build_jobs}"
        )

    command_runner = runner or CommandRunner(dry_run=dry_run)
    if dry_run:
        legacy_result = command_runner.run(plan.legacy_build_command, cwd=plan.project_dir)
        toolkit_result = run_build(plan.toolkit_build, dry_run=True, runner=command_runner)
        return CompatibilityExecution(
            plan,
            legacy_result,
            toolkit_result,
            None,
            cleanup_requested=cleanup,
            build_jobs=build_jobs,
        )

    version_environment = dict(os.environ if environment is None else environment)
    version_environment.update(plan.toolkit_build.environment)
    validate_idf_version(plan.toolkit_build, version_environment)
    _prepare_output_root(plan.output_root)
    _snapshot(plan)
    toolkit_board = plan.toolkit_clone_dir / plan.toolkit_build.board_dir.relative_to(
        plan.project_dir
    )
    toolkit_command = plan.toolkit_build.command
    if toolkit_command and toolkit_command[-1] == str(plan.toolkit_build.board_dir):
        toolkit_command = toolkit_command[:-1] + (str(toolkit_board),)
    execution_plan = replace(
        plan,
        toolkit_build=replace(
            plan.toolkit_build,
            board_dir=toolkit_board,
            command=toolkit_command,
        ),
    )
    legacy_result = CommandResult(
        args=("snapshot", str(plan.project_dir), str(plan.legacy_clone_dir)),
        returncode=0,
        executed=True,
    )

    process_environment = dict(os.environ if environment is None else environment)
    process_environment = limited_environment(plan.output_root, process_environment, build_jobs)
    process_environment["SUPLA_DEVICE_PATH"] = str(plan.supla_device_dir)
    if (
        plan.toolkit_build.command
        and Path(plan.toolkit_build.command[0]).is_absolute()
        and plan.toolkit_build.command[0].endswith("idf.py")
    ):
        idf_tools = Path(plan.toolkit_build.command[0]).parent
        idf_root = idf_tools.parent
        process_environment["IDF_PATH"] = str(idf_root)
        # Legacy scripts conventionally invoke ``idf.py`` by name.  Make the
        # explicitly selected ESP-IDF checkout available to both invocations,
        # without requiring the caller to source export.sh in advance.
        process_environment["PATH"] = os.pathsep.join(
            (str(idf_tools), process_environment.get("PATH", ""))
        ).rstrip(os.pathsep)
    legacy_result = command_runner.run(
        execution_plan.legacy_build_command,
        cwd=execution_plan.legacy_clone_dir,
        env=process_environment,
        stream=stream,
        terminal=True,
        stdout_sink=stdout_sink,
        stderr_sink=stderr_sink,
    )
    toolkit_result = run_build(
        execution_plan.toolkit_build,
        runner=command_runner,
        environment=process_environment,
        stream=stream,
        stdout_sink=stdout_sink,
        stderr_sink=stderr_sink,
        build_jobs=build_jobs,
        isolate=False,
    )
    if legacy_result.returncode != 0 or toolkit_result.result.returncode != 0:
        if cleanup:
            _cleanup_build_trees(execution_plan)
        return CompatibilityExecution(
            execution_plan,
            legacy_result,
            toolkit_result,
            None,
            cleanup_requested=cleanup,
            cleanup_performed=cleanup,
            build_jobs=build_jobs,
        )

    report, errors = _normalize_artifacts(execution_plan)
    if cleanup:
        legacy_candidates = sorted(
            execution_plan.legacy_clone_dir.rglob(f"{execution_plan.binary}.bin")
        )
        if legacy_candidates:
            _preserve_raw_artifacts(
                execution_plan,
                execution_plan.legacy_clone_dir
                / execution_plan.toolkit_build.board_dir.relative_to(
                    execution_plan.toolkit_clone_dir
                ),
                legacy_candidates[0].parent,
                execution_plan.toolkit_build.build_dir,
            )
        _cleanup_build_trees(execution_plan)
    return CompatibilityExecution(
        execution_plan,
        legacy_result,
        toolkit_result,
        report,
        errors,
        cleanup_requested=cleanup,
        cleanup_performed=cleanup,
        build_jobs=build_jobs,
    )
