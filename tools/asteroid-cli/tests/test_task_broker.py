from __future__ import annotations

import importlib.util
import json
import sys
from importlib.machinery import SourceFileLoader
from pathlib import Path
from typing import Any

import pytest

MODULE_PATH = Path(__file__).parents[3] / "tools" / "asteroid_task_broker.py"
LOADER = SourceFileLoader("asteroid_task_broker", str(MODULE_PATH))
SPEC = importlib.util.spec_from_loader(LOADER.name, LOADER)
assert SPEC is not None
broker = importlib.util.module_from_spec(SPEC)
LOADER.exec_module(broker)


def _action() -> dict[str, Any]:
    return {
        "id": "humanoid.wave",
        "description": "Raise and return the left arm.",
        "required_capabilities": [
            "joint_state_feedback@1",
            "motion.request@1",
        ],
        "arguments_schema": {
            "type": "object",
            "properties": {
                "repetitions": {
                    "type": "integer",
                    "minimum": 1,
                    "maximum": 3,
                }
            },
            "required": ["repetitions"],
            "additionalProperties": False,
        },
    }


def test_discover_actions_validates_the_builtin_catalog(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    catalog = {
        "schema_version": 1,
        "robot_profile_id": "unitree.h1.reference",
        "actions": [_action()],
    }
    commands: list[list[str]] = []
    monkeypatch.setattr(
        broker,
        "run_command",
        lambda argv, _timeout: (commands.append(argv) or json.dumps(catalog)),
    )

    profile_id, actions, capabilities = broker.discover_actions("actionctl", 5)

    assert commands == [["actionctl", "catalog"]]
    assert profile_id == "unitree.h1.reference"
    assert actions == catalog["actions"]
    assert capabilities == ["joint_state_feedback@1", "motion.request@1"]


def test_discover_actions_rejects_actuator_level_schema_fields(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    action = _action()
    action["arguments_schema"]["properties"] = {
        "joint_targets": {"type": "number"},
    }
    action["arguments_schema"]["required"] = ["joint_targets"]
    catalog = {
        "schema_version": 1,
        "robot_profile_id": "unitree.h1.reference",
        "actions": [action],
    }
    monkeypatch.setattr(
        broker,
        "run_command",
        lambda _argv, _timeout: json.dumps(catalog),
    )

    with pytest.raises(broker.BrokerError, match="prohibited actuator field"):
        broker.discover_actions("actionctl", 5)


def test_broker_dispatches_only_the_catalogued_builtin_action(
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
    capsys: pytest.CaptureFixture[str],
) -> None:
    request_path = tmp_path / "request.json"
    request_path.write_text(
        json.dumps(
            {
                "schema_version": 1,
                "instruction": "Wave once.",
                "observation": {
                    "images": [],
                    "state": {"timestamp_monotonic_ns": broker.time.monotonic_ns()},
                },
            }
        ),
        encoding="utf-8",
    )
    action = _action()
    monkeypatch.setattr(
        broker,
        "discover_actions",
        lambda _actionctl, _timeout: (
            "unitree.h1.reference",
            [action],
            action["required_capabilities"],
        ),
    )
    monkeypatch.setattr(
        broker,
        "infer",
        lambda _request, _vla, _timeout: {
            "schema_version": 1,
            "decision": "act",
            "action_id": "humanoid.wave",
            "arguments": {"repetitions": 1},
            "required_capabilities": action["required_capabilities"],
            "confidence": 0.9,
            "explanation": "A bounded wave is available.",
        },
    )
    commands: list[list[str]] = []

    def run_command(argv: list[str], _timeout: float) -> str:
        commands.append(argv)
        if argv[1] == "execute":
            return f"running {argv[3]}"
        return f"{argv[3]} completed"

    monkeypatch.setattr(broker, "run_command", run_command)
    monkeypatch.setattr(
        sys,
        "argv",
        [
            "asteroid_task_broker.py",
            str(request_path),
            "--profile",
            "unitree.h1.reference",
            "--actionctl",
            "actionctl",
            "--dispatch",
        ],
    )

    assert broker.main() == 0

    assert commands[0][:3] == ["actionctl", "execute", "humanoid.wave"]
    assert json.loads(commands[0][4]) == {"repetitions": 1}
    assert commands[1] == [
        "actionctl",
        "status",
        "humanoid.wave",
        commands[0][3],
    ]
    output = json.loads(capsys.readouterr().out)
    assert output["action_id"] == "humanoid.wave"
    assert output["state"] == "completed"


def test_observe_only_rejects_action_proposals_without_dispatch(
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
    capsys: pytest.CaptureFixture[str],
) -> None:
    request_path = tmp_path / "request.json"
    request_path.write_text(
        json.dumps({
            "schema_version": 1,
            "instruction": "Describe the camera view.",
            "observation": {
                "images": [],
                "state": {"timestamp_monotonic_ns": broker.time.monotonic_ns()},
            },
        }),
        encoding="utf-8",
    )
    action = _action()
    captured_request: dict[str, Any] = {}
    commands: list[list[str]] = []
    monkeypatch.setattr(
        broker,
        "discover_actions",
        lambda *_args: (
            "unitree.h1.reference",
            [action],
            action["required_capabilities"],
        ),
    )

    def infer(request: dict[str, Any], *_args: Any) -> dict[str, Any]:
        captured_request.update(request)
        return {
            "schema_version": 1,
            "decision": "act",
            "action_id": "humanoid.wave",
            "arguments": {"repetitions": 1},
            "required_capabilities": action["required_capabilities"],
            "confidence": 0.9,
            "explanation": "An action proposal.",
        }

    monkeypatch.setattr(broker, "infer", infer)
    monkeypatch.setattr(
        broker, "run_command", lambda argv, _timeout: commands.append(argv) or ""
    )
    monkeypatch.setattr(
        sys,
        "argv",
        [
            "asteroid_task_broker.py",
            str(request_path),
            "--profile",
            "unitree.h1.reference",
            "--actionctl",
            "actionctl",
            "--observe-only",
        ],
    )

    assert broker.main() == 1

    assert captured_request["observe_only"] is True
    assert commands == []
    assert "no action was dispatched" in capsys.readouterr().err
