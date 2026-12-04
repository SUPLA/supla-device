import hashlib
import io
import json
from pathlib import Path
import tempfile

import pytest

from supla_tools.cli import main
from supla_tools.sbom import SbomError, portable_spdx, validate_spdx


SPDX_FIXTURE = Path(__file__).with_name("fixtures") / "abc.spdx"


def test_cve_check_distinguishes_findings_from_scanner_failure(monkeypatch):
    monkeypatch.setenv("SBOM_CHECK_LOCAL_DB", "1")
    monkeypatch.setenv("SBOM_DEBUG", "1")
    monkeypatch.setenv("NVDAPIKEY", "fixture-secret")
    with tempfile.TemporaryDirectory() as temporary:
        root = Path(temporary)
        sbom = root / "sbom.spdx"
        data = SPDX_FIXTURE.read_bytes()
        sbom.write_bytes(data)
        evidence = root / "release-evidence.json"
        evidence.write_text(json.dumps({"sbom_sha256": hashlib.sha256(data).hexdigest()}))
        scanner = root / "esp-idf-sbom"
        scanner.touch()
        scanner.chmod(0o755)
        invalid = {
            "empty": "incomplete esp-idf-sbom report",
            "missing_version": "missing pkg_version",
            "missing_cve": "without a valid CVE ID",
            "wrong_package": "coverage does not match",
        }
        for count in (0, 1, "MAYBE", "EXCLUDED", "NO", None, *invalid):
            confirmed = count in (1, "missing_cve")
            report = {
                "date": "2026-01-01T00:00:00Z",
                "database": "fixture",
                "tool": {"version": "1.0.1", "cmdl": "/private/path"},
                "cves_summary": {"total_cves_count": int(confirmed)},
                "records": [{"pkg_name": "abc", "pkg_version": "1", "vulnerable": "SKIPPED"}],
            }
            if count == "empty":
                report["records"].clear()
            elif count == "missing_version":
                del report["records"][0]["pkg_version"]
            elif count == "wrong_package":
                report["records"][0]["pkg_name"] = "other"
            elif count in ("MAYBE", "EXCLUDED", "NO"):
                report["records"][0]["vulnerable"] = count
                if count != "NO":
                    report["records"][0]["cve_id"] = "CVE-2026-0001"
            elif confirmed:
                finding = {"pkg_name": "abc", "pkg_version": "1", "vulnerable": "YES"}
                if count == 1:
                    finding["cve_id"] = "CVE-2026-0001"
                report["records"].append(finding)
            response = (
                "sys.exit('database unavailable: ' + os.environ['NVDAPIKEY'])\n"
                if count is None
                else f"print({json.dumps(report)!r})\nsys.exit({int(confirmed)})\n"
            )
            scanner.write_text(
                "#!/usr/bin/env python3\n"
                "import os\n"
                "import sys\n"
                "assert 'SBOM_CHECK_LOCAL_DB' not in os.environ and 'SBOM_DEBUG' not in os.environ\n"
                "assert os.environ['NVDAPIKEY'] == 'fixture-secret'\n"
                "assert sys.argv[1:] == ['--no-progress', 'check', '--format', 'json', "
                "'--check-all-packages', '--local-db', '--no-sync-db', '-']\n"
                f"assert sys.stdin.buffer.read() == {data!r}\n"
                + response
            )
            output, errors = io.StringIO(), io.StringIO()
            status = main(
                ["cve-check", str(sbom), "--sbom-tool", str(scanner), "--local-db",
                 "--release-evidence", str(evidence)],
                stdout=output, stderr=errors,
            )
            if count is None:
                assert status == 2
                assert "database unavailable" in errors.getvalue()
                assert "fixture-secret" not in errors.getvalue()
                assert not output.getvalue()
            elif count in invalid:
                assert status == 2
                assert invalid[count] in errors.getvalue()
                assert not output.getvalue()
            else:
                assert status == int(confirmed)
                report = json.loads(output.getvalue())
                assert report["sbom_sha256"] == hashlib.sha256(data).hexdigest()
                assert report["release_evidence_sha256"] == hashlib.sha256(evidence.read_bytes()).hexdigest()
                assert report["status"] == ("findings" if confirmed else "no_findings")
                assert report["review_required"] is (count != "NO")
                assert report["skipped_packages"] == (["abc"] if count in (0, 1) else [])
                assert "cmdl" not in report["tool"]

        sbom.write_bytes(data.split(b"PackageName:")[0])
        errors = io.StringIO()
        assert main(["cve-check", str(sbom), "--sbom-tool", str(scanner)], stderr=errors) == 2
        assert "no named packages" in errors.getvalue()


def test_spdx_rejects_incomplete_and_duplicate_package_identity():
    data = SPDX_FIXTURE.read_bytes()
    package_id = b"SPDXID: SPDXRef-Package-abc\n"
    with pytest.raises(SbomError, match="incomplete document header"):
        validate_spdx(b"SPDXVersion: SPDX-2.2\nPackageName: abc\n")
    with pytest.raises(SbomError, match="valid SPDXID"):
        validate_spdx(data.replace(package_id, b""))
    extra = b"PackageName: dependency\n" + package_id + b"PackageDownloadLocation: NOASSERTION\n"
    with pytest.raises(SbomError, match="duplicate package SPDXID"):
        validate_spdx(data + extra)
    validate_spdx(data + b"PackageComment: <text>\n" + extra + b"</text>\n"
                  + extra.replace(package_id, b"SPDXID: SPDXRef-Dependency\n"))
    ambiguous = extra.replace(b"PackageName: dependency\n", b"PackageName: abc\nPackageVersion: 1\n")
    ambiguous = ambiguous.replace(package_id, b"SPDXID: SPDXRef-Other-abc\n")
    with pytest.raises(SbomError, match="SPDXRef-Package-abc and SPDXRef-Other-abc"):
        validate_spdx(data + ambiguous, unique_packages=True)


def test_portable_spdx_redacts_generator_header_after_a_comment():
    header = b"# Wrapper\r\n# Generated by esp-idf-sbom 1.0.1 with /work/tool create /work/input\r\n\r\n"
    data = SPDX_FIXTURE.read_bytes().replace(b"\n", b"\r\n")
    cleaned = portable_spdx(header + data)
    assert cleaned == b"# Wrapper\r\n# Generated by esp-idf-sbom 1.0.1\r\n\r\n" + data
    validate_spdx(cleaned)


def test_cve_check_times_out():
    with tempfile.TemporaryDirectory() as temporary:
        scanner = Path(temporary) / "esp-idf-sbom"
        scanner.write_text("#!/usr/bin/env python3\nimport time\ntime.sleep(60)\n")
        scanner.chmod(0o755)
        errors = io.StringIO()
        status = main(["cve-check", str(SPDX_FIXTURE), "--sbom-tool", str(scanner), "--timeout", "1"],
                      stderr=errors)
        assert status == 2
        assert "timed out after 1 seconds" in errors.getvalue()
