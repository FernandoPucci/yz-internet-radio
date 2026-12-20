#!/usr/bin/env python3
"""Generate the immutable firmware build identifier and its manifest."""

from __future__ import annotations

import argparse
import datetime as dt
import json
import os
import re
import subprocess
from pathlib import Path


COMMIT_RE = re.compile(r"^[0-9a-fA-F]{40}$")
IDENTIFIER_RE = re.compile(r"^[0-9a-f]{7}-\d{8}-\d{9}$")
MODES = {
    "github-actions-official": True,
    "github-actions-validation": False,
    "local-development": False,
}


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser()
    parser.add_argument("--output-header", required=True, type=Path)
    parser.add_argument("--output-manifest", required=True, type=Path)
    return parser.parse_args()


def run_git_head(repo_root: Path) -> str:
    try:
        result = subprocess.run(
            ["git", "-C", str(repo_root), "rev-parse", "HEAD"],
            check=True,
            capture_output=True,
            text=True,
        )
    except (OSError, subprocess.CalledProcessError) as exc:
        raise RuntimeError(
            "Could not determine the source commit. Run the build from a Git "
            "checkout or provide the GitHub Actions version metadata."
        ) from exc

    return result.stdout.strip()


def get_mode() -> str:
    requested = os.environ.get("YZ_FIRMWARE_VERSION_MODE")
    if requested:
        if requested not in MODES:
            raise RuntimeError(
                f"Unsupported YZ_FIRMWARE_VERSION_MODE={requested!r}; "
                f"expected one of {', '.join(sorted(MODES))}"
            )
        return requested

    if (
        os.environ.get("YZ_FIRMWARE_VERSION_COMMIT_SHA", "").strip()
        or os.environ.get("YZ_FIRMWARE_VERSION_MERGED_AT", "").strip()
    ):
        return "github-actions-official"

    if os.environ.get("GITHUB_ACTIONS", "").lower() == "true":
        return "github-actions-validation"

    return "local-development"


def get_commit(repo_root: Path, mode: str) -> str:
    detected = run_git_head(repo_root)
    official_commit = os.environ.get("YZ_FIRMWARE_VERSION_COMMIT_SHA", "").strip()
    legacy_commit = os.environ.get("YZ_FIRMWARE_SOURCE_COMMIT", "").strip()
    merged_at = os.environ.get("YZ_FIRMWARE_VERSION_MERGED_AT", "").strip()
    has_official_metadata = bool(official_commit or merged_at)

    if has_official_metadata:
        if mode != "github-actions-official":
            raise RuntimeError(
                "Official GitHub Actions version metadata cannot be used in "
                f"{mode} mode."
            )
        if not official_commit:
            raise RuntimeError(
                "YZ_FIRMWARE_VERSION_MERGED_AT was provided without "
                "YZ_FIRMWARE_VERSION_COMMIT_SHA."
            )
        if not merged_at:
            raise RuntimeError(
                "YZ_FIRMWARE_VERSION_COMMIT_SHA was provided without "
                "YZ_FIRMWARE_VERSION_MERGED_AT."
            )
        supplied = official_commit
    elif mode == "github-actions-official":
        raise RuntimeError(
            "Official GitHub Actions builds require "
            "YZ_FIRMWARE_VERSION_COMMIT_SHA and "
            "YZ_FIRMWARE_VERSION_MERGED_AT."
        )
    elif mode == "local-development":
        supplied = legacy_commit or detected
    else:
        supplied = legacy_commit or detected

    if not supplied:
        raise RuntimeError(
            "Could not determine the source commit for the firmware build."
        )

    commit = supplied
    if not COMMIT_RE.fullmatch(commit):
        raise RuntimeError(
            f"Invalid source commit {commit!r}; expected a 40-character SHA-1."
        )
    commit = commit.lower()

    if commit != detected.lower():
        raise RuntimeError(
            "The supplied source commit does not match the checked-out HEAD: "
            f"metadata={commit}, checkout={detected.lower()}"
        )

    return commit


def parse_merged_at(value: str) -> int:
    normalized = value.strip()
    if normalized.endswith("Z"):
        normalized = normalized[:-1] + "+00:00"

    try:
        merged_at = dt.datetime.fromisoformat(normalized)
    except ValueError as exc:
        raise RuntimeError(
            "Invalid YZ_FIRMWARE_VERSION_MERGED_AT; expected an ISO-8601 "
            "timestamp supplied by GitHub, for example "
            "2026-12-20T17:00:01.123Z."
        ) from exc

    if merged_at.tzinfo is None:
        raise RuntimeError(
            "YZ_FIRMWARE_VERSION_MERGED_AT must include a timezone."
        )

    merged_at_utc = merged_at.astimezone(dt.timezone.utc)
    return (
        int(merged_at_utc.timestamp()) * 1000
        + merged_at_utc.microsecond // 1000
    )


def now_utc_ms() -> int:
    current = dt.datetime.now(dt.timezone.utc)
    return int(current.timestamp() * 1000)


def previous_epoch_ms(manifest_path: Path) -> int | None:
    if not manifest_path.exists():
        return None
    try:
        previous = json.loads(manifest_path.read_text(encoding="utf-8"))
        value = previous.get("timestamp_epoch_ms")
        return int(value) if value is not None else None
    except (OSError, ValueError, TypeError):
        return None


def format_utc(epoch_ms: int) -> tuple[str, str]:
    current = dt.datetime.fromtimestamp(epoch_ms / 1000, dt.timezone.utc)
    identifier_timestamp = current.strftime("%Y%m%d-%H%M%S") + f"{epoch_ms % 1000:03d}"
    display_timestamp = current.strftime("%Y-%m-%d %H:%M:%S") + (
        f".{epoch_ms % 1000:03d} UTC"
    )
    return identifier_timestamp, display_timestamp


def c_string(value: str) -> str:
    return json.dumps(value, ensure_ascii=True)


def write_atomic(path: Path, content: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_name(f".{path.name}.tmp")
    temporary.write_text(content, encoding="utf-8")
    temporary.replace(path)


def main() -> int:
    args = parse_args()
    repo_root = Path(__file__).resolve().parents[2]
    mode = get_mode()
    commit = get_commit(repo_root, mode)

    merged_at = os.environ.get("YZ_FIRMWARE_VERSION_MERGED_AT", "").strip()
    if mode == "github-actions-official":
        if not merged_at:
            raise RuntimeError(
                "Official GitHub Actions builds require "
                "YZ_FIRMWARE_VERSION_MERGED_AT."
            )
        epoch_ms = parse_merged_at(merged_at)
        timestamp_source = "github.pull_request.merged_at"
    else:
        epoch_ms = now_utc_ms()
        previous = previous_epoch_ms(args.output_manifest)
        if previous is not None and epoch_ms <= previous:
            epoch_ms = previous + 1
        timestamp_source = "build-clock.utc"

    identifier_timestamp, display_timestamp = format_utc(epoch_ms)
    identifier = f"{commit[:7]}-{identifier_timestamp}"
    if not IDENTIFIER_RE.fullmatch(identifier):
        raise RuntimeError(f"Generated invalid firmware identifier: {identifier}")

    official = MODES[mode]
    event_name = os.environ.get("GITHUB_EVENT_NAME", "")
    ref = os.environ.get("GITHUB_REF", "")
    run_id = os.environ.get("GITHUB_RUN_ID", "")
    run_attempt = os.environ.get("GITHUB_RUN_ATTEMPT", "")

    header = f"""#ifndef FIRMWARE_VERSION_GENERATED_H
#define FIRMWARE_VERSION_GENERATED_H

#define FIRMWARE_VERSION_IDENTIFIER {c_string(identifier)}
#define FIRMWARE_VERSION_SOURCE_COMMIT {c_string(commit)}
#define FIRMWARE_VERSION_BUILD_UTC {c_string(display_timestamp)}
#define FIRMWARE_VERSION_BUILD_MODE {c_string(mode)}
#define FIRMWARE_VERSION_IS_OFFICIAL {1 if official else 0}

#endif
"""

    manifest = {
        "identifier": identifier,
        "source_commit": commit,
        "source_commit_short": commit[:7],
        "timestamp_epoch_ms": epoch_ms,
        "build_utc": display_timestamp,
        "merged_at": merged_at,
        "timestamp_source": timestamp_source,
        "mode": mode,
        "official": official,
        "github": {
            "event": event_name,
            "ref": ref,
            "run_id": run_id,
            "run_attempt": run_attempt,
        },
    }

    write_atomic(args.output_header, header)
    write_atomic(
        args.output_manifest,
        json.dumps(manifest, indent=2, ensure_ascii=False) + "\n",
    )
    print(
        f"firmware_version={identifier} mode={mode} "
        f"source_commit={commit} build_utc={display_timestamp}"
    )
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except RuntimeError as error:
        print(f"firmware version generation failed: {error}", flush=True)
        raise SystemExit(1)
