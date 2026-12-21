"""Prepare the same local build inputs from a board's native CMake configure."""

import json
from pathlib import Path
import sys

from .build import _prepare_output, prepare_build_configuration
from .development import plan_local_debug


def main(build_dir: Path) -> int:
    try:
        plan = plan_local_debug(build_dir)
        _prepare_output(plan.output_dir)
        prepare_build_configuration(plan)
    except (OSError, ValueError) as error:
        print(f"supla-idf: {error}", file=sys.stderr)
        return 2

    inputs = [*plan.sdkconfig_defaults, *(layer.source for layer in plan.normalization_layers)]
    if plan.manifest_path is not None:
        inputs.append(plan.manifest_path)
    lock = plan.board_dir / "dependencies.lock"
    if lock.is_file():
        inputs.append(lock)
    if plan.debug_device_data is not None:
        inputs.append(plan.debug_device_data[0])
    print(json.dumps({
        "IDF_TARGET": plan.target,
        "SUPLA_DEVICE_PATH": plan.environment["SUPLA_DEVICE_PATH"],
        "SDKCONFIG": str(plan.sdkconfig_path),
        "SDKCONFIG_DEFAULTS": ";".join(map(str, plan.sdkconfig_defaults)),
        "SUPLA_FLASH_ENCRYPTION": "ON" if plan.flash_encryption else "OFF",
        "SUPLA_CERTIFICATE_BUNDLE": "ON" if plan.certificate_bundle else "OFF",
        "CMAKE_PROJECT_INCLUDE_BEFORE": str(plan.cmake_project_include_before),
        "configure_inputs": ";".join(map(str, inputs)),
    }))
    return 0


if __name__ == "__main__":
    raise SystemExit(main(Path(sys.argv[1])))
