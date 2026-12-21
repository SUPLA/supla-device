"""Command-line entry point for the shared toolkit."""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import shlex
import sys
import tempfile
from typing import Callable, Sequence, TextIO
from uuid import uuid4

from . import __version__
from .build import BuildError, BuildExecution, BuildPlan, plan_build, plan_pinned_build, run_build
from .cve_assess import assess_cves
from .development import debug, monitor, provision_device_data
from .release_review import CVE_REPORT
from .sbom import DEFAULT_CVE_TIMEOUT, SbomError, check_cves, cve_report_only_warning, scan_records
from .command import CommandResult, CommandRunner
from .checks import ChecksError, ChecksReport, run_checks
from .compatibility import (
    MAX_BUILD_JOBS,
    CompatibilityError,
    CompatibilityExecution,
    plan_compatibility,
    run_compatibility,
)
from .compare import (
    CompareError,
    CompareReport,
    InspectionReport,
    compare_artifacts,
    inspect_artifacts,
)
from .cpp_lint import (
    DEFAULT_FILTERS,
    CppLintError,
    CppLintReport,
    plan_cpp_lint,
    run_cpp_lint,
)
from .doctor import DoctorReport, run_doctor
from .documentation import (
    DocumentationError,
    DocumentationReport,
    generate_product_documentation,
    write_documentation,
)
from .factory import FactoryError, FlashPlan, plan_flash
from .integrity import IntegrityError, IntegrityReport, check_integrity, check_integrity_all
from .project import project_inputs, select_manifest
from .layout import DeviceLayoutPlan, LayoutError, plan_device_layout
from .manifest import Manifest, ManifestError, load_manifest
from .nvs import NvsError, NvsExecution, NvsPlan, plan_nvs, run_nvs
from .package import (
    CVE_REPORT_ONLY_WARNING,
    PackageError,
    PackageExecution,
    PackagePlan,
    VerifyReport,
    check_archive_paths,
    pinned_package_inputs,
    firmware_output,
    load_ota_publication,
    package_archive_paths,
    plan_package,
    run_package,
    verify_package,
)
from .sdkconfig import (
    SdkconfigError,
    SdkconfigLint,
    SdkconfigPlan,
    explain_symbol,
    lint_plan,
    resolve_plan,
)
from .sdkconfig_audit import (
    SdkconfigTargetAuditReport,
    audit_target_layers,
)
from .sdkconfig_device_audit import (
    SdkconfigDeviceAuditReport,
    audit_devices,
)
from .sdkconfig_compare import SdkconfigCompareError, SdkconfigCompareReport, compare_sdkconfigs
from .sdkconfig_migration import (
    MigrationPolicy,
    SdkconfigMigrationError,
    SdkconfigMigrationReport,
    compare_product_sdkconfig,
)
from .terminal import write_diagnostic
from .versioning import VersionError, VersionResolution, resolve_package_version
from .validators import (
    ValidationError,
    ValidationReport,
    parse_date,
    parse_integer,
    validate_certificates,
    validate_partitions,
)


class _CliParser(argparse.ArgumentParser):
    def error(self, message: str) -> None:
        self.print_usage(sys.stderr)
        write_diagnostic(sys.stderr, "error", f"{self.prog}: error: {message}\n")
        self.exit(2)


def _add_output_options(parser: argparse.ArgumentParser) -> None:
    parser.add_argument(
        "--format",
        choices=("text", "json"),
        default=argparse.SUPPRESS,
        help="Output format (default: text).",
    )
    parser.add_argument(
        "--json",
        action="store_const",
        const="json",
        dest="format",
        default=argparse.SUPPRESS,
        help="Alias for --format json.",
    )


def _add_build_environment_options(parser: argparse.ArgumentParser) -> None:
    parser.add_argument(
        "--supla-device-dir", type=Path,
        help="supla-device checkout (default: SUPLA_DEVICE_PATH or the checkout containing the toolkit).",
    )
    parser.add_argument(
        "--idf-path", type=Path, help="ESP-IDF checkout (default: idf.py on PATH or IDF_PATH).",
    )
    parser.add_argument(
        "-j", "--build-jobs", type=int, choices=range(1, MAX_BUILD_JOBS + 1),
        default=MAX_BUILD_JOBS, help="Maximum concurrent build jobs.",
    )


def _add_ota_publication_options(parser: argparse.ArgumentParser, *, requires_package: bool = False) -> None:
    title = "OTA publication metadata (requires --package)" if requires_package else "OTA publication metadata"
    ota = parser.add_argument_group(title, "Fields written to updates.json for the signing and publication handoff.")
    ota.add_argument(
        "--ota-beta", action="store_true",
        help="Mark for devices that request beta updates. The firmware version stays the same.",
    )
    ota.add_argument(
        "--ota-security", action="store_true",
        help="Mark a security fix for devices configured to check for security updates only.",
    )
    ota.add_argument(
        "--ota-targets", type=Path, metavar="FILE",
        help="JSON array of recipients with plain email and/or GUID values. The ZIP gets their SHA-256 hashes.",
    )


def _add_factory_input_options(parser: argparse.ArgumentParser) -> None:
    parser.add_argument(
        "--factory-input-dir", type=Path, help="Directory containing station-prepared inputs."
    )
    parser.add_argument(
        "--factory-input", action="append", default=[], metavar="NAME=RELATIVE_FILE",
        help="Bind a required factory input to a file inside --factory-input-dir (repeatable).",
    )


def _parse_factory_inputs(bindings: list[str]) -> dict[str, str]:
    inputs: dict[str, str] = {}
    for binding in bindings:
        name, separator, relative = binding.partition("=")
        if not separator or not name or not relative or name in inputs:
            raise FactoryError("factory input must be a unique NAME=RELATIVE_FILE binding")
        inputs[name] = relative
    return inputs


def build_parser() -> argparse.ArgumentParser:
    """Create the CLI parser."""

    parser = _CliParser(
        prog="supla-idf",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        description=(
            "Build and package SUPLA firmware for ESP-IDF projects.\n\n"
            "Start here (run from your producer project or board directory):\n"
            "  Local development      supla-idf debug, then supla-idf monitor\n"
            "  Build an ordinary ZIP  supla-idf build abc_board --profile release --package\n"
            "  Package a saved build   supla-idf package abc_board --build-output-dir <dir>\n"
            "                          Add --profile if the build used a profile other than release.\n"
            "  Find product names     supla-idf list\n\n"
            "Pinned release workflow:\n"
            "  build --pinned-release --package builds, scans and verifies ZIPs.\n"
            "  If review is required, run cve-assess and package on the saved build.\n\n"
            "Run supla-idf help <command> for options and examples."
        ),
    )
    parser.add_argument(
        "--format",
        choices=("text", "json"),
        default="text",
        help="Output format (default: text).",
    )
    parser.add_argument(
        "--json",
        action="store_const",
        const="json",
        dest="format",
        help="Alias for --format json.",
    )
    subparsers = parser.add_subparsers(title="commands", dest="command", metavar="COMMAND", required=True)
    help_parser = subparsers.add_parser("help", help="Show help for a command or subcommand.")
    help_parser.add_argument("topic", nargs="*", metavar="COMMAND", help="Command path, e.g. sdkconfig plan.")

    version_parser = subparsers.add_parser(
        "version", help="Show toolkit or package version."
    )
    _add_output_options(version_parser)
    version_commands = version_parser.add_subparsers(dest="version_command")
    resolve_version_parser = version_commands.add_parser(
        "resolve", help="Resolve a package version from SUPLA and board versions."
    )
    resolve_version_parser.add_argument("product", help="Product name from the manifest.")
    resolve_version_parser.add_argument(
        "--manifest", type=Path, help="Manifest JSON file."
    )
    resolve_version_parser.add_argument("--manifest-dir", type=Path, help="Search this manifest directory.")
    resolve_version_parser.add_argument(
        "--project-dir", type=Path, help="Project checkout."
    )
    resolve_version_parser.add_argument(
        "--supla-device-dir",
        type=Path,
        help="supla-device checkout (default: SUPLA_DEVICE_PATH or the checkout containing the toolkit).",
    )
    _add_output_options(resolve_version_parser)

    doctor_parser = subparsers.add_parser("doctor", help="Check the build environment.")
    doctor_parser.add_argument(
        "--check-cpp-lint",
        action="store_true",
        help="Also require cpplint for source linting.",
    )
    _add_output_options(doctor_parser)

    run_parser = subparsers.add_parser("run", help="Run an argument-vector command.")
    run_parser.add_argument(
        "--dry-run",
        action="store_true",
        help="Print the command plan without starting a process.",
    )
    run_parser.add_argument(
        "--cwd",
        type=Path,
        help="Working directory for the command.",
    )
    _add_output_options(run_parser)
    run_parser.add_argument("command_args", nargs=argparse.REMAINDER)

    list_parser = subparsers.add_parser("list", help="List products from a manifest.")
    list_parser.add_argument("--manifest", type=Path, help="Manifest JSON file.")
    list_parser.add_argument("--manifest-dir", type=Path, help="Search this manifest directory.")
    list_parser.add_argument("--project-dir", type=Path, help="Project checkout to validate against.")
    _add_output_options(list_parser)

    show_parser = subparsers.add_parser("show", help="Show one product from a manifest.")
    show_parser.add_argument("product", help="Product name.")
    show_parser.add_argument("--manifest", type=Path, help="Manifest JSON file.")
    show_parser.add_argument("--manifest-dir", type=Path, help="Search this manifest directory.")
    show_parser.add_argument("--project-dir", type=Path, help="Project checkout to validate against.")
    _add_output_options(show_parser)

    manifest_parser = subparsers.add_parser("manifest", help="Validate a producer manifest.")
    manifest_commands = manifest_parser.add_subparsers(dest="manifest_command", required=True)
    validate_parser = manifest_commands.add_parser("validate", help="Validate manifest structure and paths.")
    validate_parser.add_argument("--manifest", type=Path, help="Manifest JSON file.")
    validate_parser.add_argument("--manifest-dir", type=Path, help="Search this manifest directory.")
    validate_parser.add_argument("--project-dir", type=Path, help="Project checkout to validate against.")
    _add_output_options(validate_parser)

    docs_parser = subparsers.add_parser(
        "docs", help="Generate manifest-derived product documentation."
    )
    docs_commands = docs_parser.add_subparsers(dest="docs_command", required=True)
    docs_generate_parser = docs_commands.add_parser(
        "generate", help="Generate one product's Markdown contract."
    )
    docs_generate_parser.add_argument("product", help="Product name from the manifest.")
    docs_generate_parser.add_argument("--manifest", type=Path, help="Manifest JSON file.")
    docs_generate_parser.add_argument("--manifest-dir", type=Path, help="Search this manifest directory.")
    docs_generate_parser.add_argument(
        "--project-dir", type=Path, help="Producer project checkout."
    )
    docs_generate_parser.add_argument(
        "--supla-device-dir",
        type=Path,
        help="supla-device checkout used to resolve the package version.",
    )
    docs_generate_parser.add_argument(
        "--output", type=Path, help="External Markdown output file (default: stdout)."
    )
    docs_generate_parser.add_argument(
        "--overwrite", action="store_true", help="Replace an existing output file."
    )
    _add_output_options(docs_generate_parser)

    lint_parser = subparsers.add_parser(
        "lint", help="Run source and configuration lint checks."
    )
    lint_commands = lint_parser.add_subparsers(dest="lint_command", required=True)
    cpp_lint_parser = lint_commands.add_parser(
        "cpp", help="Run cpplint over producer C/C++ sources."
    )
    cpp_lint_parser.add_argument(
        "product",
        nargs="?",
        help="Manifest product to lint (omit to lint all manifest products or discover boards).",
    )
    cpp_lint_parser.add_argument(
        "--manifest", type=Path, help="Optional manifest JSON file."
    )
    cpp_lint_parser.add_argument("--manifest-dir", type=Path, help="Search this manifest directory.")
    cpp_lint_parser.add_argument(
        "--project-dir", type=Path, help="Producer project checkout."
    )
    cpp_lint_parser.add_argument(
        "--cpplint", default="cpplint", help="cpplint executable name or path."
    )
    cpp_lint_parser.add_argument(
        "--filter",
        action="append",
        dest="filters",
        metavar="FILTER",
        help="cpplint filter value (repeatable; default: -build/include_subdir).",
    )
    cpp_lint_parser.add_argument(
        "--dry-run",
        action="store_true",
        help="Print the planned commands without starting cpplint.",
    )
    _add_output_options(cpp_lint_parser)

    check_parser = subparsers.add_parser(
        "check", help="Run unified source, certificate, and secret checks."
    )
    check_parser.add_argument(
        "product",
        nargs="?",
        help="Manifest product to check (omit to check every product).",
    )
    check_parser.add_argument("--manifest", type=Path, help="Manifest JSON file.")
    check_parser.add_argument("--manifest-dir", type=Path, help="Search this manifest directory.")
    check_parser.add_argument(
        "--project-dir", type=Path, help="Producer project checkout."
    )
    check_parser.add_argument(
        "--strict",
        action="store_true",
        help="Treat advisory source-hook warnings as errors.",
    )
    check_parser.add_argument(
        "--min-expiry",
        default="2034-01-01",
        help="Minimum certificate expiry date (default: 2034-01-01).",
    )
    check_parser.add_argument(
        "--cpp-lint",
        action="store_true",
        help="Also run cpplint (optional external dependency).",
    )
    check_parser.add_argument(
        "--cpplint", default="cpplint", help="cpplint executable name or path."
    )
    check_parser.add_argument(
        "--filter",
        action="append",
        dest="filters",
        metavar="FILTER",
        help="cpplint filter value (repeatable; default: -build/include_subdir).",
    )
    check_parser.add_argument(
        "--dry-run",
        action="store_true",
        help="Plan optional cpplint commands without starting them.",
    )
    _add_output_options(check_parser)

    sdkconfig_parser = subparsers.add_parser(
        "sdkconfig", help="Plan and inspect layered sdkconfig defaults."
    )
    sdkconfig_commands = sdkconfig_parser.add_subparsers(dest="sdkconfig_command", required=True)

    plan_parser = sdkconfig_commands.add_parser("plan", help="Show the ordered sdkconfig layers.")
    plan_parser.add_argument("product", help="Product name from the manifest.")
    plan_parser.add_argument("--manifest", type=Path, help="Manifest JSON file.")
    plan_parser.add_argument("--manifest-dir", type=Path, help="Search this manifest directory.")
    plan_parser.add_argument("--project-dir", type=Path, help="Project checkout.")
    plan_parser.add_argument(
        "--profile",
        choices=("debug", "release", "release_logs"),
        default="debug",
        help="Build profile (default: debug).",
    )
    _add_output_options(plan_parser)

    explain_parser = sdkconfig_commands.add_parser(
        "explain", help="Show every assignment of one sdkconfig symbol."
    )
    explain_parser.add_argument("product", help="Product name from the manifest.")
    explain_parser.add_argument("symbol", help="Kconfig symbol, for example CONFIG_IDF_TARGET.")
    explain_parser.add_argument("--manifest", type=Path, help="Manifest JSON file.")
    explain_parser.add_argument("--manifest-dir", type=Path, help="Search this manifest directory.")
    explain_parser.add_argument("--project-dir", type=Path, help="Project checkout.")
    explain_parser.add_argument(
        "--profile",
        choices=("debug", "release", "release_logs"),
        default="debug",
        help="Build profile (default: debug).",
    )
    _add_output_options(explain_parser)

    lint_parser = sdkconfig_commands.add_parser("lint", help="Check one sdkconfig layer plan.")
    lint_parser.add_argument("product", help="Product name from the manifest.")
    lint_parser.add_argument("--manifest", type=Path, help="Manifest JSON file.")
    lint_parser.add_argument("--manifest-dir", type=Path, help="Search this manifest directory.")
    lint_parser.add_argument("--project-dir", type=Path, help="Project checkout.")
    lint_parser.add_argument(
        "--profile",
        choices=("debug", "release", "release_logs"),
        default="debug",
        help="Build profile (default: debug).",
    )
    _add_output_options(lint_parser)

    audit_parser = sdkconfig_commands.add_parser(
        "audit", help="Audit all shared target sdkconfig layers."
    )
    audit_parser.add_argument(
        "--toolkit-dir",
        type=Path,
        help="Toolkit checkout containing sdkconfig/ (default: this checkout).",
    )
    _add_output_options(audit_parser)

    audit_devices_parser = sdkconfig_commands.add_parser(
        "audit-devices", help="Audit every manifest product and build profile."
    )
    audit_devices_parser.add_argument("--manifest", type=Path)
    audit_devices_parser.add_argument("--manifest-dir", "--catalog-dir", type=Path)
    audit_devices_parser.add_argument("--project-dir", type=Path)
    audit_devices_parser.add_argument(
        "--toolkit-dir",
        type=Path,
        help="Toolkit checkout containing sdkconfig/ (default: this checkout).",
    )
    audit_devices_parser.add_argument(
        "--require-manifests",
        action="store_true",
        help="Fail when a conventional producer board has no manifest entry.",
    )
    _add_output_options(audit_devices_parser)

    sdkconfig_compare_parser = sdkconfig_commands.add_parser(
        "compare", help="Compare two final sdkconfig files by symbol value."
    )
    sdkconfig_compare_parser.add_argument("left", type=Path, help="Legacy sdkconfig file.")
    sdkconfig_compare_parser.add_argument("right", type=Path, help="Shared-tool sdkconfig file.")
    sdkconfig_compare_parser.add_argument(
        "--ignore",
        action="append",
        default=[],
        metavar="SYMBOL_GLOB",
        help="Ignore symbols matching this shell-style glob (repeatable).",
    )
    _add_output_options(sdkconfig_compare_parser)

    build_parser = subparsers.add_parser(
        "build", help="Compile a product in an isolated directory, optionally creating ZIPs.",
        usage="%(prog)s PRODUCT [OPTIONS]",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        description=(
            "Compile a product in an isolated build workspace. The command prints its path.\n"
            "Use debug from the board directory for incremental local development.\n\n"
            "Build profiles:\n"
            "  debug         Development build (default here).\n"
            "  release       Production settings with firmware logs disabled.\n"
            "  release_logs  Production settings with firmware logs enabled."
        ),
        epilog=(
            "Examples (use a product name shown by supla-idf list):\n"
            "  supla-idf build abc_board --profile release --package\n"
            "  supla-idf build abc_board --profile release --pinned-release --package\n"
            "  supla-idf build abc_board --profile release --pinned-release --package --cve-report-only\n\n"
            "Keep the build workspace if you need to review the CVE report and resume packaging."
        ),
    )
    build_parser.add_argument("product", help="Product key from the manifest (see supla-idf list).")
    build_parser.add_argument("--manifest", type=Path, help="Use one manifest file explicitly.")
    build_parser.add_argument("--manifest-dir", type=Path, help="Search this catalog instead of catalog/vendors/.")
    build_parser.add_argument("--project-dir", type=Path, help="Producer checkout (normally inferred from your directory).")
    build_parser.add_argument("--output-dir", type=Path, help="External build output directory (default: unique temporary directory).")
    build_parser.add_argument(
        "--profile",
        choices=("debug", "release", "release_logs"),
        default="debug",
        help="Build profile (default: debug).",
    )
    _add_build_environment_options(build_parser)
    build_parser.add_argument(
        "--dry-run",
        action="store_true",
        help="Print the build plan without building or writing to the output directory. "
             "Pinned plans use temporary source snapshots.",
    )
    pinned_build = build_parser.add_argument_group("pinned releases")
    pinned_build.add_argument(
        "--pinned-release", action="store_true",
        help="Build from the producer's committed HEAD, ignoring local changes, and create the SBOM "
             "and release evidence. Requires a clean committed toolkit, a manifest SDK pin "
             "and a release profile.",
    )
    pinned_build.add_argument(
        "--sbom-tool", default="esp-idf-sbom",
        help="Espressif executable used to generate SBOMs and scan for CVEs.",
    )
    pinned_build.add_argument(
        "--cve-report-only", action="store_true",
        help="Create pilot ZIPs after a completed scan (requires --pinned-release and --package).",
    )
    zip_options = build_parser.add_argument_group("firmware ZIPs")
    zip_options.add_argument(
        "--package", action="store_true",
        help="Generate an SBOM and CVE report and write and verify two ZIPs in firmware/. "
             "Final pinned ZIPs require a scan that needs no assessment.",
    )
    zip_options.add_argument(
        "--version", help="ZIP filename version label (requires --package, defaults to auto).",
    )
    _add_ota_publication_options(build_parser, requires_package=True)
    _add_output_options(build_parser)

    debug_parser = subparsers.add_parser(
        "debug", help="Build the current board for local development.",
        description="Run from a board directory to build incrementally in ./build using the board's sdkconfig.",
    )
    _add_build_environment_options(debug_parser)
    debug_parser.add_argument(
        "--dry-run", action="store_true", help="Print the local build plan without writing files or starting idf.py.",
    )
    _add_output_options(debug_parser)
    monitor_parser = subparsers.add_parser(
        "monitor", help="Read serial logs from the current board.",
        description="Run from a board directory after a local build to open the ESP-IDF serial monitor.",
    )
    monitor_parser.add_argument("-p", "--port", help="Serial port (default: selected by ESP-IDF).")
    for name, summary in (
        ("dev-data-erase", "Erase the entire dev-data partition on the connected device."),
        ("dev-data-flash", "Write the prepared dev-data image to the connected device."),
    ):
        dev_data_parser = subparsers.add_parser(
            name, help=summary,
            description=f"{summary} Run from the board directory after a local build. "
                        "The tool checks the device's partition against that build before operating.",
        )
        dev_data_parser.add_argument("-p", "--port", help="Serial port (defaults to ESPPORT).")
    completion_parser = subparsers.add_parser("completion", help="Print shell completion setup.")
    completion_parser.add_argument("shell", choices=("bash",))

    package_parser = subparsers.add_parser(
        "package", help="Package an existing build into two firmware ZIPs.",
        usage="%(prog)s PRODUCT --build-output-dir DIR [OPTIONS]",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        description=(
            "Package an existing build into two ZIPs, one with the ELF and one without.\n"
            "Use the same profile as the original build. ZIPs go to firmware/ by default.\n"
            "Each ordinary packaging run generates a fresh SBOM and CVE report.\n"
            "For OTA publication, pass the ZIP to the person who signs the firmware."
        ),
        epilog=(
            "Examples (OUT is the workspace printed by build):\n"
            "  supla-idf package abc_board --build-output-dir \"$OUT\" --profile release \\\n"
            "    --ota-beta --ota-targets targets.json\n"
            "  supla-idf package abc_board --build-output-dir \"$OUT\" --profile release --pinned-release\n\n"
            "Example targets.json: [{\"email\": \"qa@example.com\"}]\n"
            "To target one device, use a guid field. Both fields in one entry must match."
        ),
    )
    package_parser.add_argument("product", help="Product key from the manifest (see supla-idf list).")
    pinned_package = package_parser.add_argument_group("pinned releases")
    pinned_package.add_argument(
        "--pinned-release", action="store_true",
        help="Require output from build --pinned-release and the completed CVE scan and review.",
    )
    pinned_package.add_argument(
        "--cve-report-only", action="store_true",
        help="Create pilot ZIPs from a pinned build using a completed CVE report before assessment.",
    )
    package_parser.add_argument(
        "--include-scan", action="store_true",
        help="Fail unless this packaging run generates both the SBOM and the CVE report.",
    )
    package_parser.add_argument("--manifest", type=Path, help="Use one manifest file explicitly.")
    package_parser.add_argument("--manifest-dir", type=Path, help="Search this catalog instead of catalog/vendors/.")
    package_parser.add_argument("--project-dir", type=Path, help="Producer checkout (normally inferred from your directory).")
    package_parser.add_argument(
        "--build-output-dir",
        type=Path,
        required=True,
        help="Build output directory or its nested build directory.",
    )
    package_parser.add_argument(
        "--output-dir", type=Path, help="Package output directory (default: firmware/ in the producer checkout)."
    )
    package_parser.add_argument(
        "--version", help="ZIP filename version label (default: auto from build version data)."
    )
    package_parser.add_argument(
        "--supla-device-dir",
        type=Path,
        help="SUPLA checkout for version resolution when the build has no saved metadata.",
    )
    package_parser.add_argument(
        "--profile",
        choices=("debug", "release", "release_logs"),
        default="release",
        help="Profile of the existing build (default: release).",
    )
    package_parser.add_argument(
        "--dry-run",
        action="store_true",
        help="Validate inputs and show package members without creating archives.",
    )
    _add_ota_publication_options(package_parser)
    _add_output_options(package_parser)

    verify_parser = subparsers.add_parser(
        "verify-package", help="Check a firmware ZIP's contents and checksums.",
        description="Check an existing ZIP's contents, checksums and release evidence. "
                    "Use --pinned-release to require completed CVE review.",
    )
    verify_parser.add_argument("package", type=Path, help="ZIP archive to verify.")
    verify_parser.add_argument("--product", help="Expected product name.")
    verify_parser.add_argument(
        "--profile",
        choices=("debug", "release", "release_logs"),
        help="Expected profile.",
    )
    verify_parser.add_argument("--version", help="Expected package version.")
    verify_parser.add_argument("--pinned-release", action="store_true", help="Require a pinned release package.")
    _add_output_options(verify_parser)

    cve_parser = subparsers.add_parser(
        "cve-check", help="Scan an SPDX SBOM and print the vulnerability report.",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        description=(
            "Scan an SPDX SBOM for vulnerabilities and print the JSON report to stdout.\n"
            "Exit 0 means the scan completed with no confirmed matches. Exit 1 means\n"
            "it completed with matches. Exit 2 means the scan failed.\n"
            "A completed report can still require review even when the exit code is 0."
        ),
        epilog=(
            "Pinned release example (OUT is the build workspace):\n"
            "  supla-idf cve-check \"$OUT/sbom.spdx\" \\\n"
            "    --release-evidence \"$OUT/release-evidence.json\" > \"$OUT/cve-report.json\"\n"
            "  After exit 0 or 1, continue with supla-idf cve-assess \"$OUT\"."
        ),
    )
    cve_parser.add_argument("sbom", type=Path, help="SPDX tag/value SBOM to scan.")
    cve_parser.add_argument(
        "--release-evidence", type=Path,
        help="Provide the build's release-evidence.json when preparing a pinned release.",
    )
    cve_parser.add_argument(
        "--sbom-tool", default="esp-idf-sbom", help="Espressif SBOM executable (default: esp-idf-sbom on PATH).",
    )
    cve_parser.add_argument(
        "--local-db", action="store_true", help="Use a pre-synced local NVD mirror without updating it.",
    )
    cve_parser.add_argument(
        "--timeout", type=int, default=DEFAULT_CVE_TIMEOUT,
        help="Maximum scan duration in seconds (default: %(default)s).",
    )
    assess_parser = subparsers.add_parser(
        "cve-assess", help="Interactively review a pinned build's scan and save the assessment.",
        description="Review a pinned build's cve-report.json interactively. "
                    "Decisions are saved in cve-assessment.json as you go. "
                    "Once the review passes, continue with package --pinned-release.",
    )
    assess_parser.add_argument("build_output", type=Path, help="Directory containing the build's SBOM and CVE report.")

    layout_parser = subparsers.add_parser(
        "layout", help="Plan a product partition, NVS, and package flash layout."
    )
    layout_commands = layout_parser.add_subparsers(dest="layout_command", required=True)
    layout_plan_parser = layout_commands.add_parser(
        "plan", help="Validate a manifest product and assemble a read-only layout plan."
    )
    layout_plan_parser.add_argument("product", help="Product name from the manifest.")
    layout_plan_parser.add_argument(
        "--manifest", type=Path, help="Manifest JSON file."
    )
    layout_plan_parser.add_argument("--manifest-dir", type=Path, help="Search this manifest directory.")
    layout_plan_parser.add_argument(
        "--project-dir", type=Path, help="Producer project checkout."
    )
    layout_plan_parser.add_argument(
        "--flash-size",
        help="Optional flash size in bytes, decimal, or hexadecimal (for example 4M).",
    )
    layout_plan_parser.add_argument(
        "--nvs-input", type=Path, help="Optional NVS values CSV to include in the plan."
    )
    layout_plan_parser.add_argument(
        "--nvs-output", type=Path, help="External output path for the planned NVS image."
    )
    layout_plan_parser.add_argument(
        "--nvs-partition-name",
        default="nvs",
        help="NVS partition name (default: nvs).",
    )
    layout_plan_parser.add_argument(
        "--idf-path", type=Path, help="ESP-IDF checkout used by the NVS generator plan."
    )
    layout_plan_parser.add_argument(
        "--nvs-version",
        type=int,
        choices=(1, 2),
        default=2,
        help="NVS image format version (default: 2).",
    )
    layout_plan_parser.add_argument(
        "--package-dir",
        type=Path,
        help="Optional extracted package to include in the verified flash plan.",
    )
    _add_factory_input_options(layout_plan_parser)
    layout_plan_parser.add_argument("--port", help="Optional serial port for the flash command.")
    layout_plan_parser.add_argument(
        "--chip", help="Optional chip override; it must match package metadata."
    )
    layout_plan_parser.add_argument(
        "--esptool", default="esptool", help="esptool executable name or path."
    )
    layout_plan_parser.add_argument("--before", help="Override esptool reset mode.")
    layout_plan_parser.add_argument("--after", help="Override esptool post-flash reset mode.")
    layout_plan_parser.add_argument(
        "--write-command",
        choices=("write-flash", "write_flash"),
        default="write-flash",
        help="esptool write subcommand (default: write-flash).",
    )
    _add_output_options(layout_plan_parser)

    nvs_parser = subparsers.add_parser(
        "nvs", help="Plan and generate an ESP-IDF NVS partition image."
    )
    nvs_commands = nvs_parser.add_subparsers(dest="nvs_command", required=True)
    for command_name, command_help in (
        ("plan", "Validate inputs and show the NVS generator command."),
        ("generate", "Generate the NVS image with ESP-IDF."),
    ):
        command_parser = nvs_commands.add_parser(command_name, help=command_help)
        command_parser.add_argument("input_csv", type=Path, help="NVS values CSV input.")
        command_parser.add_argument(
            "--partition-table", type=Path, required=True, help="ESP-IDF partition CSV."
        )
        command_parser.add_argument(
            "--partition-name", default="nvs", help="NVS data partition name (default: nvs)."
        )
        command_parser.add_argument("--output", type=Path, required=True, help="Output NVS binary.")
        command_parser.add_argument(
            "--idf-path", type=Path, help="ESP-IDF checkout (default: IDF_PATH)."
        )
        command_parser.add_argument(
            "--nvs-version",
            type=int,
            choices=(1, 2),
            default=2,
            help="NVS image format version (default: 2).",
        )
        command_parser.add_argument(
            "--project-dir",
            type=Path,
            help="Producer checkout; output is rejected inside it.",
        )
        if command_name == "generate":
            command_parser.add_argument(
                "--dry-run",
                action="store_true",
                help="Show the command without creating an image or starting Python.",
            )
        _add_output_options(command_parser)

    compare_parser = subparsers.add_parser(
        "compare", help="Compare two firmware artifact directories or ZIP archives."
    )
    compare_parser.add_argument(
        "left",
        type=Path,
        help="Legacy artifact directory/ZIP, or the literal sdkconfig for product comparison.",
    )
    compare_parser.add_argument(
        "right",
        type=Path,
        help="Shared-tool artifact directory/ZIP, or product name after sdkconfig.",
    )
    compare_parser.add_argument(
        "--ignore",
        action="append",
        default=[],
        metavar="GLOB",
        help="Ignore differences matching this member glob (repeatable).",
    )
    compare_parser.add_argument(
        "--manifest", type=Path, help="Manifest JSON file for compare sdkconfig."
    )
    compare_parser.add_argument("--manifest-dir", type=Path, help="Search this manifest directory.")
    compare_parser.add_argument(
        "--project-dir", type=Path, help="Producer checkout for compare sdkconfig."
    )
    compare_parser.add_argument(
        "--profile",
        choices=("debug", "release", "release_logs"),
        default="debug",
        help="Profile for compare sdkconfig (default: debug).",
    )
    compare_parser.add_argument(
        "--toolkit-dir", type=Path, help="Toolkit checkout for compare sdkconfig."
    )
    compare_parser.add_argument(
        "--supla-device-dir",
        type=Path,
        help="supla-device checkout recorded in compare sdkconfig provenance.",
    )
    compare_parser.add_argument(
        "--idf-path",
        type=Path,
        help="ESP-IDF checkout recorded in compare sdkconfig provenance.",
    )
    compare_parser.add_argument(
        "--expected",
        action="append",
        default=[],
        metavar="SYMBOL_GLOB",
        help="Classify matching differences as explicitly expected (repeatable).",
    )
    compare_parser.add_argument(
        "--normalized",
        action="append",
        default=[],
        metavar="SYMBOL_GLOB",
        help="Classify matching legacy differences as toolkit-normalized (repeatable).",
    )
    compare_parser.add_argument(
        "--legacy-bug",
        action="append",
        default=[],
        metavar="SYMBOL_GLOB",
        help="Classify matching differences as known legacy bugs (repeatable).",
    )
    compare_parser.add_argument(
        "--tools-bug",
        action="append",
        default=[],
        metavar="SYMBOL_GLOB",
        help="Classify matching differences as shared-tool bugs (repeatable).",
    )
    _add_output_options(compare_parser)

    inspect_parser = subparsers.add_parser(
        "inspect", help="Inspect one firmware artifact directory or ZIP archive."
    )
    inspect_parser.add_argument(
        "path", type=Path, help="Artifact directory or ZIP archive to inspect."
    )
    _add_output_options(inspect_parser)

    compatibility_parser = subparsers.add_parser(
        "compatibility", help="Build and compare legacy and toolkit artifacts."
    )
    compatibility_commands = compatibility_parser.add_subparsers(
        dest="compatibility_command", required=True
    )
    compatibility_compare_parser = compatibility_commands.add_parser(
        "compare", help="Run isolated legacy and toolkit builds and compare outputs."
    )
    compatibility_compare_parser.add_argument(
        "product", help="Product name from the manifest."
    )
    compatibility_compare_parser.add_argument(
        "--manifest", type=Path, help="Manifest JSON file."
    )
    compatibility_compare_parser.add_argument("--manifest-dir", type=Path, help="Search this manifest directory.")
    compatibility_compare_parser.add_argument(
        "--project-dir", type=Path, help="Producer project checkout."
    )
    compatibility_compare_parser.add_argument(
        "--supla-device-dir", type=Path, required=True, help="supla-device checkout."
    )
    compatibility_compare_parser.add_argument(
        "--output-root",
        type=Path,
        required=True,
        help="External output root for the snapshot, builds, and comparison.",
    )
    compatibility_compare_parser.add_argument(
        "--profile",
        choices=("debug", "release", "release_logs"),
        default="release",
        help="Build profile (default: release).",
    )
    compatibility_compare_parser.add_argument(
        "--idf-path", type=Path, help="ESP-IDF checkout used by both builds."
    )
    compatibility_compare_parser.add_argument(
        "--legacy-script",
        type=Path,
        help="Legacy build script relative to the producer checkout (default: build.sh).",
    )
    compatibility_compare_parser.add_argument(
        "--ignore",
        action="append",
        default=[],
        metavar="GLOB",
        help="Ignore normalized artifact differences matching this glob (repeatable).",
    )
    compatibility_compare_parser.add_argument(
        "--dry-run",
        action="store_true",
        help="Print both build plans without cloning, building, or comparing.",
    )
    compatibility_compare_parser.add_argument(
        "--cleanup",
        action="store_true",
        help="Keep comparison artifacts and remove output-owned build trees after the run.",
    )
    compatibility_compare_parser.add_argument(
        "--build-jobs",
        type=int,
        default=MAX_BUILD_JOBS,
        help=f"Maximum compiler jobs for both builds (1-{MAX_BUILD_JOBS}, default: {MAX_BUILD_JOBS}).",
    )
    _add_output_options(compatibility_compare_parser)

    validate_parser = subparsers.add_parser(
        "validate", help="Run read-only production-input validators."
    )
    validate_commands = validate_parser.add_subparsers(
        dest="validate_command", required=True
    )
    partition_parser = validate_commands.add_parser(
        "partitions", help="Validate an ESP-IDF CSV partition table."
    )
    partition_parser.add_argument("partition_file", type=Path, help="Partition CSV file.")
    partition_parser.add_argument(
        "--flash-size",
        help="Optional flash size in bytes, decimal, or hexadecimal (for example 4M or 0x400000).",
    )
    _add_output_options(partition_parser)
    certificate_parser = validate_commands.add_parser(
        "certificates", help="Validate board certificates and encrypted key shape."
    )
    certificate_parser.add_argument(
        "--project-dir", type=Path, help="Producer project checkout."
    )
    certificate_parser.add_argument(
        "--min-expiry",
        default="2034-01-01",
        help="Minimum certificate expiry date (default: 2034-01-01).",
    )
    _add_output_options(certificate_parser)

    integrity_parser = subparsers.add_parser(
        "integrity", help="Run read-only source and partition integrity checks."
    )
    integrity_commands = integrity_parser.add_subparsers(
        dest="integrity_command", required=True
    )
    integrity_check_parser = integrity_commands.add_parser(
        "check", help="Check one manifest product."
    )
    integrity_check_parser.add_argument("product", help="Product name from the manifest.")
    integrity_all_parser = integrity_commands.add_parser(
        "check-all", help="Check every product in the manifest."
    )
    for command_parser in (integrity_check_parser, integrity_all_parser):
        command_parser.add_argument(
            "--manifest", type=Path, help="Manifest JSON file."
        )
        command_parser.add_argument("--manifest-dir", type=Path, help="Search this manifest directory.")
        command_parser.add_argument(
            "--project-dir", type=Path, help="Producer project checkout."
        )
        command_parser.add_argument(
            "--strict",
            action="store_true",
            help="Treat advisory source-hook warnings as errors.",
        )
        _add_output_options(command_parser)

    factory_parser = subparsers.add_parser(
        "factory", help="Prepare explicit factory-station operations."
    )
    factory_commands = factory_parser.add_subparsers(dest="factory_command", required=True)
    flash_plan_parser = factory_commands.add_parser(
        "flash-plan",
        help="Validate an extracted package and print an esptool flash command.",
        description="Validate an extracted package and any factory input files, then print "
                    "an esptool command for the operator to run.",
    )
    flash_plan_parser.add_argument(
        "package_dir", type=Path, help="Extracted release package directory."
    )
    flash_plan_parser.add_argument(
        "--port", help="Serial port to include in the command (optional)."
    )
    _add_factory_input_options(flash_plan_parser)
    flash_plan_parser.add_argument(
        "--chip", help="Override the package chip only when it matches package metadata."
    )
    flash_plan_parser.add_argument(
        "--esptool", default="esptool", help="esptool executable name or path."
    )
    flash_plan_parser.add_argument(
        "--before", help="Override esptool reset mode from the package."
    )
    flash_plan_parser.add_argument(
        "--after", help="Override esptool post-flash reset mode from the package."
    )
    flash_plan_parser.add_argument(
        "--write-command",
        choices=("write-flash", "write_flash"),
        default="write-flash",
        help="esptool write subcommand (default: write-flash).",
    )
    _add_output_options(flash_plan_parser)

    return parser


def _write_json(value: object, stdout: TextIO) -> None:
    stdout.write(json.dumps(value, indent=2, sort_keys=True) + "\n")


def _write_doctor(report: DoctorReport, output_format: str, stdout: TextIO) -> None:
    if output_format == "json":
        _write_json(report.to_dict(), stdout)
        return
    for check in report.checks:
        status = "OK" if check.ok else "FAIL"
        write_diagnostic(stdout, "info" if check.ok else "error", f"{status:4} {check.name}: {check.detail}\n")
    stdout.write(f"doctor: {'OK' if report.ok else 'FAILED'}\n")


def _write_command(result: CommandResult, output_format: str, stdout: TextIO) -> None:
    if output_format == "json":
        _write_json(result.to_dict(), stdout)
        return
    stdout.write(f"$ {shlex.join(result.args)}\n")
    stdout.write(f"status: {'dry-run' if not result.executed else result.returncode}\n")
    if result.stdout:
        stdout.write(result.stdout)
    if result.stderr:
        stdout.write(result.stderr)


def _manifest_report(
    manifest: Manifest | None,
    errors: list[str],
    output_format: str,
    stdout: TextIO,
) -> None:
    value: dict[str, object] = {"ok": not errors, "errors": errors}
    if manifest is not None:
        value["repository"] = manifest.repository
        value["products"] = len(manifest.products)
    if output_format == "json":
        _write_json(value, stdout)
        return
    if manifest is not None:
        stdout.write(f"repository: {manifest.repository}\n")
        stdout.write(f"products: {len(manifest.products)}\n")
    if errors:
        stdout.write("manifest: FAILED\n")
        for error in errors:
            write_diagnostic(stdout, "error", f"ERROR: {error}\n")
    else:
        stdout.write("manifest: OK\n")


def _load_manifest_for_cli(path: Path, project_dir: Path | None) -> tuple[Manifest | None, list[str]]:
    try:
        manifest = load_manifest(path)
    except ManifestError as error:
        return None, [str(error)]
    errors = manifest.validate_project(project_dir) if project_dir is not None else []
    return manifest, errors


def _load_manifest_only(path: Path) -> tuple[Manifest | None, list[str]]:
    try:
        return load_manifest(path), []
    except ManifestError as error:
        return None, [str(error)]


def _write_product_list(manifest: Manifest, output_format: str, stdout: TextIO) -> None:
    if output_format == "json":
        _write_json(
            {
                "repository": manifest.repository,
                "products": {
                    name: manifest.products[name].to_dict() for name in sorted(manifest.products)
                },
            },
            stdout,
        )
        return
    headers = ("PRODUCT", "DIRECTORY", "TARGET")
    rows = [(name, product.directory, product.target) for name, product in sorted(manifest.products.items())]
    widths = [max(map(len, column)) for column in zip(headers, *rows)]
    separator = tuple("-" * width for width in widths)
    for row in (headers, separator, *rows):
        stdout.write(f"{row[0]:<{widths[0]}}  {row[1]:<{widths[1]}}  {row[2]}\n")


def _write_product(manifest: Manifest, product_name: str, output_format: str, stdout: TextIO) -> int:
    product = manifest.products.get(product_name)
    if product is None:
        return 1
    value = {"name": product_name, **product.to_dict()}
    if output_format == "json":
        _write_json(value, stdout)
    else:
        for key, item in value.items():
            stdout.write(f"{key}: {item}\n")
    return 0


def _write_sdkconfig_plan(plan: SdkconfigPlan, output_format: str, stdout: TextIO) -> None:
    if output_format == "json":
        _write_json(plan.to_dict(), stdout)
        return
    stdout.write(f"product: {plan.product}\n")
    stdout.write(f"target: {plan.target}\n")
    stdout.write(f"profile: {plan.profile}\n")
    stdout.write(f"flash_encryption: {'on' if plan.flash_encryption else 'off'}\n")
    stdout.write("layers:\n")
    for layer in plan.layers:
        stdout.write(f"  {layer.name}: {layer.path}\n")
    stdout.write("resolved:\n")
    for symbol, value in sorted(plan.resolved.items()):
        stdout.write(f"  {symbol}={value}\n")


def _write_sdkconfig_explanation(
    plan: SdkconfigPlan, symbol: str, output_format: str, stdout: TextIO
) -> int:
    assignments = explain_symbol(plan, symbol)
    final_value = assignments[-1].value if assignments else None
    value = {
        "product": plan.product,
        "target": plan.target,
        "profile": plan.profile,
        "symbol": symbol,
        "final_value": final_value,
        "assignments": [assignment.to_dict() for assignment in assignments],
    }
    if output_format == "json":
        _write_json(value, stdout)
    else:
        stdout.write(f"{symbol}: {final_value if final_value is not None else 'not set'}\n")
        for assignment in assignments:
            stdout.write(f"  {assignment.source}:{assignment.line} -> {assignment.value}\n")
    return 0 if assignments else 1


def _write_sdkconfig_lint(report: SdkconfigLint, output_format: str, stdout: TextIO) -> int:
    if output_format == "json":
        _write_json(report.to_dict(), stdout)
    else:
        for info in report.infos:
            stdout.write(f"INFO: {info}\n")
        for warning in report.warnings:
            write_diagnostic(stdout, "warning", f"WARNING: {warning}\n")
        for error in report.errors:
            write_diagnostic(stdout, "error", f"ERROR: {error}\n")
        stdout.write(f"sdkconfig lint: {'OK' if report.ok else 'FAILED'}\n")
    return 0 if report.ok else 1


def _write_sdkconfig_audit(
    report: SdkconfigTargetAuditReport, output_format: str, stdout: TextIO
) -> int:
    """Render the cross-target shared sdkconfig audit."""

    if output_format == "json":
        _write_json(report.to_dict(), stdout)
        return 0 if report.ok else 1
    stdout.write(f"toolkit_dir: {report.toolkit_dir}\n")
    stdout.write(f"targets: {', '.join(report.targets)}\n")
    for finding in report.findings:
        location = finding.path
        if finding.line is not None:
            location += f":{finding.line}"
        write_diagnostic(
            stdout, finding.severity, f"{finding.severity.upper()} [{finding.code}] {location}: {finding.message}\n",
        )
    summary = report.summary
    stdout.write(
        f"summary: {summary['targets']} targets, {summary['files']} files, "
        f"{summary['errors']} errors, {summary['warnings']} warnings\n"
    )
    stdout.write(f"sdkconfig audit: {'OK' if report.ok else 'FAILED'}\n")
    return 0 if report.ok else 1


def _write_sdkconfig_device_audit(
    report: SdkconfigDeviceAuditReport, output_format: str, stdout: TextIO
) -> int:
    """Render the all-device sdkconfig audit."""

    if output_format == "json":
        _write_json(report.to_dict(), stdout)
        return 0 if report.ok else 1
    stdout.write(f"toolkit_dir: {report.toolkit_dir}\n")
    stdout.write(f"catalog_dir: {report.catalog_dir}\n")
    stdout.write(f"project_dir: {report.project_dir}\n")
    for finding in report.findings:
        scope = finding.repository
        if finding.product is not None:
            scope += f"/{finding.product}"
        if finding.profile is not None:
            scope += f"[{finding.profile}]"
        location = finding.path or "(resolved plan)"
        if finding.line is not None:
            location += f":{finding.line}"
        write_diagnostic(
            stdout, finding.severity, f"{finding.severity.upper()} [{finding.code}] {scope} {location}: {finding.message}\n",
        )
    summary = report.summary
    stdout.write(
        f"summary: {summary['manifests']} manifests, {summary['products']} products, "
        f"{summary['profiles']} profiles, {summary['unmanifested']} unmanifested, "
        f"{summary['errors']} errors, "
        f"{summary['warnings']} warnings, {summary['normalized']} normalized\n"
    )
    stdout.write(f"sdkconfig device audit: {'OK' if report.ok else 'FAILED'}\n")
    return 0 if report.ok else 1


def _write_build(execution: BuildExecution, output_format: str, stdout: TextIO) -> None:
    if output_format == "json":
        _write_json(execution.to_dict(), stdout)
        return
    plan = execution.plan
    stdout.write(f"product: {plan.product}\n")
    stdout.write(f"profile: {plan.profile}\n")
    stdout.write(f"output_dir: {plan.output_dir}\n")
    stdout.write(f"$ {shlex.join(execution.result.args)}\n")
    stdout.write(f"status: {'dry-run' if not execution.result.executed else execution.result.returncode}\n")
    for warning in execution.warnings:
        write_diagnostic(stdout, "warning", f"WARNING: {warning}\n")
    if execution.plan_metadata is not None:
        stdout.write(f"plan_metadata: {execution.plan_metadata}\n")
    if execution.result_metadata is not None:
        stdout.write(f"result_metadata: {execution.result_metadata}\n")
    if not execution.result.streamed and execution.result.stdout:
        stdout.write(execution.result.stdout)
    if not execution.result.streamed and execution.result.stderr:
        stdout.write(execution.result.stderr)


def _package_cve_warning(plan: PackagePlan) -> str:
    artifact = next((item for item in plan.artifacts if item.member == CVE_REPORT), None)
    if artifact is not None:
        try:
            data = artifact.content if artifact.content is not None else artifact.source.read_bytes()
            _, records = scan_records(json.loads(data))
            return cve_report_only_warning(records)
        except (OSError, TypeError, ValueError, SbomError):
            pass
    return CVE_REPORT_ONLY_WARNING


def _package_progress(stream: TextIO, output_format: str) -> Callable[[str], None]:
    def report(message: str) -> None:
        if output_format == "text":
            write_diagnostic(stream, "info", f"supla-idf package: {message}\n")
            stream.flush()
    return report


def _write_package(execution: PackageExecution, output_format: str, stdout: TextIO) -> None:
    if output_format == "json":
        _write_json(execution.to_dict(), stdout)
        return
    plan = execution.plan
    if plan.info.get("cve_report_only") is True:
        write_diagnostic(stdout, "warning", f"WARNING: {_package_cve_warning(plan)}\n")
    for warning in plan.warnings:
        write_diagnostic(stdout, "warning", f"WARNING: {warning}\n")
    stdout.write(f"product: {plan.product}\n")
    stdout.write(f"profile: {plan.profile}\n")
    stdout.write(f"version: {plan.package_version}\n")
    stdout.write(f"version_mode: {plan.info.get('version_mode', 'explicit')}\n")
    stdout.write("members:\n")
    for artifact in plan.artifacts:
        stdout.write(f"  {artifact.member} <- {artifact.source}\n")
    extra = plan.artifacts_with_elf[len(plan.artifacts) :]
    if extra:
        stdout.write("with_elf_only:\n")
        for artifact in extra:
            stdout.write(f"  {artifact.member} <- {artifact.source}\n")
    if execution.archives:
        for archive in execution.archives:
            stdout.write(f"created: {archive}\n")
    else:
        stdout.write("status: dry-run\n")


def _write_version_resolution(
    resolution: VersionResolution, output_format: str, stdout: TextIO
) -> None:
    if output_format == "json":
        _write_json(resolution.to_dict(), stdout)
        return
    stdout.write(f"product: {resolution.product}\n")
    stdout.write(f"SUPLA version: {resolution.supla_version}\n")
    stdout.write(f"board version: {resolution.board_version_raw}\n")
    stdout.write(f"package version: {resolution.package_version}\n")
    stdout.write(f"SUPLA version file: {resolution.supla_version_file}\n")
    stdout.write(f"board version file: {resolution.board_version_file}\n")


def _write_verify(report: VerifyReport, output_format: str, stdout: TextIO) -> None:
    if output_format == "json":
        _write_json(report.to_dict(), stdout)
        return
    stdout.write(f"package: {report.package}\n")
    for warning in report.warnings:
        write_diagnostic(stdout, "warning", f"WARNING: {warning}\n")
    for error in report.errors:
        write_diagnostic(stdout, "error", f"ERROR: {error}\n")
    stdout.write(f"verify-package: {'OK' if report.ok else 'FAILED'}\n")


def _write_compare(report: CompareReport, output_format: str, stdout: TextIO) -> None:
    if output_format == "json":
        _write_json(report.to_dict(), stdout)
        return
    stdout.write(f"left: {report.left}\n")
    stdout.write(f"right: {report.right}\n")
    stdout.write(
        "summary: "
        f"{len(report.identical)} identical, "
        f"{len(report.differences)} different, "
        f"{len(report.ignored)} ignored\n"
    )
    for difference in report.differences:
        stdout.write(
            f"DIFFERENT [{difference.classification}] "
            f"{difference.status}: {difference.member}\n"
        )
    for difference in report.ignored:
        stdout.write(
            f"IGNORED [{difference.classification}] "
            f"{difference.status}: {difference.member}\n"
        )
    for error in report.errors:
        write_diagnostic(stdout, "error", f"ERROR: {error}\n")
    stdout.write(f"compare: {'OK' if report.ok else 'FAILED'}\n")


def _write_compatibility(
    execution: CompatibilityExecution, output_format: str, stdout: TextIO
) -> int:
    """Render a legacy/toolkit build comparison."""

    if output_format == "json":
        _write_json(execution.to_dict(), stdout)
        return 0 if execution.ok else 1
    plan = execution.plan
    stdout.write(f"product: {plan.product}\n")
    stdout.write(f"profile: {plan.profile}\n")
    stdout.write(f"output_root: {plan.output_root}\n")
    stdout.write(f"legacy_snapshot: {plan.legacy_clone_dir}\n")
    stdout.write(f"toolkit_snapshot: {plan.toolkit_clone_dir}\n")
    stdout.write(f"build_jobs: {execution.build_jobs}\n")
    if execution.legacy_result is not None:
        legacy_status = (
            "dry-run"
            if not execution.legacy_result.executed
            else str(execution.legacy_result.returncode)
        )
        stdout.write(
            f"legacy build: {legacy_status}\n"
        )
    if execution.toolkit_result is not None:
        toolkit_status = (
            "dry-run"
            if not execution.toolkit_result.result.executed
            else str(execution.toolkit_result.result.returncode)
        )
        stdout.write(
            f"toolkit build: {toolkit_status}\n"
        )
    if execution.comparison is not None:
        comparison = execution.comparison
        stdout.write(
            f"comparison: {len(comparison.identical)} identical, "
            f"{len(comparison.differences)} different, "
            f"{len(comparison.ignored)} ignored\n"
        )
        for difference in execution.comparison.differences:
            stdout.write(f"DIFFERENT [{difference.classification}] {difference.member}\n")
        for difference in execution.comparison.ignored:
            stdout.write(f"IGNORED [{difference.classification}] {difference.member}\n")
    for error in execution.errors:
        write_diagnostic(stdout, "error", f"ERROR: {error}\n")
    stdout.write(f"compatibility: {'OK' if execution.ok else 'FAILED'}\n")
    return 0 if execution.ok else 1


def _write_inspection(
    report: InspectionReport, output_format: str, stdout: TextIO
) -> None:
    if output_format == "json":
        _write_json(report.to_dict(), stdout)
        return
    stdout.write(f"path: {report.path}\n")
    stdout.write(
        f"summary: {len(report.members)} members, "
        f"{sum(member.summary.size for member in report.members)} bytes\n"
    )
    for member in report.members:
        stdout.write(
            f"{member.classification}: {member.member} "
            f"({member.summary.size} bytes, {member.summary.sha256})\n"
        )
    for error in report.errors:
        write_diagnostic(stdout, "error", f"ERROR: {error}\n")
    stdout.write(f"inspect: {'OK' if report.ok else 'FAILED'}\n")


def _write_validation(
    report: ValidationReport, output_format: str, stdout: TextIO
) -> None:
    if output_format == "json":
        _write_json(report.to_dict(), stdout)
        return
    stdout.write(f"validator: {report.kind}\n")
    stdout.write(f"target: {report.target}\n")
    for detail in report.details:
        if report.kind == "partitions":
            stdout.write(
                f"  {detail['name']}: offset=0x{detail['offset']:x} "
                f"size=0x{detail['size']:x} end=0x{detail['end']:x}\n"
            )
        else:
            status = detail.get("status", "unknown")
            board = detail.get("board", "unknown")
            stdout.write(f"  {board}: {status}\n")
    for warning in report.warnings:
        write_diagnostic(stdout, "warning", f"WARNING: {warning}\n")
    for error in report.errors:
        write_diagnostic(stdout, "error", f"ERROR: {error}\n")
    stdout.write(f"validate: {'OK' if report.ok else 'FAILED'}\n")


def _write_nvs(value: NvsPlan | NvsExecution, output_format: str, stdout: TextIO) -> None:
    """Render an NVS plan or execution result."""

    if output_format == "json":
        _write_json(value.to_dict(), stdout)
        return
    plan = value if isinstance(value, NvsPlan) else value.plan
    stdout.write(f"input_csv: {plan.input_csv}\n")
    stdout.write(f"partition_table: {plan.partition_table}\n")
    stdout.write(
        f"partition: {plan.partition_name} offset=0x{plan.partition_offset:x} "
        f"size={plan.partition_size}\n"
    )
    stdout.write(f"output: {plan.output}\n")
    stdout.write(f"$ {shlex.join(plan.command)}\n")
    if isinstance(value, NvsPlan):
        stdout.write("status: plan\n")
        return
    result = value.result
    stdout.write(f"status: {'dry-run' if not result.executed else result.returncode}\n")
    if not result.streamed and result.stdout:
        stdout.write(result.stdout)
    if not result.streamed and result.stderr:
        stdout.write(result.stderr)
    if result.executed and result.returncode == 0:
        stdout.write(f"created: {plan.output} ({plan.output.stat().st_size} bytes)\n")


def _write_layout(plan: DeviceLayoutPlan, output_format: str, stdout: TextIO) -> int:
    """Render a product partition/NVS/package flash layout plan."""

    if output_format == "json":
        _write_json(plan.to_dict(), stdout)
        return 0 if plan.ok else 1
    stdout.write(f"product: {plan.product}\n")
    stdout.write(f"target: {plan.target}\n")
    stdout.write(f"board_dir: {plan.board_dir}\n")
    stdout.write(f"partition_table: {plan.partition_table}\n")
    if plan.flash_size is not None:
        stdout.write(f"flash_size: {plan.flash_size}\n")
    stdout.write(f"partitions: {'OK' if plan.partitions.ok else 'FAILED'}\n")
    for detail in plan.partitions.details:
        stdout.write(
            f"  {detail['name']}: offset=0x{detail['offset']:x} "
            f"size=0x{detail['size']:x} end=0x{detail['end']:x}\n"
        )
    for warning in plan.partitions.warnings:
        write_diagnostic(stdout, "warning", f"WARNING: {warning}\n")
    for error in plan.partitions.errors:
        write_diagnostic(stdout, "error", f"ERROR: {error}\n")
    stdout.write(f"nvs_partitions: {len(plan.nvs_partitions)}\n")
    for entry in plan.nvs_partitions:
        stdout.write(
            f"  {entry.name}: offset=0x{entry.offset:x} size=0x{entry.size:x}\n"
        )
    if plan.nvs_plan is not None:
        stdout.write(f"nvs_output: {plan.nvs_plan.output}\n")
        stdout.write(f"$ {shlex.join(plan.nvs_plan.command)}\n")
    if plan.flash_plan is not None:
        stdout.write(f"flash_package: {plan.flash_plan.package_dir}\n")
        stdout.write(f"$ {shlex.join(plan.flash_plan.command)}\n")
    stdout.write(f"layout: {'OK' if plan.ok else 'FAILED'}\n")
    return 0 if plan.ok else 1


def _write_integrity(
    reports: IntegrityReport | tuple[IntegrityReport, ...],
    output_format: str,
    stdout: TextIO,
) -> None:
    """Render one or more source-integrity reports."""

    items = (reports,) if isinstance(reports, IntegrityReport) else reports
    if output_format == "json":
        if isinstance(reports, IntegrityReport):
            _write_json(items[0].to_dict(), stdout)
        else:
            _write_json(
                {
                    "ok": all(report.ok for report in items),
                    "reports": [report.to_dict() for report in items],
                },
                stdout,
            )
        return
    for report in items:
        stdout.write(f"product: {report.product}\n")
        stdout.write(f"target: {report.target}\n")
        for finding in report.details:
            severity = str(finding["severity"]).upper()
            write_diagnostic(stdout, severity.lower(), f"{severity}: {finding['message']}\n")
    if len(items) > 1:
        stdout.write(f"products checked: {len(items)}\n")
    stdout.write(f"integrity: {'OK' if all(report.ok for report in items) else 'FAILED'}\n")


def _write_checks(report: ChecksReport, output_format: str, stdout: TextIO) -> None:
    """Render the unified read-only check report."""

    if output_format == "json":
        _write_json(report.to_dict(), stdout)
        return
    stdout.write(f"project: {report.project_dir}\n")
    if report.product is not None:
        stdout.write(f"product: {report.product}\n")
    stdout.write(f"certificates: {'OK' if report.certificates.ok else 'FAILED'}\n")
    for warning in report.certificates.warnings:
        write_diagnostic(stdout, "warning", f"WARNING: {warning}\n")
    for error in report.certificates.errors:
        write_diagnostic(stdout, "error", f"ERROR: {error}\n")
    for item in report.integrity:
        stdout.write(f"integrity {item.product}: {'OK' if item.ok else 'FAILED'}\n")
        for warning in item.warnings:
            write_diagnostic(stdout, "warning", f"WARNING: {warning}\n")
        for error in item.errors:
            write_diagnostic(stdout, "error", f"ERROR: {error}\n")
    if report.cpp_lint is not None:
        stdout.write(f"cpp-lint: {'OK' if report.cpp_lint.ok else 'FAILED'}\n")
    stdout.write(
        f"summary: {len(report.integrity)} products, "
        f"{report.error_count} errors, {report.warning_count} warnings\n"
    )
    stdout.write(f"check: {'OK' if report.ok else 'FAILED'}\n")


def _write_sdkconfig_compare(
    report: SdkconfigCompareReport, output_format: str, stdout: TextIO
) -> None:
    """Render a symbol-level sdkconfig comparison report."""

    if output_format == "json":
        _write_json(report.to_dict(), stdout)
        return
    stdout.write(f"left: {report.left}\n")
    stdout.write(f"right: {report.right}\n")
    stdout.write(
        f"summary: {len(report.identical)} identical, "
        f"{len(report.differences)} different, "
        f"{len(report.ignored)} ignored\n"
    )
    for difference in report.differences:
        left = "<missing>" if difference.left is None else difference.left
        right = "<missing>" if difference.right is None else difference.right
        stdout.write(
            f"DIFFERENT [{difference.status}] {difference.symbol}: "
            f"left={left} right={right}\n"
        )
    for difference in report.ignored:
        left = "<missing>" if difference.left is None else difference.left
        right = "<missing>" if difference.right is None else difference.right
        stdout.write(
            f"IGNORED [{difference.status}] {difference.symbol}: "
            f"left={left} right={right}\n"
        )
    for error in report.errors:
        write_diagnostic(stdout, "error", f"ERROR: {error}\n")
    stdout.write(f"sdkconfig compare: {'OK' if report.ok else 'FAILED'}\n")


def _write_sdkconfig_migration(
    report: SdkconfigMigrationReport, output_format: str, stdout: TextIO
) -> None:
    """Render a legacy/shared sdkconfig migration report."""

    if output_format == "json":
        _write_json(report.to_dict(), stdout)
        return
    stdout.write(f"product: {report.product}\n")
    stdout.write(f"target: {report.target}\n")
    stdout.write(f"profile: {report.profile}\n")
    stdout.write(f"flash_encryption: {'on' if report.flash_encryption else 'off'}\n")
    stdout.write("mode: defaults-only (no application build)\n")
    summary = report.summary
    stdout.write(
        "summary: "
        f"{summary['identical']} identical, "
        f"{summary['different']} different, "
        f"{summary['expected']} expected, "
        f"{summary['normalized']} normalized, "
        f"{summary['legacy_bug']} legacy_bug, "
        f"{summary['tools_bug']} tools_bug, "
        f"{summary['unresolved']} unresolved\n"
    )
    stdout.write("legacy layers:\n")
    for layer in report.legacy.layers:
        stdout.write(f"  {layer.name}: {layer.path} sha256={layer.sha256}\n")
    stdout.write("tools layers:\n")
    for layer in report.tools.layers:
        stdout.write(f"  {layer.name}: {layer.path} sha256={layer.sha256}\n")
    commits = report.provenance.get("commits", {})
    if isinstance(commits, dict):
        stdout.write("commits:\n")
        for name in ("producer", "toolkit", "supla_device", "idf"):
            value = commits.get(name, {})
            if isinstance(value, dict):
                stdout.write(
                    f"  {name}: {value.get('commit')} dirty={value.get('dirty')}\n"
                )
    renames = report.provenance.get("sdkconfig_renames", ())
    stdout.write(f"IDF sdkconfig rename files: {len(renames) if isinstance(renames, list) else 0}\n")
    for difference in report.differences:
        legacy = "<missing>" if difference.legacy is None else difference.legacy
        tools = "<missing>" if difference.tools is None else difference.tools
        stdout.write(
            f"DIFFERENT [{difference.classification}] {difference.symbol}: "
            f"legacy={legacy} tools={tools}\n"
        )
        stdout.write(f"  reason: {difference.reason}\n")
    stdout.write(
        "security differences: "
        f"{summary['security_differences']}\n"
    )
    stdout.write(f"sdkconfig migration: {'OK' if report.ok else 'FAILED'}\n")


def _write_flash_plan(plan: FlashPlan, output_format: str, stdout: TextIO) -> None:
    """Render a factory flash plan without executing it."""

    if output_format == "json":
        _write_json(plan.to_dict(), stdout)
        return
    stdout.write(f"product: {plan.product}\n")
    stdout.write(f"version: {plan.package_version}\n")
    stdout.write(f"chip: {plan.chip}\n")
    stdout.write(f"package_dir: {plan.package_dir}\n")
    stdout.write("images:\n")
    for image in plan.images:
        stdout.write(
            f"  0x{image.offset:x} {image.member} ({image.size} bytes, "
            f"sha256={image.sha256})\n"
        )
    stdout.write(f"$ {shlex.join(plan.command)}\n")
    stdout.write("status: plan-only; no hardware operation was started\n")


def _write_documentation(
    report: DocumentationReport,
    output_format: str,
    stdout: TextIO,
    output_path: Path | None = None,
) -> None:
    """Render generated documentation or its machine-readable summary."""

    if output_format == "json":
        value = report.to_dict()
        if output_path is not None:
            value["output"] = str(output_path)
        _write_json(value, stdout)
        return
    if output_path is None:
        stdout.write(report.markdown)
    else:
        stdout.write(f"created: {output_path}\n")


def _write_cpp_lint(report: CppLintReport, output_format: str, stdout: TextIO) -> None:
    """Render a source lint report."""

    if output_format == "json":
        _write_json(report.to_dict(), stdout)
        return
    stdout.write(f"project_dir: {report.plan.project_dir}\n")
    if report.plan.product is not None:
        stdout.write(f"product: {report.plan.product}\n")
    stdout.write(f"boards: {len(report.results)}\n")
    stdout.write(f"files: {sum(len(item.target.files) for item in report.results)}\n")
    for item in report.results:
        stdout.write(f"board: {item.target.label}\n")
        stdout.write(f"$ {shlex.join(item.result.args)}\n")
        stdout.write(
            f"status: {'dry-run' if not item.result.executed else item.result.returncode}\n"
        )
        if not item.result.streamed and item.result.stdout:
            stdout.write(item.result.stdout)
        if not item.result.streamed and item.result.stderr:
            stdout.write(item.result.stderr)
    stdout.write(f"cpp lint: {'OK' if report.ok else 'FAILED'}\n")


def _bash_completion(parser: argparse.ArgumentParser) -> str:
    options = []
    commands = []
    transitions = []

    def collect(current: argparse.ArgumentParser, context: str) -> None:
        choices = [option for action in current._actions for option in action.option_strings]
        options.append(f"    {shlex.quote(context)}) candidates={shlex.quote(' '.join(choices))} ;;")
        child_names = ["bash"] if context == "completion" else []
        for action in current._actions:
            if isinstance(action, argparse._SubParsersAction):
                child_names.extend(action.choices)
                for name, child in action.choices.items():
                    child_context = f"{context} {name}".strip()
                    transitions.append(
                        f"      {shlex.quote(f'{context} {name}')}) context={shlex.quote(child_context)} ;;"
                    )
                    collect(child, child_context)
        if child_names:
            commands.append(f"    {shlex.quote(context)}) candidates={shlex.quote(' '.join(child_names))} ;;")

    collect(parser, "")
    return (
        "_supla_idf_complete() {\n"
        "  local context='' candidates='' i word=\"${COMP_WORDS[COMP_CWORD]}\"\n"
        "  for ((i = 1; i < COMP_CWORD; i++)); do\n"
        '    case "$context ${COMP_WORDS[i]}" in\n'
        + "\n".join(transitions)
        + "\n    esac\n  done\n"
        '  if [[ $word == -* ]]; then\n    case "$context" in\n'
        + "\n".join(options)
        + '\n    esac\n  else\n    case "$context" in\n'
        + "\n".join(commands)
        + '\n    esac\n  fi\n'
        '  mapfile -t COMPREPLY < <(compgen -W "$candidates" -- "$word")\n'
        "}\n"
        "complete -o bashdefault -o default -F _supla_idf_complete supla-idf\n"
    )


def main(
    argv: Sequence[str] | None = None,
    *,
    stdin: TextIO | None = None,
    stdout: TextIO | None = None,
    stderr: TextIO | None = None,
) -> int:
    """Run the CLI and return an exit status."""

    output = stdout or sys.stdout
    errors = stderr or sys.stderr
    parser = build_parser()
    args = parser.parse_args(argv)
    if args.command == "help":
        topic_parser = parser
        for name in args.topic:
            commands = next(
                (action.choices for action in topic_parser._actions if isinstance(action, argparse._SubParsersAction)),
                {},
            )
            if name not in commands:
                write_diagnostic(errors, "error", f"{topic_parser.prog}: unknown help topic {name!r}\n")
                return 2
            topic_parser = commands[name]
        topic_parser.print_help(file=output)
        return 0
    if args.command == "completion":
        output.write(_bash_completion(parser))
        return 0
    output_format = getattr(args, "format", "text")

    device_audit = args.command == "sdkconfig" and args.sdkconfig_command == "audit-devices"
    artifact_compare = args.command == "compare" and str(args.left) != "sdkconfig"
    pinned_build = args.command == "build" and args.pinned_release
    try:
        package_inputs = pinned_package_inputs(args.build_output_dir) if args.command == "package" else None
        if package_inputs is not None:
            producer_dir, args.manifest = package_inputs
            args.project_dir = args.project_dir or producer_dir
        elif hasattr(args, "manifest") and not device_audit and not artifact_compare and not pinned_build:
            product = str(args.right) if args.command == "compare" else getattr(args, "product", None)
            project, paths = project_inputs(
                project_dir=args.project_dir, manifest=args.manifest, manifest_dir=args.manifest_dir,
            )
            if args.command == "lint" and product is None and not paths and args.manifest_dir is None:
                args.project_dir = project or Path.cwd()
            else:
                args.manifest = select_manifest(paths, product)
                args.project_dir = project
                if project is None and args.command not in {"list", "show", "manifest"}:
                    raise ManifestError("project directory could not be inferred; use --project-dir")
        if args.command == "validate" and args.validate_command == "certificates" and args.project_dir is None:
            args.project_dir = Path.cwd()
    except (ManifestError, PackageError, OSError) as error:
        if output_format == "json":
            _write_json({"ok": False, "errors": [str(error)]}, output)
        else:
            write_diagnostic(errors, "error", f"supla-idf {args.command}: {error}\n")
        return 2

    if args.command == "version":
        if getattr(args, "version_command", None) == "resolve":
            try:
                resolution = resolve_package_version(
                    load_manifest(args.manifest),
                    args.product,
                    args.project_dir,
                    supla_device_dir=args.supla_device_dir,
                )
            except (ManifestError, VersionError, OSError) as error:
                if output_format == "json":
                    _write_json({"ok": False, "errors": [str(error)]}, output)
                else:
                    write_diagnostic(errors, "error", f"supla-idf version resolve: {error}\n")
                return 2
            _write_version_resolution(resolution, output_format, output)
            return 0
        value = {"tool": "supla-idf", "version": __version__}
        if output_format == "json":
            _write_json(value, output)
        else:
            output.write(f"{value['tool']} {value['version']}\n")
        return 0

    if args.command == "doctor":
        report = run_doctor(check_cpp_lint=args.check_cpp_lint)
        _write_doctor(report, output_format, output)
        return 0 if report.ok else 1

    if args.command == "run":
        command_args = list(args.command_args)
        if command_args and command_args[0] == "--":
            command_args = command_args[1:]
        if not command_args:
            write_diagnostic(errors, "error", "supla-idf run requires a command\n")
            return 2
        try:
            result = CommandRunner(dry_run=args.dry_run).run(
                command_args,
                cwd=args.cwd,
            )
        except (FileNotFoundError, ValueError) as error:
            write_diagnostic(errors, "error", f"supla-idf run: {error}\n")
            return 2
        _write_command(result, output_format, output)
        return result.returncode

    if args.command in {"monitor", "dev-data-erase", "dev-data-flash"}:
        try:
            if args.command == "monitor":
                return monitor(port=args.port)
            return provision_device_data(erase=args.command == "dev-data-erase", port=args.port)
        except (ManifestError, BuildError, OSError, ValueError) as error:
            write_diagnostic(errors, "error", f"supla-idf {args.command}: {error}\n")
            return 2

    if args.command in ("build", "debug"):
        package_execution = None
        try:
            if args.command == "debug":
                execution = debug(
                    stdout=output if output_format == "text" else errors,
                    stderr=errors,
                    terminal=output_format == "text",
                    build_jobs=args.build_jobs,
                    supla_device_dir=args.supla_device_dir,
                    idf_path=args.idf_path,
                    dry_run=args.dry_run,
                )
            else:
                if args.version is not None and not args.package:
                    raise BuildError("--version requires --package")
                if (args.ota_beta or args.ota_security or args.ota_targets is not None) and not args.package:
                    raise BuildError("--ota-beta, --ota-security and --ota-targets require --package")
                if args.cve_report_only and not (pinned_build and args.package):
                    raise BuildError("--cve-report-only requires --pinned-release and --package")
                ota_publication = load_ota_publication(
                    beta=args.ota_beta, security=args.ota_security, targets_path=args.ota_targets,
                )
                workspace = args.output_dir or Path(tempfile.gettempdir()) / f"supla-idf-{uuid4().hex}"
                if pinned_build:
                    plan = plan_pinned_build(
                        args.product, workspace, profile=args.profile, project_dir=args.project_dir,
                        manifest=args.manifest, manifest_dir=args.manifest_dir,
                        supla_device_dir=args.supla_device_dir, idf_path=args.idf_path,
                        dry_run=args.dry_run, require_changelog=args.package,
                    )
                    assert plan.pinned_provenance is not None
                    producer = plan.pinned_provenance["producer"]
                    producer_dir = Path(str(producer["directory"]))
                    log = output if output_format == "text" else errors
                    log.write(f"Producer HEAD: {producer['commit']}\n")
                    if plan.producer_checkout_dirty:
                        log.write("Producer checkout has local changes. Using only committed HEAD files.\n")
                    log.flush()
                else:
                    plan = plan_build(
                        load_manifest(args.manifest), args.product, args.project_dir, workspace,
                        profile=args.profile, supla_device_dir=args.supla_device_dir,
                        idf_path=args.idf_path, dry_run=args.dry_run,
                    )
                    producer_dir = plan.project_dir

                def check_package_destination(source: BuildPlan) -> None:
                    version = args.version
                    if version in {None, "auto"}:
                        version = resolve_package_version(
                            source.manifest, source.product, source.project_dir,
                            supla_device_dir=source.environment["SUPLA_DEVICE_PATH"],
                        ).package_version
                    check_archive_paths(package_archive_paths(
                        firmware_output(producer_dir), source.binary, version, source.profile,
                        cve_report_only=args.cve_report_only,
                    ))

                if args.package and not pinned_build:
                    check_package_destination(plan)
                if output_format == "text" and not args.dry_run:
                    output.write(f"Build workspace: {plan.output_dir}\n")
                    output.flush()
                execution = run_build(
                    plan,
                    dry_run=args.dry_run,
                    stream=output_format == "text" and not args.dry_run,
                    stdout_sink=output,
                    stderr_sink=errors,
                    sbom_tool=args.sbom_tool,
                    build_jobs=args.build_jobs,
                    before_compile=check_package_destination if args.pinned_release else None,
                    private_targets_file=ota_publication.targets_source,
                )
                if args.package and not args.dry_run and execution.result.returncode == 0:
                    if pinned_build:
                        if output_format == "text":
                            _package_progress(output, output_format)("generating SBOM and scanning for CVEs")
                        report_path = plan.output_dir / CVE_REPORT
                        _, cve_report = check_cves(
                            plan.output_dir / "sbom.spdx", tool=args.sbom_tool, local_db=False,
                            release_evidence=plan.output_dir / "release-evidence.json",
                        )
                        with report_path.open("x", encoding="utf-8") as report_file:
                            _write_json(cve_report, report_file)
                        if cve_report["review_required"] and not args.cve_report_only:
                            resume_package = [
                                "supla-idf", "package", plan.product, "--pinned-release",
                                "--profile", plan.profile, "--project-dir", str(producer_dir),
                                "--build-output-dir", str(plan.output_dir),
                            ]
                            if args.version is not None:
                                resume_package.extend(("--version", args.version))
                            if args.ota_beta:
                                resume_package.append("--ota-beta")
                            if args.ota_security:
                                resume_package.append("--ota-security")
                            if ota_publication.targets_source is not None:
                                resume_package.extend(("--ota-targets", str(ota_publication.targets_source)))
                            commands = [
                                shlex.join(("supla-idf", "cve-assess", str(plan.output_dir))),
                                shlex.join(resume_package),
                            ]
                            message = "CVE report requires assessment before packaging"
                            if output_format == "json":
                                _write_json({
                                    **execution.to_dict(), "ok": False, "errors": [message],
                                    "cve_report": str(report_path), "resume_commands": commands,
                                }, output)
                            else:
                                write_diagnostic(errors, "error", f"supla-idf build: {message}. Saved report at {report_path}\n")
                                errors.write("Resume without rebuilding:\n" + "\n".join(commands) + "\n")
                            return 2
                    progress = _package_progress(output, output_format)
                    progress("validating package inputs and preparing metadata")
                    package_plan = plan_package(
                        plan.manifest, plan.product, producer_dir, plan.output_dir,
                        None, args.version, profile=plan.profile,
                        supla_device_dir=plan.environment["SUPLA_DEVICE_PATH"],
                        pinned_release=pinned_build, cve_report_only=args.cve_report_only,
                        ota_publication=ota_publication,
                    )
                    package_execution = run_package(
                        package_plan, scan_tool=args.sbom_tool, progress=progress,
                    )
                    for archive in package_execution.archives:
                        progress(f"verifying {archive.name}")
                        report = verify_package(
                            archive, product=plan.product, profile=plan.profile,
                            package_version=package_plan.package_version,
                            pinned_release=pinned_build and not args.cve_report_only,
                        )
                        if not report.ok:
                            raise PackageError(f"{archive}: {'; '.join(report.errors)}")
        except (ManifestError, BuildError, PackageError, SbomError, VersionError, OSError) as error:
            if output_format == "json":
                _write_json({"ok": False, "errors": [str(error)]}, output)
            else:
                write_diagnostic(errors, "error", f"supla-idf {args.command}: {error}\n")
            return 2
        if package_execution is not None and output_format == "json":
            _write_json({**execution.to_dict(), "package": package_execution.to_dict()}, output)
        else:
            _write_build(execution, output_format, output)
            if package_execution is not None:
                if args.cve_report_only:
                    write_diagnostic(output, "warning", f"WARNING: {_package_cve_warning(package_execution.plan)}\n")
                for warning in package_execution.plan.warnings:
                    if warning not in execution.warnings:
                        write_diagnostic(output, "warning", f"WARNING: {warning}\n")
                for archive in package_execution.archives:
                    output.write(f"Created and verified: {archive}\n")
        return execution.result.returncode

    if args.command == "package":
        try:
            progress = _package_progress(errors, output_format)
            progress("validating package inputs and preparing metadata")
            manifest = load_manifest(args.manifest)
            plan = plan_package(
                manifest,
                args.product,
                args.project_dir,
                args.build_output_dir,
                args.output_dir,
                args.version,
                profile=args.profile,
                supla_device_dir=args.supla_device_dir,
                pinned_release=args.pinned_release,
                cve_report_only=args.cve_report_only,
                include_scan=args.include_scan,
                ota_publication=load_ota_publication(
                    beta=args.ota_beta, security=args.ota_security, targets_path=args.ota_targets,
                ),
            )
            execution = run_package(plan, dry_run=args.dry_run, progress=progress)
        except (ManifestError, PackageError, OSError) as error:
            if output_format == "json":
                _write_json({"ok": False, "errors": [str(error)]}, output)
            else:
                write_diagnostic(errors, "error", f"supla-idf package: {error}\n")
            return 2
        _write_package(execution, output_format, output)
        return 0

    if args.command == "verify-package":
        report = verify_package(
            args.package,
            product=args.product,
            profile=args.profile,
            package_version=args.version,
            pinned_release=args.pinned_release,
        )
        _write_verify(report, output_format, output)
        return 0 if report.ok else 1

    if args.command == "cve-check":
        try:
            status, report = check_cves(
                args.sbom, tool=args.sbom_tool, local_db=args.local_db, timeout=args.timeout,
                release_evidence=args.release_evidence,
            )
        except (SbomError, OSError) as error:
            write_diagnostic(errors, "error", f"supla-idf cve-check: {error}\n")
            return 2
        _write_json(report, output)
        return status

    if args.command == "cve-assess":
        try:
            return assess_cves(args.build_output, stdin=stdin if stdin is not None else sys.stdin, stdout=output)
        except (SbomError, OSError) as error:
            write_diagnostic(errors, "error", f"supla-idf cve-assess: {error}\n")
            return 2

    if args.command == "layout":
        try:
            flash_size = (
                None
                if args.flash_size is None
                else parse_integer(args.flash_size, field="flash size")
            )
            plan = plan_device_layout(
                load_manifest(args.manifest),
                args.product,
                args.project_dir,
                flash_size=flash_size,
                nvs_input=args.nvs_input,
                nvs_output=args.nvs_output,
                nvs_partition_name=args.nvs_partition_name,
                idf_path=args.idf_path,
                nvs_version=args.nvs_version,
                package_dir=args.package_dir,
                port=args.port,
                chip=args.chip,
                esptool=args.esptool,
                before=args.before,
                after=args.after,
                write_command=args.write_command,
                factory_input_dir=args.factory_input_dir,
                factory_inputs=_parse_factory_inputs(args.factory_input),
            )
        except (FactoryError, LayoutError, ManifestError, ValidationError, OSError) as error:
            if output_format == "json":
                _write_json({"ok": False, "errors": [str(error)]}, output)
            else:
                write_diagnostic(errors, "error", f"supla-idf layout: {error}\n")
            return 2
        return _write_layout(plan, output_format, output)

    if args.command == "nvs":
        try:
            plan = plan_nvs(
                args.input_csv,
                args.partition_table,
                args.output,
                partition_name=args.partition_name,
                idf_path=args.idf_path,
                nvs_version=args.nvs_version,
                project_dir=args.project_dir,
            )
            if args.nvs_command == "plan":
                _write_nvs(plan, output_format, output)
                return 0
            execution = run_nvs(
                plan,
                dry_run=args.dry_run,
                stream=output_format == "text" and not args.dry_run,
                stdout_sink=output,
                stderr_sink=errors,
            )
        except (NvsError, OSError) as error:
            if output_format == "json":
                _write_json({"ok": False, "errors": [str(error)]}, output)
            else:
                write_diagnostic(errors, "error", f"supla-idf nvs: {error}\n")
            return 2
        _write_nvs(execution, output_format, output)
        return execution.result.returncode

    if args.command == "factory":
        try:
            if args.factory_command == "flash-plan":
                plan = plan_flash(
                    args.package_dir,
                    port=args.port,
                    chip=args.chip,
                    esptool=args.esptool,
                    before=args.before,
                    after=args.after,
                    write_command=args.write_command,
                    factory_input_dir=args.factory_input_dir,
                    factory_inputs=_parse_factory_inputs(args.factory_input),
                )
            else:
                raise FactoryError(f"unknown factory command: {args.factory_command}")
        except (FactoryError, OSError) as error:
            if output_format == "json":
                _write_json({"ok": False, "errors": [str(error)]}, output)
            else:
                write_diagnostic(errors, "error", f"supla-idf factory: {error}\n")
            return 2
        _write_flash_plan(plan, output_format, output)
        return 0

    if args.command == "integrity":
        manifest, manifest_errors = _load_manifest_only(args.manifest)
        if manifest_errors or manifest is None:
            if output_format == "json":
                _write_json({"ok": False, "errors": manifest_errors}, output)
            else:
                for error in manifest_errors:
                    write_diagnostic(errors, "error", f"supla-idf integrity: {error}\n")
            return 2
        try:
            if args.integrity_command == "check":
                reports: IntegrityReport | tuple[IntegrityReport, ...] = check_integrity(
                    manifest,
                    args.product,
                    args.project_dir,
                    strict=args.strict,
                )
            else:
                reports = check_integrity_all(
                    manifest,
                    args.project_dir,
                    strict=args.strict,
                )
        except (IntegrityError, OSError) as error:
            if output_format == "json":
                _write_json({"ok": False, "errors": [str(error)]}, output)
            else:
                write_diagnostic(errors, "error", f"supla-idf integrity: {error}\n")
            return 2
        _write_integrity(reports, output_format, output)
        items = (reports,) if isinstance(reports, IntegrityReport) else reports
        return 0 if all(report.ok for report in items) else 1

    if args.command == "inspect":
        try:
            report = inspect_artifacts(args.path)
        except CompareError as error:
            if output_format == "json":
                _write_json({"ok": False, "errors": [str(error)]}, output)
            else:
                write_diagnostic(errors, "error", f"supla-idf inspect: {error}\n")
            return 2
        _write_inspection(report, output_format, output)
        return 0 if report.ok else 1

    if args.command == "compatibility":
        try:
            manifest = load_manifest(args.manifest)
            compatibility_plan = plan_compatibility(
                manifest,
                args.product,
                args.project_dir,
                args.supla_device_dir,
                args.output_root,
                profile=args.profile,
                idf_path=args.idf_path,
                legacy_script=args.legacy_script,
                ignore=args.ignore,
            )
            compatibility_execution = run_compatibility(
                compatibility_plan,
                dry_run=args.dry_run,
                stream=output_format == "text" and not args.dry_run,
                stdout_sink=output,
                stderr_sink=errors,
                cleanup=args.cleanup,
                build_jobs=args.build_jobs,
            )
        except (CompatibilityError, ManifestError, OSError) as error:
            if output_format == "json":
                _write_json({"ok": False, "errors": [str(error)]}, output)
            else:
                write_diagnostic(errors, "error", f"supla-idf compatibility: {error}\n")
            return 2
        return _write_compatibility(compatibility_execution, output_format, output)

    if args.command == "compare":
        if str(args.left) == "sdkconfig":
            policy = MigrationPolicy(
                expected=tuple(args.expected),
                normalized=tuple(args.normalized),
                legacy_bug=tuple(args.legacy_bug),
                tools_bug=tuple(args.tools_bug),
            )
            try:
                migration_report = compare_product_sdkconfig(
                    load_manifest(args.manifest),
                    str(args.right),
                    args.project_dir,
                    profile=args.profile,
                    toolkit_dir=args.toolkit_dir,
                    supla_device_dir=args.supla_device_dir,
                    idf_path=args.idf_path,
                    policy=policy,
                )
            except (ManifestError, SdkconfigMigrationError, OSError) as error:
                if output_format == "json":
                    _write_json({"ok": False, "errors": [str(error)]}, output)
                else:
                    write_diagnostic(errors, "error", f"supla-idf compare sdkconfig: {error}\n")
                return 2
            _write_sdkconfig_migration(migration_report, output_format, output)
            return 0 if migration_report.ok else 1
        try:
            report = compare_artifacts(args.left, args.right, ignore=args.ignore)
        except CompareError as error:
            if output_format == "json":
                _write_json({"ok": False, "errors": [str(error)]}, output)
            else:
                write_diagnostic(errors, "error", f"supla-idf compare: {error}\n")
            return 2
        _write_compare(report, output_format, output)
        return 0 if report.ok else 1

    if args.command == "validate":
        try:
            if args.validate_command == "partitions":
                flash_size = (
                    None
                    if args.flash_size is None
                    else parse_integer(args.flash_size, field="flash size")
                )
                report = validate_partitions(
                    args.partition_file,
                    flash_size=flash_size,
                )
            else:
                report = validate_certificates(
                    args.project_dir,
                    min_expiry=parse_date(args.min_expiry, field="minimum expiry"),
                )
        except (ValidationError, OSError) as error:
            if output_format == "json":
                _write_json({"ok": False, "errors": [str(error)]}, output)
            else:
                write_diagnostic(errors, "error", f"supla-idf validate: {error}\n")
            return 2
        _write_validation(report, output_format, output)
        return 0 if report.ok else 1

    if args.command == "check":
        try:
            report = run_checks(
                load_manifest(args.manifest),
                args.project_dir,
                product=args.product,
                strict=args.strict,
                min_expiry=parse_date(args.min_expiry, field="minimum certificate expiry"),
                cpp_lint=args.cpp_lint,
                cpplint=args.cpplint,
                filters=args.filters if args.filters is not None else DEFAULT_FILTERS,
                dry_run=args.dry_run,
                stream=output_format == "text" and args.cpp_lint and not args.dry_run,
                stdout_sink=output,
                stderr_sink=errors,
            )
        except (ChecksError, ManifestError, ValidationError, OSError) as error:
            if output_format == "json":
                _write_json({"ok": False, "errors": [str(error)]}, output)
            else:
                write_diagnostic(errors, "error", f"supla-idf check: {error}\n")
            return 2
        _write_checks(report, output_format, output)
        return 0 if report.ok else 1

    if args.command in {"list", "show"}:
        manifest, errors = _load_manifest_for_cli(args.manifest, args.project_dir)
        if errors or manifest is None:
            for error in errors:
                stderr.write(f"supla-idf {args.command}: {error}\n")
            return 2
        if args.command == "list":
            _write_product_list(manifest, output_format, output)
            return 0
        if _write_product(manifest, args.product, output_format, output) != 0:
            stderr.write(f"supla-idf show: unknown product: {args.product}\n")
            return 1
        return 0

    if args.command == "manifest" and args.manifest_command == "validate":
        manifest, errors = _load_manifest_for_cli(args.manifest, args.project_dir)
        _manifest_report(manifest, errors, output_format, output)
        return 0 if not errors else 1

    if args.command == "docs":
        try:
            manifest = load_manifest(args.manifest)
            report = generate_product_documentation(
                manifest,
                args.product,
                project_dir=args.project_dir,
                supla_device_dir=args.supla_device_dir,
            )
            output_path = None
            if args.output is not None:
                output_path = write_documentation(
                    report,
                    args.output,
                    project_dir=args.project_dir,
                    overwrite=args.overwrite,
                )
        except (DocumentationError, ManifestError, OSError) as error:
            if output_format == "json":
                _write_json({"ok": False, "errors": [str(error)]}, output)
            else:
                write_diagnostic(errors, "error", f"supla-idf docs: {error}\n")
            return 2
        _write_documentation(report, output_format, output, output_path)
        return 0

    if args.command == "lint":
        try:
            manifest = load_manifest(args.manifest) if args.manifest is not None else None
            plan = plan_cpp_lint(
                args.project_dir,
                manifest=manifest,
                product=args.product,
                cpplint=args.cpplint,
                filters=args.filters if args.filters is not None else DEFAULT_FILTERS,
            )
            report = run_cpp_lint(
                plan,
                dry_run=args.dry_run,
                stream=output_format == "text" and not args.dry_run,
                stdout_sink=output,
                stderr_sink=errors,
            )
        except (CppLintError, ManifestError, OSError) as error:
            if output_format == "json":
                _write_json({"ok": False, "errors": [str(error)]}, output)
            else:
                write_diagnostic(errors, "error", f"supla-idf lint: {error}\n")
            return 2
        _write_cpp_lint(report, output_format, output)
        return 0 if report.ok else 1

    if args.command == "sdkconfig":
        if args.sdkconfig_command == "compare":
            try:
                sdkconfig_report = compare_sdkconfigs(
                    args.left, args.right, ignore=args.ignore
                )
            except (SdkconfigCompareError, OSError) as error:
                if output_format == "json":
                    _write_json({"ok": False, "errors": [str(error)]}, output)
                else:
                    write_diagnostic(errors, "error", f"supla-idf sdkconfig compare: {error}\n")
                return 2
            _write_sdkconfig_compare(sdkconfig_report, output_format, output)
            return 0 if sdkconfig_report.ok else 1
        if args.sdkconfig_command == "audit":
            sdkconfig_audit_report = audit_target_layers(args.toolkit_dir)
            return _write_sdkconfig_audit(sdkconfig_audit_report, output_format, output)
        if args.sdkconfig_command == "audit-devices":
            sdkconfig_device_report = audit_devices(
                manifest_dir=args.manifest_dir,
                manifest_path=args.manifest,
                project_dir=args.project_dir,
                toolkit_dir=args.toolkit_dir,
                require_manifests=args.require_manifests,
            )
            return _write_sdkconfig_device_audit(
                sdkconfig_device_report, output_format, output
            )
        manifest, manifest_errors = _load_manifest_only(args.manifest)
        if manifest_errors or manifest is None:
            if output_format == "json":
                _write_json({"ok": False, "errors": manifest_errors}, output)
            else:
                for error in manifest_errors:
                    write_diagnostic(errors, "error", f"supla-idf sdkconfig: {error}\n")
            return 2
        try:
            plan = resolve_plan(
                manifest,
                args.product,
                args.project_dir,
                profile=args.profile,
            )
            if args.sdkconfig_command == "plan":
                _write_sdkconfig_plan(plan, output_format, output)
                return 0
            if args.sdkconfig_command == "explain":
                return _write_sdkconfig_explanation(plan, args.symbol, output_format, output)
            if args.sdkconfig_command == "lint":
                return _write_sdkconfig_lint(lint_plan(plan), output_format, output)
        except SdkconfigError as error:
            if output_format == "json":
                _write_json({"ok": False, "errors": [str(error)]}, output)
            else:
                write_diagnostic(errors, "error", f"supla-idf sdkconfig: {error}\n")
            return 2

    write_diagnostic(errors, "error", f"Unknown command: {args.command}\n")
    return 2
