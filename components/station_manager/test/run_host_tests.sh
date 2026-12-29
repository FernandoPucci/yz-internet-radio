#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
IDF_DIR="${IDF_PATH:-/home/fernando/.espressif/v5.5.7/esp-idf}"
BUILD_CONFIG="${ROOT_DIR}/firmware/build/config"
OUTPUT_DIR="${TMPDIR:-/tmp/opencode}/yz-station-manager-tests"
OUTPUT="${OUTPUT_DIR}/test_station_manager"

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
    -DSTATION_MANAGER_HOST_TEST \
    -I"${BUILD_CONFIG}" \
    -I"${IDF_DIR}/components/esp_common/include" \
    -I"${ROOT_DIR}/components/station_manager/include" \
    -I"${ROOT_DIR}/components/station_manager/src" \
    "${ROOT_DIR}/components/station_manager/test/test_station_manager.c" \
    "${ROOT_DIR}/components/station_manager/src/station_factory.c" \
    "${ROOT_DIR}/components/station_manager/src/station_manager.c" \
    -pthread \
    -o "${OUTPUT}"

"${OUTPUT}"
