"""Strict loader for the shared robot profile consumed by simulator tools."""

from __future__ import annotations

import json
from pathlib import Path
from typing import Any


def _unique_object(pairs: list[tuple[str, Any]]) -> dict[str, Any]:
    result: dict[str, Any] = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"robot profile contains duplicate JSON key: {key}")
        result[key] = value
    return result


def _reject_constant(value: str) -> None:
    raise ValueError(f"robot profile contains non-standard JSON constant: {value}")


def load_robot_profile(path: Path) -> dict[str, Any]:
    profile = json.loads(path.read_text(encoding="utf-8"),
                         object_pairs_hook=_unique_object,
                         parse_constant=_reject_constant)
    if not isinstance(profile, dict) or profile.get("schema_version") != 1:
        raise ValueError("robot profile must be an object using schema_version 1")
    return profile
