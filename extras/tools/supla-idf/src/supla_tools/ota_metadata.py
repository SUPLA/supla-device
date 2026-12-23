"""Build-time inputs for SUPLA update metadata."""

from datetime import date
import json
from pathlib import Path
import re
import shlex
from tempfile import TemporaryDirectory
from typing import Mapping

from .command import CommandRunner
from .manifest import OtaIdentity
from .versioning import VersionError


_NORMAL_VERSION = re.compile(r"[0-9]+\.[0-9]+(?:\.[0-9]+)?")
_VERSION_CALL = re.compile(r"(?:\.|->)\s*setSwVersion\s*\(")
_VERSION_STRINGS = re.compile(r'(?:\s*"[0-9.]*")+\s*\)')
_CPP_LINE_MARKER = re.compile(
    r'^#[ \t]+[0-9]+[ \t]+"(?:[^"\\\n]|\\.)*"(?:[ \t]+[0-9]+)*[ \t]*$',
    re.MULTILINE,
)
_CPP_LITERAL = (
    r'R"(?P<delimiter>[^\s()\\]{0,16})\(.*?\)(?P=delimiter)"'
    r'|"(?:[^"\\\n]|\\.)*"'
    r"|(?<![\w'])(?:u8|[uUL])?'(?:[^'\\\n]|\\.)+'"
)
_IDENTITY_CALL = re.compile(
    _CPP_LITERAL + r"|\bSuplaDevice\s*\.\s*(?P<method>"
    r"setManufacturerId|setProductId|setName)\s*\(",
    re.DOTALL,
)
_ARGUMENT_TOKEN = re.compile(_CPP_LITERAL + r"|(?P<paren>[()])", re.DOTALL)
_COMPILER_PROOF = re.compile(
    r"warning:[^\n]*SUPLA OTA checked ([0-9]+);[^\n]*\[-Wdeprecated-declarations\]"
)
_IDENTITY_NUMBER = re.compile(r"\s*(0[xX][0-9a-fA-F]+|0|[1-9][0-9]*)[uUlL]*\s*\)")
_NAME_STRING = r'"(?:[^"\\\n]|\\["\\])*"'
_NAME_STRINGS = re.compile(rf"(?:\s*{_NAME_STRING})+\s*\)")


def is_normal_ota_version(version: str) -> bool:
    return _NORMAL_VERSION.fullmatch(version) is not None


def _without_compile_outputs(command: list[str]) -> list[str]:
    args = iter(command)
    result = []
    for arg in args:
        if arg in {"-o", "-MF", "-MT", "-MQ"}:
            next(args)
        elif arg not in {"-c", "-MD", "-MMD", "-MP"}:
            result.append(arg)
    return result


def _argument_end(text: str, start: int) -> int:
    depth = 1
    for token in _ARGUMENT_TOKEN.finditer(text, start):
        if token["paren"] == "(":
            depth += 1
        elif token["paren"] == ")":
            depth -= 1
            if depth == 0:
                return token.start()
    raise VersionError("cannot find the end of the OTA identity argument")


def _verify_cpp_identity(
    text: str, checks: list[tuple[int, int, str, int | str]],
    command: list[str], directory: Path, source: Path, project: Path,
    build_dir: Path, environment: Mapping[str, str],
) -> None:
    # Instantiate a check at each original call, including calls inside local scopes.
    parts = []
    if any(isinstance(expected, str) for _, _, _, expected in checks):
        parts.append(
            "constexpr bool SuplaOtaNameMatches(const char *actual, const char *expected) {\n"
            "  return actual && *actual == *expected &&\n"
            "      (!*expected || SuplaOtaNameMatches(actual + 1, expected + 1));\n"
            "}\n"
        )
    cursor = 0
    rewritten = []
    for number, (start, end, _, expected) in enumerate(checks):
        helper = f"SuplaOtaIdentityCheck{number}"
        if isinstance(expected, str):
            if "\0" in expected:
                raise VersionError("manifest OTA product name contains a NUL character")
            literal = '"' + "".join(f"\\{byte:03o}" for byte in expected.encode("utf-8")) + '"'
            parameter = "bool Matches"
            assertion = "Matches"
            value = f"const char *value = {literal}"
            prefix = f"::{helper}<::SuplaOtaNameMatches(("
            suffix = f"), {literal})>::value"
        else:
            # The numeric setters accept int16_t (short on ESP-IDF targets).
            parameter = "short Actual"
            assertion = f"Actual == {expected}"
            value = "short value = Actual"
            prefix = f"::{helper}<static_cast<short>(("
            suffix = "))>::value"
        # A dependent expression in an unused template may never be checked.
        # Require a compiler diagnostic proving that each probe was resolved.
        parts.append(
            f"template <{parameter}> struct {helper} {{\n"
            f'  static_assert({assertion}, "OTA identity differs from manifest");\n'
            f'  __attribute__((deprecated("SUPLA OTA checked {number};")))\n'
            f"  static constexpr {value};\n"
            "};\n"
        )
        rewritten.extend((text[cursor:start], prefix, text[start:end], suffix))
        cursor = end
    rewritten.append(text[cursor:])
    command = [arg for arg in command if arg != "-w"]
    inputs = [
        i for i, arg in enumerate(command)
        if not arg.startswith("-") and (directory / arg).resolve() == source
    ]
    label = source.relative_to(project)
    if len(inputs) != 1:
        raise VersionError(f"{label}: cannot identify the compiler input for OTA identity")
    index = inputs[0]
    with TemporaryDirectory(prefix="ota-check-", dir=build_dir) as work_dir:
        probe = Path(work_dir) / "identity.ii"
        probe.write_text("".join(parts + rewritten), encoding="utf-8")
        verify_command = [
            *command[:index], "-x", "c++-cpp-output", str(probe),
            *command[index + 1:], "-fsyntax-only",
            "-Wdeprecated-declarations", "-Wno-error=deprecated-declarations",
            "-fdiagnostics-show-option", "-fdiagnostics-color=never",
        ]
        result = CommandRunner().run(
            verify_command, cwd=directory, env={**environment, "LC_ALL": "C"},
        )
    confirmed = {int(number) for number in _COMPILER_PROOF.findall(result.stderr)}
    if result.returncode or confirmed != set(range(len(checks))):
        fields = ", ".join(sorted({method for _, _, method, _ in checks}))
        raise VersionError(
            f"{label}: cannot confirm OTA identity from {fields}; "
            f"expected constant arguments matching the manifest\n{result.stderr.strip()[:4000]}"
        )


def verify_board_build(image: Path, expected: str) -> None:
    """Check the build ID that the device reads from the OTA image."""
    # The first segment starts after the image and segment headers (24 + 8).
    # esp_app_desc_t.version occupies bytes 16..47 of that segment.
    with image.open("rb") as stream:
        header = stream.read(80)
    if len(header) != 80 or header[0] != 0xE9 or header[32:36] != b"\x32\x54\xcd\xab":
        raise VersionError(f"invalid ESP-IDF app descriptor in {image}")
    actual = header[48:80].split(b"\0", 1)[0]
    if actual != expected.encode("utf-8"):
        raise VersionError(f"board version mismatch in {image}: expected {expected!r}, found {actual!r}")


def verify_ota_version(
    build_dir: Path, project: Path, version: str, environment: Mapping[str, str],
    *, identity: OtaIdentity | None = None,
) -> None:
    """Confirm OTA registration values in this build's active configuration."""
    identity_values: dict[str, set[int | str]] = {
        "setManufacturerId": set(), "setProductId": set(), "setName": set(),
    }
    try:
        commands = json.loads((build_dir / "compile_commands.json").read_text(encoding="utf-8"))
        if not isinstance(commands, list):
            raise ValueError("expected an array")
        versions = set()
        for item in commands:
            directory = Path(item["directory"])
            source = (directory / item["file"]).resolve()
            if not source.is_relative_to(project) or source.is_relative_to(build_dir):
                continue
            if source.suffix not in {".c", ".cc", ".cpp", ".cxx", ".C"}:
                continue
            command = _without_compile_outputs(
                item.get("arguments") or shlex.split(item["command"])
            )
            result = CommandRunner().run([*command, "-E"], cwd=directory, env=environment)
            if result.returncode:
                raise VersionError(f"unable to preprocess {source.relative_to(project)} for OTA version validation")
            # Keep GCC's system header flags for the compiler probe. Treat the
            # markers as whitespace while scanning, without shifting offsets.
            scan = _CPP_LINE_MARKER.sub(lambda marker: " " * len(marker[0]), result.stdout)
            for match in _VERSION_CALL.finditer(scan):
                strings = _VERSION_STRINGS.match(scan, match.end())
                if strings is None:
                    raise VersionError(
                        f"{source.relative_to(project)} does not set a normal, literal OTA version"
                    )
                versions.add("".join(re.findall(r'"([^"]*)"', strings.group())))
            if identity is not None:
                checks = []
                for match in _IDENTITY_CALL.finditer(scan):
                    method = match["method"]
                    if method is None:
                        continue
                    pattern = _NAME_STRINGS if method == "setName" else _IDENTITY_NUMBER
                    argument = pattern.match(scan, match.end())
                    if argument is None:
                        if source.suffix == ".c":
                            raise VersionError(
                                f"{source.relative_to(project)}: cannot confirm OTA identity from {method}; "
                                "expected a literal argument"
                            )
                        expected = {
                            "setProductId": identity.product_id,
                            "setManufacturerId": identity.manufacturer_id,
                            "setName": identity.product_name,
                        }[method]
                        end = _argument_end(scan, match.end())
                        if checks and match.start() < checks[-1][1]:
                            raise VersionError("nested OTA identity calls cannot be validated")
                        checks.append((match.end(), end, method, expected))
                        continue
                    if method == "setName":
                        value = "".join(json.loads(part) for part in re.findall(_NAME_STRING, argument[0]))
                    else:
                        value = int(argument[1], 0)
                    identity_values[method].add(value)
                if checks:
                    _verify_cpp_identity(
                        result.stdout, checks, command, directory,
                        source, project, build_dir, environment,
                    )
                    for _, _, method, expected in checks:
                        identity_values[method].add(expected)
    except VersionError:
        raise
    except (OSError, ValueError, TypeError, KeyError, StopIteration) as error:
        raise VersionError("cannot read ESP-IDF compile commands for OTA version validation") from error
    if versions != {version}:
        found = ", ".join(sorted(versions)) if versions else "no explicit version"
        raise VersionError(f"expected firmware OTA version {version}, found {found}")
    if identity is not None:
        for field, method in (
            ("manufacturer_id", "setManufacturerId"),
            ("product_id", "setProductId"),
            ("product_name", "setName"),
        ):
            expected = getattr(identity, field)
            values = identity_values[method]
            if values != {expected}:
                found = ", ".join(repr(value) for value in sorted(values)) or "no explicit value"
                raise VersionError(f"OTA identity mismatch for {field}: manifest has {expected!r}, {method} found {found}")


def release_description(board: Path, version: str, build_version: str) -> tuple[str | None, str | None]:
    changelog = board / "CHANGELOG.md"
    heading = f"{version} {build_version}"
    if not changelog.resolve().is_relative_to(board.resolve()):
        raise VersionError(f"changelog escapes the board directory: {changelog}")
    try:
        contents = changelog.read_text(encoding="utf-8")
    except FileNotFoundError:
        contents = ""
    except (OSError, UnicodeDecodeError) as error:
        raise VersionError(f"cannot read {changelog}: {error}") from error
    entries = []
    for section in re.split(r"(?m)^##[ \t]+", contents)[1:]:
        title, _, body = section.partition("\n")
        title = title.strip()
        if title == heading or title.startswith(f"{heading} ("):
            entries.append((title, body.strip()))
    if len(entries) > 1:
        raise VersionError(f"{changelog} contains multiple entries for '## {heading}'")
    if entries:
        title, body = entries[0]
        if title != heading:
            match = re.fullmatch(r"\(([0-9]{4}-[0-9]{2}-[0-9]{2})\)", title[len(heading):].strip())
            try:
                if match is None:
                    raise ValueError()
                date.fromisoformat(match[1])
            except ValueError:
                return None, f"invalid changelog date in '## {title}' in {changelog}; expected a valid YYYY-MM-DD date"
        if body:
            return body, None
    return None, f"missing changelog entry '## {heading}' in {changelog}"
