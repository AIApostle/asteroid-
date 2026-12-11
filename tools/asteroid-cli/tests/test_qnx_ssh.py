from __future__ import annotations

import io
import importlib.util
import re
import shlex
from importlib.machinery import SourceFileLoader
from pathlib import Path
from types import ModuleType, SimpleNamespace

import pytest


def _load_wrapper() -> ModuleType:
    wrapper_path = Path(__file__).parents[3] / "tools" / "asteroid-qnx-ssh"
    loader = SourceFileLoader("asteroid_qnx_ssh", str(wrapper_path))
    spec = importlib.util.spec_from_loader(loader.name, loader)
    assert spec is not None
    module = importlib.util.module_from_spec(spec)
    loader.exec_module(module)
    return module


def test_actions_command_uses_the_action_cli(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    wrapper = _load_wrapper()
    monkeypatch.setenv("ASTEROID_QNX_HOST", "root@192.0.2.10")
    monkeypatch.setattr(
        wrapper.sys,
        "argv",
        ["asteroid-qnx-ssh", "actions", "/etc/asteroid/robot_profile.json"],
    )
    commands: list[list[str]] = []
    monkeypatch.setattr(
        wrapper.subprocess,
        "run",
        lambda command, check: (
            commands.append(command) or SimpleNamespace(returncode=0)
        ),
    )

    assert wrapper.main() == 0
    assert commands[0][-2] == "root@192.0.2.10"
    assert shlex.split(commands[0][-1]) == [
        "/data/asteroid/bin/asteroid_actionctl",
        "catalog",
        "/etc/asteroid/robot_profile.json",
    ]


def test_action_command_preserves_argument_json(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    wrapper = _load_wrapper()
    monkeypatch.setenv("ASTEROID_QNX_HOST", "root@192.0.2.10")
    arguments = '{"repetitions":2}'
    monkeypatch.setattr(
        wrapper.sys,
        "argv",
        ["asteroid-qnx-ssh", "execute", "humanoid.wave", "vla-0001", arguments],
    )
    commands: list[list[str]] = []
    monkeypatch.setattr(
        wrapper.subprocess,
        "run",
        lambda command, check: (
            commands.append(command) or SimpleNamespace(returncode=0)
        ),
    )

    assert wrapper.main() == 0
    assert shlex.split(commands[0][-1]) == [
        "/data/asteroid/bin/asteroid_actionctl",
        "execute",
        "humanoid.wave",
        "vla-0001",
        arguments,
    ]


def test_observe_command_uses_the_qnx_observation_cli(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    wrapper = _load_wrapper()
    monkeypatch.setenv("ASTEROID_QNX_HOST", "root@192.0.2.10")
    monkeypatch.setattr(wrapper.sys, "argv", ["asteroid-qnx-ssh", "observe"])
    commands: list[list[str]] = []
    monkeypatch.setattr(
        wrapper.subprocess,
        "run",
        lambda command, check: (
            commands.append(command) or SimpleNamespace(returncode=0)
        ),
    )

    assert wrapper.main() == 0
    assert shlex.split(commands[0][-1]) == [
        "/data/asteroid/bin/asteroid_observationctl",
        "capture",
    ]


def test_camera_frame_command_sends_png_over_pinned_ssh(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    wrapper = _load_wrapper()
    image = b"\x89PNG\r\n\x1a\nframe"
    monkeypatch.setenv("ASTEROID_QNX_HOST", "root@192.0.2.10")
    monkeypatch.setenv("ASTEROID_QNX_SSH_IDENTITY", "/tmp/robot/id_ed25519")
    monkeypatch.setenv("ASTEROID_QNX_KNOWN_HOSTS", "/tmp/robot/known_hosts")
    monkeypatch.setattr(
        wrapper.sys, "argv", ["asteroid-qnx-ssh", "camera-frame"]
    )
    monkeypatch.setattr(
        wrapper.sys,
        "stdin",
        SimpleNamespace(buffer=io.BytesIO(image)),
    )
    calls: list[tuple[list[str], bytes | None]] = []
    monkeypatch.setattr(
        wrapper.subprocess,
        "run",
        lambda command, **kwargs: (
            calls.append((command, kwargs.get("input")))
            or SimpleNamespace(returncode=0)
        ),
    )

    assert wrapper.main() == 0
    command, sent_image = calls[0]
    assert sent_image == image
    assert "StrictHostKeyChecking=yes" in command
    assert re.fullmatch(
        r"set -C; umask 077; trap 'rm -f -- "
        r"/tmp/\.asteroid-camera-frame-[0-9a-f]{32}' EXIT; "
        r"cat > /tmp/\.asteroid-camera-frame-[0-9a-f]{32} && "
        r"chown 1003:1003 /tmp/\.asteroid-camera-frame-[0-9a-f]{32} && "
        r"chmod 0600 /tmp/\.asteroid-camera-frame-[0-9a-f]{32} && "
        r"mv -f /tmp/\.asteroid-camera-frame-[0-9a-f]{32} "
        r"/tmp/asteroid-camera-frame\.png",
        command[-1],
    )


def test_uses_robot_scoped_ssh_identity_and_pinned_known_hosts(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    wrapper = _load_wrapper()
    monkeypatch.setenv("ASTEROID_QNX_HOST", "root@192.0.2.10")
    monkeypatch.setenv("ASTEROID_QNX_SSH_IDENTITY", "/tmp/robot/id_ed25519")
    monkeypatch.setenv("ASTEROID_QNX_KNOWN_HOSTS", "/tmp/robot/known_hosts")
    monkeypatch.setenv("ASTEROID_QNX_SSH_PORT", "2222")
    monkeypatch.setattr(
        wrapper.sys, "argv", ["asteroid-qnx-ssh", "actions"]
    )
    commands: list[list[str]] = []
    monkeypatch.setattr(
        wrapper.subprocess,
        "run",
        lambda command, check: (
            commands.append(command) or SimpleNamespace(returncode=0)
        ),
    )

    assert wrapper.main() == 0
    command = commands[0]
    assert command[command.index("-p") + 1] == "2222"
    assert command[command.index("-i") + 1] == "/tmp/robot/id_ed25519"
    assert "UserKnownHostsFile=/tmp/robot/known_hosts" in command
    assert "StrictHostKeyChecking=yes" in command
