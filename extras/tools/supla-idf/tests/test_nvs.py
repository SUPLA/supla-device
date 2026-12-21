import io
import json
import tempfile
import unittest
from pathlib import Path

from supla_tools.cli import main
from supla_tools.nvs import NvsError, plan_nvs, run_nvs


class NvsTests(unittest.TestCase):
    def _inputs(self, root: Path) -> tuple[Path, Path, Path]:
        input_csv = root / "values.csv"
        input_csv.write_text("key,type,encoding,value\n", encoding="utf-8")
        partition_table = root / "partitions.csv"
        partition_table.write_text(
            "# Name, Type, SubType, Offset, Size, Flags\n"
            "nvs,data,nvs,0x9000,16K,\n"
            "otadata,data,ota,0xd000,8K,\n",
            encoding="utf-8",
        )
        idf_path = root / "esp-idf"
        generator = idf_path / "components/nvs_flash/nvs_partition_generator/nvs_partition_gen.py"
        generator.parent.mkdir(parents=True)
        generator.write_text(
            "import pathlib, sys\n"
            "if sys.argv[1] != 'generate': raise SystemExit(3)\n"
            "pathlib.Path(sys.argv[5]).write_bytes(bytes(int(sys.argv[6])))\n",
            encoding="utf-8",
        )
        return input_csv, partition_table, idf_path

    def test_plan_uses_named_partition_size_and_offset(self):
        with tempfile.TemporaryDirectory() as temporary:
            input_csv, table, idf_path = self._inputs(Path(temporary))
            plan = plan_nvs(
                input_csv,
                table,
                Path(temporary) / "out" / "nvs.bin",
                idf_path=idf_path,
            )

        self.assertEqual(plan.partition_offset, 0x9000)
        self.assertEqual(plan.partition_size, 16 * 1024)
        self.assertEqual(plan.command[-1], str(16 * 1024))

    def test_dry_run_is_non_mutating_and_reports_ok(self):
        with tempfile.TemporaryDirectory() as temporary:
            input_csv, table, idf_path = self._inputs(Path(temporary))
            output = Path(temporary) / "new" / "nvs.bin"
            plan = plan_nvs(input_csv, table, output, idf_path=idf_path)
            execution = run_nvs(plan, dry_run=True)

            self.assertFalse(output.exists())
            self.assertFalse(output.parent.exists())
            self.assertTrue(execution.to_dict()["ok"])
            self.assertTrue(execution.to_dict()["dry_run"])

    def test_generate_creates_exact_partition_size_and_refuses_overwrite(self):
        with tempfile.TemporaryDirectory() as temporary:
            input_csv, table, idf_path = self._inputs(Path(temporary))
            output = Path(temporary) / "nvs.bin"
            plan = plan_nvs(input_csv, table, output, idf_path=idf_path)
            execution = run_nvs(plan)

            self.assertEqual(execution.result.returncode, 0)
            self.assertEqual(output.stat().st_size, 16 * 1024)
            with self.assertRaises(NvsError):
                run_nvs(plan)

    def test_generate_rejects_wrong_output_size(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            input_csv, table, idf_path = self._inputs(root)
            generator = idf_path / (
                "components/nvs_flash/nvs_partition_generator/nvs_partition_gen.py"
            )
            generator.write_text(
                "import pathlib, sys\n"
                "pathlib.Path(sys.argv[5]).write_bytes(b'bad')\n",
                encoding="utf-8",
            )
            output = root / "nvs.bin"
            plan = plan_nvs(input_csv, table, output, idf_path=idf_path)

            with self.assertRaisesRegex(NvsError, "expected 16384"):
                run_nvs(plan)
            self.assertEqual(output.read_bytes(), b"bad")

    def test_invalid_partition_and_version_are_rejected(self):
        with tempfile.TemporaryDirectory() as temporary:
            input_csv, table, idf_path = self._inputs(Path(temporary))
            with self.assertRaises(NvsError):
                plan_nvs(
                    input_csv,
                    table,
                    Path(temporary) / "x.bin",
                    partition_name="factory",
                    idf_path=idf_path,
                )
            with self.assertRaises(NvsError):
                plan_nvs(
                    input_csv,
                    table,
                    Path(temporary) / "x.bin",
                    nvs_version=3,
                    idf_path=idf_path,
                )

    def test_output_inside_project_is_rejected(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            input_csv, table, idf_path = self._inputs(root)
            with self.assertRaises(NvsError):
                plan_nvs(
                    input_csv,
                    table,
                    root / "generated.bin",
                    idf_path=idf_path,
                    project_dir=root,
                )

    def test_cli_plan_json(self):
        with tempfile.TemporaryDirectory() as temporary:
            input_csv, table, idf_path = self._inputs(Path(temporary))
            output = io.StringIO()
            status = main(
                [
                    "nvs",
                    "plan",
                    str(input_csv),
                    "--partition-table",
                    str(table),
                    "--output",
                    str(Path(temporary) / "nvs.bin"),
                    "--idf-path",
                    str(idf_path),
                    "--json",
                ],
                stdout=output,
                stderr=io.StringIO(),
            )
            value = json.loads(output.getvalue())

        self.assertEqual(status, 0)
        self.assertEqual(value["partition_size"], 16 * 1024)
        self.assertEqual(value["partition_offset"], 0x9000)


if __name__ == "__main__":
    unittest.main()
