#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
IDF_DIR="${IDF_PATH:-/home/fernando/.espressif/v5.5.7/esp-idf}"
BUILD_CONFIG="${ROOT_DIR}/firmware/build/config"
OUTPUT_DIR="${TMPDIR:-/tmp/opencode}/yz-config-manager-tests"
OUTPUT="${OUTPUT_DIR}/test_config_format"

if [[ ! -f "${BUILD_CONFIG}/sdkconfig.h" ]]; then
    echo "firmware/build/config/sdkconfig.h not found; run idf.py reconfigure first" >&2
    exit 1
fi

mkdir -p "${OUTPUT_DIR}"
gcc \
    -std=c17 \
    -Wall \
    -Wextra \
    -Werror \
    -I"${BUILD_CONFIG}" \
    -I"${ROOT_DIR}/components/config_manager/include" \
    -I"${ROOT_DIR}/components/config_manager/src" \
    -I"${IDF_DIR}/components/esp_common/include" \
    -I"${IDF_DIR}/components/nvs_flash/include" \
    -I"${IDF_DIR}/components/esp_partition/include" \
    "${ROOT_DIR}/components/config_manager/test/test_config_format.c" \
    "${ROOT_DIR}/components/config_manager/src/config_serialization.c" \
    "${ROOT_DIR}/components/config_manager/src/config_validation.c" \
    "${ROOT_DIR}/components/config_manager/src/config_migration.c" \
    -o "${OUTPUT}"

"${OUTPUT}"
