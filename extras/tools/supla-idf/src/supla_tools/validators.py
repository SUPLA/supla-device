"""Read-only validation for partition tables and device certificates."""

from __future__ import annotations

import csv
from dataclasses import dataclass
from datetime import date, datetime, timezone
import hashlib
import re
from pathlib import Path
import ssl
import struct


class ValidationError(ValueError):
    """Raised when a validation input cannot be inspected."""


class ValidationInputError(ValidationError):
    """Raised when a validator input is missing or unreadable."""


@dataclass(frozen=True)
class PartitionEntry:
    """One parsed ESP-IDF partition-table row."""

    name: str
    partition_type: str
    subtype: str
    offset: int
    size: int
    flags: tuple[str, ...]
    line: int

    def to_dict(self) -> dict[str, object]:
        return {
            "name": self.name,
            "type": self.partition_type,
            "subtype": self.subtype,
            "offset": self.offset,
            "size": self.size,
            "end": self.offset + self.size,
            "flags": list(self.flags),
            "line": self.line,
        }


@dataclass(frozen=True)
class ValidationReport:
    """A machine-readable validation result."""

    kind: str
    target: Path
    ok: bool
    errors: tuple[str, ...] = ()
    warnings: tuple[str, ...] = ()
    details: tuple[dict[str, object], ...] = ()

    def to_dict(self) -> dict[str, object]:
        return {
            "kind": self.kind,
            "target": str(self.target),
            "ok": self.ok,
            "errors": list(self.errors),
            "warnings": list(self.warnings),
            "details": list(self.details),
        }


_SIZE_RE = re.compile(r"^(0[xX][0-9a-fA-F]+|[0-9]+)([kKmMgG]?)$")
_PRODUCT_DEFINE_RE = re.compile(
    r"^\s*#define\s+PRODUCT_NAME\s+\"([^\"]+)\"", re.MULTILINE
)
_PRODUCT_CONST_RE = re.compile(
    r"\bPRODUCT_NAME\s*(?:\[[^\]]*\])?\s*=\s*\"([^\"]+)\"", re.MULTILINE
)


def _parse_size(value: str, *, field: str, line: int) -> int:
    match = _SIZE_RE.fullmatch(value)
    if match is None:
        raise ValidationError(f"line {line}: invalid {field}: {value!r}")
    number, suffix = match.groups()
    base = int(number, 0 if number.lower().startswith("0x") else 10)
    multiplier = {"": 1, "k": 1024, "m": 1024**2, "g": 1024**3}[suffix.lower()]
    result = base * multiplier
    if result <= 0:
        raise ValidationError(f"line {line}: {field} must be positive")
    return result


def _align_up(value: int, alignment: int) -> int:
    return (value + alignment - 1) // alignment * alignment


def parse_partition_table(path: Path | str) -> tuple[PartitionEntry, ...]:
    """Parse an ESP-IDF CSV partition table and resolve blank offsets."""

    table = Path(path).expanduser().resolve()
    if not table.is_file():
        raise ValidationInputError(f"partition table does not exist: {table}")
    try:
        lines = table.read_text(encoding="utf-8").splitlines()
    except OSError as error:
        raise ValidationInputError(
            f"cannot read partition table: {table}: {error}"
        ) from error

    entries: list[PartitionEntry] = []
    names: set[str] = set()
    cursor = 0
    for line_number, raw_line in enumerate(lines, 1):
        if not raw_line.strip() or raw_line.lstrip().startswith("#"):
            continue
        try:
            fields = next(csv.reader([raw_line], skipinitialspace=True))
        except csv.Error as error:
            raise ValidationError(f"line {line_number}: invalid CSV: {error}") from error
        fields = [field.strip() for field in fields]
        while len(fields) > 5 and fields[-1] == "":
            fields.pop()
        if len(fields) not in (5, 6):
            raise ValidationError(
                f"line {line_number}: expected 5 or 6 fields, got {len(fields)}"
            )
        name, partition_type, subtype, offset_text, size_text = fields[:5]
        flags = tuple(
            flag
            for flag in (re.split(r"[,\s]+", fields[5]) if len(fields) == 6 else ())
            if flag
        )
        if not name or not partition_type or not subtype:
            raise ValidationError(f"line {line_number}: name, type, and subtype are required")
        if name in names:
            raise ValidationError(f"line {line_number}: duplicate partition name: {name}")
        names.add(name)
        size = _parse_size(size_text, field="size", line=line_number)
        if offset_text:
            offset = _parse_size(offset_text, field="offset", line=line_number)
        else:
            alignment = 0x10000 if partition_type.lower() == "app" else 0x1000
            offset = _align_up(cursor, alignment)
        alignment = 0x10000 if partition_type.lower() == "app" else 0x1000
        if offset % alignment:
            raise ValidationError(
                f"line {line_number}: {name} offset 0x{offset:x} is not aligned to 0x{alignment:x}"
            )
        entry = PartitionEntry(
            name=name,
            partition_type=partition_type,
            subtype=subtype,
            offset=offset,
            size=size,
            flags=flags,
            line=line_number,
        )
        entries.append(entry)
        cursor = max(cursor, offset + size)
    if not entries:
        raise ValidationError(f"partition table is empty: {table}")
    return tuple(entries)


_BINARY_PARTITION = struct.Struct("<2sBBII16sI")
_PARTITION_END = b"\xff" * _BINARY_PARTITION.size
_PARTITION_MD5 = b"\xeb\xeb" + b"\xff" * 14


def parse_binary_partition_table(data: bytes) -> tuple[PartitionEntry, ...]:
    """Decode an ESP-IDF partition image, checking its terminator and optional digest."""
    entries: list[PartitionEntry] = []
    names: set[str] = set()
    width = _BINARY_PARTITION.size
    for index in range(0, len(data), width):
        entry = data[index : index + width]
        if entry == _PARTITION_END:
            break
        if entry.startswith(_PARTITION_MD5):
            if (entry[16:] != hashlib.md5(data[:index], usedforsecurity=False).digest()
                    or data[index + width : index + 2 * width] != _PARTITION_END):
                raise ValidationError("invalid binary partition table checksum or terminator")
            break
        if len(entry) != width or not entry.startswith(b"\xaa\x50"):
            raise ValidationError("invalid binary partition table entry")
        _, kind, subtype, offset, size, label, bits = _BINARY_PARTITION.unpack(entry)
        try:
            name = label.split(b"\x00", 1)[0].decode("utf-8")
        except UnicodeDecodeError as error:
            raise ValidationError("invalid binary partition name") from error
        if not name or name in names or not size:
            raise ValidationError(f"empty or duplicate binary partition: {name}")
        names.add(name)
        kind_name = {0: "app", 1: "data", 2: "bootloader", 3: "partition_table"}.get(kind, hex(kind))
        subtype_name = hex(subtype)
        if kind == 0:
            if subtype == 0:
                subtype_name = "factory"
            elif 0x10 <= subtype <= 0x1F:
                subtype_name = f"ota_{subtype - 0x10}"
        elif kind == 1:
            subtype_name = {0: "ota", 1: "phy", 2: "nvs", 4: "nvs_keys"}.get(subtype, subtype_name)
        flags = tuple(flag for bit, flag in enumerate(("encrypted", "readonly")) if bits & (1 << bit))
        entries.append(PartitionEntry(name, kind_name, subtype_name, offset, size, flags, index // width + 1))
    else:
        raise ValidationError("binary partition table lacks a terminator")
    if not entries:
        raise ValidationError("binary partition table is empty")
    return tuple(entries)


def validate_partitions(
    path: Path | str,
    *,
    flash_size: int | None = None,
) -> ValidationReport:
    """Validate alignment, duplicate names, overlap, and optional flash bounds."""

    table = Path(path).expanduser().resolve()
    try:
        entries = parse_partition_table(table)
    except ValidationInputError:
        raise
    except ValidationError as error:
        return ValidationReport("partitions", table, False, errors=(str(error),))
    return validate_partition_entries(table, entries, flash_size=flash_size)


def validate_partition_entries(
    table: Path, entries: tuple[PartitionEntry, ...], *, flash_size: int | None = None,
) -> ValidationReport:
    errors: list[str] = []
    ordered = sorted(entries, key=lambda entry: entry.offset)
    for previous, current in zip(ordered, ordered[1:]):
        if current.offset < previous.offset + previous.size:
            errors.append(
                f"partitions overlap: {previous.name} (line {previous.line}) and "
                f"{current.name} (line {current.line})"
            )
    if flash_size is not None:
        if flash_size <= 0:
            errors.append("flash size must be positive")
        else:
            for entry in entries:
                if entry.offset + entry.size > flash_size:
                    errors.append(
                        f"partition exceeds flash size: {entry.name} ends at "
                        f"0x{entry.offset + entry.size:x}, limit is 0x{flash_size:x}"
                    )
    return ValidationReport(
        "partitions",
        table,
        not errors,
        errors=tuple(errors),
        details=tuple(entry.to_dict() for entry in entries),
    )


def _discover_boards(project: Path, board_dir: Path | None) -> tuple[Path, ...]:
    root = project.resolve()
    markers = (
        project.rglob("main/rsa_public_key.h")
        if board_dir is None
        else board_dir.glob("main/rsa_public_key.h")
    )
    boards: set[Path] = set()
    for marker in markers:
        board = marker.parent.parent.resolve()
        try:
            board.relative_to(root)
            marker.resolve().relative_to(root)
        except ValueError:
            continue
        if board.name != "board_template":
            boards.add(board)
    return tuple(sorted(boards))


def _board_file(board: Path, relative: str) -> Path:
    root = board.resolve()
    path = (board / relative).resolve()
    try:
        path.relative_to(root)
    except ValueError as error:
        raise ValidationError(
            f"{board.name}: certificate path escapes board directory: {relative}"
        ) from error
    return path


def _read_product_names(main_dir: Path) -> tuple[str, ...]:
    values: set[str] = set()
    for source in sorted(main_dir.glob("*.cpp")):
        try:
            text = source.read_text(encoding="utf-8")
        except OSError:
            continue
        values.update(match.group(1) for match in _PRODUCT_DEFINE_RE.finditer(text))
        values.update(match.group(1) for match in _PRODUCT_CONST_RE.finditer(text))
    return tuple(sorted(values))


def _certificate_info(path: Path) -> tuple[str | None, date | None]:
    try:
        decoded = ssl._ssl._test_decode_cert(str(path))
    except (OSError, ValueError, ssl.SSLError) as error:
        raise ValidationError(f"cannot parse certificate {path}: {error}") from error
    common_name: str | None = None
    for rdn in decoded.get("subject", ()):
        for key, value in rdn:
            if key == "commonName":
                common_name = value
                break
        if common_name is not None:
            break
    not_after = decoded.get("notAfter")
    if not_after is None:
        raise ValidationError(f"certificate has no expiration date: {path}")
    try:
        expires = datetime.fromtimestamp(
            ssl.cert_time_to_seconds(not_after), tz=timezone.utc
        ).date()
    except (TypeError, ValueError, OverflowError) as error:
        raise ValidationError(f"invalid certificate expiration in {path}: {error}") from error
    return common_name, expires


def validate_certificates(
    project_dir: Path | str,
    *,
    min_expiry: date = date(2034, 1, 1),
    board_dir: Path | None = None,
) -> ValidationReport:
    """Validate board certificate presence, expiry, CN, and encrypted-key shape.

    If supplied, board_dir points to the selected board within the project.
    The encrypted private key is only inspected for existence and byte length;
    this function never decrypts or reads its contents.
    """

    project = Path(project_dir).expanduser().resolve()
    if not project.is_dir():
        return ValidationReport(
            "certificates", project, False, errors=(f"project directory does not exist: {project}",)
        )
    errors: list[str] = []
    warnings: list[str] = []
    details: list[dict[str, object]] = []
    boards = _discover_boards(project, board_dir)
    if not boards:
        warnings.append("no board certificate markers were found")
    now = datetime.now(timezone.utc).date()
    for board in boards:
        relative_board = board.relative_to(project)
        detail: dict[str, object] = {"board": str(relative_board)}
        board_errors_before = len(errors)
        try:
            scaffold = _board_file(board, "main/certs/scaffold_only.txt")
            cert_dir = _board_file(board, "main/certs")
            server_cert = _board_file(board, "main/certs/servercert.pem")
            encrypted_key = _board_file(board, "main/certs/prvtkey.pem.enc")
        except ValidationError as error:
            errors.append(str(error))
            detail["status"] = "failed"
            details.append(detail)
            continue
        if scaffold.is_file():
            detail["status"] = "skipped-scaffold"
            details.append(detail)
            continue
        if not cert_dir.is_dir():
            errors.append(f"{relative_board}: missing main/certs directory")
            detail["status"] = "failed"
            details.append(detail)
            continue
        if not server_cert.is_file():
            errors.append(f"{relative_board}: missing main/certs/servercert.pem")
        if not encrypted_key.is_file():
            errors.append(f"{relative_board}: missing main/certs/prvtkey.pem.enc")
        elif encrypted_key.stat().st_size == 0 or encrypted_key.stat().st_size % 16:
            errors.append(
                f"{relative_board}: encrypted private key size is not a positive multiple of 16"
            )
        product_names = _read_product_names(board / "main")
        if len(product_names) != 1:
            errors.append(
                f"{relative_board}: expected exactly one PRODUCT_NAME, found "
                f"{list(product_names)!r}"
            )
        else:
            detail["product_name"] = product_names[0]
        if server_cert.is_file():
            try:
                common_name, expires = _certificate_info(server_cert)
            except ValidationError as error:
                errors.append(str(error))
            else:
                detail["common_name"] = common_name
                detail["expires"] = expires.isoformat()
                if common_name is None:
                    errors.append(f"{relative_board}: certificate has no commonName")
                if expires < min_expiry:
                    errors.append(
                        f"{relative_board}: certificate expires {expires}, before {min_expiry}"
                    )
                if expires < now:
                    errors.append(f"{relative_board}: certificate is expired ({expires})")
                if len(product_names) == 1:
                    expected_cn = product_names[0].replace("/", " ")
                    if common_name != expected_cn:
                        errors.append(
                            f"{relative_board}: certificate CN {common_name!r} does not match "
                            f"PRODUCT_NAME {product_names[0]!r}"
                        )
                    elif expected_cn != product_names[0]:
                        warnings.append(
                            f"{relative_board}: PRODUCT_NAME slash was normalized "
                            "for certificate CN"
                        )
        detail.setdefault(
            "status", "failed" if len(errors) > board_errors_before else "ok"
        )
        details.append(detail)
    return ValidationReport(
        "certificates",
        project,
        not errors,
        errors=tuple(errors),
        warnings=tuple(warnings),
        details=tuple(details),
    )


def parse_date(value: str, *, field: str = "date") -> date:
    """Parse an ISO-8601 calendar date for validator options."""

    try:
        return date.fromisoformat(value)
    except ValueError as error:
        raise ValidationError(f"invalid {field}: {value!r}; expected YYYY-MM-DD") from error


def parse_integer(value: str, *, field: str = "value") -> int:
    """Parse decimal, hexadecimal, or binary-size integer input."""

    match = _SIZE_RE.fullmatch(value)
    if match is not None:
        number, suffix = match.groups()
        base = int(number, 0 if number.lower().startswith("0x") else 10)
        multiplier = {"": 1, "k": 1024, "m": 1024**2, "g": 1024**3}[suffix.lower()]
        return base * multiplier
    try:
        return int(value, 0)
    except ValueError as error:
        raise ValidationError(f"invalid {field}: {value!r}") from error
