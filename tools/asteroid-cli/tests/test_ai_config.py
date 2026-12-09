from __future__ import annotations

from types import ModuleType, SimpleNamespace

import pytest
from keyring.backend import KeyringBackend
from keyring.backends.chainer import ChainerBackend

from asteroid_cli import ai_config, setup_gui


def _fake_keyring(
    *,
    set_password: object | None = None,
    get_password: object | None = None,
) -> ModuleType:
    module = ModuleType("keyring")
    backend_type = type(
        "SecretServiceKeyring",
        (KeyringBackend,),
        {
            "__module__": "keyring.backends.SecretService",
            "set_password": lambda _self, *args: set_password(*args),
            "get_password": lambda _self, *args: get_password(*args),
        },
    )
    setattr(module, "get_keyring", lambda: backend_type())
    setattr(module, "set_password", set_password)
    setattr(module, "get_password", get_password)
    return module


def test_store_api_key_uses_operating_system_credential_manager(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    saved: list[tuple[str, str, str]] = []
    monkeypatch.setattr(
        ai_config,
        "keyring",
        _fake_keyring(set_password=lambda *args: saved.append(args)),
    )

    ai_config.store_api_key("test.provider", "  mock-key  ")

    assert saved == [(ai_config.CREDENTIAL_SERVICE, "test.provider", "mock-key")]


def test_store_api_key_accepts_a_chainer_of_os_keyrings(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    saved: list[tuple[str, str, str]] = []
    module = _fake_keyring(set_password=lambda *args: saved.append(args))
    secret_service = module.get_keyring()
    libsecret_type = type(
        "LibsecretKeyring",
        (KeyringBackend,),
        {
            "__module__": "keyring.backends.libsecret",
            "set_password": lambda _self, *args: saved.append(args),
            "get_password": lambda _self, *_args: None,
        },
    )
    chainer_type = type(
        "TestChainerBackend",
        (ChainerBackend,),
        {
            "__module__": "keyring.backends.chainer",
            "backends": property(
                lambda _self: [secret_service, libsecret_type()]
            ),
        },
    )
    setattr(module, "get_keyring", lambda: chainer_type())
    monkeypatch.setattr(ai_config, "keyring", module)

    ai_config.store_api_key("test.provider", "mock-key")

    assert saved == [(ai_config.CREDENTIAL_SERVICE, "test.provider", "mock-key")]


def test_store_api_key_rejects_chainer_with_file_backend(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    module = _fake_keyring()
    secret_service = module.get_keyring()
    file_type = type("FileKeyring", (), {"__module__": "keyrings.alt.file"})
    chainer_type = type(
        "TestChainerBackend",
        (ChainerBackend,),
        {
            "__module__": "keyring.backends.chainer",
            "backends": property(lambda _self: [secret_service, file_type()]),
        },
    )
    setattr(module, "get_keyring", lambda: chainer_type())
    monkeypatch.setattr(ai_config, "keyring", module)

    with pytest.raises(ai_config.CredentialStoreError, match="file-based"):
        ai_config.store_api_key("test.provider", "mock-key")


def test_store_api_key_rejects_empty_key(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    monkeypatch.setattr(ai_config, "keyring", _fake_keyring())

    with pytest.raises(ai_config.CredentialStoreError, match="non-empty"):
        ai_config.store_api_key("test.provider", " \n ")


def test_saving_key_closes_setup_before_startup_continues(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    events: list[str] = []
    monkeypatch.setattr(
        setup_gui,
        "store_api_key",
        lambda provider_id, _api_key: events.append(f"saved:{provider_id}"),
    )

    setup_gui._store_key_and_close(
        "test.provider",
        "mock-key",
        lambda: events.append("closed"),
    )

    assert events == ["saved:test.provider", "closed"]


def test_get_api_key_does_not_expose_keyring_errors(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    def fail(_service: str, _account: str) -> None:
        raise ai_config.KeyringError("credential backend detail")

    monkeypatch.setattr(
        ai_config,
        "keyring",
        _fake_keyring(get_password=fail),
    )

    with pytest.raises(ai_config.CredentialStoreError, match="unavailable or locked"):
        ai_config.get_api_key("test.provider")


def test_file_based_keyring_backend_is_rejected(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    module = _fake_keyring()
    backend_type = type(
        "PlaintextKeyring",
        (),
        {"__module__": "keyrings.alt.file"},
    )
    setattr(module, "get_keyring", lambda: backend_type())
    monkeypatch.setattr(ai_config, "keyring", module)

    with pytest.raises(ai_config.CredentialStoreError, match="file-based"):
        ai_config.store_api_key("test.provider", "mock-key")


def test_setup_connection_uses_google_live_streaming_endpoint(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    captured: dict[str, object] = {}

    class FakeSession:
        async def __aenter__(self) -> FakeSession:
            return self

        async def __aexit__(self, *_: object) -> None:
            return None

        async def send_client_content(self, **_: object) -> None:
            return None

        async def receive(self) -> object:
            yield SimpleNamespace(
                server_content=SimpleNamespace(
                    model_turn=SimpleNamespace(
                        parts=[SimpleNamespace(text="ready")]
                    ),
                    turn_complete=True,
                )
            )

    class FakeLive:
        def connect(self, *, model: str, config: object) -> FakeSession:
            captured["model"] = model
            captured["config"] = config
            return FakeSession()

    class FakeAsyncClient:
        live = FakeLive()

        async def aclose(self) -> None:
            return None

    class FakeClient:
        def __init__(self, **kwargs: object) -> None:
            captured["client"] = kwargs
            self.aio = FakeAsyncClient()

    monkeypatch.setattr(
        setup_gui,
        "genai",
        SimpleNamespace(Client=FakeClient, errors=setup_gui.genai.errors),
    )

    assert setup_gui.test_live_connection("mock-key") is True

    assert captured["model"] == "gemini-robotics-er-2-streaming-preview"
    assert captured["client"] == {
        "api_key": "mock-key",
        "http_options": setup_gui.types.HttpOptions(api_version="v1beta"),
    }


def test_setup_connection_accepts_completed_turn_without_text(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    class FakeSession:
        async def __aenter__(self) -> FakeSession:
            return self

        async def __aexit__(self, *_: object) -> None:
            return None

        async def send_client_content(self, **_: object) -> None:
            return None

        async def receive(self) -> object:
            yield SimpleNamespace(
                server_content=SimpleNamespace(
                    model_turn=SimpleNamespace(parts=[]),
                    turn_complete=True,
                )
            )

    class FakeLive:
        def connect(self, **_: object) -> FakeSession:
            return FakeSession()

    class FakeAsyncClient:
        live = FakeLive()

        async def aclose(self) -> None:
            return None

    class FakeClient:
        def __init__(self, **_: object) -> None:
            self.aio = FakeAsyncClient()

    monkeypatch.setattr(
        setup_gui,
        "genai",
        SimpleNamespace(Client=FakeClient, errors=setup_gui.genai.errors),
    )

    assert setup_gui.test_live_connection("mock-key") is False


def test_setup_connection_rejects_stream_ending_before_turn_complete(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    class FakeSession:
        async def __aenter__(self) -> FakeSession:
            return self

        async def __aexit__(self, *_: object) -> None:
            return None

        async def send_client_content(self, **_: object) -> None:
            return None

        async def receive(self) -> object:
            if False:
                yield None

    class FakeLive:
        def connect(self, **_: object) -> FakeSession:
            return FakeSession()

    class FakeAsyncClient:
        live = FakeLive()

        async def aclose(self) -> None:
            return None

    class FakeClient:
        def __init__(self, **_: object) -> None:
            self.aio = FakeAsyncClient()

    monkeypatch.setattr(
        setup_gui,
        "genai",
        SimpleNamespace(Client=FakeClient, errors=setup_gui.genai.errors),
    )

    with pytest.raises(
        ai_config.CredentialStoreError,
        match="ended before completing",
    ):
        setup_gui.test_live_connection("mock-key")


def test_setup_connection_rejects_empty_key() -> None:
    with pytest.raises(ai_config.CredentialStoreError, match="non-empty"):
        setup_gui.test_live_connection(" \n ")


def test_setup_can_test_a_saved_key_without_reentering_it(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    monkeypatch.setattr(
        ai_config,
        "keyring",
        _fake_keyring(get_password=lambda *_: "saved-mock-key"),
    )

    assert setup_gui._key_for_test("test.provider", "") == "saved-mock-key"


def test_setup_reports_when_there_is_no_entered_or_saved_key(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    monkeypatch.setattr(
        ai_config,
        "keyring",
        _fake_keyring(get_password=lambda *_: None),
    )

    with pytest.raises(ai_config.CredentialStoreError, match="Enter an API key"):
        setup_gui._key_for_test("test.provider", "")


def test_setup_diagnostic_redacts_key_and_bounds_error_text() -> None:
    diagnostic = setup_gui._safe_diagnostic(
        RuntimeError("rejected secret-key-value " + "x" * 500),
        "secret-key-value",
    )

    assert "secret-key-value" not in diagnostic
    assert "[redacted]" in diagnostic
    assert len(diagnostic) <= 425
