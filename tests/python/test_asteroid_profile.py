from __future__ import annotations

import json
from pathlib import Path

from tools.asteroid_profile import validate


def test_profile_validation_is_independent_of_simulator_model(tmp_path: Path) -> None:
    profile = tmp_path / "robot.json"
    profile.write_text(
        json.dumps(
            {
                "schema_version": 1,
                "robot_id": "vendor.humanoid",
                "hardware_adapter": {
                    "id": "vendor.qnx",
                    "interface_version": 1,
                },
                "coordinate_frame": "base",
                "controlled_joints": ["shoulder"],
                "capabilities": [
                    {"id": "joint_state_feedback", "interface_version": 1}
                ],
            }
        ),
        encoding="utf-8",
    )
    policy = tmp_path / "safety.conf"
    policy.write_text(
        "schema_version=1\n"
        "maximum_request_age_ns=500000000\n"
        "maximum_state_age_ns=250000000\n"
        "robot_enabled=false\n"
        "emergency_stop_active=true\n"
        "joint_limit=shoulder,-1,1,1,1\n",
        encoding="utf-8",
    )

    result = validate(profile, policy)

    assert result["hardware_adapter"]["id"] == "vendor.qnx"
    assert result["controlled_joint_count"] == 1
    assert "model" not in result


def test_profile_reports_optional_model_path(tmp_path: Path) -> None:
    profile = tmp_path / "robot.json"
    profile.write_text(
        json.dumps(
            {
                "schema_version": 1,
                "robot_id": "vendor.humanoid",
                "hardware_adapter": {"id": "vendor.qnx", "interface_version": 1},
                "coordinate_frame": "base",
                "controlled_joints": ["shoulder"],
                "capabilities": [
                    {"id": "joint_state_feedback", "interface_version": 1}
                ],
                "model": "vendor-model.xml",
            }
        ),
        encoding="utf-8",
    )
    policy = tmp_path / "safety.conf"
    policy.write_text(
        "schema_version=1\n"
        "maximum_request_age_ns=500000000\n"
        "maximum_state_age_ns=250000000\n"
        "robot_enabled=false\n"
        "emergency_stop_active=true\n"
        "joint_limit=shoulder,-1,1,1,1\n",
        encoding="utf-8",
    )

    result = validate(profile, policy)

    assert result["model"] == str((tmp_path / "vendor-model.xml").resolve())
