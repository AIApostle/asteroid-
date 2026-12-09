#!/usr/bin/env python3
"""Validate a robot profile and its matching Asteroid safety policy."""
from __future__ import annotations

import argparse
import json
import math
import re
import sys
from pathlib import Path
from typing import Any


class ProfileError(Exception):
    pass


def unique_object(pairs: list[tuple[str, Any]]) -> dict[str, Any]:
    result: dict[str, Any] = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"duplicate JSON key: {key}")
        result[key] = value
    return result


def reject_json_constant(value: str) -> None:
    raise ValueError(f"non-standard JSON constant: {value}")


def read_profile(path: Path) -> tuple[dict[str, Any], Path | None]:
    try:
        profile = json.loads(path.read_text(encoding="utf-8"),
                             object_pairs_hook=unique_object,
                             parse_constant=reject_json_constant)
    except (OSError, UnicodeDecodeError, ValueError) as error:
        raise ProfileError(f"cannot read robot profile {path}: {error}") from error
    if not isinstance(profile, dict) or profile.get("schema_version") != 1:
        raise ProfileError("robot profile must be an object using schema_version 1")
    robot_id = profile.get("robot_id")
    if not isinstance(robot_id, str) or not re.fullmatch(r"[a-z][a-z0-9.-]{0,63}", robot_id):
        raise ProfileError("robot_id must be a lowercase dot/dash identifier")
    adapter = profile.get("hardware_adapter")
    if (not isinstance(adapter, dict) or not isinstance(adapter.get("id"), str) or
            not re.fullmatch(r"[a-z][a-z0-9.-]{0,63}", adapter["id"]) or
            isinstance(adapter.get("interface_version"), bool) or
            not isinstance(adapter.get("interface_version"), int) or
            adapter["interface_version"] <= 0):
        raise ProfileError("hardware_adapter must declare an id and positive interface_version")
    frame = profile.get("coordinate_frame")
    if not isinstance(frame, str) or not re.fullmatch(r"[A-Za-z][A-Za-z0-9_.-]{0,62}", frame):
        raise ProfileError("coordinate_frame must be a non-empty identifier")
    controlled = profile.get("controlled_joints")
    gripper = profile.get("gripper_joints", [])
    if (not isinstance(controlled, list) or not 1 <= len(controlled) <= 20 or
            any(not isinstance(name, str) or not name for name in controlled)):
        raise ProfileError("controlled_joints must contain 1–20 non-empty joint names")
    if (not isinstance(gripper, list) or len(gripper) not in (0, 2) or
            any(not isinstance(name, str) or not name for name in gripper)):
        raise ProfileError("gripper_joints must be empty or contain exactly two names")
    all_joints = controlled + gripper
    if len(set(all_joints)) != len(all_joints):
        raise ProfileError("profile joint names must be unique")
    capabilities = profile.get("capabilities")
    if not isinstance(capabilities, list) or len(capabilities) > 16:
        raise ProfileError("profile must declare at most 16 capabilities")
    parsed_capabilities: set[tuple[str, int]] = set()
    capability_ids: set[str] = set()
    for entry in capabilities:
        if (not isinstance(entry, dict) or not isinstance(entry.get("id"), str) or
                not re.fullmatch(r"[a-z][a-z0-9._-]{0,63}", entry["id"]) or
                isinstance(entry.get("interface_version"), bool) or
                not isinstance(entry.get("interface_version"), int) or
                entry["interface_version"] <= 0):
            raise ProfileError("each capability needs an id and positive interface_version")
        capability = (entry["id"], entry["interface_version"])
        if capability in parsed_capabilities or capability[0] in capability_ids:
            raise ProfileError(f"profile repeats capability id {capability[0]}")
        parsed_capabilities.add(capability)
        capability_ids.add(capability[0])
    has_gripper = ("gripper", 1) in parsed_capabilities
    if bool(gripper) != has_gripper:
        raise ProfileError("gripper_joints and gripper@1 capability must be declared together")
    if (("gripper.command", 1) in parsed_capabilities) and not has_gripper:
        raise ProfileError("gripper.command@1 requires gripper@1")
    if gripper:
        gap = profile.get("gripper_nominal_gap_m")
        if isinstance(gap, bool) or not isinstance(gap, (float, int)) or not math.isfinite(gap) or gap < 0:
            raise ProfileError("a gripper profile needs a finite non-negative gripper_nominal_gap_m")
    motion_actions = profile.get("motion_actions", [])
    if not isinstance(motion_actions, list) or len(motion_actions) > 16:
        raise ProfileError("motion_actions must be an array of at most 16 simulation gestures")
    if motion_actions and adapter["id"] not in {"mujoco.tcp", "asteroid.virtual.reference"}:
        raise ProfileError(
            "profile-defined motion_actions are simulation-only; physical robots need "
            "a robot-specific action service and hardware validation"
        )
    if motion_actions and not {
        ("joint_state_feedback", 1),
        ("motion.request", 1),
    }.issubset(parsed_capabilities):
        raise ProfileError(
            "profile-defined motion_actions require joint_state_feedback@1 and motion.request@1"
        )
    action_ids: set[str] = set()
    for action in motion_actions:
        if not isinstance(action, dict):
            raise ProfileError("each motion action must be an object")
        allowed_action_keys = {"id", "description", "duration_ms", "joint_offsets"}
        if set(action) != allowed_action_keys:
            raise ProfileError("motion action fields must be id, description, duration_ms, and joint_offsets")
        action_id = action["id"]
        description = action["description"]
        duration = action["duration_ms"]
        offsets = action["joint_offsets"]
        if (not isinstance(action_id, str) or
                not re.fullmatch(r"humanoid\.[a-z][a-z0-9._-]{0,54}", action_id) or
                action_id in {"humanoid.wave", "humanoid.gripper.set_opening"} or
                action_id in action_ids):
            raise ProfileError("motion action IDs must be unique humanoid.* identifiers")
        action_ids.add(action_id)
        if not isinstance(description, str) or not 1 <= len(description) <= 200:
            raise ProfileError("motion action descriptions must contain 1–200 characters")
        if (isinstance(duration, bool) or not isinstance(duration, int) or
                not 1000 <= duration <= 15000):
            raise ProfileError("motion action duration_ms must be between 1000 and 15000")
        if not isinstance(offsets, list) or not 1 <= len(offsets) <= 4:
            raise ProfileError("motion action joint_offsets must contain 1–4 joints")
        offset_joints: set[str] = set()
        for offset in offsets:
            if not isinstance(offset, dict) or set(offset) != {"joint", "offset_rad"}:
                raise ProfileError("each joint offset must contain only joint and offset_rad")
            joint = offset["joint"]
            radians = offset["offset_rad"]
            if not isinstance(joint, str) or joint not in controlled:
                raise ProfileError("motion action joints must be declared in controlled_joints")
            if joint in offset_joints:
                raise ProfileError("motion action repeats a joint")
            offset_joints.add(joint)
            if (isinstance(radians, bool) or not isinstance(radians, (int, float)) or
                    not math.isfinite(radians) or radians == 0 or abs(radians) > 0.2):
                raise ProfileError("motion action offsets must be finite and within +/-0.2 radians")
    model = profile.get("model")
    if model is not None and (not isinstance(model, str) or not model):
        raise ProfileError("model must be a non-empty path when provided")
    model_path = (path.parent / model).resolve() if model is not None else None
    return profile, model_path


def read_policy(path: Path) -> tuple[list[str], bool, bool, bool]:
    singleton: dict[str, str] = {}
    joint_names: list[str] = []
    gripper_limit = False
    allowed = {"schema_version", "maximum_request_age_ns", "maximum_state_age_ns",
               "robot_enabled", "emergency_stop_active", "joint_limit", "gripper_limit"}
    try:
        lines = path.read_text(encoding="utf-8").splitlines()
    except (OSError, UnicodeDecodeError) as error:
        raise ProfileError(f"cannot read safety policy {path}: {error}") from error
    for number, line in enumerate(lines, 1):
        content = line.split("#", 1)[0].strip()
        if not content:
            continue
        if "=" not in content:
            raise ProfileError(f"safety policy line {number} has no '='")
        key, value = (part.strip() for part in content.split("=", 1))
        if key not in allowed:
            raise ProfileError(f"safety policy line {number} uses unknown key {key}")
        if key == "joint_limit":
            fields = [part.strip() for part in value.split(",")]
            if len(fields) != 5 or not fields[0]:
                raise ProfileError(f"safety policy line {number} needs name,min,max,max_velocity,max_acceleration")
            try:
                minimum, maximum, velocity, acceleration = map(float, fields[1:])
            except ValueError as error:
                raise ProfileError(f"safety policy line {number} has invalid numeric limits") from error
            if (not all(map(math.isfinite, (minimum, maximum, velocity, acceleration))) or
                    minimum >= maximum or velocity <= 0 or acceleration <= 0):
                raise ProfileError(f"safety policy line {number} has invalid numeric limits")
            joint_names.append(fields[0])
            continue
        if key == "gripper_limit":
            if gripper_limit:
                raise ProfileError("safety policy repeats gripper_limit")
            fields = [part.strip() for part in value.split(",")]
            if len(fields) != 4:
                raise ProfileError(f"safety policy line {number} needs min,max,max_velocity,max_acceleration")
            try:
                minimum, maximum, velocity, acceleration = map(float, fields)
            except ValueError as error:
                raise ProfileError(f"safety policy line {number} has invalid gripper limits") from error
            if (not all(map(math.isfinite, (minimum, maximum, velocity, acceleration))) or
                    minimum < 0 or minimum >= maximum or velocity <= 0 or acceleration <= 0):
                raise ProfileError(f"safety policy line {number} has invalid gripper limits")
            gripper_limit = True
            continue
        if key in singleton:
            raise ProfileError(f"safety policy repeats {key}")
        singleton[key] = value

    for key in ("schema_version", "maximum_request_age_ns", "maximum_state_age_ns",
                "robot_enabled", "emergency_stop_active"):
        if key not in singleton:
            raise ProfileError(f"safety policy is missing {key}")
    if singleton["schema_version"] != "1":
        raise ProfileError("safety policy schema_version must be 1")
    for key in ("maximum_request_age_ns", "maximum_state_age_ns"):
        if not singleton[key].isdigit() or int(singleton[key]) <= 0:
            raise ProfileError(f"safety policy {key} must be a positive integer")
    for key in ("robot_enabled", "emergency_stop_active"):
        if singleton[key] not in {"true", "false"}:
            raise ProfileError(f"safety policy {key} must be true or false")
    if len(joint_names) != len(set(joint_names)):
        raise ProfileError("safety policy repeats a joint_limit")
    return (joint_names, gripper_limit, singleton["robot_enabled"] == "true",
            singleton["emergency_stop_active"] == "true")


def validate(profile_path: Path, policy_path: Path) -> dict[str, Any]:
    profile, model_path = read_profile(profile_path)
    (policy_joints, has_gripper_limit, motion_enabled,
     emergency_stop_active) = read_policy(policy_path)
    expected = profile["controlled_joints"]
    if policy_joints != expected:
        raise ProfileError("safety policy joint_limit order must exactly match profile controlled_joints")
    profile_has_gripper = bool(profile.get("gripper_joints"))
    if profile_has_gripper != has_gripper_limit:
        raise ProfileError("safety policy gripper_limit must match profile gripper_joints")
    result = {
        "robot_id": profile["robot_id"],
        "hardware_adapter": profile["hardware_adapter"],
        "controlled_joint_count": len(expected),
        "gripper": profile_has_gripper,
        "capabilities": profile["capabilities"],
        "safety_policy": str(policy_path.resolve()),
        "motion_enabled": motion_enabled,
        "emergency_stop_active": emergency_stop_active,
    }
    if model_path is not None:
        result["model"] = str(model_path)
    return result


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="asteroid-profile",
        description="Check that a robot profile and Safety policy agree")
    parser.add_argument("validate", choices=["validate"])
    parser.add_argument("--profile", type=Path, required=True)
    parser.add_argument("--safety-policy", type=Path, required=True)
    args = parser.parse_args(argv)
    try:
        print(json.dumps(validate(args.profile, args.safety_policy), indent=2))
        return 0
    except ProfileError as error:
        print(f"asteroid-profile: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
