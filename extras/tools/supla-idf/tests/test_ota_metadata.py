import json
import os
import shutil
import struct

import pytest

from supla_tools.manifest import OtaIdentity
from supla_tools.ota_metadata import verify_board_build, verify_ota_version
from supla_tools.versioning import VersionError


def test_board_build_must_match_the_app_descriptor(tmp_path):
    image = tmp_path / "app.bin"
    image.write_bytes(struct.pack("<B31xI12x32s", 0xE9, 0xABCD5432, b"board_v02"))
    verify_board_build(image, "board_v02")
    with pytest.raises(VersionError, match="board version mismatch"):
        verify_board_build(image, "board_v03")
    image.write_bytes(b"")
    with pytest.raises(VersionError, match="invalid ESP-IDF app descriptor"):
        verify_board_build(image, "board_v02")


@pytest.fixture
def ota_build(tmp_path):
    compiler = shutil.which(os.environ.get("CXX", "g++"))
    if compiler is None:
        pytest.skip("requires a C++ compiler")
    project = tmp_path / "source"
    project.mkdir()
    build = tmp_path / "build"
    build.mkdir()
    source = project / "main.cpp"
    system_headers = tmp_path / "system"
    system_headers.mkdir()
    (system_headers / "product.h").write_text(
        "inline constexpr short systemProductId(int unused) { return 9610; }\n"
    )
    (build / "compile_commands.json").write_text(json.dumps([{
        "directory": str(build),
        "file": str(source),
        "arguments": [
            compiler, "-std=c++17", "-DENABLE_OTA=1", "-Werror",
            "-Wunused-parameter", "-isystem", str(system_headers),
            "-c", "../source/main.cpp", "-o", "main.o",
            "-MMD", "-MF", "main.d",
        ],
    }]))

    def verify(
        product_setup: str,
        name_setup: str = 'SuplaDevice.setName("ZAMEL MEW-02 MODBUS");',
        expected_name: str = "ZAMEL MEW-02 MODBUS",
    ) -> None:
        source.write_text(
            "struct Device {\n"
            "  void setProductId(short); void setManufacturerId(short);\n"
            "  void setName(const char*); void setSwVersion(const char*);\n"
            "} SuplaDevice;\n"
            "enum class Product : short { Mew = 9610 };\n"
            "void init() {\n"
            "  SuplaDevice.setSwVersion(\"26.12\");\n"
            f"  {name_setup}\n"
            "  constexpr short manufacturer = 23;\n"
            "  SuplaDevice.setManufacturerId(manufacturer);\n"
            "}\n"
            + product_setup,
        )
        verify_ota_version(
            build, project, "26.12", os.environ,
            identity=OtaIdentity(23, 9610, expected_name),
        )
        assert sorted(path.name for path in build.iterdir()) == ["compile_commands.json"]

    return verify


def test_ota_identity_resolves_constant_expressions_in_their_original_scope(ota_build):
    ota_build(
        'const char *unused = R"tag(SuplaDevice.setProductId(9))tag";\n'
        "void product() {\n"
        "#if ENABLE_OTA\n"
        "  constexpr short productId = static_cast<short>(Product::Mew);\n"
        "  SuplaDevice.setProductId((productId + (L')' == ')') - 1));\n"
        "#else\n"
        "  SuplaDevice.setProductId(9);\n"
        "#endif\n"
        "}\n"
    )


def test_ota_identity_preserves_system_header_warning_suppression(ota_build):
    ota_build(
        "#include <product.h>\n"
        "void product() {\n"
        "  SuplaDevice.setProductId(\n"
        '#line 100 "board-product.cpp"\n'
        "      systemProductId(0));\n"
        "}\n"
    )


def test_ota_identity_confirms_constexpr_product_name(ota_build):
    ota_build(
        "void product() { SuplaDevice.setProductId(9610); }",
        'constexpr const char PRODUCT_NAME[] = "ZAMEL ROW-02m";\n'
        "  SuplaDevice.setName(PRODUCT_NAME);",
        "ZAMEL ROW-02m",
    )


@pytest.mark.parametrize("name_setup", [
    'constexpr char name[] = "ZAMEL ROW-02m extra"; SuplaDevice.setName(name);',
    'char name[] = "ZAMEL ROW-02m"; SuplaDevice.setName(name);',
    'constexpr char name[] = "ZAMEL ROW"; SuplaDevice.setName(name);',
    'SuplaDevice.setName(nullptr);',
])
def test_ota_identity_rejects_unconfirmed_product_name(ota_build, name_setup):
    with pytest.raises(VersionError, match="cannot confirm OTA identity.*setName"):
        ota_build("void product() { SuplaDevice.setProductId(9610); }",
                  name_setup, "ZAMEL ROW-02m")


@pytest.mark.parametrize(("product_setup", "error"), [
    ("void product() { SuplaDevice.setProductId(static_cast<short>(Product::Mew) + 1); }",
     "OTA identity differs from manifest"),
    ("void product(short id) { SuplaDevice.setProductId(id); }",
     "cannot confirm OTA identity.*setProductId"),
    ("template <typename T> void product(T id) { SuplaDevice.setProductId(id); }",
     "cannot confirm OTA identity.*setProductId"),
    ("void product() { SuplaDevice.setProductId(9610); SuplaDevice.setProductId(9); }",
     "OTA identity mismatch for product_id"),
    ("", "no explicit value"),
])
def test_ota_identity_rejects_unconfirmed_product(ota_build, product_setup, error):
    with pytest.raises(VersionError, match=error):
        ota_build(product_setup)
