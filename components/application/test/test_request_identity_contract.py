#!/usr/bin/env python3
"""Host-side contract tests for application playback request identity."""

from dataclasses import dataclass


INVALID_GENERATION = 0


@dataclass
class PlaybackIdentity:
    last_command_request_id: int = 0
    active_playback_request_id: int = 0
    active_session_generation: int = INVALID_GENERATION
    session_valid: bool = False

    def receive_play(self, accepted: bool, generation: int = INVALID_GENERATION):
        self.last_command_request_id += 1
        request_id = self.last_command_request_id
        if accepted:
            self.active_playback_request_id = request_id
            self.active_session_generation = generation
            self.session_valid = generation != INVALID_GENERATION
        return request_id

    def accepts_playback_event(self, request_id: int, generation: int) -> bool:
        return (
            self.session_valid
            and request_id == self.active_playback_request_id
            and generation == self.active_session_generation
        )


def test_rejected_play_does_not_invalidate_active_session():
    identity = PlaybackIdentity()
    active_request = identity.receive_play(accepted=True, generation=7)

    rejected_request = identity.receive_play(accepted=False)

    assert rejected_request == active_request + 1
    assert identity.last_command_request_id == rejected_request
    assert identity.active_playback_request_id == active_request
    assert identity.active_session_generation == 7
    assert identity.session_valid
    assert identity.accepts_playback_event(active_request, 7)
    assert not identity.accepts_playback_event(rejected_request, INVALID_GENERATION)


def test_pending_replacement_keeps_old_session_until_commit():
    identity = PlaybackIdentity()
    active_request = identity.receive_play(accepted=True, generation=7)
    next_request = identity.last_command_request_id + 1
    identity.last_command_request_id = next_request

    assert identity.accepts_playback_event(active_request, 7)

    identity.active_playback_request_id = next_request
    identity.active_session_generation = 8
    identity.session_valid = True

    assert not identity.accepts_playback_event(active_request, 7)
    assert identity.accepts_playback_event(next_request, 8)


if __name__ == "__main__":
    test_rejected_play_does_not_invalidate_active_session()
    test_pending_replacement_keeps_old_session_until_commit()
    print("application request identity host tests: ok")
