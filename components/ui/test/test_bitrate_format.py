#!/usr/bin/env python3
"""Host checks for the bitrate presentation contract."""

from pathlib import Path


ROOT = Path(__file__).resolve().parents[3]
SOURCE = (ROOT / "components/ui/main_ui.c").read_text()


def format_bitrate(bitrate_bps, format_valid):
    if format_valid and bitrate_bps > 0:
        return f"{bitrate_bps // 1000} kbps"
    return "indisponivel"


def test_common_bitrates_use_integer_kbps_conversion():
    assert format_bitrate(128000, True) == "128 kbps"
    assert format_bitrate(96000, True) == "96 kbps"
    assert format_bitrate(192000, True) == "192 kbps"


def test_invalid_and_zero_bitrates_are_unavailable():
    assert format_bitrate(0, True) == "indisponivel"
    assert format_bitrate(128000, False) == "indisponivel"


def test_source_contract_uses_kbps_and_integer_division():
    assert '"%lu kbps"' in SOURCE
    assert "audio->audio_bitrate_bps / 1000U" in SOURCE
    assert 'snprintf(bitrate, sizeof(bitrate), "indisponivel")' in SOURCE


if __name__ == "__main__":
    tests = [
        test_common_bitrates_use_integer_kbps_conversion,
        test_invalid_and_zero_bitrates_are_unavailable,
        test_source_contract_uses_kbps_and_integer_division,
    ]
    for test in tests:
        test()
    print("ui bitrate host tests: ok")
