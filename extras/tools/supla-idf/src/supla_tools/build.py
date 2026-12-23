"""Safe, reproducible ESP-IDF build planning and execution."""

from __future__ import annotations

from contextlib import nullcontext
from dataclasses import dataclass, replace
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
from tempfile import TemporaryDirectory
from typing import IO, Callable, Mapping

from . import __version__
from .command import CommandResult, CommandRunner
from .build_runtime import (
    git_checkout_info, limited_environment, snapshot_git_commit, snapshot_sources, validate_board_review,
)
from .flash_contract import firmware_image_members
from .manifest import Manifest, ManifestError, load_manifest
from .ota_metadata import is_normal_ota_version, release_description, verify_board_build, verify_ota_version
from .paths import (
    PathSafetyError, bundled_supla_device, existing_directory, read_data_act_reports, read_device_data_archive,
    validate_output_directory,
)
from .project import project_inputs, select_manifest
from .sbom import SbomError, generate_spdx
from .sdkconfig import SdkconfigError, resolve_plan
from .sdkconfig_normalize import GeneratedLayer, normalize_plan, write_generated_layers
from .versioning import VersionError, read_board_version, read_supla_version, resolve_package_version


class BuildError(ValueError):
    """Raised when a build cannot be planned safely."""


@dataclass(frozen=True)
class BuildPlan:
    """All inputs to one isolated ``idf.py build`` invocation."""

    product: str
    target: str
    profile: str
    flash_encryption: bool
    project_dir: Path
    board_dir: Path
    output_dir: Path
    build_dir: Path
    sdkconfig_path: Path
    sdkconfig_defaults: tuple[Path, ...]
    command: tuple[str, ...]
    environment: Mapping[str, str]
    manifest_path: Path | None
    toolkit_version: str
    idf_version_expected: str
    manifest: Manifest
    normalization_layers: tuple[GeneratedLayer, ...] = ()
    cmake_project_include_before: Path | None = None
    dependencies_lock_path: Path | None = None
    binary: str = ""
    supla_device_commit: str | None = None
    debug_device_data: tuple[Path, str] | None = None
    certificate_bundle: bool = False
    pinned_provenance: Mapping[str, Mapping[str, object]] | None = None
    producer_checkout_dirty: bool = False

    def to_dict(self) -> dict[str, object]:
        return {
            "product": self.product,
            "binary": self.binary,
            "target": self.target,
            "profile": self.profile,
            "flash_encryption": self.flash_encryption,
            "project_dir": str(self.project_dir),
            "board_dir": str(self.board_dir),
            "output_dir": str(self.output_dir),
            "build_dir": str(self.build_dir),
            "sdkconfig_path": str(self.sdkconfig_path),
            "sdkconfig_defaults": [str(path) for path in self.sdkconfig_defaults],
            "command": list(self.command),
            "environment": dict(sorted(self.environment.items())),
            "manifest": None if self.manifest_path is None else str(self.manifest_path),
            "toolkit_version": self.toolkit_version,
            "idf_version_expected": self.idf_version_expected,
            "supla_device_commit": self.supla_device_commit,
            "sdkconfig_normalization": [
                layer.to_dict() for layer in self.normalization_layers
            ],
            "cmake_project_include_before": (
                None
                if self.cmake_project_include_before is None
                else str(self.cmake_project_include_before)
            ),
            "dependencies_lock_path": (
                None
                if self.dependencies_lock_path is None
                else str(self.dependencies_lock_path)
            ),
        }


@dataclass(frozen=True)
class BuildExecution:
    """The plan and process result, including metadata file locations."""

    plan: BuildPlan
    result: CommandResult
    plan_metadata: Path | None = None
    result_metadata: Path | None = None
    provenance: Mapping[str, object] | None = None
    warnings: tuple[str, ...] = ()

    def to_dict(self) -> dict[str, object]:
        return {
            "plan": self.plan.to_dict(),
            "result": self.result.to_dict(),
            "plan_metadata": None if self.plan_metadata is None else str(self.plan_metadata),
            "result_metadata": None if self.result_metadata is None else str(self.result_metadata),
            "provenance": self.provenance,
            "warnings": list(self.warnings),
        }


def _idf_command(
    idf_path: Path | str | None,
    environment: Mapping[str, str],
    *,
    required: bool,
) -> str:
    if idf_path is not None:
        try:
            root = existing_directory(idf_path, label="ESP-IDF directory")
        except PathSafetyError as error:
            raise BuildError(str(error)) from error
        candidate = root / "tools" / "idf.py"
        if not candidate.is_file():
            raise BuildError(f"ESP-IDF idf.py does not exist: {candidate}")
        return str(candidate)
    on_path = shutil.which("idf.py", path=environment.get("PATH"))
    if on_path:
        return on_path
    configured = environment.get("IDF_PATH")
    if configured:
        root = Path(configured).expanduser().resolve()
        candidate = root / "tools" / "idf.py"
        if candidate.is_file():
            return str(candidate)
        if required:
            raise BuildError(f"ESP-IDF idf.py does not exist: {candidate}")
    if required:
        raise BuildError("idf.py was not found; source ESP-IDF export.sh or pass --idf-path")
    return "idf.py"


def _environment_values(
    plan_target: str,
    profile: str,
    flash_encryption: bool,
    sdkconfig_path: Path,
    sdkconfig_defaults: tuple[Path, ...],
    toolkit_root: Path,
    supla_device_dir: Path,
) -> dict[str, str]:
    return {
        "IDF_TARGET": plan_target,
        "SUPLA_IDF_TARGET": plan_target,
        "SUPLA_BUILD_PROFILE": profile,
        "SUPLA_FLASH_ENCRYPTION": "ON" if flash_encryption else "OFF",
        "SUPLA_TOOLS_PATH": str(toolkit_root),
        "SUPLA_DEVICE_PATH": str(supla_device_dir),
        "SDKCONFIG": str(sdkconfig_path),
        "SDKCONFIG_DEFAULTS": ";".join(str(path) for path in sdkconfig_defaults),
    }


def _cmake_override_content(
    *,
    target: str,
    sdkconfig_defaults: tuple[Path, ...],
    dependencies_lock_path: Path | None,
    logging_policy_path: Path,
    debug_device_data: tuple[Path, str] | None = None,
) -> str:
    """Return the external CMake adapter used by legacy producer projects."""

    defaults = ";".join(
        str(path).replace("\\", "/").replace('"', '\\"')
        for path in sdkconfig_defaults
    )
    lock_path = (
        ""
        if dependencies_lock_path is None
        else str(dependencies_lock_path).replace("\\", "/").replace('"', '\\"')
    )
    lock_assignment = (
        ""
        if not lock_path
        else f'  idf_build_set_property(DEPENDENCIES_LOCK "{lock_path}")\n'
    )
    device_data = ""
    if debug_device_data is not None:
        image, partition = debug_device_data
        device_data = (
            f"  set(SUPLA_TOOLS_DEBUG_DEVICE_DATA [==[{image.as_posix()}]==])\n"
            f"  set(SUPLA_TOOLS_DEBUG_DEVICE_PARTITION [==[{partition}]==])\n"
            f'  include("{logging_policy_path.with_name("debug_device_data.cmake").as_posix()}")\n'
        )
    return (
        "# Generated by supla-idf; do not edit.\n"
        "# This runs before each top-level CMake project() call.\n"
        "if(NOT DEFINED SUPLA_TOOLS_NORMALIZATION_APPLIED)\n"
        "  set(SUPLA_TOOLS_NORMALIZATION_APPLIED TRUE)\n"
        f'  set(SUPLA_IDF_TARGET "{target}")\n'
        f'  set(SUPLA_IDF_TARGET "{target}" CACHE STRING "SUPLA target" FORCE)\n'
        f'  set(IDF_TARGET "{target}")\n'
        f'  set(IDF_TARGET "{target}" CACHE STRING "ESP-IDF target" FORCE)\n'
        f'  set(SDKCONFIG_DEFAULTS "{defaults}")\n'
        f'  set(SDKCONFIG_DEFAULTS "{defaults}" CACHE STRING "SDKCONFIG defaults" FORCE)\n'
        f"{lock_assignment}"
        f'  include("{logging_policy_path.as_posix()}")\n'
        f"{device_data}"
        "endif()\n"
    )


def plan_build(
    manifest: Manifest,
    product_name: str,
    project_dir: Path | str,
    output_dir: Path | str,
    *,
    profile: str = "debug",
    flash_encryption: bool | None = None,
    supla_device_dir: Path | str | None = None,
    idf_path: Path | str | None = None,
    environment: Mapping[str, str] | None = None,
    toolkit_root: Path | str | None = None,
    dry_run: bool = True,
    local_debug: bool = False,
) -> BuildPlan:
    """Build a validated command plan without creating output directories."""

    values = dict(os.environ if environment is None else environment)
    toolkit = (
        Path(toolkit_root).expanduser().resolve()
        if toolkit_root is not None
        else Path(__file__).resolve().parents[2]
    )
    try:
        project = existing_directory(project_dir, label="Project directory")
    except PathSafetyError as error:
        raise BuildError(str(error)) from error
    try:
        sdk_plan = resolve_plan(
            manifest,
            product_name,
            project,
            profile=profile,
            toolkit_dir=toolkit / "sdkconfig",
        )
    except SdkconfigError as error:
        raise BuildError(str(error)) from error
    product = manifest.products[product_name]
    board = project / product.directory
    try:
        if product.version_file is not None:
            read_board_version(board, product.version_file)
        read_device_data_archive(board, product_name)
        read_data_act_reports(board, product_name)
    except (PathSafetyError, VersionError) as error:
        raise BuildError(str(error)) from error
    output = Path(output_dir).expanduser()
    if local_debug:
        if profile != "debug" or not board.resolve().is_relative_to(project):
            raise BuildError("local output is supported only for a debug board inside the project")
        build_dir = output.parent
        if not build_dir.is_absolute() or output.name != ".supla-tools" or build_dir.is_symlink() or output.is_symlink():
            raise BuildError("local debug requires a regular .supla-tools directory in the build directory")
        sdkconfig_path = board.resolve() / "sdkconfig"
        if sdkconfig_path.is_symlink():
            raise BuildError("local debug requires a regular sdkconfig file")
    else:
        try:
            output = validate_output_directory(output, project_dir=project)
        except PathSafetyError as error:
            raise BuildError(str(error)) from error
        build_dir = output / "build"
        sdkconfig_path = output / "sdkconfig"
    normalization = normalize_plan(
        sdk_plan,
        output / "sdkconfig-normalized",
    )
    sdk_plan = normalization.plan

    if flash_encryption is None:
        encryption = product.flash_encryption
    else:
        encryption = flash_encryption
        if encryption != product.flash_encryption:
            raise BuildError(
                f"flash encryption override for {product_name} disagrees with the manifest"
            )

    configured_supla = supla_device_dir
    if configured_supla is None:
        configured_supla = values.get("SUPLA_DEVICE_PATH") or bundled_supla_device(toolkit)
    if not configured_supla:
        raise BuildError("SUPLA_DEVICE_PATH is required; pass --supla-device-dir")
    try:
        supla_device = existing_directory(configured_supla, label="supla-device directory")
    except PathSafetyError as error:
        raise BuildError(str(error)) from error

    board_defaults = tuple(
        layer.path
        for layer in sdk_plan.layers
        if layer.name.startswith("board-defaults:")
    )
    board_production = tuple(
        layer.path
        for layer in sdk_plan.layers
        if layer.name.startswith("board-production:")
    )
    sdkconfig_defaults = tuple(layer.path for layer in sdk_plan.layers)
    cmake_project_include_before = output / "cmake-overrides" / "sdkconfig.cmake"
    dependencies_lock_path = output / "component-state" / "dependencies.lock"
    command_parts = [
        _idf_command(idf_path, values, required=not dry_run),
        "-B",
        str(build_dir),
        "-D",
        f"IDF_TARGET={product.target}",
        "-D",
        f"SUPLA_BUILD_PROFILE={profile}",
        "-D",
        f"SUPLA_FLASH_ENCRYPTION={'ON' if encryption else 'OFF'}",
        "-D",
        f"SDKCONFIG={sdkconfig_path}",
        "-D",
        f"SDKCONFIG_DEFAULTS={';'.join(str(path) for path in sdkconfig_defaults)}",
        "-D",
        f"CMAKE_PROJECT_INCLUDE_BEFORE={cmake_project_include_before}",
    ]
    if product.ota is not None:
        command_parts.extend(("-D", "CMAKE_EXPORT_COMPILE_COMMANDS=ON"))
    command_parts.append("build")
    command = tuple(command_parts)
    selected_environment = _environment_values(
        product.target,
        profile,
        encryption,
        sdkconfig_path,
        sdkconfig_defaults,
        toolkit,
        supla_device,
    )
    if idf_path is not None:
        selected_environment["IDF_PATH"] = str(Path(command[0]).parent.parent)
    selected_environment["SUPLA_CERTIFICATE_BUNDLE"] = "ON" if product.certificate_bundle else "OFF"
    if board_defaults:
        selected_environment["SUPLA_BOARD_DEFAULTS"] = ";".join(map(str, board_defaults))
    if board_production:
        selected_environment["SUPLA_BOARD_PRODUCTION_DEFAULTS"] = ";".join(map(str, board_production))
    return BuildPlan(
        product=product_name,
        target=product.target,
        profile=profile,
        flash_encryption=encryption,
        project_dir=project,
        board_dir=board,
        output_dir=output,
        build_dir=build_dir,
        sdkconfig_path=sdkconfig_path,
        sdkconfig_defaults=tuple(layer.path for layer in sdk_plan.layers),
        command=command,
        environment=selected_environment,
        manifest_path=manifest.source,
        toolkit_version=__version__,
        idf_version_expected=manifest.idf_version,
        manifest=manifest,
        normalization_layers=normalization.generated_layers,
        cmake_project_include_before=cmake_project_include_before,
        dependencies_lock_path=dependencies_lock_path,
        binary=product.binary,
        supla_device_commit=product.supla_device_commit,
        certificate_bundle=product.certificate_bundle,
    )


def _prepare_output(output: Path) -> None:
    if output.exists() and not output.is_dir():
        raise BuildError(f"Output path is not a directory: {output}")
    marker = output / ".supla-tools-owner"
    if output.exists() and any(output.iterdir()) and not marker.is_file():
        raise BuildError(
            f"Output directory is not toolkit-owned and is not empty: {output}"
        )
    output.mkdir(mode=0o700, parents=True, exist_ok=True)
    if not marker.exists():
        marker.write_text("supla-idf-tools\n", encoding="utf-8")


def _write_cmake_project_override(plan: BuildPlan) -> None:
    """Write the CMake adapter after output ownership has been established."""

    path = plan.cmake_project_include_before
    if path is None:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.exists() and not path.is_file():
        raise OSError(f"CMake override path is not a regular file: {path}")
    content = _cmake_override_content(
        target=plan.target,
        sdkconfig_defaults=plan.sdkconfig_defaults,
        dependencies_lock_path=plan.dependencies_lock_path,
        logging_policy_path=Path(plan.environment["SUPLA_TOOLS_PATH"]) / "cmake/release_logging.cmake",
        debug_device_data=plan.debug_device_data,
    )
    if plan.sdkconfig_path == plan.board_dir.resolve() / "sdkconfig":
        # CMake tracks this include, so a checkout switch invalidates the incremental configuration.
        content += f"# Local SUPLA checkout: {json.dumps(plan.environment['SUPLA_DEVICE_PATH'])}\n"
        content += f"# Local idf.py: {json.dumps(plan.command[0])}\n"
    if not path.is_file() or path.read_text(encoding="utf-8") != content:
        path.write_text(content, encoding="utf-8")


def _prepare_dependencies_lock(plan: BuildPlan) -> None:
    """Seed an output-owned lock file without writing into the producer tree."""

    destination = plan.dependencies_lock_path
    if destination is None:
        return
    destination.parent.mkdir(parents=True, exist_ok=True)
    if destination.exists() and not destination.is_file():
        raise OSError(f"dependency lock path is not a regular file: {destination}")
    source = plan.board_dir / "dependencies.lock"
    if source.is_file():
        content = source.read_bytes()
        if not destination.is_file() or destination.read_bytes() != content:
            destination.write_bytes(content)


def prepare_build_configuration(plan: BuildPlan) -> None:
    """Write the defaults and CMake adapter for a planned build."""
    try:
        write_generated_layers(plan.normalization_layers)
        _prepare_dependencies_lock(plan)
        _write_cmake_project_override(plan)
    except OSError as error:
        raise BuildError(str(error)) from error


def _write_json(path: Path, value: object) -> None:
    path.write_text(json.dumps(value, indent=2, sort_keys=True) + "\n", encoding="utf-8")


def _file_sha256(path: Path) -> str:
    """Return the SHA-256 digest of one regular input file."""

    return hashlib.sha256(path.read_bytes()).hexdigest()


def _collect_provenance(plan: BuildPlan) -> dict[str, object]:
    toolkit = Path(plan.environment["SUPLA_TOOLS_PATH"])
    supla_device = Path(plan.environment["SUPLA_DEVICE_PATH"])
    idf_command = Path(plan.command[0])
    idf_root: Path | None = None
    if idf_command.is_absolute() and idf_command.name == "idf.py":
        idf_root = idf_command.parent.parent
    dependencies_lock = plan.board_dir / "dependencies.lock"
    provenance = {
        "idf": {
            "expected_version": plan.idf_version_expected,
            "directory": None if idf_root is None else str(idf_root),
            "commit": git_checkout_info(idf_root)["commit"],
        },
    }
    if plan.pinned_provenance is not None:
        return {**plan.pinned_provenance, **provenance}
    return {
        **provenance,
        "toolkit": {"version": plan.toolkit_version, **git_checkout_info(toolkit)},
        "producer": {
            "directory": str(plan.project_dir),
            **git_checkout_info(plan.project_dir),
            "dependencies_lock": {
                "sha256": (
                    _file_sha256(dependencies_lock)
                    if dependencies_lock.is_file()
                    else None
                )
            },
        },
        "supla_device": {"directory": str(supla_device), **git_checkout_info(supla_device)},
    }


def validate_idf_version(plan: BuildPlan, environment: Mapping[str, str]) -> None:
    """Reject an unavailable or unexpected SDK before starting a build."""
    version = CommandRunner().run(
        [plan.command[0], "--version"], env=environment, cwd=plan.board_dir
    )
    actual = re.search(r"ESP-IDF v(\d+\.\d+(?:\.\d+)?)(?=$|[-\s])", version.stdout)
    if version.returncode != 0 or actual is None or actual.group(1) != plan.idf_version_expected:
        raise BuildError(
            f"ESP-IDF version mismatch: expected {plan.idf_version_expected}, "
            f"received {version.stdout.strip() or version.stderr.strip()!r}"
        )


def _validate_sdk_pin(manifest: Manifest, product_name: str, dependency: Path) -> str:
    pin = manifest.products[product_name].supla_device_commit
    if pin is None:
        raise BuildError(f"{product_name}: set supla_device_commit in the producer HEAD manifest")
    command = CommandRunner().run(
        ["git", "--no-replace-objects", "rev-parse", "--verify", f"{pin}^{{commit}}"],
        cwd=dependency,
    )
    if command.returncode or command.stdout.strip() != pin:
        raise BuildError(f"supla-device commit {pin} is unavailable in {dependency}")
    return pin


def plan_pinned_build(
    product_name: str,
    output_dir: Path,
    *,
    profile: str,
    project_dir: Path | None = None,
    manifest: Path | None = None,
    manifest_dir: Path | None = None,
    supla_device_dir: Path | str | None = None,
    idf_path: Path | str | None = None,
    toolkit_root: Path | None = None,
    dry_run: bool = False,
    require_changelog: bool = False,
) -> BuildPlan:
    """Plan a pinned build using only materialized Git snapshots."""
    if profile not in ("release", "release_logs"):
        raise BuildError("--pinned-release requires release or release_logs")
    if manifest is not None and manifest_dir is not None:
        raise BuildError("--manifest and --manifest-dir are mutually exclusive")
    selection = manifest if manifest is not None else manifest_dir
    if selection is not None:
        # Keep the repository-relative name even if the worktree entry changed.
        selection = Path(os.path.abspath(selection.expanduser()))
    if project_dir is None and manifest is not None and selection is not None:
        catalog = selection.parent
        if catalog.name == "vendors" and catalog.parent.name == "catalog":
            project_dir = catalog.parent.parent
    if project_dir is None:
        lookup = CommandRunner().run(
            ["git", "rev-parse", "--show-toplevel"], cwd=Path.cwd(),
        )
        if lookup.returncode != 0:
            raise BuildError("producer Git checkout could not be inferred; use --project-dir")
        project_dir = Path(lookup.stdout.strip())
    try:
        producer = existing_directory(project_dir, label="Producer directory")
        output = validate_output_directory(output_dir, project_dir=producer)
    except PathSafetyError as error:
        raise BuildError(str(error)) from error
    if selection is not None and not selection.is_relative_to(producer):
        raise BuildError("pinned release requires a manifest inside the producer Git checkout")
    producer_info = git_checkout_info(producer)
    producer_commit = producer_info["commit"]
    if not isinstance(producer_commit, str):
        raise BuildError(f"cannot resolve producer HEAD in {producer}")

    toolkit = toolkit_root.resolve() if toolkit_root is not None else Path(__file__).resolve().parents[2]
    toolkit_info = git_checkout_info(toolkit)
    toolkit_commit = toolkit_info["commit"]
    if not isinstance(toolkit_commit, str) or toolkit_info["dirty"] is not False:
        raise BuildError("pinned release requires a clean toolkit checkout")

    try:
        if not dry_run:
            _prepare_output(output)
            if any(path.name != ".supla-tools-owner" for path in output.iterdir()):
                raise BuildError("pinned release requires a fresh build output directory")
        with TemporaryDirectory(prefix="supla-idf-plan-") if dry_run else nullcontext(output) as workspace:
            root = Path(workspace)
            source = root / "source-checkout"
            snapshot_git_commit(producer, source, producer_commit)
            selected = source / selection.relative_to(producer) if selection is not None else None
            try:
                _, paths = project_inputs(
                    project_dir=source,
                    manifest=selected if manifest is not None else None,
                    manifest_dir=selected if manifest_dir is not None else None,
                )
                committed_manifest = load_manifest(select_manifest(paths, product_name))
            except ManifestError as error:
                raise BuildError(f"producer HEAD {producer_commit}: {error}") from error

            configured_sdk = supla_device_dir or os.environ.get("SUPLA_DEVICE_PATH") or bundled_supla_device(toolkit)
            if not configured_sdk:
                raise BuildError("SUPLA_DEVICE_PATH is required; pass --supla-device-dir")
            dependency = existing_directory(configured_sdk, label="supla-device directory")
            pin = _validate_sdk_pin(committed_manifest, product_name, dependency)
            if committed_manifest.products[product_name].ota is None:
                raise BuildError(f"{product_name}: set ota in the producer HEAD manifest for a pinned release")
            sdk_snapshot = root / "supla-device-checkout"
            snapshot_git_commit(dependency, sdk_snapshot, pin)
            if require_changelog:
                try:
                    version = resolve_package_version(
                        committed_manifest, product_name, source, supla_device_dir=sdk_snapshot,
                    )
                    description, missing_description = release_description(
                        source / committed_manifest.products[product_name].directory,
                        version.supla_version, f"v{version.board_version_number}",
                    )
                except VersionError as error:
                    raise BuildError(str(error)) from error
                if description is None:
                    raise BuildError(str(missing_description))

            toolkit_snapshot = root / "toolkit-checkout"
            snapshot_git_commit(toolkit, toolkit_snapshot, toolkit_commit, allow_subdirectory=True)
            plan = plan_build(
                committed_manifest, product_name, source, output, profile=profile,
                supla_device_dir=sdk_snapshot, idf_path=idf_path, toolkit_root=toolkit_snapshot,
                dry_run=dry_run,
            )
            version = resolve_package_version(committed_manifest, product_name, source, supla_device_dir=sdk_snapshot)
            validate_board_review(source, plan.board_dir, version, profile)
            lock = plan.board_dir / "dependencies.lock"
            return replace(plan, pinned_provenance={
                "producer": {
                    "directory": str(producer), "commit": producer_commit, "dirty": False,
                    "dependencies_lock": {"sha256": _file_sha256(lock) if lock.is_file() else None},
                },
                "toolkit": {"version": plan.toolkit_version, **toolkit_info},
                "supla_device": {"directory": str(sdk_snapshot), "commit": pin, "dirty": False},
            }, producer_checkout_dirty=producer_info["dirty"] is True)
    except (ValueError, OSError) as error:
        if isinstance(error, BuildError):
            raise
        raise BuildError(str(error)) from error


def _verify_built_supla_component(description: Path, dependency: Path) -> None:
    """Check the selected ESP-IDF component against the exported Git tree."""
    try:
        data = json.loads(description.read_text(encoding="utf-8"))
    except (OSError, UnicodeError, json.JSONDecodeError) as error:
        raise BuildError(f"cannot read ESP-IDF project description: {error}") from error
    if not isinstance(data, dict):
        raise BuildError("invalid ESP-IDF project description")
    names, paths = data.get("build_components"), data.get("build_component_paths")
    if not isinstance(names, list) or not isinstance(paths, list) or len(names) != len(paths):
        raise BuildError("ESP-IDF project description lacks matching component names and paths")
    selected = [path for name, path in zip(names, paths) if name in ("supla-device", "idf::supla-device")]
    expected = dependency / "extras/esp-idf/supla-device"
    if (len(selected) != 1 or not isinstance(selected[0], str)
            or not Path(selected[0]).is_absolute() or Path(selected[0]).resolve() != expected
            or not (expected / "CMakeLists.txt").is_file()):
        raise BuildError(f"ESP-IDF did not select supla-device from the pinned snapshot: {selected!r}")


def _write_release_evidence(
    plan: BuildPlan, provenance: Mapping[str, object], supla_version: str,
    sbom_executable: str, environment: Mapping[str, str],
) -> None:
    sbom_path = plan.output_dir / "sbom.spdx"
    evidence_path = plan.output_dir / "release-evidence.json"
    for path in (sbom_path, evidence_path):
        if path.exists() or path.is_symlink():
            raise BuildError(f"refusing to overwrite {path}")
    description = plan.build_dir / "project_description.json"
    members = (*firmware_image_members(plan.binary), f"{plan.binary}.elf")
    artifacts = {name: plan.build_dir / name for name in members}
    config = plan.sdkconfig_path
    for path in (description, config, *artifacts.values()):
        if not path.is_file():
            raise BuildError(f"release build did not produce {path}")
    artifact_hashes = {name: _file_sha256(path) for name, path in artifacts.items()}
    _verify_built_supla_component(description, Path(plan.environment["SUPLA_DEVICE_PATH"]))
    try:
        sbom = generate_spdx(description, sbom_path, tool=sbom_executable, environment=environment)
    except (SbomError, OSError) as error:
        raise BuildError(str(error)) from error
    local_paths = [str(plan.output_dir), sbom_executable]
    local_paths.extend(details["directory"] for details in provenance.values()
                       if isinstance(details, dict) and isinstance(details.get("directory"), str))
    if any(path and os.fsencode(path) in sbom for path in local_paths):
        raise BuildError("esp-idf-sbom output contains a local build or checkout path")
    sbom_path.write_bytes(sbom)
    lock = plan.dependencies_lock_path
    _write_json(evidence_path, {
        "product": plan.product,
        "profile": plan.profile,
        "target": plan.target,
        "supla_device_commit": plan.supla_device_commit,
        "supla_device_version": supla_version,
        "idf_version": plan.idf_version_expected,
        "provenance": {
            name: {key: value for key, value in details.items() if key != "directory"}
            for name, details in provenance.items() if isinstance(details, dict)
        },
        "firmware_sha256": artifact_hashes[f"{plan.binary}.bin"],
        "artifacts_sha256": artifact_hashes,
        "sdkconfig_sha256": _file_sha256(config),
        "dependencies_lock_sha256": _file_sha256(lock) if lock is not None and lock.is_file() else None,
        "sbom_sha256": _file_sha256(sbom_path),
    })


def run_build(
    plan: BuildPlan,
    *,
    dry_run: bool = False,
    runner: CommandRunner | None = None,
    environment: Mapping[str, str] | None = None,
    stream: bool = False,
    terminal: bool = True,
    stdout_sink: IO[str] | None = None,
    stderr_sink: IO[str] | None = None,
    build_jobs: int = 6,
    isolate: bool = True,
    sbom_tool: str = "esp-idf-sbom",
    before_compile: Callable[[BuildPlan], None] | None = None,
    private_targets_file: Path | None = None,
) -> BuildExecution:
    """Execute a plan, writing metadata only for a real invocation."""

    pinned_release = plan.pinned_provenance is not None
    if dry_run:
        result = (runner or CommandRunner(dry_run=True)).run(
            plan.command, cwd=None if pinned_release else plan.board_dir,
        )
        return BuildExecution(plan=plan, result=result, provenance=plan.pinned_provenance)
    if not 1 <= build_jobs <= 6:
        raise BuildError("build_jobs must be between 1 and 6")
    if plan.sdkconfig_path == plan.board_dir.resolve() / "sdkconfig" and (isolate or pinned_release):
        raise BuildError("local debug cannot run in an isolated or pinned release build")
    process_environment = dict(os.environ if environment is None else environment)
    process_environment.update(plan.environment)
    validate_idf_version(plan, process_environment)
    supla_version = None
    sbom_executable = None
    if pinned_release:
        sbom_executable = shutil.which(sbom_tool, path=process_environment.get("PATH"))
        if not sbom_executable:
            raise BuildError(f"SBOM generator not found: {sbom_tool}")
        sbom_executable = str(Path(sbom_executable).resolve())
        try:
            supla_version = read_supla_version(Path(plan.environment["SUPLA_DEVICE_PATH"]) / "src/supla/version.h")
        except VersionError as error:
            raise BuildError(str(error)) from error
        if not is_normal_ota_version(supla_version):
            raise BuildError(f"pinned release requires a normal numeric SUPLA version, got {supla_version}")
    _prepare_output(plan.output_dir)
    if before_compile is not None:
        before_compile(plan)
    source_project = plan.project_dir
    board_dir = plan.board_dir
    if isolate and not pinned_release:
        snapshot = plan.output_dir / "source-checkout"
        if snapshot.exists():
            raise BuildError(f"source snapshot already exists; use a fresh output directory: {snapshot}")
        snapshot_sources(plan.project_dir, snapshot, private_file=private_targets_file)
        source_project = snapshot
        board_dir = snapshot / plan.board_dir.relative_to(plan.project_dir)
    # Seed and hash dependencies.lock from the same tree used by idf.py.
    input_plan = replace(plan, board_dir=board_dir)
    provenance = _collect_provenance(input_plan)
    prepare_build_configuration(input_plan)
    plan_metadata = plan.output_dir / "build-plan.json"
    plan_metadata_value = plan.to_dict()
    plan_metadata_value["provenance"] = provenance
    plan_metadata_value["pinned_release"] = pinned_release
    _write_json(plan_metadata, plan_metadata_value)
    if pinned_release:
        plan_metadata_value["execution_supla_device_dir"] = plan.environment["SUPLA_DEVICE_PATH"]
        plan_metadata_value["execution_command"] = list(plan.command)
        plan_metadata_value["supla_device_version"] = supla_version
        assert plan.manifest_path is not None
        plan_metadata_value["pinned_manifest"] = plan.manifest_path.relative_to(source_project).as_posix()
    ota_product = plan.manifest.products[plan.product]
    ota_metadata: dict[str, object] = {
        "identity": None if ota_product.ota is None else ota_product.ota.to_dict(),
    }
    try:
        version_resolution = resolve_package_version(
            plan.manifest, plan.product, source_project,
            supla_device_dir=plan.environment["SUPLA_DEVICE_PATH"],
        )
    except (VersionError, UnicodeDecodeError) as error:
        version_resolution = None
        ota_metadata["resolution_error"] = str(error)
    else:
        ota_metadata["version_resolution"] = version_resolution.to_dict()
        try:
            description, problem = release_description(
                board_dir, version_resolution.supla_version, f"v{version_resolution.board_version_number}",
            )
        except VersionError as error:
            ota_metadata["changelog_error"] = str(error)
        else:
            ota_metadata.update(description=description, description_warning=problem)
    plan_metadata_value["ota_metadata"] = ota_metadata
    plan_metadata_value["execution_board_dir"] = str(board_dir)
    plan_metadata_value["build_jobs"] = build_jobs
    plan_metadata_value["idf_version_verified"] = plan.idf_version_expected
    _write_json(plan_metadata, plan_metadata_value)
    process_environment = limited_environment(plan.output_dir, process_environment, build_jobs)
    result = (runner or CommandRunner()).run(
        plan.command,
        cwd=board_dir,
        env=process_environment,
        stream=stream,
        terminal=terminal,
        stdout_sink=stdout_sink,
        stderr_sink=stderr_sink,
    )
    warnings = ()
    if result.returncode == 0 and ota_product.ota is not None:
        try:
            if version_resolution is None:
                raise VersionError(str(ota_metadata["resolution_error"]))
            version = version_resolution.supla_version
            if not is_normal_ota_version(version):
                raise VersionError(f"expected a normal numeric OTA version, got {version}")
            verify_ota_version(
                plan.build_dir, source_project, version, process_environment,
                identity=ota_product.ota if pinned_release else None,
            )
            image = plan.build_dir / f"{plan.binary}.bin"
            verify_board_build(image, version_resolution.board_version_raw)
            ota_metadata["firmware_sha256"] = _file_sha256(image)
        except (VersionError, OSError) as error:
            warning = f"firmware OTA validation failed: {error}" if pinned_release else (
                f"firmware OTA version could not be validated: {error}"
            )
            ota_metadata["version_warning"] = warning
            warnings = (warning,)
        else:
            ota_metadata["validated_version"] = version
            if pinned_release:
                ota_metadata["validated_identity"] = ota_product.ota.to_dict()
        _write_json(plan_metadata, plan_metadata_value)
    result_metadata = plan.output_dir / "build-result.json"
    _write_json(
        result_metadata,
        {
            "plan": plan_metadata_value,
            "result": result.to_dict(),
        },
    )
    if pinned_release and warnings:
        raise BuildError(warnings[0])
    if result.returncode == 0 and supla_version is not None and sbom_executable is not None:
        _write_release_evidence(plan, provenance, supla_version, sbom_executable, process_environment)
    return BuildExecution(
        plan=plan,
        result=result,
        plan_metadata=plan_metadata,
        result_metadata=result_metadata,
        provenance=provenance,
        warnings=warnings,
    )
