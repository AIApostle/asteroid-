from __future__ import annotations

import json
from pathlib import Path
from types import SimpleNamespace

import pytest

from asteroid_cli import observation


def test_host_camera_frame_is_sent_to_qnx_before_observation(
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    profile = tmp_path / "profile.json"
    profile.write_text(
        json.dumps(
            {
                "schema_version": 1,
                "robot_id": "asteroid.humanoid.reference",
                "capabilities": [{"id": "camera.frame", "interface_version": 1}],
            }
        ),
        encoding="utf-8",
    )
    calls: list[tuple[list[str], bytes | None]] = []
    envelope = {
        "schema_version": 1,
        "robot_profile_id": "asteroid.humanoid.reference",
        "observation": {
            "images": [
                {
                    "camera_id": "host-webcam",
                    "media_type": "image/png",
                    "data_base64": "iVBORw0KGgo=",
                }
            ],
            "state": {"joints": []},
        },
    }

    def fake_run(command: list[str], **kwargs: object) -> SimpleNamespace:
        frame = kwargs.get("input")
        calls.append((command, frame if isinstance(frame, bytes) else None))
        stdout = json.dumps(envelope).encode() if command[-1] == "observe" else b""
        return SimpleNamespace(returncode=0, stdout=stdout, stderr=b"")

    monkeypatch.setattr(observation.subprocess, "run", fake_run)
    monkeypatch.setattr(
        observation.HostCameraAdapter,
        "capture_png",
        lambda _self: b"\x89PNG\r\n\x1a\nframe",
    )
    source = observation.ObservationSource(
        profile,
        Path("/usr/bin/asteroid-qnx-ssh"),
        2.0,
        host_camera=True,
    )

    result = source.capture()

    assert calls == [
        (["/usr/bin/asteroid-qnx-ssh", "camera-frame"], b"\x89PNG\r\n\x1a\nframe"),
        (["/usr/bin/asteroid-qnx-ssh", "observe"], None),
    ]
    assert result["observation"]["state"]["timestamp_monotonic_ns"] > 0


def test_host_camera_requires_camera_capability(tmp_path: Path) -> None:
    profile = tmp_path / "profile.json"
    profile.write_text(
        json.dumps(
            {"schema_version": 1, "robot_id": "asteroid.humanoid.reference"}
        ),
        encoding="utf-8",
    )

    with pytest.raises(ValueError, match="camera.frame@1"):
        observation.ObservationSource(
            profile,
            Path("/usr/bin/asteroid-qnx-ssh"),
            2.0,
            host_camera=True,
        )
