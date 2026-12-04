"""Environment diagnostics for local and CI use."""

from __future__ import annotations

from dataclasses import dataclass
import os
from pathlib import Path
import shutil
import sys
from typing import Callable, Mapping

from .paths import bundled_supla_device


@dataclass(frozen=True)
class DoctorCheck:
    """One diagnostic result."""

    name: str
    ok: bool
    detail: str

    def to_dict(self) -> dict[str, object]:
        return {"name": self.name, "ok": self.ok, "detail": self.detail}


@dataclass(frozen=True)
class DoctorReport:
    """The complete diagnostic report."""

    checks: tuple[DoctorCheck, ...]

    @property
    def ok(self) -> bool:
        return all(check.ok for check in self.checks)

    def to_dict(self) -> dict[str, object]:
        return {"ok": self.ok, "checks": [check.to_dict() for check in self.checks]}


def _path_check(name: str, value: Path | str | None) -> DoctorCheck:
    if not value:
        return DoctorCheck(name, False, "environment variable is not set")
    path = Path(value).expanduser().resolve()
    if not path.is_dir():
        return DoctorCheck(name, False, f"directory does not exist: {path}")
    return DoctorCheck(name, True, str(path))


def run_doctor(
    env: Mapping[str, str] | None = None,
    *,
    command_finder: Callable[[str], str | None] = shutil.which,
    check_cpp_lint: bool = False,
) -> DoctorReport:
    """Check prerequisites without running a build or modifying files.

    The cpplint check is opt-in because build-only workflows do not need the
    source-lint dependency.
    """

    values = os.environ if env is None else env
    checks: list[DoctorCheck] = []
    version_ok = sys.version_info >= (3, 10)
    checks.append(
        DoctorCheck(
            "python",
            version_ok,
            f"{sys.version_info.major}.{sys.version_info.minor}.{sys.version_info.micro}",
        )
    )
    idf_check = _path_check("IDF_PATH", values.get("IDF_PATH"))
    checks.append(idf_check)

    idf_command = command_finder("idf.py")
    if idf_command:
        checks.append(DoctorCheck("idf.py", True, idf_command))
    elif idf_check.ok:
        candidate = Path(idf_check.detail) / "tools" / "idf.py"
        checks.append(DoctorCheck("idf.py", candidate.is_file(), str(candidate)))
    else:
        checks.append(DoctorCheck("idf.py", False, "not found on PATH"))

    checks.append(_path_check("SUPLA_DEVICE_PATH", values.get("SUPLA_DEVICE_PATH") or bundled_supla_device()))
    for command in ("git", "cmake"):
        location = command_finder(command)
        checks.append(
            DoctorCheck(
                command,
                location is not None,
                location or "not found on PATH",
            )
        )
    if check_cpp_lint:
        location = command_finder("cpplint")
        checks.append(
            DoctorCheck(
                "cpplint",
                location is not None,
                location or "not found on PATH",
            )
        )
    return DoctorReport(tuple(checks))
