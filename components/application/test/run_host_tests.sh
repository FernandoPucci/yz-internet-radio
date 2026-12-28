#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
IDF_DIR="${IDF_PATH:-/home/fernando/.espressif/v5.5.7/esp-idf}"
BUILD_CONFIG="${ROOT_DIR}/firmware/build/config"
TEST_DIR="${ROOT_DIR}/components/application/test"
OUTPUT_DIR="${TMPDIR:-/tmp/opencode}/yz-application-tests"
OUTPUT="${OUTPUT_DIR}/test_application_controller"
DISCOVERY_OUTPUT="${OUTPUT_DIR}/test_application_discovery"
CATALOG_OUTPUT="${OUTPUT_DIR}/test_application_catalog"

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
    -I"${TEST_DIR}/host_stubs" \
    -I"${BUILD_CONFIG}" \
    -I"${IDF_DIR}/components/esp_common/include" \
    -I"${ROOT_DIR}/components/application/include" \
    -I"${ROOT_DIR}/components/station_manager/include" \
    -I"${ROOT_DIR}/components/station_manager/src" \
    "${TEST_DIR}/test_application_controller.c" \
    "${ROOT_DIR}/components/application/application_controller.c" \
    "${ROOT_DIR}/components/station_manager/src/station_manager.c" \
    "${ROOT_DIR}/components/station_manager/src/station_factory.c" \
    "${TEST_DIR}/host_freertos.c" \
    -pthread \
    -o "${OUTPUT}"

"${OUTPUT}"
gcc \
    -std=c17 \
    -Wall \
    -Wextra \
    -Werror \
    -D_GNU_SOURCE \
    -DSTATION_MANAGER_HOST_TEST \
    -I"${TEST_DIR}/host_stubs" \
    -I"${BUILD_CONFIG}" \
    -I"${IDF_DIR}/components/esp_common/include" \
    -I"${ROOT_DIR}/components/application/include" \
    -I"${ROOT_DIR}/components/station_manager/include" \
    -I"${ROOT_DIR}/components/station_manager/src" \
    "${TEST_DIR}/test_application_discovery.c" \
    "${ROOT_DIR}/components/application/application_controller.c" \
    "${ROOT_DIR}/components/station_manager/src/station_manager.c" \
    "${ROOT_DIR}/components/station_manager/src/station_factory.c" \
    "${TEST_DIR}/host_freertos.c" \
    -pthread \
    -o "${DISCOVERY_OUTPUT}"

"${DISCOVERY_OUTPUT}"
gcc \
    -std=c17 \
    -Wall \
    -Wextra \
    -Werror \
    -D_GNU_SOURCE \
    -DSTATION_MANAGER_HOST_TEST \
    -I"${TEST_DIR}/host_stubs" \
    -I"${BUILD_CONFIG}" \
    -I"${IDF_DIR}/components/esp_common/include" \
    -I"${ROOT_DIR}/components/application/include" \
    -I"${ROOT_DIR}/components/station_manager/include" \
    -I"${ROOT_DIR}/components/station_manager/src" \
    "${TEST_DIR}/test_application_catalog.c" \
    "${ROOT_DIR}/components/application/application_controller.c" \
    "${ROOT_DIR}/components/station_manager/src/station_manager.c" \
    "${ROOT_DIR}/components/station_manager/src/station_factory.c" \
    "${TEST_DIR}/host_freertos.c" \
    -pthread \
    -o "${CATALOG_OUTPUT}"

"${CATALOG_OUTPUT}"
python3 "${TEST_DIR}/test_request_identity_contract.py"
