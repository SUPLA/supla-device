"""Interactive review of the CVE report in a pinned build directory."""

from __future__ import annotations

import json
from pathlib import Path
import re
import tempfile
from typing import TextIO

from .release_review import (
    CVE_ASSESSMENT,
    CVE_REPORT,
    decision_key,
    read_assessment,
    review_requirements,
    validate_release_review,
)
from .sbom import SbomError, is_cve_id, read_json_object, validate_spdx


def _ask(stdin: TextIO, stdout: TextIO, prompt: str) -> str:
    stdout.write(prompt)
    stdout.flush()
    answer = stdin.readline()
    if not answer:
        raise EOFError
    return answer.strip()


def _selection(answer: str, count: int) -> list[int]:
    selected: set[int] = set()
    for token in re.split(r"[\s,]+", answer):
        if not re.fullmatch(r"[0-9]{1,9}(?:-[0-9]{1,9})?", token):
            return []
        start, _, end = token.partition("-")
        first, last = int(start), int(end or start)
        if not 1 <= first <= last <= count:
            return []
        selected.update(range(first - 1, last))
    return sorted(selected)


def _save_assessment(path: Path, data: bytes, previous: bytes | None) -> None:
    if path.is_symlink() or (path.read_bytes() if path.exists() else None) != previous:
        raise SbomError("CVE assessment changed during review. Restart the review to reload it.")
    stream = tempfile.NamedTemporaryFile(dir=path.parent, delete=False)
    temporary = Path(stream.name)
    try:
        with stream:
            stream.write(data)
        temporary.replace(path)
    finally:
        temporary.unlink(missing_ok=True)


def assess_cves(build_dir: Path, *, stdin: TextIO, stdout: TextIO) -> int:
    """Record decisions as they are entered and return 1 while review blocks handoff."""
    root = build_dir.expanduser().resolve()
    payload = {name: (root / name).read_bytes() for name in ("sbom.spdx", "release-evidence.json", CVE_REPORT)}
    packages = validate_spdx(payload["sbom.spdx"], unique_packages=True)
    report_hash, scanned = review_requirements(payload, packages)
    records = read_json_object(payload[CVE_REPORT], CVE_REPORT)["records"]
    path = root / CVE_ASSESSMENT
    if path.is_symlink():
        raise SbomError("CVE assessment must be a regular file in the build output directory")
    previous = path.read_bytes() if path.exists() else None
    assessment = read_assessment(previous, report_hash) if previous is not None else {
        "report_sha256": report_hash, "decisions": [], "manual_findings": [],
    }
    saved_decisions = assessment["decisions"]
    saved_manual = assessment.get("manual_findings", [])
    decisions = {decision_key(item): item for item in saved_decisions}
    manual = {decision_key(item): item for item in saved_manual}
    if len(decisions) != len(saved_decisions) or len(manual) != len(saved_manual):
        raise SbomError("CVE assessment contains duplicate decisions")

    try:
        show_items = True
        while True:
            items = sorted(scanned | manual.keys(), key=lambda key: (not key[2], key))
            if show_items:
                stdout.write("Vulnerability review\n")
                for number, key in enumerate(items, 1):
                    package, version, cve = key
                    entry = manual.get(key) or decisions.get(key, {})
                    status = entry.get("status", "pending")
                    label = f"{cve} (manual)" if key in manual else cve or "coverage gap"
                    stdout.write(f"{number:3}. {package} {version or '(no version)'} | {label} | {status}\n")
                show_items = False
            if not items:
                stdout.write("No scanner findings or coverage gaps require review.\n")
            answer = _ask(stdin, stdout, "Select number(s), l to list, m for a manual CVE, or q to finish: ")
            if answer == "q":
                break
            if answer == "l":
                show_items = True
                continue
            if answer == "m":
                package = _ask(stdin, stdout, "Package or firmware module: ")
                version = _ask(stdin, stdout, "Version (blank if unavailable): ")
                cve = _ask(stdin, stdout, "CVE ID: ").upper()
                key = (package, version, cve)
                if not package or not is_cve_id(cve) or key in scanned or key in manual:
                    stdout.write("Enter a package and valid CVE ID that is not already listed.\n")
                    continue
                selected = [key]
            else:
                selected = [items[index] for index in _selection(answer, len(items))]
                if not selected or (len(selected) > 1 and any(key[2] for key in selected)):
                    stdout.write("Select one CVE or select only coverage gaps to review as a group.\n")
                    continue

            for package, version, cve in selected:
                stdout.write(f"  {package} {version or '(no version)'} | {cve or 'coverage gap'}\n")
            if selected[0][2]:
                details = {
                    tuple(str(record.get(field) or "") for field in
                          ("vulnerable", "cvss_base_severity", "cve_link", "exclude_reason"))
                    for record in records
                    if (record["pkg_name"], record["pkg_version"], record.get("cve_id")) == selected[0]
                }
                for detail in sorted(details):
                    stdout.write("  " + " | ".join(part for part in detail if part) + "\n")
                choice = _ask(stdin, stdout, "1 = not affected, 2 = affected, 3 = pending, Enter = cancel: ")
                status = {"1": "not_affected", "2": "affected", "3": "pending"}.get(choice)
                if status is None:
                    continue
            else:
                status = "reviewed"
            reason = _ask(stdin, stdout, "Reason covering the selected item(s) (Enter = cancel): ")
            if not reason:
                continue
            reviewer = assessment.get("reviewer") or _ask(stdin, stdout, "Reviewer name: ")
            if not reviewer:
                stdout.write("Reviewer name is required. Nothing was saved.\n")
                continue
            for key in selected:
                package, version, cve = key
                target = decisions if key in scanned else manual
                target[key] = {"package": package, "version": version, "cve": cve,
                               "status": status, "reason": reason}
            assessment.update(reviewer=reviewer, decisions=list(decisions.values()), manual_findings=list(manual.values()))
            data = (json.dumps(assessment, indent=2, sort_keys=True) + "\n").encode("utf-8")
            _save_assessment(path, data, previous)
            previous = data
            stdout.write(f"Saved {path}\n")
    except (EOFError, KeyboardInterrupt):
        stdout.write("\nReview ended. Recorded decisions remain saved.\n")

    if previous is not None:
        payload[CVE_ASSESSMENT] = previous
    try:
        validate_release_review(payload, packages)
    except SbomError as error:
        stdout.write(f"{error}\n")
        return 1
    stdout.write("Vulnerability review complete. The build can proceed to packaging.\n")
    return 0
