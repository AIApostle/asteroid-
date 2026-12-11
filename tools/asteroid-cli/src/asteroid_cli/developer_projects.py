"""Persistent host projects for Asteroid Developer.

Projects refer to Asteroid's existing profile and Safety policy; they do not
create a second source of truth for joint limits or hardware capabilities.
"""

from __future__ import annotations

import json
import os
import re
import subprocess
import tempfile
import uuid
from dataclasses import dataclass
from pathlib import Path

PROJECT_ID = re.compile(r"^[0-9a-f]{32}$")


class ProjectError(ValueError):
    pass


@dataclass(frozen=True)
class RobotProject:
    project_id: str
    name: str
    robot_name: str
    robot_type: str
    deployment: str
    profile: Path
    safety_policy: Path

    @property
    def runtime_id(self) -> str:
        """Robot workspace ID managed by the existing Asteroid CLI."""
        return f"developer-{self.project_id}"

    def as_json(self) -> dict[str, str | int]:
        return {
            "schema_version": 1,
            "project_id": self.project_id,
            "name": self.name,
            "robot_name": self.robot_name,
            "robot_type": self.robot_type,
            "deployment": self.deployment,
            "profile": str(self.profile),
            "safety_policy": str(self.safety_policy),
        }


@dataclass(frozen=True)
class ValidationResult:
    label: str
    ok: bool
    detail: str


class ProjectManager:
    def __init__(self, state_dir: Path, root: Path) -> None:
        self.state_dir = state_dir / "developer" / "projects"
        self.root = root

    def create(self, name: str, robot_name: str, robot_type: str,
               deployment: str) -> RobotProject:
        name, robot_name = name.strip(), robot_name.strip()
        if not name or len(name) > 80 or not robot_name or len(robot_name) > 80:
            raise ProjectError("Project and robot names must contain 1–80 characters.")
        if any(ord(char) < 32 for char in name + robot_name):
            raise ProjectError("Names may not contain control characters.")
        if robot_type != "humanoid" or deployment != "simulation":
            raise ProjectError("Only humanoid simulation projects are supported today.")
        project = RobotProject(
            uuid.uuid4().hex, name, robot_name, robot_type, deployment,
            self.root / "profiles/virtual-humanoid/robot_profile.json",
            self.root / "profiles/virtual-humanoid/safety_policy.conf",
        )
        if not project.profile.is_file() or not project.safety_policy.is_file():
            raise ProjectError("The packaged virtual robot profile or Safety policy is missing.")
        self.state_dir.mkdir(parents=True, exist_ok=True, mode=0o700)
        self.state_dir.chmod(0o700)
        destination = self.state_dir / f"{project.project_id}.json"
        fd, temporary = tempfile.mkstemp(prefix=".project-", dir=self.state_dir)
        try:
            with os.fdopen(fd, "w", encoding="utf-8") as stream:
                json.dump(project.as_json(), stream, indent=2)
                stream.write("\n")
            os.chmod(temporary, 0o600)
            os.replace(temporary, destination)
        finally:
            if os.path.exists(temporary):
                os.unlink(temporary)
        return project

    def load(self, project_id: str) -> RobotProject:
        if not PROJECT_ID.fullmatch(project_id):
            raise ProjectError("Invalid project ID.")
        path = self.state_dir / f"{project_id}.json"
        try:
            raw = json.loads(path.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError) as error:
            raise ProjectError(f"Could not load project {project_id}: {error}") from error
        if not isinstance(raw, dict) or raw.get("schema_version") != 1 or raw.get("project_id") != project_id:
            raise ProjectError(f"Project {project_id} has an unsupported schema.")
        try:
            project = RobotProject(
                project_id, raw["name"], raw["robot_name"], raw["robot_type"],
                raw["deployment"], Path(raw["profile"]), Path(raw["safety_policy"]),
            )
        except (KeyError, TypeError, ValueError) as error:
            raise ProjectError(f"Project {project_id} is incomplete.") from error
        if (not all(isinstance(value, str) and value for value in
                    (project.name, project.robot_name, project.robot_type, project.deployment))
                or project.robot_type != "humanoid" or project.deployment != "simulation"):
            raise ProjectError(f"Project {project_id} has unsupported configuration.")
        return project

    def list_projects(self) -> list[RobotProject]:
        if not self.state_dir.is_dir():
            return []
        return [self.load(path.stem) for path in sorted(self.state_dir.glob("*.json"))
                if PROJECT_ID.fullmatch(path.stem)]

    def profile(self, project: RobotProject) -> dict:
        try:
            value = json.loads(project.profile.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError) as error:
            raise ProjectError(f"Could not read robot profile: {error}") from error
        if not isinstance(value, dict):
            raise ProjectError("Robot profile is not a JSON object.")
        return value

    def validate(self, project: RobotProject) -> list[ValidationResult]:
        results = [
            ValidationResult("Compute target", project.deployment == "simulation",
                             "QNX 8.0 x86_64 virtual target"),
            ValidationResult("Robot profile", project.profile.is_file(), str(project.profile)),
            ValidationResult("Safety policy", project.safety_policy.is_file(),
                             str(project.safety_policy)),
        ]
        if not results[1].ok or not results[2].ok:
            return results
        command = [str(self.root / "tools/asteroid-profile"), "validate",
                   "--profile", str(project.profile), "--safety-policy",
                   str(project.safety_policy)]
        try:
            completed = subprocess.run(command, capture_output=True, text=True,
                                       timeout=15, check=False)
            detail = (completed.stderr or completed.stdout).strip()[:500]
            results.append(ValidationResult("Profile and Safety contract",
                                            completed.returncode == 0,
                                            detail or "Validator completed."))
        except (OSError, subprocess.TimeoutExpired) as error:
            results.append(ValidationResult("Profile and Safety contract", False,
                                            str(error)))
        return results
