"""Safe subprocess execution used by the toolkit."""

from __future__ import annotations

import codecs
from contextlib import ExitStack
from dataclasses import dataclass
import errno
import locale
import os
from pathlib import Path
import queue
import re
import struct
import subprocess
import sys
import threading
from typing import IO, Iterator, Mapping, Sequence

from .terminal import supports_color


_ANSI_SEQUENCE = re.compile(r"\x1b\[[0-?]*[ -/]*[@-~]")


def _open_terminal(sink: IO[str], readers: ExitStack, writers: ExitStack) -> tuple[int, int]:
    import fcntl
    import termios

    master, slave = os.openpty()
    readers.callback(os.close, master)
    writers.callback(os.close, slave)
    settings = termios.tcgetattr(slave)
    settings[1] &= ~termios.OPOST
    termios.tcsetattr(slave, termios.TCSANOW, settings)
    try:
        columns, lines = os.get_terminal_size(sink.fileno())
    except (OSError, ValueError):
        columns, lines = 80, 24
    fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", lines or 24, columns or 80, 0, 0))
    return master, slave


def _read_terminal(fd: int) -> Iterator[str]:
    decoder = codecs.getincrementaldecoder(locale.getpreferredencoding(False))()
    while True:
        try:
            data = os.read(fd, 8192)
        except OSError as error:
            if error.errno != errno.EIO:
                raise
            data = b""  # A closed PTY slave reports EIO on Linux.
        if not data:
            break
        yield decoder.decode(data)
    yield decoder.decode(b"", final=True)


@dataclass(frozen=True)
class CommandResult:
    """A captured command result that is also safe to serialize."""

    args: tuple[str, ...]
    returncode: int
    stdout: str = ""
    stderr: str = ""
    executed: bool = True
    streamed: bool = False

    def to_dict(self) -> dict[str, object]:
        """Return a JSON-compatible representation."""

        return {
            "args": list(self.args),
            "returncode": self.returncode,
            "stdout": self.stdout,
            "stderr": self.stderr,
            "executed": self.executed,
            "streamed": self.streamed,
        }


class CommandRunner:
    """Run argument-vector commands without invoking a shell.

    The dry-run mode still validates the working directory, but never starts a
    process. This makes command planning testable without an ESP-IDF install or
    hardware.
    """

    def __init__(self, dry_run: bool = False) -> None:
        self.dry_run = dry_run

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
        """Run ``args`` and capture both output streams.

        When ``stream`` is true, each output line is also written immediately
        to its selected sink.  Captured copies are retained for metadata and
        callers that need to inspect the completed command.
        With `terminal=True`, terminal sinks get a PTY so programs can retain
        their native colors even while the output is being captured.
        """

        normalized = tuple(str(arg) for arg in args)
        if not normalized or any(not arg for arg in normalized):
            raise ValueError("Command arguments must be non-empty strings")

        cwd_path: Path | None = None
        if cwd is not None:
            cwd_path = Path(cwd).expanduser().resolve()
            if not cwd_path.is_dir():
                raise FileNotFoundError(f"Working directory does not exist: {cwd_path}")

        if self.dry_run:
            return CommandResult(
                args=normalized,
                returncode=0,
                executed=False,
            )

        process_env = None if env is None else {str(key): str(value) for key, value in env.items()}
        if stream:
            return self._run_streamed(
                normalized,
                cwd_path=cwd_path,
                process_env=process_env,
                terminal=terminal,
                stdout_sink=stdout_sink,
                stderr_sink=stderr_sink,
            )
        try:
            completed = subprocess.run(
                normalized,
                cwd=str(cwd_path) if cwd_path is not None else None,
                env=process_env,
                capture_output=True,
                text=True,
                check=False,
                shell=False,
            )
        except FileNotFoundError as error:
            return CommandResult(
                args=normalized,
                returncode=127,
                stderr=str(error),
            )
        except OSError as error:
            return CommandResult(
                args=normalized,
                returncode=126,
                stderr=str(error),
            )

        return CommandResult(
            args=normalized,
            returncode=completed.returncode,
            stdout=completed.stdout,
            stderr=completed.stderr,
        )

    def _run_streamed(
        self,
        args: tuple[str, ...],
        *,
        cwd_path: Path | None,
        process_env: Mapping[str, str] | None,
        terminal: bool,
        stdout_sink: IO[str] | None,
        stderr_sink: IO[str] | None,
    ) -> CommandResult:
        """Run a process while teeing line output to the caller's sinks."""

        sinks = {"stdout": stdout_sink or sys.stdout, "stderr": stderr_sink or sys.stderr}
        use_terminal = terminal and os.name == "posix" and supports_color(sinks["stdout"], process_env)
        with ExitStack() as readers:
            terminal_fds = {}
            try:
                with ExitStack() as writers:
                    outputs = {name: subprocess.PIPE for name in sinks}
                    for name, sink in sinks.items():
                        if use_terminal and supports_color(sink, process_env):
                            try:
                                master, slave = _open_terminal(sink, readers, writers)
                            except OSError:
                                break
                            terminal_fds[name], outputs[name] = master, slave
                    process = subprocess.Popen(
                        args,
                        cwd=str(cwd_path) if cwd_path is not None else None,
                        env=process_env,
                        stdout=outputs["stdout"],
                        stderr=outputs["stderr"],
                        text=True,
                        bufsize=1,
                        shell=False,
                    )
            except FileNotFoundError as error:
                return CommandResult(args=args, returncode=127, stderr=str(error))
            except OSError as error:
                return CommandResult(args=args, returncode=126, stderr=str(error))
            return self._tee(process, args, sinks, terminal_fds)

    @staticmethod
    def _tee(
        process: subprocess.Popen[str], args: tuple[str, ...],
        sinks: dict[str, IO[str]], terminal_fds: dict[str, int],
    ) -> CommandResult:

        events: queue.Queue[tuple[str, str | None]] = queue.Queue()

        def pump(name: str, pipe: IO[str] | None) -> None:
            try:
                chunks = _read_terminal(terminal_fds[name]) if pipe is None else iter(pipe.readline, "")
                for chunk in chunks:
                    events.put((name, chunk))
            finally:
                if pipe is not None:
                    pipe.close()
                events.put((name, None))

        threads = [
            threading.Thread(target=pump, args=("stdout", process.stdout), daemon=True),
            threading.Thread(target=pump, args=("stderr", process.stderr), daemon=True),
        ]
        for thread in threads:
            thread.start()

        captured: dict[str, list[str]] = {"stdout": [], "stderr": []}
        completed_streams = 0
        while completed_streams < 2:
            name, chunk = events.get()
            if chunk is None:
                completed_streams += 1
                continue
            captured[name].append(chunk)
            sinks[name].write(chunk)
            sinks[name].flush()
        returncode = process.wait()
        for thread in threads:
            thread.join()
        for name in terminal_fds:
            plain = _ANSI_SEQUENCE.sub("", "".join(captured[name]))
            captured[name] = [plain.replace("\r\n", "\n").replace("\r", "\n")]
        return CommandResult(
            args=args,
            returncode=returncode,
            stdout="".join(captured["stdout"]),
            stderr="".join(captured["stderr"]),
            streamed=True,
        )
