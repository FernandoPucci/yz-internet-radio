#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"

python3 "${ROOT_DIR}/components/audio_engine/test/test_audio_engine_format.py"
