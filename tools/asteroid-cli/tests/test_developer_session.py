from __future__ import annotations

import io

import pytest

from asteroid_cli.developer_session import DeveloperSession, SessionError


class FakeProcess:
    def __init__(self) -> None:
        self.stdin = io.StringIO()
        self.exit_code: int | None = None

    def poll(self) -> int | None:
        return self.exit_code

    def wait(self, timeout: float) -> int:
        self.exit_code = 0
        return 0


def test_commands_require_observed_runtime_ready_and_stop_cleanly() -> None:
    session = DeveloperSession()
    process = FakeProcess()
    session.process = process  # type: ignore[assignment]
    with pytest.raises(SessionError, match="Start the virtual robot"):
        session.command("wave")
    session.events.put("Asteroid ready: asteroid.humanoid.reference on QNX/QEMU.")
    session.events.put("Available built-in actions: humanoid.wave, humanoid.gripper.set_opening")
    assert session.drain()
    assert "humanoid.wave" in session.available_actions
    assert "humanoid.gripper.set_opening" in session.available_actions
    session.command("wave")
    assert process.stdin.getvalue() == "wave\n"
    session.stop()
    assert process.stdin.getvalue() == "wave\nquit\n"
    assert session.ready is False


def test_failed_session_never_reports_online() -> None:
    session = DeveloperSession()
    session.events.put("Asteroid session exited (code 1).")
    session.drain()
    assert session.ready is False
