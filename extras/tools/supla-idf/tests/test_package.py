from dataclasses import replace
import hashlib
import io
import json
import os
from pathlib import Path
import struct
import tempfile
from time import mktime
import unittest
from unittest.mock import patch
import zipfile

from fakes import write_required_board_artifacts
from supla_tools.cli import main
from supla_tools.manifest import Manifest
from supla_tools.paths import DATA_ACT_REPORTS, DEVICE_DATA_ARCHIVE
from supla_tools.package import PackageError, load_ota_publication, plan_package, run_package, verify_package
from supla_tools.versioning import resolve_package_version


def _partition_image(*rows: tuple[int, int, int, int, bytes, int]) -> bytes:
    entries = b"".join(struct.pack("<HBBII16sI", 0x50AA, *row) for row in rows)
    digest = hashlib.md5(entries, usedforsecurity=False).digest()
    return entries + b"\xeb\xeb" + b"\xff" * 14 + digest + b"\xff" * 32


def _manifest(
    *, extra_artifacts: list[str] | None = None, version_file: str | None = None,
    supla_device_commit: str | None = None,
    ota: dict[str, object] | None = None,
) -> Manifest:
    return Manifest.from_dict(
        {
            "format_version": 1,
            "repository": "fixture",
            "toolkit": {"version": "0.1.0-dev"},
            "supla_device": {"ref": "local"},
            "idf": {"version": "6.0.2"},
            "defaults": {
                "profiles": ["debug", "release", "release_logs"],
                "flash_encryption": True,
                "sdkconfig": {"defaults": ["sdkconfig.defaults"], "production": ["sdkconfig.prod"]},
                "partitions": "partitions.csv",
                "version_file": version_file,
                "extra_artifacts": extra_artifacts or [],
            },
            "products": {
                "board": {
                    "directory": "board",
                    "binary": "fixture",
                    "target": "esp32",
                    **({"supla_device_commit": supla_device_commit} if supla_device_commit else {}),
                    **({"ota": ota} if ota is not None else {}),
                }
            },
        }
    )


def _inputs(root: Path) -> tuple[Path, Path]:
    project = root / "project"
    board = project / "board"
    board.mkdir(parents=True)
    write_required_board_artifacts(board)
    (board / "partitions.csv").write_text("ota_0,app,ota_0,0x10000,1M,\n", encoding="utf-8")
    (board / "README.md").write_text("Fixture board\n", encoding="utf-8")
    (board / "sdkconfig.defaults").write_text("CONFIG_FIXTURE=y\n", encoding="utf-8")
    (board / "sdkconfig.prod").write_text("CONFIG_FIXTURE=n\n", encoding="utf-8")
    build = root / "build-output" / "build"
    (build / "bootloader").mkdir(parents=True)
    (build / "partition_table").mkdir()
    (build / "bootloader" / "bootloader.bin").write_bytes(b"bootloader")
    (build / "partition_table" / "partition-table.bin").write_bytes(
        _partition_image((0, 0x10, 0x10000, 0x100000, b"ota_0", 0))
    )
    (build / "ota_data_initial.bin").write_bytes(b"ota")
    (build / "fixture.bin").write_bytes(b"firmware")
    (build / "fixture.elf").write_bytes(b"elf")
    (build / "flash_args").write_text("--flash-mode dio\n", encoding="utf-8")
    (build / "flasher_args.json").write_text(json.dumps({
        "write_flash_args": ["--flash-mode", "dio"],
        "flash_files": {"0x0": "bootloader/bootloader.bin", "0x8000": "partition_table/partition-table.bin",
                       "0xd000": "ota_data_initial.bin", "0x10000": "fixture.bin"},
        "extra_esptool_args": {"chip": "esp32"},
    }), encoding="utf-8")
    (build / "sdkconfig").write_text(
        'CONFIG_IDF_TARGET="esp32"\n'
        "CONFIG_BOOTLOADER_OFFSET_IN_FLASH=0x0\n"
        "CONFIG_PARTITION_TABLE_OFFSET=0x8000\n"
        "CONFIG_SUPLA_DEBUG_BUILD=n\n"
        "CONFIG_LOG_MAXIMUM_LEVEL=0\n"
        "CONFIG_SECURE_FLASH_ENC_ENABLED=y\n",
        encoding="utf-8",
    )
    return project, root / "build-output"


class PackageTests(unittest.TestCase):
    def test_updates_metadata_is_in_both_archives(self):
        ota = {"manufacturer_id": 121, "product_id": 456, "product_name": "ABC Switch"}
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            changelog = project / "board/CHANGELOG.md"
            for identity, status, date_suffix in (
                (ota, "configured", " (2026-12-01)"),
                (None, "unconfigured", ""),
            ):
                with self.subTest(status=status):
                    changelog.write_text(
                        f"# Changelog\n\n## 26.12 v2{date_suffix}\n\n- Update behavior.\n"
                        "\n## 26.12 v1\n\n- Initial release.\n",
                        encoding="utf-8",
                    )
                    plan = plan_package(_manifest(ota=identity), "board", project, build,
                                        root / status, "26.12_v2")
                    for path in run_package(plan).archives:
                        self.assertTrue(verify_package(path).ok)
                        with zipfile.ZipFile(path) as archive:
                            updates = json.loads(archive.read("updates.json"))
                            self.assertEqual(updates["schemaVersion"], 1)
                            self.assertIs(updates["isBeta"], False)
                            self.assertIs(updates["isSecurityUpdate"], False)
                            self.assertEqual(updates["targets"], [])
                            self.assertEqual(updates["platform"], 2)
                            self.assertEqual(updates["version"], None if identity else "26.12")
                            self.assertEqual(updates["buildVersion"], "v2")
                            self.assertEqual(updates["description"], "- Update behavior.")
                            self.assertEqual(updates["firmware"], "fixture.bin")
                            self.assertEqual(updates["packageVersion"], "26.12_v2")
                            self.assertEqual(updates["profile"], "release")
                            self.assertEqual(updates["status"], status)
                            self.assertEqual(updates["manufacturerId"], 121 if identity else None)
                            self.assertEqual(updates["productId"], 456 if identity else None)
                            self.assertEqual(updates["productName"], "ABC Switch" if identity else None)
                            self.assertIn(b"  updates.json\n", archive.read("SHA256SUMS"))
                            self.assertNotIn(b"updates.json", archive.read("flash_args"))

    def test_package_cli_hashes_ota_targets_in_both_archives(self):
        ota = {"manufacturer_id": 121, "product_id": 456, "product_name": "ABC Switch"}
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            manifest = project / "manifest.json"
            manifest_data = _manifest(ota=ota).to_dict()
            manifest_data["defaults"] = {"sdkconfig": {"defaults": ["sdkconfig.defaults"]}}
            manifest.write_text(json.dumps(manifest_data), encoding="utf-8")
            targets = root / "targets.json"
            targets.write_text(json.dumps([
                {"email": " Tester.One@Example.com "},
                {"guid": "00112233445566778899AABBCCDDEEFF"},
                {"email": "qa@example.com", "guid": "11223344-5566-7788-99aa-bbccddeeff00"},
            ]), encoding="utf-8")
            output = io.StringIO()
            status = main([
                "package", "board", "--manifest", str(manifest), "--project-dir", str(project),
                "--build-output-dir", str(build), "--output-dir", str(root / "packages"),
                "--version", "26.11_v4", "--ota-beta", "--ota-security", "--ota-targets", str(targets),
                "--json",
            ], stdout=output, stderr=io.StringIO())
            self.assertEqual(status, 0, output.getvalue())
            archives = json.loads(output.getvalue())["archives"]
            self.assertEqual(len(archives), 2)
            for path in archives:
                self.assertTrue(verify_package(path).ok)
                with zipfile.ZipFile(path) as archive:
                    updates = json.loads(archive.read("updates.json"))
                    self.assertIsNone(updates["version"])
                    self.assertIs(updates["isBeta"], True)
                    self.assertIs(updates["isSecurityUpdate"], True)
                    self.assertEqual(updates["targets"], [
                        {"userEmailHash": "d45127939c0aec26a32e67189ab1f5da782e506f7be0b58ac55ae80a2aa36383"},
                        {"guidHash": "a8faed6abbf35c12a4b26e40f6feb19d736d90045c83b9f9a31f638d323e6811"},
                        {
                            "userEmailHash": "70a842432bd857c020c4ee849fe8921160e218e274ce0225b96d1ea9c939deee",
                            "guidHash": "908883545ad4186728fbfe00ee3d68a300ebfea8b4888a716d2131772a165902",
                        },
                    ])
                    self.assertNotIn("targets.json", archive.namelist())

    def test_invalid_ota_targets_are_rejected(self):
        with tempfile.TemporaryDirectory() as temporary:
            targets = Path(temporary) / "targets.json"
            for content, error in (
                ("{", "cannot read OTA targets"),
                ("[]", "non-empty JSON array"),
                ("[{}]", "must contain email, guid, or both"),
                ('[{"email": "qa@example.com", "notes": "unexpected"}]', "must contain email, guid, or both"),
                ('[{"email": "qa@example.com", "email": null}]', "duplicate JSON fields"),
                ('[{"email": "malformed-private-value"}]', "invalid email"),
                ('[{"guid": "malformed-private-value"}]', "invalid GUID"),
            ):
                with self.subTest(error=error):
                    targets.write_text(content, encoding="utf-8")
                    with self.assertRaisesRegex(PackageError, error) as raised:
                        load_ota_publication(targets_path=targets)
                    self.assertNotIn("malformed-private-value", str(raised.exception))

    def test_ota_targets_cannot_be_packaged_as_a_producer_artifact(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            targets = project / "board/targets.json"
            targets.write_text('[{"email": "qa@example.com"}]', encoding="utf-8")
            manifest = _manifest(extra_artifacts=["targets.json"])
            with self.assertRaisesRegex(PackageError, "plaintext OTA targets file"):
                plan_package(
                    manifest, "board", project, build, root / "packages", "26.11_v4",
                    ota_publication=load_ota_publication(targets_path=targets),
                )

    def test_release_package_warns_about_missing_changelog_or_invalid_date(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            manifest = project / "manifest.json"
            manifest_data = _manifest().to_dict()
            manifest_data["defaults"] = {"sdkconfig": {"defaults": ["sdkconfig.defaults"]}}
            manifest.write_text(json.dumps(manifest_data))
            for case, warning in (
                ("missing", "missing changelog entry '## 26.12 v2'"),
                ("invalid", "invalid changelog date in '## 26.12 v2 (2026-02-29)'"),
            ):
                with self.subTest(case=case):
                    if case == "invalid":
                        (project / "board/CHANGELOG.md").write_text(
                            "## 26.12 v2 (2026-02-29)\n\n- Update behavior.\n"
                        )
                    output = io.StringIO()
                    errors = io.StringIO()
                    packages = root / case
                    status = main(
                        ["package", "board", "--manifest", str(manifest), "--project-dir", str(project),
                         "--build-output-dir", str(build), "--output-dir", str(packages),
                         "--version", "26.12_v2"],
                        stdout=output, stderr=errors,
                    )
                    self.assertEqual(status, 0, errors.getvalue())
                    self.assertIn(f"WARNING: {warning}", output.getvalue())
                    with zipfile.ZipFile(packages / "fixture_26.12_v2_release.zip") as archive:
                        self.assertIsNone(json.loads(archive.read("updates.json"))["description"])

    def test_changelog_dates_do_not_distinguish_duplicate_entries(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            (project / "board/CHANGELOG.md").write_text(
                "## 26.12 v2 (2026-12-01)\n\n- First entry.\n"
                "## 26.12 v2 (2026-12-02)\n\n- Second entry.\n"
            )
            with self.assertRaisesRegex(PackageError, "multiple entries for '## 26.12 v2'"):
                plan_package(_manifest(), "board", project, build, root / "packages", "26.12_v2")

    def test_producer_artifacts_are_packaged_without_flash_mapping(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            device_data_member = "main/certs/aes_key_devdata.bin.age"
            manifest = Manifest.from_dict({
                **_manifest(extra_artifacts=[device_data_member, DATA_ACT_REPORTS[0]]).to_dict(),
                "defaults": {"sdkconfig": {"defaults": ["sdkconfig.defaults"]}},
                "package_artifacts": ["tools/abc_test_mode.bin"],
            })
            source = project / "tools/abc_test_mode.bin"
            source.parent.mkdir()
            source.write_bytes(b"synthetic test-mode data")
            plan = plan_package(manifest, "board", project, build, root / "packages", "1")
            for path in run_package(plan).archives:
                self.assertTrue(verify_package(path).ok)
                with zipfile.ZipFile(path) as archive:
                    for member, original in (
                        (source.name, source),
                        (device_data_member, project / "board" / device_data_member),
                        *((name, project / "board" / name) for name in DATA_ACT_REPORTS),
                    ):
                        self.assertEqual(archive.namelist().count(member), 1)
                        self.assertEqual(archive.read(member), original.read_bytes())
                        self.assertNotIn(member.encode(), archive.read("flash_args"))
                        self.assertIn(member.encode(), archive.read("SHA256SUMS"))

    def test_package_rejects_missing_or_unsafe_device_data_archive(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            source = project / "board/main/certs/aes_key_devdata.bin.age"
            outside = root / source.name
            source.rename(outside)
            output = root / "packages"
            with self.assertRaisesRegex(PackageError, "required device-data archive is missing"):
                plan_package(_manifest(), "board", project, build, output, "1")
            source.write_bytes(b"synthetic plaintext")
            with self.assertRaisesRegex(PackageError, "invalid age header"):
                plan_package(_manifest(), "board", project, build, output, "1")
            source.unlink()
            source.symlink_to(outside)
            with self.assertRaisesRegex(PackageError, "escapes the board directory"):
                plan_package(_manifest(), "board", project, build, output, "1")
            self.assertFalse(output.exists())

    def test_package_rejects_an_incomplete_data_act_report_set(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            report = project / "board/docs/data-act/data-act_pl.csv"
            output = root / "packages"
            report.unlink()
            with self.assertRaisesRegex(PackageError, "required Data Act report is missing"):
                plan_package(_manifest(), "board", project, build, output, "1")
            report.touch()
            with self.assertRaisesRegex(PackageError, "required Data Act report is empty"):
                plan_package(_manifest(), "board", project, build, output, "1")
            self.assertFalse(output.exists())

    def test_pinned_package_cli_rejects_missing_or_unpinned_build_plan(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            manifest = project / "manifest.json"
            manifest_data = _manifest().to_dict()
            manifest_data["defaults"] = {"sdkconfig": {"defaults": ["sdkconfig.defaults"]}}
            manifest.write_text(json.dumps(manifest_data))
            args = [
                "package", "board", "--manifest", str(manifest), "--project-dir", str(project),
                "--build-output-dir", str(build), "--output-dir", str(root / "packages"),
                "--version", "1", "--pinned-release",
            ]
            for metadata in (None, {"pinned_release": False}):
                if metadata is not None:
                    (build / "build-plan.json").write_text(json.dumps(metadata))
                errors = io.StringIO()
                self.assertEqual(main(args, stderr=errors), 2)
                self.assertIn("requires a pinned build-plan.json", errors.getvalue())
                self.assertFalse((root / "packages").exists())

    def test_pinned_package_includes_portable_sbom_and_matching_evidence(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            commit = "a" * 40
            ota = {"manufacturer_id": 121, "product_id": 456, "product_name": "ABC Switch"}
            manifest = _manifest(supla_device_commit=commit, version_file="version.txt", ota=ota)
            snapshot_board = build / "source-checkout/board"
            snapshot_board.mkdir(parents=True)
            write_required_board_artifacts(snapshot_board)
            (snapshot_board / "version.txt").write_text("board_v3\n")
            board_review = snapshot_board / "docs/data-act/firmware-review.json"
            review = {"version": 1, "board_path": "board", "build_variant": "release",
                      "firmware_version": "1.0.0 v2"}
            board_review.write_text(json.dumps(review))
            (project / "board/version.txt").write_text("board_v4\n")
            snapshot_version = build / "supla-device-checkout/src/supla/version.h"
            snapshot_version.parent.mkdir(parents=True)
            snapshot_version.write_text('#define SUPLA_SHORT_VERSION "1.0.0"\n')
            provenance = {
                "toolkit": {"commit": "b" * 40, "dirty": False},
                "producer": {"commit": "c" * 40, "dirty": False, "dependencies_lock": {"sha256": None}},
                "supla_device": {"commit": commit, "dirty": False},
                "idf": {"expected_version": "6.0.2", "commit": "d" * 40},
            }
            identity = {
                "product": "board", "profile": "release", "target": "esp32",
                "supla_device_commit": commit, "supla_device_version": "1.0.0",
            }
            plan_path = build / "build-plan.json"
            build_metadata = {
                **identity, "pinned_release": True, "binary": "fixture", "build_dir": str(build / "build"),
                "provenance": {**provenance, "toolkit": {**provenance["toolkit"], "directory": "/private/tools"}},
            }
            plan_path.write_text(json.dumps(build_metadata))
            (build / "build/sdkconfig").rename(build / "sdkconfig")
            with self.assertRaisesRegex(PackageError, "expected Data Act firmware version 1.0.0 v3"):
                plan_package(manifest, "board", project, build, root / "packages", "1")
            board_review.write_text(json.dumps({**review, "firmware_version": "1.0.0 v3"}))
            with self.assertRaisesRegex(PackageError, "no matching validated OTA identity"):
                plan_package(manifest, "board", project, build, root / "packages", "1")
            version_resolution = resolve_package_version(
                manifest, "board", snapshot_board.parent, supla_device_dir=snapshot_version.parents[2],
            )
            build_metadata["ota_metadata"] = {
                "identity": ota,
                "validated_identity": {**ota, "product_id": 457},
                "validated_version": "1.0.0",
                "firmware_sha256": hashlib.sha256(b"firmware").hexdigest(),
                "version_resolution": version_resolution.to_dict(),
                "description": "- Pinned entry.",
            }
            plan_path.write_text(json.dumps(build_metadata))
            with self.assertRaisesRegex(PackageError, "no matching validated OTA identity"):
                plan_package(manifest, "board", project, build, root / "packages", "1")
            build_metadata["ota_metadata"]["validated_identity"] = ota
            plan_path.write_text(json.dumps(build_metadata))
            with self.assertRaisesRegex(PackageError, "sbom.spdx"):
                plan_package(manifest, "board", project, build, root / "packages", "1")

            fixture = Path(__file__).with_name("fixtures") / "abc.spdx"
            sbom = b"# Generated by esp-idf-sbom 1.0.1\n" + fixture.read_bytes()
            (build / "saved.spdx").write_bytes(sbom)
            (build / "sbom.spdx").symlink_to("saved.spdx")
            evidence = {
                **identity, "idf_version": "6.0.2", "provenance": provenance,
                "firmware_sha256": hashlib.sha256(b"firmware").hexdigest(),
                "artifacts_sha256": {
                    name: hashlib.sha256((build / "build" / name).read_bytes()).hexdigest()
                    for name in ("bootloader/bootloader.bin", "partition_table/partition-table.bin",
                                 "ota_data_initial.bin", "fixture.bin", "fixture.elf")
                },
                "sdkconfig_sha256": hashlib.sha256((build / "sdkconfig").read_bytes()).hexdigest(),
                "sbom_sha256": hashlib.sha256(sbom).hexdigest(),
                "dependencies_lock_sha256": hashlib.sha256(b"generated lock").hexdigest(),
            }
            metadata = build / "release-evidence.json"
            for field, bad_value in (
                ("supla_device_commit", "0" * 40), ("supla_device_version", None),
                ("provenance", {**provenance, "producer": {"commit": "0" * 40, "dirty": False}}),
            ):
                metadata.write_text(json.dumps({**evidence, field: bad_value}))
                with self.subTest(field=field), self.assertRaisesRegex(PackageError, field):
                    plan_package(manifest, "board", project, build, root / "packages", "1")
            metadata.write_text(json.dumps(evidence))
            with self.assertRaisesRegex(PackageError, "completed cve-check report"):
                plan_package(manifest, "board", project, build, root / "packages", "1")
            with self.assertRaisesRegex(PackageError, "completed cve-check report"):
                plan_package(manifest, "board", project, build, root / "pilot", "1", cve_report_only=True)
            report = {
                "sbom_sha256": evidence["sbom_sha256"],
                "release_evidence_sha256": hashlib.sha256(metadata.read_bytes()).hexdigest(),
                "status": "findings",
                "review_required": True,
                "date": "2026-01-01T00:00:00Z",
                "database": "fixture",
                "tool": {"version": "1.0.1"},
                "cves_summary": {"total_cves_count": 1},
                "records": [
                    {"pkg_name": "abc", "pkg_version": "1", "vulnerable": status, "cve_id": cve}
                    for status, cve in (
                        ("YES", "CVE-2026-0001"), ("MAYBE", "CVE-2026-0002"),
                        ("EXCLUDED", "CVE-2026-0003"), ("SKIPPED", ""),
                    )
                ],
            }
            report_file = build / "cve-report.json"
            report_file.write_text(json.dumps(report))
            with self.assertRaisesRegex(PackageError, "pending vulnerability review.*CVE-2026-0001"):
                plan_package(manifest, "board", project, build, root / "packages", "1")
            self.assertFalse((root / "packages").exists())
            pilot = plan_package(manifest, "board", project, build, root / "pilot", "1",
                                 pinned_release=True, cve_report_only=True)
            for path in run_package(pilot).archives:
                self.assertIn("_cve-report-only", path.name)
                verified = verify_package(path)
                self.assertTrue(verified.ok)
                self.assertTrue(any("pilot use" in warning for warning in verified.warnings))
                self.assertFalse(verify_package(path, pinned_release=True).ok)
                with zipfile.ZipFile(path) as archive:
                    self.assertEqual(archive.read("cve-report.json"), report_file.read_bytes())
                    self.assertIn(b"  cve-report.json\n", archive.read("SHA256SUMS"))
                    self.assertNotIn("cve-assessment.json", archive.namelist())
            decisions = [
                {"package": "abc", "version": "1", "cve": record["cve_id"],
                 "status": "not_affected" if record["cve_id"] else "reviewed", "reason": "Fixture rationale"}
                for record in report["records"]
            ]
            review = {"report_sha256": hashlib.sha256(report_file.read_bytes()).hexdigest(),
                      "reviewer": "fixture reviewer", "decisions": decisions}
            assessment_file = build / "cve-assessment.json"
            for update, message in (
                ({"report_sha256": "0" * 64}, "does not match the scan report"),
                ({"decisions": decisions[:-1]}, "scan coverage gap"),
                ({"decisions": [{**decisions[0], "status": "affected"}, *decisions[1:]]}, "release blocked by"),
            ):
                assessment_file.write_text(json.dumps({**review, **update}))
                with self.subTest(update=update), self.assertRaisesRegex(PackageError, message):
                    plan_package(manifest, "board", project, build, root / "packages", "1")
            assessment_file.write_text(json.dumps(review))
            bootloader = build / "build/bootloader/bootloader.bin"
            original = bootloader.read_bytes()
            bootloader.write_bytes(b"different bootloader")
            with self.assertRaisesRegex(PackageError, "checksum mismatch: bootloader/bootloader.bin"):
                plan_package(manifest, "board", project, build, root / "packages", "1")
            bootloader.write_bytes(original)
            plan = plan_package(manifest, "board", project, build / "build", None)
            self.assertEqual(plan.package_version, "1.0.0_v3")
            self.assertEqual(plan.output_dir, project / "firmware")
            for path in run_package(plan).archives:
                self.assertTrue(verify_package(path).ok)
                with zipfile.ZipFile(path) as archive:
                    portable = archive.read("sbom.spdx")
                    updates = json.loads(archive.read("updates.json"))
                    self.assertEqual(updates["description"], "- Pinned entry.")
                    self.assertEqual(updates["version"], "1.0.0")
                    self.assertEqual(updates["buildVersion"], "v3")
                    archived_evidence = json.loads(archive.read("release-evidence.json"))
                    self.assertEqual(portable, sbom)
                    self.assertEqual(archived_evidence, evidence)
                    self.assertEqual(archived_evidence["sbom_sha256"], hashlib.sha256(portable).hexdigest())
                    self.assertIn(b"  release-evidence.json\n", archive.read("SHA256SUMS"))
                    self.assertEqual(archive.read("cve-report.json"), report_file.read_bytes())
                    self.assertEqual(archive.read("cve-assessment.json"), assessment_file.read_bytes())
                    self.assertIn(b"  cve-report.json\n", archive.read("SHA256SUMS"))
            # A new pinned build carries the manifest path and packages from its snapshot.
            snapshot_manifest = build / "source-checkout/catalog/vendors/fixture.json"
            snapshot_manifest.parent.mkdir(parents=True)
            manifest_data = manifest.to_dict()
            manifest_data["defaults"] = {"sdkconfig": {"defaults": ["sdkconfig.defaults"]}}
            snapshot_manifest.write_text(json.dumps(manifest_data))
            live_manifest = project / "catalog/vendors/fixture.json"
            live_manifest.parent.mkdir(parents=True)
            live_manifest.write_text("invalid local manifest")
            (project / "board/README.md").write_text("Local README")
            (snapshot_board / "README.md").write_text("Committed README")
            partition_name = manifest.products["board"].partitions
            (project / "board" / partition_name).rename(snapshot_board / partition_name)
            (project / "board" / partition_name).write_text("Local partition table")
            plan_path = build / "build-plan.json"
            build_metadata = json.loads(plan_path.read_text())
            build_metadata["pinned_manifest"] = "catalog/vendors/fixture.json"
            build_metadata["provenance"]["producer"]["directory"] = str(project)
            plan_path.write_text(json.dumps(build_metadata))
            errors = io.StringIO()
            status = main([
                "package", "board", "--profile", "release", "--pinned-release",
                "--build-output-dir", str(build / "build"), "--output-dir", str(root / "from-snapshot"),
            ], stdout=io.StringIO(), stderr=errors)
            self.assertEqual(status, 0, errors.getvalue())
            snapshot_packages = list((root / "from-snapshot").glob("*.zip"))
            self.assertEqual(len(snapshot_packages), 2)
            for path in snapshot_packages:
                self.assertTrue(verify_package(path, pinned_release=True).ok)
                with zipfile.ZipFile(path) as archive:
                    self.assertEqual(archive.read("README.md"), b"Committed README")
                    self.assertEqual(archive.read(partition_name), (snapshot_board / partition_name).read_bytes())
            with zipfile.ZipFile(plan.archive_path) as archive:
                contents = {name: archive.read(name) for name in archive.namelist()}
            mixed = root / "mixed-build.zip"
            with zipfile.ZipFile(mixed, "w") as archive:
                member = "bootloader/bootloader.bin"
                changed_bootloader = b"different bootloader"
                old_hash = hashlib.sha256(original).hexdigest()
                new_hash = hashlib.sha256(changed_bootloader).hexdigest()
                sha = contents["SHA256SUMS"].replace(
                    f"{old_hash}  {member}".encode(), f"{new_hash}  {member}".encode(),
                )
                mixed_info = json.loads(contents["package-info.json"])
                mixed_info["sha256"][member] = new_hash
                replacements = {member: changed_bootloader, "SHA256SUMS": sha,
                                "package-info.json": json.dumps(mixed_info)}
                for name, data in contents.items():
                    archive.writestr(name, replacements.get(name, data))
            self.assertIn("release-evidence.json checksum mismatch: bootloader/bootloader.bin",
                          verify_package(mixed).errors)
            info = json.loads(contents["package-info.json"])
            del info["pinned_release"]
            downgraded = root / "downgraded.zip"
            with zipfile.ZipFile(downgraded, "w") as archive:
                for name, data in contents.items():
                    archive.writestr(name, json.dumps(info) if name == "package-info.json" else data)
            self.assertIn("package-info.json requires pinned_release: true", verify_package(downgraded).errors)
            assessment_file.unlink()
            clean_report = {**report, "status": "no_findings", "cves_summary": {"total_cves_count": 0},
                            "review_required": False,
                            "records": [{"pkg_name": "abc", "pkg_version": "1", "vulnerable": "NO"}]}
            for changes, message in (
                ({"release_evidence_sha256": "0" * 64}, "does not match release-evidence.json"),
                ({"records": [{"pkg_name": "other", "pkg_version": "1", "vulnerable": "NO"}]}, "coverage does not match"),
            ):
                report_file.write_text(json.dumps({**clean_report, **changes}))
                with self.subTest(changes=changes), self.assertRaisesRegex(PackageError, message):
                    plan_package(manifest, "board", project, build, root / "other", "1")
                with self.subTest(changes=changes), self.assertRaisesRegex(PackageError, message):
                    plan_package(manifest, "board", project, build, root / "other", "1", cve_report_only=True)
            report_file.write_text(json.dumps(clean_report))
            manual = {"package": "firmware module", "version": "1", "cve": "CVE-2026-0004",
                      "status": "affected", "reason": "Found during code review"}
            manual_review = {"report_sha256": hashlib.sha256(report_file.read_bytes()).hexdigest(),
                             "reviewer": "fixture reviewer", "decisions": [], "manual_findings": [manual]}
            for status in ("affected", "pending"):
                manual["status"] = status
                assessment_file.write_text(json.dumps(manual_review))
                with self.subTest(status=status), self.assertRaisesRegex(PackageError, "CVE-2026-0004"):
                    plan_package(manifest, "board", project, build, root / "other", "1")
            manual["status"] = "not_affected"
            assessment_file.write_text(json.dumps(manual_review))
            reviewed = plan_package(manifest, "board", project, build, root / "reviewed", "1")
            self.assertTrue(verify_package(run_package(reviewed).archives[0]).ok)
            assessment_file.unlink()
            clean = plan_package(manifest, "board", project, build, root / "clean", "1")
            self.assertTrue(verify_package(run_package(clean).archives[0]).ok)
            self.assertEqual((build / "sbom.spdx").read_bytes(), sbom)
            (build / "sbom.spdx").write_bytes(b"unrelated SBOM")
            with self.assertRaisesRegex(PackageError, "checksum mismatch: sbom.spdx"):
                plan_package(manifest, "board", project, build, root / "other", "1")

    def test_ordinary_package_regenerates_scan_on_every_run(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            manifest = project / "manifest.json"
            data = _manifest(extra_artifacts=["sbom.spdx", "release-evidence.json"]).to_dict()
            data["defaults"] = {"sdkconfig": {"defaults": ["sdkconfig.defaults"]}}
            data["package_artifacts"] = ["legacy/cve-report.json"]
            manifest.write_text(json.dumps(data), encoding="utf-8")
            (project / "board" / "release-evidence.json").write_bytes(b"producer artifact")
            old_sbom = (Path(__file__).parent / "fixtures" / "abc.spdx").read_bytes()
            (build / "sbom.spdx").write_bytes(old_sbom)
            records = [{
                "pkg_name": "abc", "pkg_version": "1", "cve_id": "CVE-2026-1234",
                "vulnerable": "YES", "cvss_base_severity": "HIGH",
            }]
            old_report = {
                "status": "findings", "sbom_sha256": hashlib.sha256(old_sbom).hexdigest(),
                "cves_summary": {"total_cves_count": 1}, "tool": {"version": "fixture"},
                "date": "2026-12-01", "database": "fixture", "records": records,
            }
            report_path = build / "cve-report.json"
            report_path.write_text(json.dumps(old_report), encoding="utf-8")
            (build / "build-plan.json").write_text(json.dumps({"build_dir": str(build / "build")}))
            description = build / "build" / "project_description.json"
            args = [
                "package", "board", "--manifest", str(manifest), "--project-dir", str(project),
                "--build-output-dir", str(build / "build"), "--version", "26.11_v4", "--json",
            ]

            def generate(source, destination, **kwargs):
                self.assertEqual(source, description)
                return old_sbom.replace(b"DocumentName: abc", b"DocumentName: " + source.read_bytes())

            def scan(source, **kwargs):
                fresh_sbom = source.read_bytes()
                self.assertNotEqual(fresh_sbom, old_sbom)
                return 1, {**old_report, "sbom_sha256": hashlib.sha256(fresh_sbom).hexdigest()}

            with (
                patch("supla_tools.package.shutil.which", return_value="/test/esp-idf-sbom"),
                patch("supla_tools.package.generate_spdx", side_effect=generate) as generator,
                patch("supla_tools.package.check_cves", side_effect=scan) as scanner,
            ):
                for name, options in (("first-build", []), ("next-build", ["--include-scan"])):
                    description.write_text(name, encoding="utf-8")
                    output = io.StringIO()
                    package_args = [*args, "--output-dir", str(root / name), *options]
                    self.assertEqual(main(package_args, stdout=output), 0, output.getvalue())
                    result = json.loads(output.getvalue())
                    self.assertEqual(len(result["archives"]), 2)
                    self.assertTrue(any("HIGH 1" in warning for warning in result["plan"]["warnings"]))
                    for path in result["archives"]:
                        self.assertTrue(verify_package(path).ok)
                        with zipfile.ZipFile(path) as archive:
                            fresh_sbom = archive.read("sbom.spdx")
                            actual_report = json.loads(archive.read("cve-report.json"))
                            self.assertIn(f"DocumentName: {name}".encode(), fresh_sbom)
                            self.assertEqual(actual_report["sbom_sha256"], hashlib.sha256(fresh_sbom).hexdigest())
                            self.assertEqual(archive.read("release-evidence.json"), b"producer artifact")
                            self.assertNotIn("cve-assessment.json", archive.namelist())
                self.assertEqual(generator.call_count, 2)
                self.assertEqual(scanner.call_count, 2)

            self.assertEqual((build / "sbom.spdx").read_bytes(), old_sbom)
            self.assertEqual(json.loads(report_path.read_bytes()), old_report)

    def test_ordinary_package_scan_failure_does_not_reuse_reports(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            (build / "build/project_description.json").write_text("{}", encoding="utf-8")
            (build / "cve-report.json").write_text("old report", encoding="utf-8")
            sbom = (Path(__file__).parent / "fixtures" / "abc.spdx").read_bytes()
            manifest = _manifest()
            strict_dir = root / "required"
            plan = plan_package(manifest, "board", project, build, root / "packages", "1")
            strict = plan_package(manifest, "board", project, build, strict_dir, "1", include_scan=True)
            with (
                patch("supla_tools.package.shutil.which", return_value="/test/esp-idf-sbom"),
                patch("supla_tools.package.generate_spdx", return_value=sbom),
                patch("supla_tools.package.check_cves", side_effect=OSError("scanner unavailable")) as scanner,
            ):
                self.assertEqual(run_package(plan, dry_run=True).archives, ())
                scanner.assert_not_called()
                execution = run_package(plan)
                self.assertTrue(any("no CVE report" in warning for warning in execution.plan.warnings))
                for path in execution.archives:
                    with zipfile.ZipFile(path) as archive:
                        self.assertEqual(archive.read("sbom.spdx"), sbom)
                        self.assertNotIn("cve-report.json", archive.namelist())
                with self.assertRaisesRegex(PackageError, "--include-scan requires fresh SBOM and CVE results"):
                    run_package(strict)
                self.assertFalse(strict_dir.exists())

    def test_package_accepts_an_application_in_a_nondefault_slot(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            (build / "build/partition_table/partition-table.bin").write_bytes(
                _partition_image(
                    (0, 0, 0x10000, 0x100000, b"factory", 0),
                    (0, 0x10, 0x110000, 0x100000, b"ota_0", 0),
                )
            )
            flasher = build / "build/flasher_args.json"
            data = json.loads(flasher.read_text())
            data["flash_files"]["0x110000"] = data["flash_files"].pop("0x10000")
            flasher.write_text(json.dumps(data))
            plan = plan_package(_manifest(), "board", project, build, root / "packages", "1")
            self.assertTrue(verify_package(run_package(plan).archives[0]).ok)

    def test_package_rejects_images_at_wrong_aligned_addresses(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            flasher = build / "build/flasher_args.json"
            original = flasher.read_text()
            for address, wrong, message in (
                ("0x0", "0x1000", "CONFIG_BOOTLOADER_OFFSET_IN_FLASH"),
                ("0x8000", "0x7000", "CONFIG_PARTITION_TABLE_OFFSET"),
                ("0x10000", "0x120000", "no application partition"),
            ):
                data = json.loads(original)
                data["flash_files"][wrong] = data["flash_files"].pop(address)
                flasher.write_text(json.dumps(data))
                with self.subTest(address=address), self.assertRaisesRegex(PackageError, message):
                    plan_package(_manifest(), "board", project, build, root / "packages", "1")

    def test_package_rejects_missing_flash_images_even_when_the_files_exist(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            flasher = build / "build/flasher_args.json"
            original = flasher.read_text()
            for offset in ("0x0", "0x8000", "0x10000"):
                data = json.loads(original)
                missing = data["flash_files"].pop(offset)
                flasher.write_text(json.dumps(data))
                with self.subTest(missing=missing), self.assertRaisesRegex(PackageError, "required images missing"):
                    plan_package(_manifest(), "board", project, build, root / "packages", "1")

    def test_package_accepts_idf_resolved_csv_fields(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            table = project / "board/partitions.csv"
            table.write_text(
                "bootloader,bootloader,primary,N/A,N/A,\n"
                "partition_table,partition_table,primary,N/A,N/A,\n"
                + table.read_text()
            )
            plan = plan_package(_manifest(), "board", project, build, root / "packages", "1")
            self.assertTrue(verify_package(run_package(plan).archives[0]).ok)

    def test_package_accepts_toolkit_output_layout(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            nested_sdkconfig = build / "build" / "sdkconfig"
            (build / "sdkconfig").write_bytes(nested_sdkconfig.read_bytes())
            nested_sdkconfig.unlink()

            plan = plan_package(
                _manifest(), "board", project, build, root / "packages", "1.2.3", profile="release"
            )
            execution = run_package(plan)

        self.assertEqual(plan.build_dir, build / "build")
        self.assertEqual(len(execution.archives), 2)

    def test_package_uses_automatic_version_when_omitted(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            (project / "board" / "version.txt").write_text(
                "abc_board_sw_v07\n", encoding="utf-8"
            )
            supla_version = root / "supla-device" / "src" / "supla"
            supla_version.mkdir(parents=True)
            (supla_version / "version.h").write_text(
                '#define SUPLA_SHORT_VERSION "26.09.01"\n', encoding="utf-8"
            )
            plan = plan_package(
                _manifest(version_file="version.txt"),
                "board",
                project,
                build,
                root / "packages",
                profile="release",
                supla_device_dir=root / "supla-device",
            )

        self.assertEqual(plan.package_version, "26.09.01_v7")
        self.assertEqual(plan.info["version_mode"], "auto")
        self.assertIsNotNone(plan.version_resolution)

    def test_dry_run_lists_payload_without_creating_output(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            output = root / "packages"
            plan = plan_package(
                _manifest(), "board", project, build, output, "1.2.3", profile="release"
            )
            execution = run_package(plan, dry_run=True)

        self.assertEqual(execution.archives, ())
        self.assertFalse(output.exists())
        self.assertIn("fixture.bin", [artifact.member for artifact in plan.artifacts])
        self.assertIn("fixture.elf", [artifact.member for artifact in plan.artifacts_with_elf])

    def test_package_and_verify_both_variants_with_real_timestamps(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            output = root / "packages"
            source_date = (2025, 6, 12, 10, 15, 20)
            package_date = (2026, 12, 3, 14, 20, 30)
            mtime = mktime((*source_date, -1, -1, -1))
            os.utime(build / "build/fixture.bin", (mtime, mtime))
            plan = plan_package(
                _manifest(), "board", project, build, output, "1.2.3", profile="release"
            )
            with patch("supla_tools.package.time", return_value=mktime((*package_date, -1, -1, -1))):
                execution = run_package(plan)
            for path in execution.archives:
                with zipfile.ZipFile(path) as archive:
                    self.assertEqual(archive.getinfo("fixture.bin").date_time, source_date)
                    for member in ("updates.json", "package-info.json", "SHA256SUMS", "flash_args"):
                        self.assertEqual(archive.getinfo(member).date_time, package_date)
            verified = [
                verify_package(
                    path,
                    product="board",
                    profile="release",
                    package_version="1.2.3",
                )
                for path in execution.archives
            ]
            with zipfile.ZipFile(execution.archives[0]) as archive:
                standard_info = json.loads(archive.read("package-info.json"))
            with zipfile.ZipFile(execution.archives[1]) as archive:
                elf_info = json.loads(archive.read("package-info.json"))

        self.assertEqual(len(execution.archives), 2)
        self.assertTrue(all(report.ok for report in verified), verified)
        self.assertNotIn("fixture.elf", standard_info["members"])
        self.assertIn("fixture.elf", elf_info["members"])

    def test_package_carries_sanitized_build_provenance(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            provenance = {
                "toolkit": {
                    "version": "0.1.0-dev",
                    "commit": "tools-commit",
                    "dirty": False,
                    "directory": "/tmp/tools",
                },
                "producer": {
                    "commit": "producer-commit",
                    "dirty": True,
                    "directory": "/tmp/producer",
                    "dependencies_lock": {"sha256": "lock-hash"},
                },
                "supla_device": {
                    "commit": "supla-commit",
                    "dirty": False,
                    "directory": "/example/supla-device",
                },
                "idf": {
                    "expected_version": "6.0.2",
                    "commit": "idf-commit",
                    "directory": "/tmp/esp-idf",
                },
            }
            (build / "build-plan.json").write_text(
                json.dumps({"provenance": provenance}), encoding="utf-8"
            )
            plan = plan_package(
                _manifest(), "board", project, build, root / "packages", "1.2.3", profile="release"
            )
            run_package(plan)
            with zipfile.ZipFile(plan.archive_path) as archive:
                info = json.loads(archive.read("package-info.json"))

        self.assertEqual(
            info["provenance"],
            {
                "toolkit": {"version": "0.1.0-dev", "commit": "tools-commit", "dirty": False},
                "producer": {
                    "commit": "producer-commit",
                    "dirty": True,
                    "dependencies_lock": {"sha256": "lock-hash"},
                },
                "supla_device": {"commit": "supla-commit", "dirty": False},
                "idf": {"expected_version": "6.0.2", "commit": "idf-commit"},
            },
        )

    def test_verify_rejects_malformed_provenance(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            plan = plan_package(
                _manifest(), "board", project, build, root / "packages", "1.2.3", profile="release"
            )
            run_package(plan)
            malformed = root / "malformed-provenance.zip"
            with (
                zipfile.ZipFile(plan.archive_path) as source,
                zipfile.ZipFile(malformed, "w") as target,
            ):
                for name in source.namelist():
                    data = source.read(name)
                    if name == "package-info.json":
                        value = json.loads(data)
                        value["provenance"] = ["invalid"]
                        data = (json.dumps(value) + "\n").encode("utf-8")
                    target.writestr(name, data)
            report = verify_package(malformed)

        self.assertFalse(report.ok)
        self.assertIn("package-info.json provenance must be an object or null", report.errors)

    def test_package_does_not_overwrite_existing_archive(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            output = root / "packages"
            plan = plan_package(
                _manifest(), "board", project, build, output, "1.2.3", profile="release"
            )
            run_package(plan)
            original = plan.archive_path.read_bytes()

            with self.assertRaises(PackageError):
                run_package(plan)

            self.assertEqual(plan.archive_path.read_bytes(), original)

    def test_package_does_not_create_sibling_after_archive_collision(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            output = root / "packages"
            plan = plan_package(
                _manifest(), "board", project, build, output, "1.2.3", profile="release"
            )
            output.mkdir()
            plan.archive_path.write_bytes(b"pre-existing")

            with self.assertRaises(PackageError):
                run_package(plan)

            self.assertEqual(plan.archive_path.read_bytes(), b"pre-existing")
            self.assertFalse(plan.archive_with_elf_path.exists())

    def test_verify_detects_payload_tampering(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            output = root / "packages"
            plan = plan_package(
                _manifest(), "board", project, build, output, "1.2.3", profile="release"
            )
            run_package(plan)
            tampered = root / "tampered.zip"
            with (
                zipfile.ZipFile(plan.archive_path) as source,
                zipfile.ZipFile(tampered, "w") as target,
            ):
                for name in source.namelist():
                    data = source.read(name)
                    if name == "fixture.bin":
                        data = b"modified"
                    target.writestr(name, data)
            report = verify_package(tampered)

        self.assertFalse(report.ok)
        self.assertTrue(any("checksum mismatch: fixture.bin" in error for error in report.errors))

    def test_verify_enforces_versioned_device_data_contract(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            plan = plan_package(_manifest(), "board", project, build, root / "packages", "1")
            self.assertEqual(plan.info["device_data_contract_version"], 1)
            self.assertTrue(all(verify_package(path).ok for path in run_package(plan).archives))

            for label, version, missing, expected_error in (
                ("missing", 1, True, "missing required device-data archive"),
                ("invalid-age", 1, False, "invalid age header"),
                ("unsupported", 2, False, "unsupported device_data_contract_version"),
                ("legacy", None, True, None),
            ):
                with self.subTest(label=label):
                    info = dict(plan.info)
                    if version is None:
                        del info["device_data_contract_version"]
                    else:
                        info["device_data_contract_version"] = version
                    artifacts = tuple(
                        replace(artifact, content=b"invalid age file")
                        if artifact.member == DEVICE_DATA_ARCHIVE and label == "invalid-age" else artifact
                        for artifact in plan.artifacts
                        if not (missing and artifact.member == DEVICE_DATA_ARCHIVE)
                    )
                    altered = replace(
                        plan, info=info, artifacts=artifacts, artifacts_with_elf=artifacts,
                        archive_path=plan.output_dir / f"{label}.zip",
                        archive_with_elf_path=plan.output_dir / f"{label}_with_elf.zip",
                    )
                    report = verify_package(run_package(altered).archives[0])
                    if expected_error is None:
                        self.assertTrue(report.ok, report.errors)
                    else:
                        self.assertEqual(len(report.errors), 1, report.errors)
                        self.assertIn(expected_error, report.errors[0])

    def test_verify_requires_a_complete_data_act_set_in_new_packages(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            plan = plan_package(_manifest(), "board", project, build, root / "packages", "1")
            missing = "docs/data-act/data-act_en.csv"
            without_report = replace(
                plan,
                artifacts=tuple(artifact for artifact in plan.artifacts if artifact.member != missing),
                artifacts_with_elf=tuple(artifact for artifact in plan.artifacts_with_elf if artifact.member != missing),
            )
            report = verify_package(run_package(without_report).archives[0])
            self.assertEqual(len(report.errors), 1, report.errors)
            self.assertIn(f"required Data Act report: {missing}", report.errors[0])

    def test_verify_rejects_duplicate_checksum_entries(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            output = root / "packages"
            plan = plan_package(
                _manifest(), "board", project, build, output, "1.2.3", profile="release"
            )
            run_package(plan)
            duplicate = root / "duplicate.zip"
            with (
                zipfile.ZipFile(plan.archive_path) as source,
                zipfile.ZipFile(duplicate, "w") as target,
            ):
                for name in source.namelist():
                    data = source.read(name)
                    if name == "SHA256SUMS":
                        data += data
                    target.writestr(name, data)
            report = verify_package(duplicate)

        self.assertFalse(report.ok)
        self.assertTrue(any("duplicate SHA256SUMS entry" in error for error in report.errors))

    def test_verify_rejects_symbolic_link_member(self):
        with tempfile.TemporaryDirectory() as temporary:
            archive_path = Path(temporary) / "symlink.zip"
            entry = zipfile.ZipInfo("firmware.bin")
            entry.external_attr = (0o120777 << 16) | 0x10
            with zipfile.ZipFile(archive_path, "w") as archive:
                archive.writestr(entry, b"target")

            report = verify_package(archive_path)

        self.assertFalse(report.ok)
        self.assertTrue(any("symbolic-link" in error for error in report.errors))

    def test_plan_rejects_readme_symlink_outside_board(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            readme = project / "board" / "README.md"
            readme.unlink()
            readme.symlink_to(root / "outside-readme.md")
            (root / "outside-readme.md").write_text("outside\n", encoding="utf-8")

            with self.assertRaises(PackageError):
                plan_package(
                    _manifest(),
                    "board",
                    project,
                    build,
                    root / "packages",
                    "1.2.3",
                    profile="release",
                )

    def test_plan_rejects_plaintext_key_extra(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            private_key = project / "board" / "main" / "certs" / "private.pem"
            private_key.parent.mkdir(parents=True, exist_ok=True)
            private_key.write_text("secret\n", encoding="utf-8")
            with self.assertRaises(PackageError):
                plan_package(
                    _manifest(extra_artifacts=["main/certs/private.pem"]),
                    "board",
                    project,
                    build,
                    root / "packages",
                    "1.2.3",
                    profile="release",
                )

    def test_rejects_bad_version_and_profile_configuration(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            with self.assertRaises(PackageError):
                plan_package(_manifest(), "board", project, build, root / "packages", "../unsafe")
            (build / "build" / "sdkconfig").write_text(
                'CONFIG_IDF_TARGET="esp32"\nCONFIG_SUPLA_DEBUG_BUILD=y\n', encoding="utf-8"
            )
            with self.assertRaises(PackageError):
                plan_package(
                    _manifest(),
                    "board",
                    project,
                    build,
                    root / "packages",
                    "1.2.3",
                    profile="release",
                )

    def test_debug_profile_rejects_legacy_encryption_symbol(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            project, build = _inputs(root)
            (build / "build" / "sdkconfig").write_text(
                'CONFIG_IDF_TARGET="esp32"\n'
                "CONFIG_SUPLA_DEBUG_BUILD=y\n"
                "CONFIG_FLASH_ENCRYPTION_ENABLED=y\n",
                encoding="utf-8",
            )

            with self.assertRaises(PackageError):
                plan_package(
                    _manifest(),
                    "board",
                    project,
                    build,
                    root / "packages",
                    "1.2.3",
                    profile="debug",
                )


if __name__ == "__main__":
    unittest.main()
