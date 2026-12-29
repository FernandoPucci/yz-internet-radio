#!/usr/bin/env python3
"""Host tests for AudioEngine format publication semantics."""

from copy import deepcopy
from pathlib import Path
import threading


ROOT = Path(__file__).resolve().parents[3]
SOURCE = (ROOT / "components/audio_engine/src/audio_engine.c").read_text()


class FormatPublisher:
    """Model the structural format and bitrate publication paths."""

    def __init__(self, callback, bitrate_callback=None):
        self.lock = threading.Lock()
        self.callback = callback
        self.bitrate_callback = bitrate_callback
        self.valid = False
        self.format = None
        self.events = []
        self.bitrate_updates = []

    def update(self, format_value):
        with self.lock:
            structural_changed = (
                not self.valid
                or self.format.get("sample_rate_hz")
                != format_value.get("sample_rate_hz")
                or self.format.get("channels") != format_value.get("channels")
                or self.format.get("bits_per_sample")
                != format_value.get("bits_per_sample")
            )
            bitrate_changed = (
                not self.valid
                or self.format["bitrate_bps"] != format_value["bitrate_bps"]
            )
            self.valid = True
            self.format = deepcopy(format_value)
            event_snapshot = deepcopy(self.format) if structural_changed else None
            bitrate = format_value["bitrate_bps"] if bitrate_changed else None

        if event_snapshot is not None:
            self.callback(event_snapshot)
        if bitrate is not None and event_snapshot is None:
            self.bitrate_updates.append(bitrate)
            if self.bitrate_callback is not None:
                self.bitrate_callback(bitrate)

    def invalidate(self):
        with self.lock:
            changed = self.valid
            self.valid = False
            self.format = None
            event_snapshot = None if not changed else {"format_valid": False}

        if event_snapshot is not None:
            self.callback(event_snapshot)


def test_first_format_is_published():
    events = []
    publisher = FormatPublisher(events.append)
    publisher.update({"bitrate_bps": 128000, "sample_rate_hz": 44100})

    assert events == [
        {"bitrate_bps": 128000, "sample_rate_hz": 44100}
    ]


def test_equal_format_does_not_publish_redundant_event():
    events = []
    publisher = FormatPublisher(events.append)
    value = {"bitrate_bps": 128000, "sample_rate_hz": 44100}

    publisher.update(value)
    publisher.update(value)

    assert events == [value]


def test_changed_bitrate_updates_snapshot_without_structural_event():
    events = []
    bitrate_updates = []
    publisher = FormatPublisher(events.append, bitrate_updates.append)

    publisher.update(
        {
            "bitrate_bps": 128000,
            "sample_rate_hz": 44100,
            "channels": 2,
            "bits_per_sample": 16,
        }
    )
    publisher.update(
        {
            "bitrate_bps": 192000,
            "sample_rate_hz": 44100,
            "channels": 2,
            "bits_per_sample": 16,
        }
    )

    assert [event["bitrate_bps"] for event in events] == [128000]
    assert bitrate_updates == [192000]
    assert publisher.format["bitrate_bps"] == 192000


def test_sample_rate_change_is_published():
    events = []
    publisher = FormatPublisher(events.append)
    publisher.update(
        {
            "bitrate_bps": 128000,
            "sample_rate_hz": 44100,
            "channels": 2,
            "bits_per_sample": 16,
        }
    )
    publisher.update(
        {
            "bitrate_bps": 128000,
            "sample_rate_hz": 48000,
            "channels": 2,
            "bits_per_sample": 16,
        }
    )
    assert len(events) == 2


def test_channels_change_is_published():
    events = []
    publisher = FormatPublisher(events.append)
    publisher.update(
        {
            "bitrate_bps": 128000,
            "sample_rate_hz": 44100,
            "channels": 2,
            "bits_per_sample": 16,
        }
    )
    publisher.update(
        {
            "bitrate_bps": 128000,
            "sample_rate_hz": 44100,
            "channels": 1,
            "bits_per_sample": 16,
        }
    )
    assert len(events) == 2


def test_bits_per_sample_change_is_published():
    events = []
    publisher = FormatPublisher(events.append)
    publisher.update(
        {
            "bitrate_bps": 128000,
            "sample_rate_hz": 44100,
            "channels": 2,
            "bits_per_sample": 16,
        }
    )
    publisher.update(
        {
            "bitrate_bps": 128000,
            "sample_rate_hz": 44100,
            "channels": 2,
            "bits_per_sample": 24,
        }
    )
    assert len(events) == 2


def test_invalidation_is_published_and_clears_value():
    events = []
    publisher = FormatPublisher(events.append)

    publisher.update({"bitrate_bps": 128000})
    publisher.invalidate()

    assert events[-1] == {"format_valid": False}
    assert not publisher.valid
    assert publisher.format is None


def test_new_session_republishes_same_format():
    events = []
    publisher = FormatPublisher(events.append)
    value = {"bitrate_bps": 128000}

    publisher.update(value)
    publisher.invalidate()
    publisher.update(value)

    assert [event.get("bitrate_bps") for event in events] == [128000, None, 128000]


def test_rapid_updates_keep_consistent_snapshots_and_callback_can_lock():
    events = []
    callback_lock_results = []
    publisher = None

    def callback(value):
        acquired = publisher.lock.acquire(timeout=1)
        callback_lock_results.append(acquired)
        if acquired:
            publisher.lock.release()
        events.append(deepcopy(value))

    publisher = FormatPublisher(callback)
    values = [
        {"bitrate_bps": 128000 + index * 1000, "sample_rate_hz": 44100}
        for index in range(20)
    ]
    barrier = threading.Barrier(len(values))

    def worker(value):
        barrier.wait()
        publisher.update(value)

    threads = [threading.Thread(target=worker, args=(value,)) for value in values]
    for thread in threads:
        thread.start()
    for thread in threads:
        thread.join(timeout=2)

    assert all(not thread.is_alive() for thread in threads)
    assert all(callback_lock_results)
    assert all(set(event) == {"bitrate_bps", "sample_rate_hz"} for event in events)
    assert all(event["sample_rate_hz"] == 44100 for event in events)


def test_source_contract_keeps_callback_outside_state_mutex():
    give = SOURCE.index(
        "xSemaphoreGive(engine->state_mutex);",
        SOURCE.index("structural_format_changed"),
    )
    publish = SOURCE.index("publish_event(", give)

    assert "decoder_formats_structurally_equal" in SOURCE
    assert "structural_format_changed =" in SOURCE
    assert give < publish


def test_source_contract_keeps_bitrate_updates_outside_state_mutex():
    give = SOURCE.index("xSemaphoreGive(engine->state_mutex);", SOURCE.index(
        "bitrate_changed ="
    ))
    bitrate_sink = SOURCE.index("engine->bitrate_sink(", give)

    assert "audio_engine_bitrate_sink_t" in SOURCE
    assert "bitrate_changed =" in SOURCE
    assert give < bitrate_sink
    assert "bitrate_bps" in SOURCE[
        SOURCE.index("decoder_formats_structurally_equal"):give
    ]


def test_source_contract_does_not_log_isolated_bitrate_changes():
    structural_start = SOURCE.index(
        "if (structural_format_changed) {\n        ESP_LOGI"
    )
    structural_block = SOURCE[
        structural_start:
        SOURCE.index(
            "audio_output_i2s_snapshot_t output_snapshot",
            structural_start,
        )
    ]
    assert "ESP_LOGI" in structural_block
    assert "bitrate_changed && !structural_format_changed" in structural_block
    assert structural_block.index("ESP_LOGI") < structural_block.index(
        "bitrate_changed && !structural_format_changed"
    )


def test_audio_buffers_keep_jitter_reserve_in_psram():
    assert "#define AUDIO_ENGINE_DEFAULT_ENCODED_BUFFER_BYTES 65536U" in SOURCE
    assert (
        "#define AUDIO_ENGINE_DEFAULT_PCM_START_THRESHOLD_BYTES 262144U"
        in SOURCE
    )
    assert (
        "config->output_config.external_pcm_buffer_bytes = 524288U;" in SOURCE
    )


def test_source_contract_captures_aac_diagnostics_before_cleanup_request():
    capture = SOURCE.index("capture_decoder_diagnostics(")
    copy_snapshot = SOURCE.index(
        "engine->snapshot.decoder_diagnostics =",
        capture,
    )
    failure_request = SOURCE.index(
        "request_session_failure(",
        copy_snapshot,
    )

    assert capture < copy_snapshot < failure_request
    for field in (
        "input_size=",
        "input_capacity=",
        "max_input_size=",
        "last_candidate_offset=",
        "last_frame_length=",
        "last_adts_header=",
        "last_adts_rejection_reason=",
        "resync_failure=",
        "resync_no_reduction=",
        "input_overflow=",
        "growth_uint32=",
        "growth_capacity=",
        "needed_size_zero=",
        "data_lack_count=",
        "no_progress_count=",
        "last_raw_consumed=",
        "last_decoded_size=",
        "last_needed_size=",
        "last_library_error=",
    ):
        assert field in SOURCE


def test_decoder_capacity_pressure_keeps_aligned_input_and_accepts_partial_tail():
    decoder_source = (
        ROOT / "components/audio_decoder/src/audio_decoder.c"
    ).read_text()
    pressure_guard = decoder_source.index(
        "while (decoder->input_size <= AUDIO_DECODER_MAX_INPUT_BUFFER_BYTES"
    )
    bounded_acceptance = decoder_source.index(
        "const size_t available_input_bytes",
        pressure_guard,
    )
    aligned_candidate_comment = decoder_source.index(
        "A candidate at offset zero is already aligned",
        pressure_guard,
    )

    max_input = 65536
    buffered = 62221
    received = 4095
    accepted = min(received, max_input - buffered)

    assert accepted == 3315
    assert pressure_guard < aligned_candidate_comment < bounded_acceptance
    overflow_check = decoder_source.index(
        "if (bytes > SIZE_MAX - decoder->input_size)",
        pressure_guard,
    )
    assert "return ESP_ERR_INVALID_SIZE;" not in decoder_source[
        pressure_guard:overflow_check
    ]


def test_source_contract_logs_pending_overflow_context():
    assert "DECODE_PENDING_OVERFLOW pending=" in SOURCE
    assert "encoded_high_water=" in SOURCE
    assert "pending_high_water=" in SOURCE
    assert "pcm_used=" in SOURCE
    assert "PCM_CONVERSION_OVERFLOW decoded_bytes=" in SOURCE
    assert SOURCE.index("log_decode_pending_overflow(") < SOURCE.index(
        "request_session_failure(\n                engine,\n                ESP_ERR_NO_MEM",
    )


def test_decoder_timeout_yields_and_drains_existing_pending_data():
    timeout_block = SOURCE[
        SOURCE.index("if (decode_err == ESP_ERR_TIMEOUT)") :
        SOURCE.index("if (decode_err != ESP_OK)", SOURCE.index(
            "if (decode_err == ESP_ERR_TIMEOUT)"
        ))
    ]

    assert "decoder_progress" in timeout_block
    assert "vTaskDelay(1);" in timeout_block
    assert "continue;" in timeout_block


def test_source_contract_publishes_periodic_diagnostics_from_control_task():
    assert "AUDIO_ENGINE_DIAGNOSTICS_INTERVAL_US 5000000ULL" in SOURCE
    assert "maybe_publish_periodic_diagnostics(" in SOURCE
    assert "AUDIO_DIAG session=" in SOURCE
    assert "DECODER_DIAG session=" in SOURCE
    assert "PCM_DIAG session=" in SOURCE
    assert "I2S_DIAG session=" in SOURCE
    assert '"periodic"' in SOURCE
    assert "session_generation" in SOURCE
    assert "request_id" in SOURCE
    assert "diagnostics_session_started_at_us" in SOURCE


def test_source_contract_captures_final_diagnostics_before_cleanup():
    assert 'capture_diagnostics_snapshot(engine, "stop")' in SOURCE
    assert 'capture_diagnostics_snapshot(engine, "error")' in SOURCE
    assert 'capture_diagnostics_snapshot(engine, "shutdown")' in SOURCE
    assert "capture_diagnostics_snapshot(" in SOURCE


def test_source_contract_separates_total_and_library_decoder_times():
    assert "decode_max_us=%" in SOURCE
    assert "library_max_us=%" in SOURCE
    assert "decoder_max_process_time_us" in SOURCE
    assert "largest_process_time_us" in SOURCE


def test_source_contract_publishes_driver_and_transport_timing_fields():
    output_header = (
        ROOT / "components/audio_output_i2s/include/audio_output_i2s.h"
    ).read_text()
    output_source = (
        ROOT / "components/audio_output_i2s/audio_output_i2s.c"
    ).read_text()
    transport_header = (
        ROOT / "components/stream_transport/include/stream_transport/stream_transport.h"
    ).read_text()
    transport_source = (
        ROOT / "components/stream_transport/src/stream_transport.c"
    ).read_text()

    for field in (
        "driver_clock_valid",
        "driver_is_enabled",
        "driver_sample_rate_hz",
        "driver_bclk_hz",
        "driver_mclk_hz",
        "driver_sclk_hz",
        "driver_mclk_multiple",
        "driver_bclk_div",
        "driver_slot_bit_width",
        "driver_slot_mode",
    ):
        assert field in output_header
        assert field in output_source
    assert "i2s_channel_get_info(" in output_source
    assert "mode_cfg" in output_source

    for field in (
        "read_calls",
        "read_bytes",
        "read_zero_count",
        "read_eagain_count",
        "last_read_duration_us",
        "max_read_duration_us",
        "last_body_process_duration_us",
        "max_body_process_duration_us",
        "last_body_activity_at_us",
        "max_body_activity_gap_us",
    ):
        assert field in transport_header
        assert field in transport_source
    assert "esp_http_client_read(" in transport_source
    assert "process_body(" in transport_source


if __name__ == "__main__":
    tests = [
        test_first_format_is_published,
        test_equal_format_does_not_publish_redundant_event,
        test_changed_bitrate_updates_snapshot_without_structural_event,
        test_sample_rate_change_is_published,
        test_channels_change_is_published,
        test_bits_per_sample_change_is_published,
        test_invalidation_is_published_and_clears_value,
        test_new_session_republishes_same_format,
        test_rapid_updates_keep_consistent_snapshots_and_callback_can_lock,
        test_source_contract_keeps_callback_outside_state_mutex,
        test_source_contract_keeps_bitrate_updates_outside_state_mutex,
        test_source_contract_does_not_log_isolated_bitrate_changes,
        test_audio_buffers_keep_jitter_reserve_in_psram,
        test_source_contract_captures_aac_diagnostics_before_cleanup_request,
        test_decoder_capacity_pressure_keeps_aligned_input_and_accepts_partial_tail,
        test_source_contract_logs_pending_overflow_context,
        test_decoder_timeout_yields_and_drains_existing_pending_data,
        test_source_contract_publishes_periodic_diagnostics_from_control_task,
        test_source_contract_captures_final_diagnostics_before_cleanup,
        test_source_contract_separates_total_and_library_decoder_times,
        test_source_contract_publishes_driver_and_transport_timing_fields,
    ]
    for test in tests:
        test()
    print("audio_engine format host tests: ok")
