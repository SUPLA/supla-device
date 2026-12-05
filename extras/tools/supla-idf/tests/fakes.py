"""Test doubles for commands that must not require ESP-IDF or hardware."""

from __future__ import annotations

from pathlib import Path
from typing import IO, Mapping, Sequence

from supla_tools.command import CommandResult


class FakeCommandRunner:
    """Record commands and return controlled results without starting them."""

    def __init__(self, result: CommandResult | None = None) -> None:
        self.calls: list[tuple[tuple[str, ...], Path | str | None]] = []
        self.result = result or CommandResult(args=(), returncode=0, executed=False)

    def run(
        self,
        args: Sequence[str],
        *,
        cwd: Path | str | None = None,
        env: Mapping[str, str] | None = None,
        stream: bool = False,
        terminal: bool = False,
        stdout_sink: IO[str] | None = None,
        stderr_sink: IO[str] | None = None,
    ) -> CommandResult:
        del env, terminal
        call = tuple(str(arg) for arg in args)
        self.calls.append((call, cwd))
        if stream:
            if stdout_sink is not None:
                stdout_sink.write(self.result.stdout)
            if stderr_sink is not None:
                stderr_sink.write(self.result.stderr)
        return CommandResult(
            args=call,
            returncode=self.result.returncode,
            stdout=self.result.stdout,
            stderr=self.result.stderr,
            executed=False,
            streamed=stream,
        )
