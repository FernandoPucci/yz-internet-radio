#!/usr/bin/env python3
"""Host checks for the A2-F2 synchronization protocol.

The production transport uses FreeRTOS primitives, so this test exercises the
same ownership and transition invariants with Python locks and events. Source
contract checks below tie the model to the implementation's required
serialization and completion points.
"""

from pathlib import Path
import threading
import time


ROOT = Path(__file__).resolve().parents[3]
SOURCE = (ROOT / "components/stream_transport/src/stream_transport.c").read_text()
HEADER = (
    ROOT / "components/stream_transport/include/stream_transport/stream_transport.h"
).read_text()


class TransportModel:
    def __init__(self):
        self.state_lock = threading.Lock()
        self.callback_lock = threading.Lock()
        self.lifecycle_lock = threading.Lock()
        self.state = "STOPPING"
        self.task_owned = True
        self.completed = threading.Event()
        self.freed = False
        self.active_callbacks = 0
        self.max_active_callbacks = 0

    def get_snapshot(self):
        with self.state_lock:
            return self.state

    def publish_event(self, callback):
        with self.callback_lock:
            self.active_callbacks += 1
            self.max_active_callbacks = max(
                self.max_active_callbacks, self.active_callbacks
            )
            try:
                callback()
            finally:
                self.active_callbacks -= 1

    def commit_final_snapshot(self):
        with self.state_lock:
            if self.state == "STOPPING":
                self.state = "IDLE"
            self.task_owned = False
            self.completed.set()

    def finish_session(self, timeout):
        if not self.state_lock.acquire(timeout=timeout):
            return False
        try:
            if self.state == "STOPPING":
                self.state = "IDLE"
            self.task_owned = False
            return True
        finally:
            self.state_lock.release()

    def destroy(self, timeout):
        with self.lifecycle_lock:
            self.completed.wait(timeout=timeout)
            if not self.completed.is_set() or self.active_callbacks:
                return False
            self.freed = True
            return True


def test_callbacks_are_serialized_and_snapshot_is_reentrant():
    model = TransportModel()
    first_entered = threading.Event()
    release_first = threading.Event()
    second_entered = threading.Event()

    def first_callback():
        assert model.get_snapshot() == "STOPPING"
        first_entered.set()
        release_first.wait(timeout=2)

    def second_callback():
        second_entered.set()

    first = threading.Thread(target=model.publish_event, args=(first_callback,))
    second = threading.Thread(target=model.publish_event, args=(second_callback,))
    first.start()
    assert first_entered.wait(timeout=1)
    second.start()
    time.sleep(0.05)
    assert not second_entered.is_set()
    release_first.set()
    first.join(timeout=1)
    second.join(timeout=1)
    assert not first.is_alive()
    assert not second.is_alive()
    assert model.max_active_callbacks == 1


def test_state_contention_preserves_retryable_ownership():
    model = TransportModel()
    assert model.state_lock.acquire(timeout=1)
    try:
        assert not model.finish_session(timeout=0.02)
        assert model.task_owned
        assert model.state == "STOPPING"
    finally:
        model.state_lock.release()
    assert model.finish_session(timeout=1)
    assert model.state == "IDLE"
    assert not model.task_owned


def test_error_is_never_converted_to_idle():
    model = TransportModel()
    with model.state_lock:
        model.state = "ERROR"
    assert model.finish_session(timeout=1)
    assert model.state == "ERROR"


def test_completion_waits_for_final_snapshot_commit():
    model = TransportModel()
    assert model.state_lock.acquire(timeout=1)
    committer = threading.Thread(target=model.commit_final_snapshot)
    committer.start()
    time.sleep(0.05)
    assert not model.completed.is_set()
    assert model.task_owned
    model.state_lock.release()
    committer.join(timeout=1)
    assert not committer.is_alive()
    assert model.completed.is_set()
    assert not model.task_owned


def test_destroy_waits_for_blocked_stream_callback_and_completion():
    model = TransportModel()
    callback_entered = threading.Event()
    release_callback = threading.Event()

    def callback():
        callback_entered.set()
        release_callback.wait(timeout=2)

    publisher = threading.Thread(target=model.publish_event, args=(callback,))
    publisher.start()
    assert callback_entered.wait(timeout=1)

    result = []

    def destroy():
        result.append(model.destroy(timeout=0.1))

    destroyer = threading.Thread(target=destroy)
    destroyer.start()
    destroyer.join(timeout=1)
    assert result == [False]
    assert not model.freed

    release_callback.set()
    publisher.join(timeout=1)
    assert not publisher.is_alive()
    model.commit_final_snapshot()
    assert model.destroy(timeout=1)
    assert model.freed


def test_source_contracts():
    assert "SemaphoreHandle_t callback_mutex;" in SOURCE
    assert "created->callback_mutex = xSemaphoreCreateMutex();" in SOURCE
    assert "vSemaphoreDelete(transport->callback_mutex);" in SOURCE

    definition = SOURCE.index(
        "static esp_err_t publish_event(",
        SOURCE.index("static esp_err_t publish_event(") + 1,
    )
    body_end = SOURCE.index(
        "\n}\n\nstatic bool error_wins_cancellation", definition
    ) + 2
    body = SOURCE[definition:body_end]
    assert "transport->config.event_sink(" in body
    assert "transport->state_mutex" not in body
    assert "transport->lifecycle_mutex" not in body

    completion = SOURCE.index(
        "atomic_store_explicit(\n        &transport->completed_generation"
    )
    completion_end = SOURCE.index(");", completion) + 2
    task_delete = SOURCE.index("vTaskDelete(NULL);", completion_end)
    assert "transport->" not in SOURCE[completion_end:task_delete]

    assert "connection_done is a one-shot notification" in HEADER
    assert "Initialization is single-owner" in HEADER
    assert "caller exclusively owns the raw pointer" in HEADER


def test_source_contracts_publish_read_and_body_timing_metrics():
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
        assert field in HEADER
        assert field in SOURCE

    read_call = SOURCE.index("const int read = esp_http_client_read(")
    read_lock = SOURCE.index(
        "xSemaphoreTake(\n                    transport->state_mutex",
        read_call,
    )
    assert read_call < read_lock

    body_call = SOURCE.index("err = process_body(", read_call)
    body_lock = SOURCE.index(
        "xSemaphoreTake(\n                        transport->state_mutex",
        body_call,
    )
    assert body_call < body_lock
    assert "read == -ESP_ERR_HTTP_EAGAIN" in SOURCE


if __name__ == "__main__":
    tests = [
        test_callbacks_are_serialized_and_snapshot_is_reentrant,
        test_state_contention_preserves_retryable_ownership,
        test_error_is_never_converted_to_idle,
        test_completion_waits_for_final_snapshot_commit,
        test_destroy_waits_for_blocked_stream_callback_and_completion,
        test_source_contracts,
        test_source_contracts_publish_read_and_body_timing_metrics,
    ]
    for test in tests:
        test()
    print("stream_transport A2-F2 synchronization model tests: ok")
