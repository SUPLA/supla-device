from datetime import date
import io
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

from supla_tools.cli import main
from supla_tools.validators import (
    parse_partition_table,
    validate_certificates,
    validate_partitions,
)


class PartitionValidatorTests(unittest.TestCase):
    def test_resolves_auto_offsets_and_reports_entries(self):
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary) / "partitions.csv"
            path.write_text(
                "nvs,data,nvs,0x9000,16K,encrypted\n"
                "ota_0,app,ota_0,,1M,\n",
                encoding="utf-8",
            )
            entries = parse_partition_table(path)
            report = validate_partitions(path, flash_size=4 * 1024 * 1024)

        self.assertEqual(entries[1].offset, 0x10000)
        self.assertTrue(report.ok, report.errors)
        self.assertEqual(report.details[1]["end"], 0x110000)

    def test_rejects_overlap_and_bad_alignment(self):
        with tempfile.TemporaryDirectory() as temporary:
            overlap_path = Path(temporary) / "overlap.csv"
            overlap_path.write_text(
                "first,data,0x40,0x9000,0x2000,\n"
                "second,data,0x41,0xA000,0x1000,\n",
                encoding="utf-8",
            )
            alignment_path = Path(temporary) / "alignment.csv"
            alignment_path.write_text(
                "app,app,ota_0,0xA800,1M,\n",
                encoding="utf-8",
            )
            overlap_report = validate_partitions(overlap_path)
            alignment_report = validate_partitions(alignment_path)

        self.assertFalse(overlap_report.ok)
        self.assertTrue(any("overlap" in error for error in overlap_report.errors))
        self.assertFalse(alignment_report.ok)
        self.assertTrue(any("aligned" in error for error in alignment_report.errors))

    def test_cli_reports_flash_size_in_bytes(self):
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary) / "partitions.csv"
            path.write_text("nvs,data,nvs,0x9000,16K,\n", encoding="utf-8")
            output = io.StringIO()
            status = main(
                ["validate", "partitions", str(path), "--flash-size", "0x10000", "--json"],
                stdout=output,
                stderr=io.StringIO(),
            )

        self.assertEqual(status, 0)
        self.assertIn('"ok": true', output.getvalue())


@unittest.skipUnless(shutil.which("openssl"), "openssl is required for certificate fixtures")
class CertificateValidatorTests(unittest.TestCase):
    def _fixture(self, root: Path) -> Path:
        project = root / "producer"
        main_dir = project / "fixture-board" / "main"
        cert_dir = main_dir / "certs"
        cert_dir.mkdir(parents=True)
        (main_dir / "rsa_public_key.h").write_text("fixture\n", encoding="utf-8")
        (main_dir / "fixture.cpp").write_text(
            '#define PRODUCT_NAME "FIXTURE BOARD"\n', encoding="utf-8"
        )
        key = root / "temporary-key.pem"
        cert = cert_dir / "servercert.pem"
        subprocess.run(
            [
                "openssl",
                "req",
                "-x509",
                "-newkey",
                "rsa:2048",
                "-nodes",
                "-keyout",
                str(key),
                "-out",
                str(cert),
                "-subj",
                "/CN=FIXTURE BOARD",
                "-days",
                "5000",
            ],
            check=True,
            capture_output=True,
        )
        key.unlink()
        (cert_dir / "prvtkey.pem.enc").write_bytes(b"0" * 16)
        return project

    def test_validates_expiry_cn_and_encrypted_key_shape(self):
        with tempfile.TemporaryDirectory() as temporary:
            project = self._fixture(Path(temporary))
            report = validate_certificates(project, min_expiry=date(2034, 1, 1))

        self.assertTrue(report.ok, report.errors)
        self.assertEqual(report.details[0]["status"], "ok")
        self.assertEqual(report.details[0]["common_name"], "FIXTURE BOARD")

    def test_rejects_non_block_aligned_encrypted_key(self):
        with tempfile.TemporaryDirectory() as temporary:
            project = self._fixture(Path(temporary))
            key = project / "fixture-board" / "main" / "certs" / "prvtkey.pem.enc"
            key.write_bytes(b"0" * 15)
            report = validate_certificates(project)

        self.assertFalse(report.ok)
        self.assertTrue(any("positive multiple of 16" in error for error in report.errors))


if __name__ == "__main__":
    unittest.main()
