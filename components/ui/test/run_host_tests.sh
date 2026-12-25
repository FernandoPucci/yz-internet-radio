#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"

python3 "${ROOT_DIR}/components/ui/test/test_bitrate_format.py"
python3 "${ROOT_DIR}/components/ui/test/test_standby_presentation_contract.py"
