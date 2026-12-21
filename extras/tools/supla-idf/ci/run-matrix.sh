#!/usr/bin/env bash

set -Eeuo pipefail

usage() {
  cat <<'EOF'
Usage:
  ci/run-matrix.sh --manifest FILE --project-dir DIR \
    --supla-device-dir DIR --output-root DIR [options]

Required arguments:
  --manifest FILE             Manifest in the tools checkout.
  --project-dir DIR           Producer repository checkout.
  --supla-device-dir DIR      supla-device repository checkout.
  --output-root DIR           External root for per-product output.

Options:
  --product NAME              Run only this product (repeatable).
  --profile PROFILE           debug, release, or release_logs (default: release).
  --version VERSION           Package version or auto (default: auto).
  --idf-path DIR              ESP-IDF checkout; otherwise use IDF_PATH or PATH.
  --expected-tools-commit SHA Require this exact tools checkout commit.
  --expected-project-commit SHA
                              Require this exact producer checkout commit.
  --expected-supla-commit SHA Require this exact supla-device checkout commit.
  --expected-idf-commit SHA   Require this exact ESP-IDF checkout commit.
  --continue-on-error         Run every selected product after a failure.
  --dry-run                   Validate and print every operation without building.
  -h, --help                  Show this help.

The script discovers products from the manifest and invokes build-package.sh
once per product. Every invocation receives its own output directory. It never
clones, fetches, modifies, or cleans a checkout.
EOF
}

fail() {
  echo "ci/run-matrix.sh: $*" >&2
  exit 2
}

require_value() {
  if [[ -z "${2:-}" ]]; then
    fail "$1 requires a value"
  fi
}

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
TOOLS_DIR="$(cd -- "$SCRIPT_DIR/.." && pwd)"
BUILD_SCRIPT="$SCRIPT_DIR/build-package.sh"
TOOL="$TOOLS_DIR/bin/supla-idf"
MANIFEST=""
PROJECT_DIR=""
SUPLA_DEVICE_DIR=""
OUTPUT_ROOT=""
PROFILE="release"
VERSION="auto"
IDF_PATH_ARG=""
EXPECTED_TOOLS_COMMIT=""
EXPECTED_PROJECT_COMMIT=""
EXPECTED_SUPLA_COMMIT=""
EXPECTED_IDF_COMMIT=""
CONTINUE_ON_ERROR=false
DRY_RUN=false
REQUESTED_PRODUCTS=()

while [[ $# -gt 0 ]]; do
  case "$1" in
    --manifest)
      require_value "$1" "${2:-}"
      MANIFEST="$2"
      shift 2
      ;;
    --project-dir)
      require_value "$1" "${2:-}"
      PROJECT_DIR="$2"
      shift 2
      ;;
    --supla-device-dir)
      require_value "$1" "${2:-}"
      SUPLA_DEVICE_DIR="$2"
      shift 2
      ;;
    --output-root)
      require_value "$1" "${2:-}"
      OUTPUT_ROOT="$2"
      shift 2
      ;;
    --product)
      require_value "$1" "${2:-}"
      REQUESTED_PRODUCTS+=("$2")
      shift 2
      ;;
    --profile)
      require_value "$1" "${2:-}"
      PROFILE="$2"
      shift 2
      ;;
    --version)
      require_value "$1" "${2:-}"
      VERSION="$2"
      shift 2
      ;;
    --idf-path)
      require_value "$1" "${2:-}"
      IDF_PATH_ARG="$2"
      shift 2
      ;;
    --expected-tools-commit)
      require_value "$1" "${2:-}"
      EXPECTED_TOOLS_COMMIT="$2"
      shift 2
      ;;
    --expected-project-commit)
      require_value "$1" "${2:-}"
      EXPECTED_PROJECT_COMMIT="$2"
      shift 2
      ;;
    --expected-supla-commit)
      require_value "$1" "${2:-}"
      EXPECTED_SUPLA_COMMIT="$2"
      shift 2
      ;;
    --expected-idf-commit)
      require_value "$1" "${2:-}"
      EXPECTED_IDF_COMMIT="$2"
      shift 2
      ;;
    --continue-on-error)
      CONTINUE_ON_ERROR=true
      shift
      ;;
    --pinned-release|--sbom-tool)
      fail "$1 requires separate build, cve-check, and package commands. See docs/pinned-release.md."
      ;;
    --dry-run)
      DRY_RUN=true
      shift
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      fail "unknown argument: $1"
      ;;
  esac
done

[[ -n "$MANIFEST" ]] || fail "--manifest is required"
[[ -n "$PROJECT_DIR" ]] || fail "--project-dir is required"
[[ -n "$SUPLA_DEVICE_DIR" ]] || fail "--supla-device-dir is required"
[[ -n "$OUTPUT_ROOT" ]] || fail "--output-root is required"
[[ -x "$BUILD_SCRIPT" ]] || fail "build script is not executable: $BUILD_SCRIPT"
[[ -x "$TOOL" ]] || fail "toolkit CLI is not executable: $TOOL"

MANIFEST="$(cd -- "$(dirname -- "$MANIFEST")" 2>/dev/null && pwd)/$(basename -- "$MANIFEST")" \
  || fail "manifest path cannot be resolved"
[[ -f "$MANIFEST" ]] || fail "manifest does not exist: $MANIFEST"
PROJECT_DIR="$(cd -- "$PROJECT_DIR" 2>/dev/null && pwd)" \
  || fail "producer checkout does not exist: $PROJECT_DIR"
SUPLA_DEVICE_DIR="$(cd -- "$SUPLA_DEVICE_DIR" 2>/dev/null && pwd)" \
  || fail "supla-device checkout does not exist: $SUPLA_DEVICE_DIR"
OUTPUT_ROOT="$(realpath -m -- "$OUTPUT_ROOT")"

mapfile -t ALL_PRODUCTS < <(
  "$TOOL" list --manifest "$MANIFEST" --format json |
    python3 -c 'import json, sys; print("\n".join(sorted(json.load(sys.stdin)["products"])))'
)
[[ "${#ALL_PRODUCTS[@]}" -gt 0 ]] || fail "manifest contains no products: $MANIFEST"

PRODUCTS=("${ALL_PRODUCTS[@]}")
if [[ "${#REQUESTED_PRODUCTS[@]}" -gt 0 ]]; then
  PRODUCTS=()
  for requested in "${REQUESTED_PRODUCTS[@]}"; do
    found=false
    for available in "${ALL_PRODUCTS[@]}"; do
      if [[ "$requested" == "$available" ]]; then
        found=true
        break
      fi
    done
    [[ "$found" == true ]] || fail "product is not present in manifest: $requested"
    duplicate=false
    for selected in "${PRODUCTS[@]}"; do
      if [[ "$selected" == "$requested" ]]; then
        duplicate=true
        break
      fi
    done
    [[ "$duplicate" == true ]] || PRODUCTS+=("$requested")
  done
fi

echo "CI matrix: ${#PRODUCTS[@]} product(s)"
matrix_status=0
for product in "${PRODUCTS[@]}"; do
  product_output="$OUTPUT_ROOT/$product"
  echo ""
  echo "===== CI product: $product ====="
  command=(
    "$BUILD_SCRIPT"
    --product "$product"
    --manifest "$MANIFEST"
    --project-dir "$PROJECT_DIR"
    --supla-device-dir "$SUPLA_DEVICE_DIR"
    --output-root "$product_output"
    --profile "$PROFILE"
    --version "$VERSION"
  )
  if [[ -n "$IDF_PATH_ARG" ]]; then
    command+=(--idf-path "$IDF_PATH_ARG")
  fi
  if [[ -n "$EXPECTED_TOOLS_COMMIT" ]]; then
    command+=(--expected-tools-commit "$EXPECTED_TOOLS_COMMIT")
  fi
  if [[ -n "$EXPECTED_PROJECT_COMMIT" ]]; then
    command+=(--expected-project-commit "$EXPECTED_PROJECT_COMMIT")
  fi
  if [[ -n "$EXPECTED_SUPLA_COMMIT" ]]; then
    command+=(--expected-supla-commit "$EXPECTED_SUPLA_COMMIT")
  fi
  if [[ -n "$EXPECTED_IDF_COMMIT" ]]; then
    command+=(--expected-idf-commit "$EXPECTED_IDF_COMMIT")
  fi
  if [[ "$DRY_RUN" == true ]]; then
    command+=(--dry-run)
  fi
  if "${command[@]}"; then
    echo "CI product $product: OK"
  else
    product_status=$?
    matrix_status=1
    echo "CI product $product: FAILED (status $product_status)" >&2
    if [[ "$CONTINUE_ON_ERROR" != true ]]; then
      exit "$product_status"
    fi
  fi
done

if [[ "$matrix_status" -eq 0 ]]; then
  echo "CI matrix: OK"
else
  echo "CI matrix: FAILED" >&2
fi
exit "$matrix_status"
