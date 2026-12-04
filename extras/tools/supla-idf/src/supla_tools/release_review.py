"""Validate vulnerability scan evidence and product decisions for a pinned release."""

from __future__ import annotations

import hashlib
from typing import Mapping

from .sbom import SbomError, is_cve_id, read_json_object, review_items, scan_records


CVE_REPORT = "cve-report.json"
CVE_ASSESSMENT = "cve-assessment.json"


def review_requirements(
    payload: Mapping[str, bytes], packages: set[tuple[str, str]],
) -> tuple[str, set[tuple[str, str, str]]]:
    if CVE_REPORT not in payload:
        raise SbomError("pinned release requires a completed cve-check report bound to its release evidence")
    report_bytes = payload[CVE_REPORT]
    report = read_json_object(report_bytes, CVE_REPORT)
    count, records = scan_records(report)
    if report.get("status") != ("findings" if count else "no_findings"):
        raise SbomError("CVE report status disagrees with its records")
    for field, filename in (
        ("sbom_sha256", "sbom.spdx"),
        ("release_evidence_sha256", "release-evidence.json"),
    ):
        if report.get(field) != hashlib.sha256(payload[filename]).hexdigest():
            raise SbomError(f"CVE report does not match {filename}")

    required = review_items(records, packages)
    if report.get("review_required") is not bool(required):
        raise SbomError("CVE report review_required disagrees with its records")
    return hashlib.sha256(report_bytes).hexdigest(), required


def read_assessment(data: bytes, report_hash: str) -> dict[str, object]:
    assessment = read_json_object(data, CVE_ASSESSMENT)
    if assessment.get("report_sha256") != report_hash:
        raise SbomError("CVE assessment does not match the scan report")
    reviewer, decisions = assessment.get("reviewer"), assessment.get("decisions")
    if not isinstance(reviewer, str) or not reviewer.strip() or not isinstance(decisions, list):
        raise SbomError("CVE assessment requires a reviewer and a decisions array")
    if not isinstance(assessment.get("manual_findings", []), list):
        raise SbomError("CVE assessment manual_findings must be an array")
    return assessment


def decision_key(decision: object) -> tuple[str, str, str]:
    if not isinstance(decision, dict):
        raise SbomError("CVE assessment decision must be an object")
    package, version, cve = decision.get("package"), decision.get("version"), decision.get("cve", "")
    if not isinstance(package, str) or not package.strip() or not isinstance(version, str) or not isinstance(cve, str):
        raise SbomError("CVE assessment decision requires package, version, and a CVE string when applicable")
    return package, version, cve


def validate_release_review(
    payload: Mapping[str, bytes], packages: set[tuple[str, str]],
) -> None:
    report_hash, required = review_requirements(payload, packages)
    accepted: set[tuple[str, str, str]] = set()
    if CVE_ASSESSMENT in payload:
        assessment = read_assessment(payload[CVE_ASSESSMENT], report_hash)
        decisions = assessment["decisions"]
        manual_findings = assessment.get("manual_findings", [])
        scanned = required.copy()
        for index, decision in enumerate(decisions + manual_findings):
            manual = index >= len(decisions)
            key = decision_key(decision)
            package, version, cve = key
            reason = decision.get("reason")
            if not isinstance(reason, str) or not reason.strip():
                raise SbomError("CVE assessment decision requires a reason")
            if manual:
                if not is_cve_id(cve):
                    raise SbomError("manual finding requires a valid CVE ID")
                if key in scanned:
                    raise SbomError(f"manual finding duplicates a scanned CVE: {package} {version} {cve}")
                required.add(key)
            if key not in required or key in accepted:
                raise SbomError(f"unexpected or duplicate CVE assessment decision for {package} {version} {cve}".rstrip())
            expected = "not_affected" if cve else "reviewed"
            if decision.get("status") != expected:
                raise SbomError(f"release blocked by CVE assessment of {package} {version} {cve}".rstrip())
            accepted.add(key)
    if pending := required - accepted:
        labels = [f"{package} {version} ({cve or 'scan coverage gap'})" for package, version, cve in sorted(pending)]
        remaining = f" and {len(labels) - 8} more" if len(labels) > 8 else ""
        raise SbomError(f"release blocked pending vulnerability review: {', '.join(labels[:8])}{remaining}")
