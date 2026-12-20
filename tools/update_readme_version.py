#!/usr/bin/env python3
"""Update only the generated firmware version section in README.md."""

from __future__ import annotations

import argparse
import json
import re
from pathlib import Path


START = "<!-- FIRMWARE_VERSION_START -->"
END = "<!-- FIRMWARE_VERSION_END -->"
IDENTIFIER_RE = re.compile(r"^[0-9a-f]{7}-\d{8}-\d{9}$")


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser()
    parser.add_argument("--readme", required=True, type=Path)
    parser.add_argument("--manifest", required=True, type=Path)
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    manifest = json.loads(args.manifest.read_text(encoding="utf-8"))

    if manifest.get("mode") != "github-actions-official" or not manifest.get("official"):
        raise SystemExit("README publication requires an official build manifest")

    identifier = manifest.get("identifier", "")
    source_commit = manifest.get("source_commit", "")
    build_utc = manifest.get("build_utc", "")
    if not IDENTIFIER_RE.fullmatch(identifier):
        raise SystemExit(f"Invalid firmware identifier in manifest: {identifier!r}")
    if not re.fullmatch(r"[0-9a-f]{40}", source_commit):
        raise SystemExit("Invalid source commit in manifest")
    if not build_utc.endswith(" UTC"):
        raise SystemExit("Manifest build timestamp is not explicitly UTC")

    section = f"""{START}
## Versão atual do firmware

`{identifier}`

- **Commit:** `{source_commit[:7]}`
- **Build:** `{build_utc}`

Última versão oficial gerada para a branch principal. O identificador
corresponde ao commit de origem usado para compilar o firmware; uma atualização
posterior desta seção pode estar em um commit de documentação diferente.
{END}"""

    readme = args.readme.read_text(encoding="utf-8")
    start = readme.find(START)
    end = readme.find(END)
    if start < 0 or end < 0 or end < start:
        raise SystemExit("README version markers were not found or are invalid")
    end += len(END)

    updated = readme[:start] + section + readme[end:]
    args.readme.write_text(updated, encoding="utf-8")
    print(f"README updated to firmware version {identifier}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
