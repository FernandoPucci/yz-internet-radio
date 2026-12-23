#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
IDF_DIR="${IDF_PATH:-/home/fernando/.espressif/v5.5.7/esp-idf}"
OUTPUT_DIR="${TMPDIR:-/tmp/opencode}/yz-stream-transport-tests"
OUTPUT="${OUTPUT_DIR}/test_stream_transport_icy"

mkdir -p "${OUTPUT_DIR}"
gcc \
    -std=c17 \
    -Wall \
    -Wextra \
    -Werror \
    -I"${ROOT_DIR}/firmware/build/config" \
    -I"${IDF_DIR}/components/esp_common/include" \
    -I"${ROOT_DIR}/components/stream_transport/include" \
    "${ROOT_DIR}/components/stream_transport/test/test_stream_transport_icy.c" \
    "${ROOT_DIR}/components/stream_transport/src/stream_transport_icy.c" \
    -o "${OUTPUT}"

"${OUTPUT}"
echo "stream_transport ICY host tests: ok"
