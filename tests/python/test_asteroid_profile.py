from __future__ import annotations

import json
from pathlib import Path

import pytest

from tools.asteroid_profile import ProfileError, validate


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


def test_profile_validates_simulation_motion_action_bounds(tmp_path: Path) -> None:
    profile = tmp_path / "robot.json"
    profile.write_text(
        json.dumps(
            {
                "schema_version": 1,
                "robot_id": "unitree.h1.reference",
                "hardware_adapter": {"id": "mujoco.tcp", "interface_version": 1},
                "coordinate_frame": "base",
                "controlled_joints": ["left_elbow", "right_elbow"],
                "capabilities": [
                    {"id": "joint_state_feedback", "interface_version": 1},
                    {"id": "motion.request", "interface_version": 1},
                ],
                "motion_actions": [
                    {
                        "id": "humanoid.arms.tuck",
                        "description": "Gently bend both elbows and return.",
                        "duration_ms": 5000,
                        "joint_offsets": [
                            {"joint": "left_elbow", "offset_rad": 0.1},
                            {"joint": "right_elbow", "offset_rad": 0.1},
                        ],
                    }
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
        "joint_limit=left_elbow,-1,1,1,1\n"
        "joint_limit=right_elbow,-1,1,1,1\n",
        encoding="utf-8",
    )

    result = validate(profile, policy)

    assert result["controlled_joint_count"] == 2


def test_profile_rejects_motion_actions_for_physical_adapters(tmp_path: Path) -> None:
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
                "motion_actions": [
                    {
                        "id": "humanoid.shoulder.demo",
                        "description": "Move the shoulder.",
                        "duration_ms": 5000,
                        "joint_offsets": [
                            {"joint": "shoulder", "offset_rad": 0.1}
                        ],
                    }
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

    with pytest.raises(ProfileError, match="simulation-only"):
        validate(profile, policy)
