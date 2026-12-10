from __future__ import annotations

import json
from pathlib import Path
from types import SimpleNamespace

import pytest

from simulation.observation import ObservationSource


def _envelope() -> dict[str, object]:
    return {
        "schema_version": 1,
        "robot_profile_id": "unitree.h1.reference",
        "observation": {
            "images": [{
                "camera_id": "simulator-scene",
                "media_type": "image/png",
                "data_base64": "iVBORw0KGgo=",
            }],
            "state": {
                "timestamp_monotonic_ns": 10,
                "joints": [],
            },
        },
    }


def test_observation_source_uses_qnx_output_and_restamps_host_clock(
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    profile = tmp_path / "profile.json"
    profile.write_text(json.dumps({
        "schema_version": 1,
        "robot_id": "unitree.h1.reference",
    }), encoding="utf-8")
    calls: list[list[str]] = []
    monkeypatch.setattr(
        "simulation.observation.subprocess.run",
        lambda args, **_kwargs: (
            calls.append(args) or SimpleNamespace(
                returncode=0,
                stdout=json.dumps(_envelope()),
                stderr="",
            )
        ),
    )
    source = ObservationSource(profile, Path("/usr/bin/asteroid-qnx-ssh"), 2.0)

    result = source.capture()

    assert calls == [["/usr/bin/asteroid-qnx-ssh", "observe"]]
    assert result["observation"]["state"]["timestamp_monotonic_ns"] > 10


def test_observation_source_rejects_profile_mismatch(
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    profile = tmp_path / "profile.json"
    profile.write_text(json.dumps({
        "schema_version": 1,
        "robot_id": "unitree.h1.reference",
    }), encoding="utf-8")
    wrong_profile = _envelope()
    wrong_profile["robot_profile_id"] = "other.robot"
    monkeypatch.setattr(
        "simulation.observation.subprocess.run",
        lambda *_args, **_kwargs: SimpleNamespace(
            returncode=0,
            stdout=json.dumps(wrong_profile),
            stderr="",
        ),
    )
    source = ObservationSource(profile, Path("/usr/bin/asteroid-qnx-ssh"), 2.0)

    with pytest.raises(RuntimeError, match="profile or schema mismatch"):
        source.capture()
