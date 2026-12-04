import io
import os
import sys
import tempfile
import unittest
from pathlib import Path

from supla_tools.command import CommandRunner
from supla_tools.command import CommandResult
from fakes import FakeCommandRunner


class CommandRunnerTests(unittest.TestCase):
    def test_runs_argument_vector_without_shell(self):
        result = CommandRunner().run(
            [sys.executable, "-c", "print('hello')"],
        )

        self.assertTrue(result.executed)
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, "hello\n")

    def test_captures_nonzero_status_and_stderr(self):
        result = CommandRunner().run(
            [sys.executable, "-c", "import sys; print('bad', file=sys.stderr); sys.exit(7)"],
        )

        self.assertEqual(result.returncode, 7)
        self.assertEqual(result.stderr, "bad\n")

    def test_streams_and_captures_output(self):
        stdout = io.StringIO()
        stderr = io.StringIO()
        result = CommandRunner().run(
            [
                sys.executable,
                "-c",
                "import sys; print('out', flush=True); print('err', file=sys.stderr, flush=True)",
            ],
            stream=True,
            stdout_sink=stdout,
            stderr_sink=stderr,
        )

        self.assertTrue(result.streamed)
        self.assertEqual(result.stdout, "out\n")
        self.assertEqual(result.stderr, "err\n")
        self.assertEqual(stdout.getvalue(), result.stdout)
        self.assertEqual(stderr.getvalue(), result.stderr)

    @unittest.skipUnless(os.name == "posix", "requires POSIX pseudoterminals")
    def test_terminal_stream_preserves_child_colors_and_keeps_capture_plain(self):
        class Terminal(io.StringIO):
            def isatty(self):
                return True

        script = (
            "import sys; "
            "sys.stdout.write('\\x1b[32mout\\x1b[0m\\n' if sys.stdout.isatty() else 'out\\n'); "
            "sys.stderr.write('\\x1b[35merr\\x1b[0m' if sys.stderr.isatty() else 'err')"
        )
        for no_color in ("", "1"):
            with self.subTest(no_color=no_color):
                stdout, stderr = Terminal(), Terminal()
                result = CommandRunner().run(
                    [sys.executable, "-c", script],
                    env=dict(os.environ, NO_COLOR=no_color, TERM="xterm"),
                    stream=True, terminal=True, stdout_sink=stdout, stderr_sink=stderr,
                )
                self.assertEqual(result.returncode, 0)
                self.assertEqual((result.stdout, result.stderr), ("out\n", "err"))
                expected = ("out\n", "err") if no_color else (
                    "\x1b[32mout\x1b[0m\n", "\x1b[35merr\x1b[0m",
                )
                self.assertEqual((stdout.getvalue(), stderr.getvalue()), expected)

    def test_dry_run_does_not_start_process(self):
        with tempfile.TemporaryDirectory() as temporary:
            marker = Path(temporary) / "started"
            result = CommandRunner(dry_run=True).run(
                [sys.executable, "-c", f"open({str(marker)!r}, 'w').close()"],
            )

        self.assertFalse(result.executed)
        self.assertEqual(result.returncode, 0)
        self.assertFalse(marker.exists())

    def test_missing_command_has_shell_free_failure_status(self):
        result = CommandRunner().run(["command-that-does-not-exist-supla-idf-test"])

        self.assertEqual(result.returncode, 127)
        self.assertIn("command-that-does-not-exist", result.stderr)

    def test_invalid_arguments_are_rejected(self):
        with self.assertRaises(ValueError):
            CommandRunner().run([])
        with self.assertRaises(ValueError):
            CommandRunner().run(["echo", ""])

    def test_working_directory_is_validated(self):
        with self.assertRaises(FileNotFoundError):
            CommandRunner(dry_run=True).run(["true"], cwd="/path/that/does/not/exist")

    def test_fake_runner_records_without_starting_process(self):
        fake = FakeCommandRunner(CommandResult(args=("ignored",), returncode=9))

        result = fake.run(["idf.py", "build"], cwd="/tmp")

        self.assertEqual(fake.calls, [(("idf.py", "build"), "/tmp")])
        self.assertEqual(result.returncode, 9)
        self.assertFalse(result.executed)


if __name__ == "__main__":
    unittest.main()
