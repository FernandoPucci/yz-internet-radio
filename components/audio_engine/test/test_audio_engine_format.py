#!/usr/bin/env python3
"""Host tests for AudioEngine format publication semantics."""

from copy import deepcopy
from pathlib import Path
import threading


ROOT = Path(__file__).resolve().parents[3]
SOURCE = (ROOT / "components/audio_engine/src/audio_engine.c").read_text()


class FormatPublisher:
    """Small lock-backed model of the decoder_pcm_sink format section."""

    def __init__(self, callback):
        self.lock = threading.Lock()
        self.callback = callback
        self.valid = False
        self.format = None
        self.events = []

    def update(self, format_value):
        with self.lock:
            changed = not self.valid or self.format != format_value
            self.valid = True
            self.format = deepcopy(format_value)
            event_snapshot = deepcopy(self.format) if changed else None

        if event_snapshot is not None:
            self.callback(event_snapshot)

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


def test_changed_bitrate_is_published():
    events = []
    publisher = FormatPublisher(events.append)

    publisher.update({"bitrate_bps": 128000, "sample_rate_hz": 44100})
    publisher.update({"bitrate_bps": 192000, "sample_rate_hz": 44100})

    assert [event["bitrate_bps"] for event in events] == [128000, 192000]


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
    give = SOURCE.index("xSemaphoreGive(engine->state_mutex);", SOURCE.index("format_changed"))
    publish = SOURCE.index("publish_event(", give)

    assert "decoder_formats_equal" in SOURCE
    assert "format_changed =" in SOURCE
    assert give < publish


def test_audio_buffers_keep_jitter_reserve_in_psram():
    assert "#define AUDIO_ENGINE_DEFAULT_ENCODED_BUFFER_BYTES 65536U" in SOURCE
    assert (
        "#define AUDIO_ENGINE_DEFAULT_PCM_START_THRESHOLD_BYTES 131072U"
        in SOURCE
    )
    assert (
        "config->output_config.external_pcm_buffer_bytes = 262144U;" in SOURCE
    )


if __name__ == "__main__":
    tests = [
        test_first_format_is_published,
        test_equal_format_does_not_publish_redundant_event,
        test_changed_bitrate_is_published,
        test_invalidation_is_published_and_clears_value,
        test_new_session_republishes_same_format,
        test_rapid_updates_keep_consistent_snapshots_and_callback_can_lock,
        test_source_contract_keeps_callback_outside_state_mutex,
        test_audio_buffers_keep_jitter_reserve_in_psram,
    ]
    for test in tests:
        test()
    print("audio_engine format host tests: ok")
