from __future__ import annotations

import base64
import importlib.util
import json
from types import SimpleNamespace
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
    return _action_request()


def _action_request() -> dict[str, Any]:
    return {
        "schema_version": 1,
        "instruction": "Wave once.",
        "robot": {
            "profile_id": "unitree.h1.reference",
            "capabilities": ["joint_state_feedback@1", "motion.request@1"],
            "available_actions": [
                {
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
            ],
        },
        "observation": {"images": [], "state": {}},
    }


def _response() -> dict[str, Any]:
    return {
        "schema_version": 1,
        "action_id": "humanoid.wave",
        "arguments": {"repetitions": 1},
        "confidence": 0.9,
        "explanation": "A bounded wave is available.",
    }


def test_builtin_action_response_is_checked_against_catalog_schema() -> None:
    request = _action_request()
    response = {
        "schema_version": 1,
        "action_id": "humanoid.wave",
        "arguments": {"repetitions": 2},
        "confidence": 0.9,
        "explanation": "A bounded wave is available.",
    }

    result = vla.validate_response(response, request)

    assert result["action_id"] == "humanoid.wave"
    assert result["arguments"] == {"repetitions": 2}
    assert result["required_capabilities"] == [
        "joint_state_feedback@1",
        "motion.request@1",
    ]


def test_builtin_action_response_rejects_out_of_schema_arguments() -> None:
    request = _action_request()
    response = {
        "schema_version": 1,
        "action_id": "humanoid.wave",
        "arguments": {"repetitions": 2, "target_position_rad": 1.0},
        "confidence": 0.9,
        "explanation": "Attempt to provide a direct target.",
    }

    with pytest.raises(vla.VLAError):
        vla.validate_response(response, request)


def test_builtin_action_response_rejects_out_of_range_values() -> None:
    response = {
        "schema_version": 1,
        "action_id": "humanoid.wave",
        "arguments": {"repetitions": 4},
        "confidence": 0.9,
    }

    with pytest.raises(vla.VLAError, match="outside its numeric bounds"):
        vla.validate_response(response, _action_request())


def test_vla_accepts_only_bounded_16khz_pcm_audio() -> None:
    request = _action_request()
    request["audio"] = {
        "mime_type": "audio/pcm;rate=16000",
        "data_base64": base64.b64encode(b"\x00\x00" * 1600).decode("ascii"),
    }

    assert vla.validate_request(request)["audio"]["mime_type"] == "audio/pcm;rate=16000"

    request["audio"]["mime_type"] = "audio/wav"
    with pytest.raises(vla.VLAError, match="16 kHz PCM"):
        vla.validate_request(request)

    request["audio"] = {
        "mime_type": "audio/pcm;rate=16000",
        "data_base64": "not-base64",
    }
    with pytest.raises(vla.VLAError, match="invalid"):
        vla.validate_request(request)

    request["audio"] = {
        "mime_type": "audio/pcm;rate=16000",
        "data_base64": base64.b64encode(
            b"\x00\x00" * (vla.MAX_AUDIO_BYTES // 2 + 1)
        ).decode("ascii"),
    }
    with pytest.raises(vla.VLAError, match="30 seconds"):
        vla.validate_request(request)


def test_vla_rejects_unknown_request_and_response_fields() -> None:
    request = _action_request()
    request["robot"].pop("available_actions")
    with pytest.raises(vla.VLAError, match="available_actions"):
        vla.validate_request(request)

    with pytest.raises(vla.VLAError, match="unsupported fields"):
        vla.validate_response(
            {
                "schema_version": 1,
                "unsupported": "not part of the action contract",
                "confidence": 0.9,
            },
            _action_request(),
        )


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

    assert result["action_id"] == "humanoid.wave"
    assert opener.request.full_url == provider["endpoint"]
    assert opener.timeout == 12


def test_gemini_cloud_adapter_sends_key_and_returns_validated_action(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    opener = FakeOpener({
        "candidates": [{
            "content": {
                "parts": [{
                    "functionCall": {
                        "name": "propose_action",
                        "args": _response(),
                    }
                }]
            }
        }]
    })
    monkeypatch.setattr(vla.urllib.request, "build_opener", lambda *_: opener)
    monkeypatch.setenv("GEMINI_API_KEY", "test-key-not-a-real-credential")
    provider = {
        "id": "google.gemini-robotics-er-2-legacy",
        "adapter": "google-gemini-er",
        "model_role": "embodied_reasoner",
        "model_id": "gemini-robotics-er-2-preview",
        "endpoint": (
            "https://generativelanguage.googleapis.com/v1beta/models/"
            "gemini-robotics-er-2-preview:generateContent"
        ),
        "auth_env": "GEMINI_API_KEY",
    }

    result = vla.call_provider(provider, _request(), timeout=7)

    assert result["action_id"] == "humanoid.wave"
    assert opener.request.get_header("X-goog-api-key") == "test-key-not-a-real-credential"
    assert opener.timeout == 7


def test_gemini_observe_only_sends_camera_image_without_action_tool(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    opener = FakeOpener({
        "candidates": [{
            "content": {
                "parts": [{
                    "functionCall": {
                        "name": "complete_task",
                        "args": {
                            "confidence": 0.8,
                            "explanation": "A robot and a low barrier are visible.",
                        },
                    }
                }]
            }
        }]
    })
    monkeypatch.setattr(vla.urllib.request, "build_opener", lambda *_: opener)
    monkeypatch.setenv("GEMINI_API_KEY", "test-key-not-a-real-credential")
    provider = {
        "id": "google.gemini-robotics-er-2-legacy",
        "adapter": "google-gemini-er",
        "model_role": "embodied_reasoner",
        "model_id": "gemini-robotics-er-2-preview",
        "endpoint": (
            "https://generativelanguage.googleapis.com/v1beta/models/"
            "gemini-robotics-er-2-preview:generateContent"
        ),
        "auth_env": "GEMINI_API_KEY",
    }
    image = base64.b64encode(b"camera-frame").decode("ascii")
    request = _request()
    request["observe_only"] = True
    request["observation"]["images"] = [{
        "camera_id": "simulator-scene",
        "media_type": "image/png",
        "data_base64": image,
    }]

    result = vla.call_provider(provider, request, timeout=7)

    payload = json.loads(opener.request.data)
    assert result["decision"] == "complete"
    assert payload["tool_config"]["function_calling_config"]["allowed_function_names"] == [
        "complete_task"
    ]
    image_part = next(
        part
        for part in payload["contents"][0]["parts"]
        if "inline_data" in part
    )
    assert image_part["inline_data"] == {
        "mime_type": "image/png",
        "data": image,
    }


def test_gemini_cloud_adapter_reports_missing_key_without_request(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    monkeypatch.delenv("GEMINI_API_KEY", raising=False)
    provider = {
        "id": "google.gemini-robotics-er-2-legacy",
        "adapter": "google-gemini-er",
        "model_role": "embodied_reasoner",
        "model_id": "gemini-robotics-er-2-preview",
        "endpoint": (
            "https://generativelanguage.googleapis.com/v1beta/models/"
            "gemini-robotics-er-2-preview:generateContent"
        ),
        "auth_env": "GEMINI_API_KEY",
    }

    with pytest.raises(vla.VLAError, match="GEMINI_API_KEY"):
        vla.call_provider(provider, _request(), timeout=7)


class FakeLiveSession:
    def __init__(self, function_call: Any) -> None:
        self.function_call = function_call
        self.sent_content: Any = None
        self.sent_tool_response: Any = None
        self.sent_realtime_inputs: list[dict[str, Any]] = []

    async def __aenter__(self) -> FakeLiveSession:
        return self

    async def __aexit__(self, *_: object) -> None:
        return None

    async def send_client_content(self, **kwargs: Any) -> None:
        self.sent_content = kwargs

    async def send_tool_response(self, **kwargs: Any) -> None:
        self.sent_tool_response = kwargs

    async def send_realtime_input(self, **kwargs: Any) -> None:
        self.sent_realtime_inputs.append(kwargs)

    async def receive(self) -> Any:
        yield SimpleNamespace(
            tool_call=SimpleNamespace(function_calls=[self.function_call]),
            server_content=None,
        )


class FakeLiveTypes:
    class Part:
        def __init__(self, **kwargs: Any) -> None:
            self.kwargs = kwargs

    class Blob:
        def __init__(self, **kwargs: Any) -> None:
            self.kwargs = kwargs

    class Content:
        def __init__(self, **kwargs: Any) -> None:
            self.kwargs = kwargs

    class LiveConnectConfig:
        def __init__(self, **kwargs: Any) -> None:
            self.kwargs = kwargs

    class HttpOptions:
        def __init__(self, **kwargs: Any) -> None:
            self.kwargs = kwargs

    class FunctionResponse:
        def __init__(self, **kwargs: Any) -> None:
            self.kwargs = kwargs


def test_gemini_live_adapter_uses_blocking_action_proposal_and_validates_result(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    arguments = {
        "action_id": "humanoid.wave",
        "arguments": {"repetitions": 1},
        "confidence": 0.9,
        "explanation": "A bounded wave is available.",
    }
    session = FakeLiveSession(
        SimpleNamespace(name="propose_action", args=arguments, id="call-1")
    )
    captured: dict[str, Any] = {}

    class FakeLive:
        def connect(self, *, model: str, config: Any) -> FakeLiveSession:
            captured["model"] = model
            captured["config"] = config
            return session

    class FakeAsyncClient:
        live = FakeLive()

        async def aclose(self) -> None:
            return None

    class FakeClient:
        def __init__(self, **kwargs: Any) -> None:
            captured["client"] = kwargs
            self.aio = FakeAsyncClient()

    class FakeAPIError(Exception):
        pass

    fake_genai = SimpleNamespace(
        Client=FakeClient,
        errors=SimpleNamespace(APIError=FakeAPIError),
    )
    monkeypatch.setattr(
        vla, "_load_google_genai", lambda: (fake_genai, FakeLiveTypes)
    )
    monkeypatch.setattr(vla, "get_api_key", lambda provider_id: "mock-key")
    provider = vla.load_registry(vla.DEFAULT_REGISTRY)["providers"][0]

    result = vla.call_provider(provider, _action_request(), timeout=7)

    assert result["action_id"] == "humanoid.wave"
    assert captured["model"] == "gemini-robotics-er-2-streaming-preview"
    assert captured["client"]["api_key"] == "mock-key"
    declarations = captured["config"].kwargs["tools"][0]["function_declarations"]
    assert [item["name"] for item in declarations] == [
        "propose_action",
        "complete_task",
    ]
    assert all(item["behavior"] == "BLOCKING" for item in declarations)
    response = session.sent_tool_response["function_responses"][0].kwargs
    assert response["response"]["motion_executed"] is False


def test_gemini_live_adapter_streams_validated_audio_input(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    arguments = {
        "action_id": "humanoid.wave",
        "arguments": {"repetitions": 1},
        "confidence": 0.9,
        "explanation": "A bounded wave is available.",
    }
    session = FakeLiveSession(
        SimpleNamespace(name="propose_action", args=arguments, id="call-audio")
    )
    captured: dict[str, Any] = {}

    class FakeLive:
        def connect(self, *, model: str, config: Any) -> FakeLiveSession:
            captured["model"] = model
            captured["config"] = config
            return session

    class FakeAsyncClient:
        live = FakeLive()

        async def aclose(self) -> None:
            return None

    class FakeClient:
        def __init__(self, **kwargs: Any) -> None:
            self.aio = FakeAsyncClient()

    fake_genai = SimpleNamespace(
        Client=FakeClient,
        errors=SimpleNamespace(APIError=type("FakeAPIError", (Exception,), {})),
    )
    monkeypatch.setattr(vla, "_load_google_genai", lambda: (fake_genai, FakeLiveTypes))
    monkeypatch.setattr(vla, "get_api_key", lambda _provider_id: "mock-key")
    provider = vla.load_registry(vla.DEFAULT_REGISTRY)["providers"][0]
    request = _action_request()
    pcm = b"\x01\x00" * 1600
    request["audio"] = {
        "mime_type": "audio/pcm;rate=16000",
        "data_base64": base64.b64encode(pcm).decode("ascii"),
    }

    result = vla.call_provider(provider, request, timeout=7)

    assert result["action_id"] == "humanoid.wave"
    assert session.sent_content["turn_complete"] is False
    assert session.sent_realtime_inputs[0]["audio"].kwargs == {
        "data": pcm,
        "mime_type": "audio/pcm;rate=16000",
    }
    assert session.sent_realtime_inputs[1] == {"audio_stream_end": True}


def test_audio_request_requires_gemini_live_provider() -> None:
    request = _action_request()
    request["audio"] = {
        "mime_type": "audio/pcm;rate=16000",
        "data_base64": base64.b64encode(b"\x00\x00" * 1600).decode("ascii"),
    }
    provider = {"adapter": "google-gemini-er"}

    with pytest.raises(vla.VLAError, match="Gemini Live"):
        vla.call_provider(provider, request, timeout=7)


def test_gemini_live_adapter_requires_keyring_credential(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    monkeypatch.setattr(vla, "get_api_key", lambda _provider_id: None)
    provider = vla.load_registry(vla.DEFAULT_REGISTRY)["providers"][0]

    with pytest.raises(vla.VLAError, match="asteroid ai configure"):
        vla.call_provider(provider, _request(), timeout=7)


def test_gemini_live_config_is_accepted_by_google_genai_sdk() -> None:
    from google.genai import types

    declarations = vla._gemini_live_declarations(_action_request())
    config = vla._gemini_live_config(types, declarations)

    assert config.response_modalities == ["TEXT"]
    assert config.tools[0].function_declarations[0].behavior == "BLOCKING"
    assert config.system_instruction.parts[0].text


def test_provider_registry_selects_the_streaming_preview_model() -> None:
    provider = vla.load_registry(vla.DEFAULT_REGISTRY)["providers"][0]

    assert provider["adapter"] == "google-gemini-er-live"
    assert provider["model_id"] == "gemini-robotics-er-2-streaming-preview"
    assert provider["model_role"] == "embodied_reasoner"
