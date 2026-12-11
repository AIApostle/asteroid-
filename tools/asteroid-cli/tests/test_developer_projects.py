from __future__ import annotations

import json
from pathlib import Path

import pytest

from asteroid_cli.developer_projects import ProjectError, ProjectManager


def _fixture(tmp_path: Path) -> ProjectManager:
    root = tmp_path / "source"
    profile = root / "profiles/virtual-humanoid/robot_profile.json"
    policy = root / "profiles/virtual-humanoid/safety_policy.conf"
    validator = root / "tools/asteroid-profile"
    profile.parent.mkdir(parents=True)
    policy.parent.mkdir(parents=True, exist_ok=True)
    validator.parent.mkdir(parents=True)
    profile.write_text(json.dumps({"schema_version": 1, "controlled_joints": ["elbow"]}))
    policy.write_text("schema_version=1\n")
    validator.write_text("#!/bin/sh\nexit 0\n")
    validator.chmod(0o755)
    return ProjectManager(tmp_path / "state", root)


def test_project_persists_and_loads_between_managers(tmp_path: Path) -> None:
    manager = _fixture(tmp_path)
    created = manager.create("Demo", "Demo Humanoid", "humanoid", "simulation")
    reopened = ProjectManager(tmp_path / "state", manager.root)
    assert reopened.load(created.project_id) == created
    assert created.runtime_id == f"developer-{created.project_id}"
    assert reopened.list_projects() == [created]
    assert (reopened.state_dir / f"{created.project_id}.json").stat().st_mode & 0o777 == 0o600


def test_invalid_project_and_broken_policy_are_reported(tmp_path: Path) -> None:
    manager = _fixture(tmp_path)
    with pytest.raises(ProjectError, match="Only humanoid simulation"):
        manager.create("Demo", "Robot", "mobile", "simulation")
    project = manager.create("Demo", "Robot", "humanoid", "simulation")
    project.safety_policy.unlink()
    results = manager.validate(project)
    assert any(result.label == "Safety policy" and not result.ok for result in results)
    assert not any(result.label == "Profile and Safety contract" for result in results)


def test_validator_failure_is_not_reported_as_ready(tmp_path: Path) -> None:
    manager = _fixture(tmp_path)
    project = manager.create("Demo", "Robot", "humanoid", "simulation")
    validator = manager.root / "tools/asteroid-profile"
    validator.write_text("#!/bin/sh\necho 'bad joint limit' >&2\nexit 1\n")
    results = manager.validate(project)
    assert results[-1].ok is False
    assert "bad joint limit" in results[-1].detail
