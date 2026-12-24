#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
IDF_DIR="${IDF_PATH:-/home/fernando/.espressif/v5.5.7/esp-idf}"
OUTPUT_DIR="${TMPDIR:-/tmp}/yz-stream-transport-tests"
ICY_OUTPUT="${OUTPUT_DIR}/test_stream_transport_icy"
IDLE_OUTPUT="${OUTPUT_DIR}/test_stream_transport_idle"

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
    -o "${ICY_OUTPUT}"

"${ICY_OUTPUT}"

gcc \
    -std=c17 \
    -Wall \
    -Wextra \
    -Werror \
    -I"${ROOT_DIR}/components/stream_transport/include" \
    "${ROOT_DIR}/components/stream_transport/test/test_stream_transport_idle.c" \
    "${ROOT_DIR}/components/stream_transport/src/stream_transport_idle.c" \
    -o "${IDLE_OUTPUT}"

"${IDLE_OUTPUT}"

python3 \
    "${ROOT_DIR}/components/stream_transport/test/test_stream_transport_sync_model.py"

python3 \
    "${ROOT_DIR}/components/stream_transport/test/test_stream_transport_uri.py"

echo "stream_transport URI resolver host tests: ok"
echo "stream_transport ICY host tests: ok"
echo "stream_transport idle timeout host tests: ok"
