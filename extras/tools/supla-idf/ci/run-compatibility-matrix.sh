#!/usr/bin/env bash

set -Eeuo pipefail

MAX_BUILD_PROCESSES=6

usage() {
  cat <<'EOF'
Usage:
  ci/run-compatibility-matrix.sh --manifest FILE --project-dir DIR \
    --supla-device-dir DIR --output-root DIR [options]

Required arguments:
  --manifest FILE             Manifest in the tools checkout.
  --project-dir DIR           Producer repository checkout.
  --supla-device-dir DIR      supla-device repository checkout.
  --output-root DIR           External root for per-product output.

Options:
  --product NAME              Run only this product (repeatable).
  --profile PROFILE           debug, release, or release_logs (default: release).
  --idf-path DIR              ESP-IDF checkout; otherwise use IDF_PATH or PATH.
  --legacy-script FILE        Legacy script relative to the producer checkout.
  --ignore GLOB               Ignore a normalized difference (repeatable).
  --jobs COUNT                Run this many products concurrently (default: 1).
  --build-jobs COUNT          Compiler jobs per product (1-6, default: 6).
                              The global compiler limit is 6 (`jobs * build-jobs`).
  --expected-tools-commit SHA Require this exact tools checkout commit.
  --expected-project-commit SHA
                              Require this exact producer checkout commit.
  --expected-supla-commit SHA Require this exact supla-device checkout commit.
  --expected-idf-commit SHA   Require this exact ESP-IDF checkout commit.
  --continue-on-error         Run every selected product after a failure.
  --dry-run                   Validate and print every operation without building.
  --cleanup                   Keep comparison artifacts and remove output-owned build trees.
  -h, --help                  Show this help.

The runner invokes `supla-idf compatibility compare` once per manifest
product. It never clones, fetches, cleans, modifies, or deletes a producer
checkout. `--cleanup` only removes output-owned snapshots and build trees.
EOF
}

fail() {
  echo "ci/run-compatibility-matrix.sh: $*" >&2
  exit 2
}

require_value() {
  if [[ -z "${2:-}" ]]; then
    fail "$1 requires a value"
  fi
}

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
TOOLS_DIR="$(cd -- "$SCRIPT_DIR/.." && pwd)"
TOOL="$TOOLS_DIR/bin/supla-idf"
MANIFEST=""
PROJECT_DIR=""
SUPLA_DEVICE_DIR=""
OUTPUT_ROOT=""
PROFILE="release"
IDF_PATH_ARG=""
LEGACY_SCRIPT=""
EXPECTED_TOOLS_COMMIT=""
EXPECTED_PROJECT_COMMIT=""
EXPECTED_SUPLA_COMMIT=""
EXPECTED_IDF_COMMIT=""
CONTINUE_ON_ERROR=false
DRY_RUN=false
CLEANUP=false
REQUESTED_PRODUCTS=()
IGNORE_PATTERNS=()
JOBS=1
BUILD_JOBS=6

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
    --idf-path)
      require_value "$1" "${2:-}"
      IDF_PATH_ARG="$2"
      shift 2
      ;;
    --legacy-script)
      require_value "$1" "${2:-}"
      LEGACY_SCRIPT="$2"
      shift 2
      ;;
    --ignore)
      require_value "$1" "${2:-}"
      IGNORE_PATTERNS+=("$2")
      shift 2
      ;;
    --jobs)
      require_value "$1" "${2:-}"
      JOBS="$2"
      shift 2
      ;;
    --build-jobs)
      require_value "$1" "${2:-}"
      BUILD_JOBS="$2"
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
    --dry-run)
      DRY_RUN=true
      shift
      ;;
    --cleanup)
      CLEANUP=true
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
[[ -x "$TOOL" ]] || fail "toolkit CLI is not executable: $TOOL"
[[ "$JOBS" =~ ^[1-9][0-9]*$ ]] || fail "--jobs must be a positive integer: $JOBS"
[[ "$BUILD_JOBS" =~ ^[1-6]$ ]] || fail "--build-jobs must be between 1 and 6: $BUILD_JOBS"
(( JOBS * BUILD_JOBS <= MAX_BUILD_PROCESSES )) || fail \
  "--jobs $JOBS and --build-jobs $BUILD_JOBS exceed the global compiler limit of $MAX_BUILD_PROCESSES"

MANIFEST="$(cd -- "$(dirname -- "$MANIFEST")" 2>/dev/null && pwd)/$(basename -- "$MANIFEST")" \
  || fail "manifest path cannot be resolved"
[[ -f "$MANIFEST" ]] || fail "manifest does not exist: $MANIFEST"
PROJECT_DIR="$(cd -- "$PROJECT_DIR" 2>/dev/null && pwd)" \
  || fail "producer checkout does not exist: $PROJECT_DIR"
SUPLA_DEVICE_DIR="$(cd -- "$SUPLA_DEVICE_DIR" 2>/dev/null && pwd)" \
  || fail "supla-device checkout does not exist: $SUPLA_DEVICE_DIR"
OUTPUT_ROOT="$(realpath -m -- "$OUTPUT_ROOT")"

git_commit() {
  local directory="$1"
  local label="$2"
  local expected="$3"
  local actual
  actual="$(git -C "$directory" rev-parse --verify HEAD 2>/dev/null)" \
    || fail "$label is not a Git checkout: $directory"
  if [[ -n "$expected" && "$actual" != "$expected" ]]; then
    fail "$label commit is $actual, expected $expected"
  fi
  echo "$label commit: $actual"
}

git_commit "$TOOLS_DIR" "tools" "$EXPECTED_TOOLS_COMMIT"
git_commit "$PROJECT_DIR" "producer" "$EXPECTED_PROJECT_COMMIT"
git_commit "$SUPLA_DEVICE_DIR" "supla-device" "$EXPECTED_SUPLA_COMMIT"

if [[ -n "$IDF_PATH_ARG" ]]; then
  IDF_PATH="$(cd -- "$IDF_PATH_ARG" 2>/dev/null && pwd)" \
    || fail "ESP-IDF checkout does not exist: $IDF_PATH_ARG"
  export IDF_PATH
fi
if [[ -n "$EXPECTED_IDF_COMMIT" ]]; then
  [[ -n "${IDF_PATH:-}" ]] || fail "--expected-idf-commit requires IDF_PATH or --idf-path"
  git_commit "$IDF_PATH" "ESP-IDF" "$EXPECTED_IDF_COMMIT"
fi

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

echo "Compatibility matrix: ${#PRODUCTS[@]} product(s)"
matrix_status=0
first_failure_status=1
stop_launching=false

run_product() {
  local product="$1"
  product_output="$OUTPUT_ROOT/$product"
  echo ""
  echo "===== Compatibility product: $product ====="
  command=(
    "$TOOL" compatibility compare "$product"
    --manifest "$MANIFEST"
    --project-dir "$PROJECT_DIR"
    --supla-device-dir "$SUPLA_DEVICE_DIR"
    --output-root "$product_output"
    --profile "$PROFILE"
    --build-jobs "$BUILD_JOBS"
  )
  if [[ -n "$IDF_PATH_ARG" ]]; then
    command+=(--idf-path "$IDF_PATH_ARG")
  fi
  if [[ -n "$LEGACY_SCRIPT" ]]; then
    command+=(--legacy-script "$LEGACY_SCRIPT")
  fi
  for pattern in "${IGNORE_PATTERNS[@]}"; do
    command+=(--ignore "$pattern")
  done
  if [[ "$DRY_RUN" == true ]]; then
    command+=(--dry-run)
  fi
  if [[ "$CLEANUP" == true ]]; then
    command+=(--cleanup)
  fi
  "${command[@]}"
}

running_pids=()
running_products=()

collect_one() {
  local pid="${running_pids[0]}"
  local product="${running_products[0]}"
  local product_status=0
  if wait "$pid"; then
    echo "Compatibility product $product: OK"
  else
    product_status=$?
    matrix_status=1
    [[ "$first_failure_status" -ne 1 ]] || first_failure_status="$product_status"
    echo "Compatibility product $product: FAILED (status $product_status)" >&2
    [[ "$CONTINUE_ON_ERROR" == true ]] || stop_launching=true
  fi
  running_pids=("${running_pids[@]:1}")
  running_products=("${running_products[@]:1}")
}

for product in "${PRODUCTS[@]}"; do
  [[ "$stop_launching" == true ]] && break
  run_product "$product" &
  running_pids+=("$!")
  running_products+=("$product")
  if (( ${#running_pids[@]} >= JOBS )); then
    collect_one
  fi
done

while (( ${#running_pids[@]} > 0 )); do
  collect_one
done

if [[ "$stop_launching" == true && "$CONTINUE_ON_ERROR" != true ]]; then
  exit "$first_failure_status"
fi

if [[ "$matrix_status" -eq 0 ]]; then
  echo "Compatibility matrix: OK"
else
  echo "Compatibility matrix: FAILED" >&2
fi
exit "$matrix_status"
