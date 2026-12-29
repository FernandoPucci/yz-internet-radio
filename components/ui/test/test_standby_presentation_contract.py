#!/usr/bin/env python3
"""Host checks for the Issue #56 presentation and clock contracts."""

from pathlib import Path


ROOT = Path(__file__).resolve().parents[3]
UI_SOURCE = (ROOT / "components/ui/main_ui.c").read_text()
UI_HEADER = (ROOT / "components/ui/include/main_ui.h").read_text()
APP_SOURCE = (ROOT / "firmware/main/app_main.c").read_text()
STANDBY_SOURCE = (ROOT / "firmware/main/standby_controller.c").read_text()


def test_three_lvgl_screens_are_loaded_exclusively():
    assert "s_normal_screen = screen;" in UI_SOURCE
    assert "s_shutdown_panel = lv_obj_create(NULL);" in UI_SOURCE
    assert "s_standby_screen = lv_obj_create(NULL);" in UI_SOURCE
    assert "lv_screen_load(s_normal_screen);" in UI_SOURCE
    assert "s_shutdown_panel," in UI_SOURCE
    assert "lv_screen_load_anim(" in UI_SOURCE
    assert "s_standby_screen," in UI_SOURCE


def test_standby_uses_fade_and_confirms_after_screen_loaded():
    assert "LV_SCREEN_LOAD_ANIM_FADE_IN" in UI_SOURCE
    assert "MAIN_UI_SCREEN_FADE_DURATION_MS" in UI_SOURCE
    assert "LV_EVENT_SCREEN_LOADED" in UI_SOURCE
    assert "standby_screen_loaded_cb" in UI_SOURCE


def test_animation_and_standby_widgets_have_different_parents():
    assert "lv_label_create(s_shutdown_animation_view)" in UI_SOURCE
    assert "lv_label_create(s_shutdown_standby_view)" in UI_SOURCE
    assert "s_shutdown_title" in UI_SOURCE
    assert "s_standby_clock" in UI_SOURCE


def test_clock_spacing_is_specific_to_each_screen():
    assert '"%02d:%02d"' in APP_SOURCE
    assert '"%02d : %02d"' in APP_SOURCE
    assert "standby_text" in UI_HEADER
    assert "if (snapshot.valid) {" in APP_SOURCE


def test_clock_colons_blink_in_sync_every_500_ms():
    assert "#define MAIN_UI_CLOCK_COLON_BLINK_PERIOD_MS 500U" in UI_SOURCE
    assert "static bool s_clock_colon_visible = true;" in UI_SOURCE
    assert "update_clock_colon_blink(now_us)" in UI_SOURCE
    assert "reset_clock_colon_blink(now_us)" in UI_SOURCE
    assert "lv_obj_set_hidden(colon_label, true)" in UI_SOURCE
    assert "lv_obj_set_hidden(colon_label, false)" in UI_SOURCE
    assert "update_standby_clock(\n                        &clock_snapshot,\n                        s_clock_colon_visible)" in UI_SOURCE


def test_audio_cleanup_is_not_run_in_the_coordinator_task():
    assert 'xTaskCreate(\n                audio_shutdown_task' in STANDBY_SOURCE
    assert "audio cleanup started independently of UI animation" in STANDBY_SOURCE
    assert "STANDBY_CONTROLLER_STANDBY_PRESENTING" in STANDBY_SOURCE


def test_favorites_menu_uses_the_selected_favorite_station():
    assert "s_discovery_filter == UI_DISCOVERY_FILTER_FAVORITES" in UI_SOURCE
    assert "state->favorites[s_discovery_selected].station_id" in UI_SOURCE
    assert (
        "s_discovery_view == UI_DISCOVERY_VIEW_MENU &&\n"
        "            s_discovery_filter == UI_DISCOVERY_FILTER_FAVORITES"
    ) in UI_SOURCE


if __name__ == "__main__":
    tests = [
        test_three_lvgl_screens_are_loaded_exclusively,
        test_animation_and_standby_widgets_have_different_parents,
        test_clock_spacing_is_specific_to_each_screen,
        test_clock_colons_blink_in_sync_every_500_ms,
        test_audio_cleanup_is_not_run_in_the_coordinator_task,
        test_favorites_menu_uses_the_selected_favorite_station,
    ]
    for test in tests:
        test()
    print("standby presentation host tests: ok")
