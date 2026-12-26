#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
IDF_DIR="${IDF_PATH:-/home/fernando/.espressif/v5.5.7/esp-idf}"
BUILD_CONFIG="${ROOT_DIR}/firmware/build/config"
OUTPUT_DIR="${TMPDIR:-/tmp/opencode}/yz-station-storage-tests"
OUTPUT="${OUTPUT_DIR}/test_station_storage"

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
    -D_GNU_SOURCE \
    -DSTATION_MANAGER_HOST_TEST \
    -DSTATION_STORAGE_HOST_TEST \
    -I"${BUILD_CONFIG}" \
    -I"${IDF_DIR}/components/esp_common/include" \
    -I"${IDF_DIR}/components/json/cJSON" \
    -I"${ROOT_DIR}/components/station_manager/include" \
    -I"${ROOT_DIR}/components/station_manager/src" \
    -I"${ROOT_DIR}/components/station_storage/include" \
    -I"${ROOT_DIR}/components/station_storage/src" \
    "${ROOT_DIR}/components/station_storage/test/test_station_storage.c" \
    "${ROOT_DIR}/components/station_storage/src/station_storage.c" \
    "${ROOT_DIR}/components/station_storage/src/station_storage_codec.c" \
    "${ROOT_DIR}/components/station_manager/src/station_manager.c" \
    "${ROOT_DIR}/components/station_manager/src/station_factory.c" \
    "${IDF_DIR}/components/json/cJSON/cJSON.c" \
    -pthread \
    -o "${OUTPUT}"

"${OUTPUT}"
