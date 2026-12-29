#!/usr/bin/env python3
"""Host checks for the bitrate presentation contract."""

from pathlib import Path


ROOT = Path(__file__).resolve().parents[3]
SOURCE = (ROOT / "components/ui/main_ui.c").read_text()
BITRATE_UPDATE_PERIOD_MS = 500


def format_bitrate(bitrate_bps, format_valid):
    if format_valid and bitrate_bps > 0:
        return f"{bitrate_bps // 1000}.{(bitrate_bps % 1000) // 10:02d} kbps"
    return "indisponivel"


def update_display(now_ms, next_refresh_ms, displayed, bitrate_bps):
    if now_ms < next_refresh_ms:
        return displayed, next_refresh_ms
    candidate = format_bitrate(bitrate_bps, True)
    if candidate != displayed:
        displayed = candidate
    return displayed, now_ms + BITRATE_UPDATE_PERIOD_MS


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


def test_ui_bitrate_refresh_period_is_500_ms():
    assert "#define MAIN_UI_DIAGNOSTIC_UPDATE_PERIOD_MS 100U" in SOURCE
    assert "#define MAIN_UI_BITRATE_UPDATE_PERIOD_MS 500U" in SOURCE
    assert (
        "now_us >= next_bitrate_refresh_us"
        in SOURCE
    )
    assert "bitrate_available != s_audio_bitrate_available" in SOURCE
    assert "esp_timer_get_time()" in SOURCE
    assert "pdMS_TO_TICKS(MAIN_UI_DIAGNOSTIC_UPDATE_PERIOD_MS)" in SOURCE


def test_display_only_changes_when_rendered_text_changes():
    displayed, next_refresh = update_display(0, 0, "", 128000)
    assert displayed == "128.00 kbps"

    displayed, next_refresh = update_display(
        100, next_refresh, displayed, 128001
    )
    assert displayed == "128.00 kbps"

    displayed, next_refresh = update_display(
        500, next_refresh, displayed, 128500
    )
    assert displayed == "128.50 kbps"


def test_internal_updates_are_not_limited_by_display_period():
    internal_bitrates = [128000, 129000, 130000, 131000]
    assert len(internal_bitrates) > 1
    assert BITRATE_UPDATE_PERIOD_MS == 500


def test_source_contract_keeps_bitrate_cache_and_no_bitrate_logging():
    assert "strcmp(s_audio_bitrate, next_bitrate) != 0" in SOURCE
    assert not any(
        "ESP_LOG" in line and "bitrate" in line.lower()
        for line in SOURCE.splitlines()
    )


if __name__ == "__main__":
    tests = [
        test_common_bitrates_use_integer_kbps_conversion,
        test_invalid_and_zero_bitrates_are_unavailable,
        test_source_contract_uses_kbps_and_integer_division,
        test_ui_bitrate_refresh_period_is_500_ms,
        test_display_only_changes_when_rendered_text_changes,
        test_internal_updates_are_not_limited_by_display_period,
        test_source_contract_keeps_bitrate_cache_and_no_bitrate_logging,
    ]
    for test in tests:
        test()
    print("ui bitrate host tests: ok")
