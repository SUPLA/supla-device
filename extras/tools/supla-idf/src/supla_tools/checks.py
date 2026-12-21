"""Unified read-only source, certificate, and secret checks."""

from __future__ import annotations

from dataclasses import dataclass
from datetime import date
from pathlib import Path
from typing import IO, Iterable, Mapping

from .command import CommandRunner
from .cpp_lint import (
    DEFAULT_FILTERS,
    CppLintError,
    CppLintReport,
    plan_cpp_lint,
    run_cpp_lint,
)
from .integrity import IntegrityError, IntegrityReport, check_integrity, check_integrity_all
from .manifest import Manifest
from .validators import ValidationReport, validate_certificates


class ChecksError(ValueError):
    """Raised when unified check inputs cannot be inspected."""


@dataclass(frozen=True)
class ChecksReport:
    """Combined report for one producer checkout and manifest."""

    project_dir: Path
    product: str | None
    strict: bool
    certificates: ValidationReport
    integrity: tuple[IntegrityReport, ...]
    cpp_lint: CppLintReport | None = None

    @property
    def ok(self) -> bool:
        """Return true when every selected check passes."""

        return (
            self.certificates.ok
            and all(report.ok for report in self.integrity)
            and (self.cpp_lint is None or self.cpp_lint.ok)
        )

    @property
    def warning_count(self) -> int:
        """Return the number of warnings across all check families."""

        return len(self.certificates.warnings) + sum(
            len(report.warnings) for report in self.integrity
        )

    @property
    def error_count(self) -> int:
        """Return the number of errors across all check families."""

        return len(self.certificates.errors) + sum(
            len(report.errors) for report in self.integrity
        ) + (
            0
            if self.cpp_lint is None
            else sum(item.result.returncode != 0 for item in self.cpp_lint.results)
        )

    def to_dict(self) -> dict[str, object]:
        return {
            "ok": self.ok,
            "project_dir": str(self.project_dir),
            "product": self.product,
            "strict": self.strict,
            "summary": {
                "products": len(self.integrity),
                "errors": self.error_count,
                "warnings": self.warning_count,
                "cpp_lint": self.cpp_lint is not None,
            },
            "certificates": self.certificates.to_dict(),
            "integrity": [report.to_dict() for report in self.integrity],
            "cpp_lint": None if self.cpp_lint is None else self.cpp_lint.to_dict(),
        }


def run_checks(
    manifest: Manifest,
    project_dir: Path | str,
    *,
    product: str | None = None,
    strict: bool = False,
    min_expiry: date = date(2034, 1, 1),
    cpp_lint: bool = False,
    cpplint: str = "cpplint",
    filters: Iterable[str] = DEFAULT_FILTERS,
    dry_run: bool = False,
    environment: Mapping[str, str] | None = None,
    stream: bool = False,
    stdout_sink: IO[str] | None = None,
    stderr_sink: IO[str] | None = None,
) -> ChecksReport:
    """Run source, certificate, and optional C++ lint checks read-only."""

    project = Path(project_dir).expanduser().resolve()
    try:
        integrity_reports = (
            (check_integrity(manifest, product, project, strict=strict),)
            if product is not None
            else check_integrity_all(manifest, project, strict=strict)
        )
    except IntegrityError as error:
        raise ChecksError(str(error)) from error

    certificates = validate_certificates(
        project,
        min_expiry=min_expiry,
        board_dir=integrity_reports[0].target if product is not None else None,
    )
    lint_report: CppLintReport | None = None
    if cpp_lint:
        try:
            lint_plan = plan_cpp_lint(
                project,
                manifest=manifest,
                product=product,
                cpplint=cpplint,
                filters=filters,
            )
            lint_report = run_cpp_lint(
                lint_plan,
                dry_run=dry_run,
                runner=CommandRunner(dry_run=dry_run),
                environment=environment,
                stream=stream,
                stdout_sink=stdout_sink,
                stderr_sink=stderr_sink,
            )
        except (CppLintError, OSError) as error:
            raise ChecksError(str(error)) from error
    return ChecksReport(
        project,
        product,
        strict,
        certificates,
        tuple(integrity_reports),
        lint_report,
    )
