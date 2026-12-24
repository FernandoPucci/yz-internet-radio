#!/usr/bin/env python3
"""Host checks for the bitrate presentation contract."""

from pathlib import Path


ROOT = Path(__file__).resolve().parents[3]
SOURCE = (ROOT / "components/ui/main_ui.c").read_text()


def format_bitrate(bitrate_bps, format_valid):
    if format_valid and bitrate_bps > 0:
        return f"{bitrate_bps // 1000}.{(bitrate_bps % 1000) // 10:02d} kbps"
    return "indisponivel"


def test_common_bitrates_use_integer_kbps_conversion():
    assert format_bitrate(128000, True) == "128.00 kbps"
    assert format_bitrate(96000, True) == "96.00 kbps"
    assert format_bitrate(192000, True) == "192.00 kbps"
    assert format_bitrate(128500, True) == "128.50 kbps"


def test_invalid_and_zero_bitrates_are_unavailable():
    assert format_bitrate(0, True) == "indisponivel"
    assert format_bitrate(128000, False) == "indisponivel"


def test_source_contract_uses_kbps_and_integer_division():
    assert '"%lu.%02lu kbps"' in SOURCE
    assert "audio->audio_bitrate_bps / 1000U" in SOURCE
    assert "(audio->audio_bitrate_bps % 1000U) / 10U" in SOURCE
    assert '"indisponivel");' in SOURCE


def test_ui_polling_period_is_one_second():
    assert "#define MAIN_UI_DIAGNOSTIC_UPDATE_PERIOD_MS 100U" in SOURCE
    assert "#define MAIN_UI_BITRATE_UPDATE_PERIOD_MS 1000U" in SOURCE
    assert (
        "now_us >= next_bitrate_refresh_us"
        in SOURCE
    )
    assert "bitrate_available != s_audio_bitrate_available" in SOURCE
    assert "esp_timer_get_time()" in SOURCE
    assert "pdMS_TO_TICKS(MAIN_UI_DIAGNOSTIC_UPDATE_PERIOD_MS)" in SOURCE


if __name__ == "__main__":
    tests = [
        test_common_bitrates_use_integer_kbps_conversion,
        test_invalid_and_zero_bitrates_are_unavailable,
        test_source_contract_uses_kbps_and_integer_division,
        test_ui_polling_period_is_one_second,
    ]
    for test in tests:
        test()
    print("ui bitrate host tests: ok")
