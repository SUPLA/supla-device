"""Compare effective values from two ESP-IDF sdkconfig files."""

from __future__ import annotations

from dataclasses import dataclass
import fnmatch
from pathlib import Path
from typing import Iterable

from .sdkconfig import SdkconfigError, parse_sdkconfig


class SdkconfigCompareError(ValueError):
    """Raised when sdkconfig comparison inputs cannot be inspected."""


@dataclass(frozen=True)
class SdkconfigDifference:
    """One missing or different effective sdkconfig symbol."""

    symbol: str
    status: str
    left: str | None
    right: str | None

    def to_dict(self) -> dict[str, object]:
        return {
            "symbol": self.symbol,
            "status": self.status,
            "left": self.left,
            "right": self.right,
        }


@dataclass(frozen=True)
class SdkconfigCompareReport:
    """A deterministic comparison of two effective sdkconfig maps."""

    left: Path
    right: Path
    ignore: tuple[str, ...]
    identical: tuple[str, ...]
    differences: tuple[SdkconfigDifference, ...]
    ignored: tuple[SdkconfigDifference, ...]
    errors: tuple[str, ...] = ()

    @property
    def ok(self) -> bool:
        """Return true when all non-ignored symbols match."""

        return not self.errors and not self.differences

    def to_dict(self) -> dict[str, object]:
        return {
            "ok": self.ok,
            "left": str(self.left),
            "right": str(self.right),
            "ignore": list(self.ignore),
            "summary": {
                "identical": len(self.identical),
                "different": len(self.differences),
                "ignored": len(self.ignored),
                "errors": len(self.errors),
            },
            "identical": list(self.identical),
            "differences": [item.to_dict() for item in self.differences],
            "ignored": [item.to_dict() for item in self.ignored],
            "errors": list(self.errors),
        }


def _effective_values(path: Path) -> dict[str, str]:
    try:
        assignments = parse_sdkconfig(path)
    except (SdkconfigError, OSError) as error:
        raise SdkconfigCompareError(str(error)) from error
    values: dict[str, str] = {}
    for assignment in assignments:
        previous = values.get(assignment.symbol)
        if previous is not None and previous != assignment.value:
            raise SdkconfigCompareError(
                f"{path}: conflicting duplicate assignment for {assignment.symbol} "
                f"at line {assignment.line}: {previous!r} and {assignment.value!r}"
            )
        values[assignment.symbol] = assignment.value
    return values


def _matches(symbol: str, patterns: Iterable[str]) -> bool:
    return any(fnmatch.fnmatchcase(symbol, pattern) for pattern in patterns)


def compare_sdkconfigs(
    left: Path | str,
    right: Path | str,
    *,
    ignore: Iterable[str] = (),
) -> SdkconfigCompareReport:
    """Compare two final sdkconfig files by effective symbol value."""

    left_path = Path(left).expanduser().resolve()
    right_path = Path(right).expanduser().resolve()
    patterns = tuple(str(pattern) for pattern in ignore)
    left_values = _effective_values(left_path)
    right_values = _effective_values(right_path)
    identical: list[str] = []
    differences: list[SdkconfigDifference] = []
    ignored: list[SdkconfigDifference] = []
    for symbol in sorted(set(left_values) | set(right_values)):
        left_value = left_values.get(symbol)
        right_value = right_values.get(symbol)
        if left_value == right_value and left_value is not None:
            identical.append(symbol)
            continue
        difference = SdkconfigDifference(
            symbol=symbol,
            status=(
                "missing_left"
                if left_value is None
                else "missing_right"
                if right_value is None
                else "different"
            ),
            left=left_value,
            right=right_value,
        )
        (ignored if _matches(symbol, patterns) else differences).append(difference)
    return SdkconfigCompareReport(
        left=left_path,
        right=right_path,
        ignore=patterns,
        identical=tuple(identical),
        differences=tuple(differences),
        ignored=tuple(ignored),
    )
