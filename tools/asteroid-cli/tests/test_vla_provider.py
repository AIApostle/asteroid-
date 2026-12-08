from __future__ import annotations

import importlib.util
import json
from pathlib import Path
from typing import Any

import pytest

MODULE_PATH = Path(__file__).parents[3] / "tools/asteroid_vla.py"
SPEC = importlib.util.spec_from_file_location("asteroid_vla", MODULE_PATH)
assert SPEC is not None and SPEC.loader is not None
vla = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(vla)


class FakeResponse:
    def __init__(self, body: dict[str, Any]) -> None:
        self.body = json.dumps(body).encode("utf-8")

    def __enter__(self) -> FakeResponse:
        return self

    def __exit__(self, *_: object) -> None:
        return None

    def read(self, _limit: int) -> bytes:
        return self.body


class FakeOpener:
    def __init__(self, body: dict[str, Any]) -> None:
        self.body = body
        self.request: Any = None
        self.timeout: float | None = None

    def open(self, request: Any, timeout: float) -> FakeResponse:
        self.request = request
        self.timeout = timeout
        return FakeResponse(self.body)


def _request() -> dict[str, Any]:
    return {
        "schema_version": 1,
        "instruction": "Check the robot status",
        "robot": {
            "profile_id": "test.humanoid",
            "capabilities": ["joint_state_feedback@1"],
            "available_skills": ["asteroid.status"],
            "available_skill_actions": {"asteroid.status": ["status"]},
        },
        "observation": {"images": [], "state": {}},
    }


def _response() -> dict[str, Any]:
    return {
        "schema_version": 1,
        "skill_id": "asteroid.status",
        "goal": {"action": "status"},
        "required_capabilities": [],
        "confidence": 0.9,
        "explanation": "Status is available.",
    }


def test_local_provider_uses_asteroid_json_contract(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    opener = FakeOpener(_response())
    monkeypatch.setattr(vla.urllib.request, "build_opener", lambda *_: opener)
    provider = {
        "adapter": "asteroid-json-http",
        "endpoint": "http://127.0.0.1:8080/asteroid/v1/infer",
    }

    result = vla.call_provider(provider, _request(), timeout=12)

    assert result["skill_id"] == "asteroid.status"
    assert opener.request.full_url == provider["endpoint"]
    assert opener.timeout == 12


def test_gemini_cloud_adapter_sends_key_and_returns_validated_goal(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    opener = FakeOpener({
        "candidates": [{
            "content": {
                "parts": [{
                    "functionCall": {
                        "name": "propose_skill_goal",
                        "args": _response(),
                    }
                }]
            }
        }]
    })
    monkeypatch.setattr(vla.urllib.request, "build_opener", lambda *_: opener)
    monkeypatch.setenv("GEMINI_API_KEY", "test-key-not-a-real-credential")
    provider = vla.load_registry(vla.DEFAULT_REGISTRY)["providers"][0]

    result = vla.call_provider(provider, _request(), timeout=7)

    assert result["skill_id"] == "asteroid.status"
    assert opener.request.get_header("X-goog-api-key") == "test-key-not-a-real-credential"
    assert opener.timeout == 7


def test_gemini_cloud_adapter_reports_missing_key_without_request(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    monkeypatch.delenv("GEMINI_API_KEY", raising=False)
    provider = vla.load_registry(vla.DEFAULT_REGISTRY)["providers"][0]

    with pytest.raises(vla.VLAError, match="GEMINI_API_KEY"):
        vla.call_provider(provider, _request(), timeout=7)
