from __future__ import annotations

import importlib.util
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
