#!/usr/bin/env bash

set -Eeuo pipefail

usage() {
  cat <<'EOF'
Usage:
  ci/build-package.sh --product PRODUCT --manifest FILE --project-dir DIR \
    --supla-device-dir DIR --output-root DIR [options]

Required arguments:
  --product NAME             Product name from the manifest.
  --manifest FILE            Manifest in the tools checkout.
  --project-dir DIR          Producer repository checkout.
  --supla-device-dir DIR     supla-device repository checkout.
  --output-root DIR          External directory for build and package output.

Options:
  --profile PROFILE          debug, release, or release_logs (default: release).
  --version VERSION          Package version or auto (default: auto).
  --idf-path DIR             ESP-IDF checkout; otherwise use IDF_PATH or PATH.
  --expected-tools-commit SHA
                             Require this exact tools checkout commit.
  --expected-project-commit SHA
                             Require this exact producer checkout commit.
  --expected-supla-commit SHA
                             Require this exact supla-device checkout commit.
  --expected-idf-commit SHA  Require this exact ESP-IDF checkout commit.
  --dry-run                  Validate and print every operation without building.
  -h, --help                Show this help.

The script assumes that CI has already checked out the producer, this toolkit,
and supla-device.  It never clones, fetches, modifies, or cleans a checkout.
EOF
}

fail() {
  echo "ci/build-package.sh: $*" >&2
  exit 2
}

require_value() {
  if [[ -z "${2:-}" ]]; then
    fail "$1 requires a value"
  fi
}

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
TOOLS_DIR="$(cd -- "$SCRIPT_DIR/.." && pwd)"
PRODUCT=""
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
DRY_RUN=false

while [[ $# -gt 0 ]]; do
  case "$1" in
    --product)
      require_value "$1" "${2:-}"
      PRODUCT="$2"
      shift 2
      ;;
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

[[ -n "$PRODUCT" ]] || fail "--product is required"
[[ -n "$MANIFEST" ]] || fail "--manifest is required"
[[ -n "$PROJECT_DIR" ]] || fail "--project-dir is required"
[[ -n "$SUPLA_DEVICE_DIR" ]] || fail "--supla-device-dir is required"
[[ -n "$OUTPUT_ROOT" ]] || fail "--output-root is required"

MANIFEST="$(cd -- "$(dirname -- "$MANIFEST")" && pwd)/$(basename -- "$MANIFEST")"
PROJECT_DIR="$(cd -- "$PROJECT_DIR" 2>/dev/null && pwd)" || fail "producer checkout does not exist: $PROJECT_DIR"
SUPLA_DEVICE_DIR="$(cd -- "$SUPLA_DEVICE_DIR" 2>/dev/null && pwd)" || fail "supla-device checkout does not exist: $SUPLA_DEVICE_DIR"
OUTPUT_ROOT="$(realpath -m -- "$OUTPUT_ROOT")"
BUILD_OUTPUT_DIR="$OUTPUT_ROOT/build"
PACKAGE_OUTPUT_DIR="$OUTPUT_ROOT/package"
TOOL="$TOOLS_DIR/bin/supla-idf"

[[ -x "$TOOL" ]] || fail "toolkit CLI is not executable: $TOOL"
[[ -f "$MANIFEST" ]] || fail "manifest does not exist: $MANIFEST"

git_commit() {
  local directory="$1"
  local label="$2"
  local expected="$3"
  local actual
  actual="$(git -C "$directory" rev-parse --verify HEAD 2>/dev/null)" || \
    fail "$label is not a Git checkout: $directory"
  if [[ -n "$expected" && "$actual" != "$expected" ]]; then
    fail "$label commit is $actual, expected $expected"
  fi
  echo "$label commit: $actual"
}

echo "tools checkout: $TOOLS_DIR"
git_commit "$TOOLS_DIR" "tools" "$EXPECTED_TOOLS_COMMIT"
git_commit "$PROJECT_DIR" "producer" "$EXPECTED_PROJECT_COMMIT"
git_commit "$SUPLA_DEVICE_DIR" "supla-device" "$EXPECTED_SUPLA_COMMIT"

export SUPLA_DEVICE_PATH="$SUPLA_DEVICE_DIR"
if [[ -n "$IDF_PATH_ARG" ]]; then
  IDF_PATH="$(cd -- "$IDF_PATH_ARG" 2>/dev/null && pwd)" || fail "ESP-IDF checkout does not exist: $IDF_PATH_ARG"
  export IDF_PATH
fi
if [[ -n "$EXPECTED_IDF_COMMIT" ]]; then
  [[ -n "${IDF_PATH:-}" ]] || fail "--expected-idf-commit requires IDF_PATH or --idf-path"
  git_commit "$IDF_PATH" "ESP-IDF" "$EXPECTED_IDF_COMMIT"
fi

MANIFEST_ARGS=(
  --manifest "$MANIFEST"
  --project-dir "$PROJECT_DIR"
)
COMMON_ARGS=(
  "${MANIFEST_ARGS[@]}"
  --supla-device-dir "$SUPLA_DEVICE_DIR"
)

echo "validating manifest"
"$TOOL" manifest validate "${MANIFEST_ARGS[@]}"

echo "running unified source, certificate, and partition checks: $PRODUCT"
"$TOOL" check "$PRODUCT" --manifest "$MANIFEST" --project-dir "$PROJECT_DIR"

echo "linting sdkconfig profile: $PROFILE"
"$TOOL" sdkconfig lint "$PRODUCT" "${MANIFEST_ARGS[@]}" --profile "$PROFILE"

if [[ "$VERSION" == "auto" ]]; then
  echo "resolving package version: auto"
  "$TOOL" version resolve "$PRODUCT" "${COMMON_ARGS[@]}" --json
else
  echo "using explicit package version: $VERSION"
fi

BUILD_ARGS=(
  build "$PRODUCT"
  "${COMMON_ARGS[@]}"
  --output-dir "$BUILD_OUTPUT_DIR"
  --profile "$PROFILE"
)
if [[ -n "$IDF_PATH_ARG" ]]; then
  BUILD_ARGS+=(--idf-path "$IDF_PATH")
fi
if [[ "$DRY_RUN" == true ]]; then
  BUILD_ARGS+=(--dry-run)
fi

echo "building product: $PRODUCT"
"$TOOL" "${BUILD_ARGS[@]}"

PACKAGE_ARGS=(
  package "$PRODUCT"
  "${COMMON_ARGS[@]}"
  --build-output-dir "$BUILD_OUTPUT_DIR"
  --output-dir "$PACKAGE_OUTPUT_DIR"
  --version "$VERSION"
  --profile "$PROFILE"
)
if [[ "$DRY_RUN" == true && ! -f "$BUILD_OUTPUT_DIR/sdkconfig" && ! -f "$BUILD_OUTPUT_DIR/build/sdkconfig" ]]; then
  echo "packaging product: $PRODUCT (skipped: dry-run produced no build artifacts)"
  echo "CI dry-run: OK"
  exit 0
fi
if [[ "$DRY_RUN" == true ]]; then
  PACKAGE_ARGS+=(--dry-run)
fi

echo "packaging product: $PRODUCT"
"$TOOL" "${PACKAGE_ARGS[@]}"

if [[ "$DRY_RUN" == true ]]; then
  echo "CI dry-run: OK"
  exit 0
fi

mapfile -t archives < <(find "$PACKAGE_OUTPUT_DIR" -maxdepth 1 -type f -name '*.zip' -print | sort)
[[ "${#archives[@]}" -eq 2 ]] || fail "expected two package archives in $PACKAGE_OUTPUT_DIR"
for archive in "${archives[@]}"; do
  echo "verifying package: $archive"
  "$TOOL" verify-package "$archive" --product "$PRODUCT" --profile "$PROFILE"
done

echo "CI build and package: OK"
echo "artifacts: $PACKAGE_OUTPUT_DIR"
