import hashlib
import io
import json
from pathlib import Path

from supla_tools.cli import main


def test_cve_assess_saves_groups_and_resumes_a_blocked_review(tmp_path):
    sbom = (Path(__file__).with_name("fixtures") / "abc.spdx").read_bytes()
    for name in ("helper", "driver"):
        sbom += (f"\nPackageName: {name}\nSPDXID: SPDXRef-{name}\n"
                 "PackageVersion: 2\nPackageDownloadLocation: NOASSERTION\n").encode()
    (tmp_path / "sbom.spdx").write_bytes(sbom)
    evidence = json.dumps({"sbom_sha256": hashlib.sha256(sbom).hexdigest()}).encode()
    (tmp_path / "release-evidence.json").write_bytes(evidence)
    report = {
        "sbom_sha256": hashlib.sha256(sbom).hexdigest(),
        "release_evidence_sha256": hashlib.sha256(evidence).hexdigest(),
        "status": "no_findings",
        "review_required": True,
        "date": "2026-01-01T00:00:00Z",
        "database": "fixture",
        "tool": {"version": "1.0.1"},
        "cves_summary": {"total_cves_count": 0},
        "records": [
            {"pkg_name": "abc", "pkg_version": "1", "vulnerable": "MAYBE", "cve_id": "CVE-2026-0001"},
            {"pkg_name": "helper", "pkg_version": "2", "vulnerable": "SKIPPED"},
            {"pkg_name": "driver", "pkg_version": "2", "vulnerable": "SKIPPED"},
        ],
    }
    report_path = tmp_path / "cve-report.json"
    report_path.write_text(json.dumps(report))
    assessment = tmp_path / "cve-assessment.json"
    args = ["cve-assess", str(tmp_path)]

    output = io.StringIO()
    status = main(args, stdin=io.StringIO("1-3\n2-3\nSame vendor advisory review\nTester\nq\n"), stdout=output)
    assert status == 1
    assert "Select one CVE" in output.getvalue()
    saved = json.loads(assessment.read_bytes())
    assert saved["reviewer"] == "Tester"
    assert saved["report_sha256"] == hashlib.sha256(report_path.read_bytes()).hexdigest()
    assert [(row["package"], row["reason"]) for row in saved["decisions"]] == [
        ("driver", "Same vendor advisory review"), ("helper", "Same vendor advisory review"),
    ]

    status = main(args, stdin=io.StringIO("1\n1\nFeature is disabled\nm\nmodule\n\nCVE-2026-0002\n"
                                         "2\nConfirmed in source review\nq\n"), stdout=io.StringIO())
    assert status == 1
    assert json.loads(assessment.read_bytes())["manual_findings"][0]["status"] == "affected"

    output = io.StringIO()
    status = main(args, stdin=io.StringIO("2\n1\nThe affected path is excluded\nq\n"), stdout=output)
    assert status == 0
    assert "review complete" in output.getvalue()

    saved_bytes = assessment.read_bytes()
    report_path.write_text(json.dumps({**report, "date": "2026-01-02T00:00:00Z"}))
    errors = io.StringIO()
    assert main(args, stdin=io.StringIO("q\n"), stderr=errors) == 2
    assert "does not match the scan report" in errors.getvalue()
    assert assessment.read_bytes() == saved_bytes
