#!/usr/bin/env python3
"""Host-level contract checks for the platform-specific TimeService."""

from pathlib import Path


ROOT = Path(__file__).resolve().parents[3]
SOURCE = (ROOT / "components/time_service/src/time_service.c").read_text()
HEADER = (ROOT / "components/time_service/include/time_service/time_service.h").read_text()
UI_SOURCE = (ROOT / "components/ui/main_ui.c").read_text()
DEFAULTS = (ROOT / "firmware/sdkconfig.defaults").read_text()


def test_default_timezone_and_ntp_servers_are_centralized():
    assert 'config->timezone_id = "America/Sao_Paulo";' in SOURCE
    assert 'config->ntp_servers[0] = "a.ntp.br";' in SOURCE
    assert 'config->ntp_servers[1] = "b.ntp.br";' in SOURCE
    assert 'config->ntp_servers[2] = "c.ntp.br";' in SOURCE
    assert 'config->ntp_servers[3] = "pool.ntp.org";' in SOURCE
    assert 'CONFIG_LWIP_SNTP_MAX_SERVERS=4' in DEFAULTS


def test_timezone_mapping_and_sntp_lifecycle_are_owned_by_service():
    assert '.id = "America/Sao_Paulo"' in SOURCE
    assert '.posix_rule = "BRT3"' in SOURCE
    assert "setenv(\"TZ\"" in SOURCE
    assert "tzset();" in SOURCE
    assert "esp_netif_sntp_init(&config)" in SOURCE
    assert "esp_netif_sntp_start()" in SOURCE
    assert "esp_netif_sntp_deinit()" in SOURCE
    assert "time_service_notify_network_event" in HEADER


def test_clock_contract_is_minute_aligned_and_starts_unknown():
    assert 'lv_label_set_text(s_clock, "--");' in UI_SOURCE
    assert 'lv_label_set_text(s_clock_colon, ":");' in UI_SOURCE
    assert 'lv_label_set_text(s_clock_minutes, "--");' in UI_SOURCE
    assert "LV_ALIGN_TOP_LEFT" in UI_SOURCE
    assert "lvgl_port_lock(100)" in UI_SOURCE
    assert "next_minute_monotonic_us" in SOURCE
    assert "TIME_SERVICE_INVALID_RETRY_US" in SOURCE
    assert "lv_timer_create" not in UI_SOURCE


if __name__ == "__main__":
    for test in (
        test_default_timezone_and_ntp_servers_are_centralized,
        test_timezone_mapping_and_sntp_lifecycle_are_owned_by_service,
        test_clock_contract_is_minute_aligned_and_starts_unknown,
    ):
        test()
    print("time service host tests: ok")
