#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
IDF_DIR="${IDF_PATH:-/home/fernando/.espressif/v5.5.7/esp-idf}"
BUILD_CONFIG="${ROOT_DIR}/firmware/build/config"
OUTPUT_DIR="${TMPDIR:-/tmp/opencode}/yz-bmp280-tests"
OUTPUT="${OUTPUT_DIR}/test_bmp280_compensation"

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
    -I"${IDF_DIR}/components/esp_common/include" \
    -I"${ROOT_DIR}/components/bmp280/src" \
    "${ROOT_DIR}/components/bmp280/test/test_bmp280_compensation.c" \
    "${ROOT_DIR}/components/bmp280/src/bmp280_compensation.c" \
    -lm \
    -o "${OUTPUT}"

"${OUTPUT}"
echo "bmp280 compensation host tests: ok"
