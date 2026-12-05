"""Terminal colors for human-readable output."""

import os
from typing import IO, Mapping


def supports_color(stream: IO[str], environment: Mapping[str, str] | None = None) -> bool:
    env = os.environ if environment is None else environment
    return stream.isatty() and not env.get("NO_COLOR") and env.get("TERM") != "dumb"


def write_diagnostic(stream: IO[str], severity: str, message: str) -> None:
    color = {"warning": "38;5;208", "error": "31"}.get(severity)
    if color and supports_color(stream):
        line = message.removesuffix("\n")
        ending = "\n" if message.endswith("\n") else ""
        message = f"\x1b[{color}m{line}\x1b[0m{ending}"
    stream.write(message)
