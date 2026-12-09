from __future__ import annotations

from typing import Final

import keyring
from keyring.backend import KeyringBackend
from keyring.backends.chainer import ChainerBackend
from keyring.errors import KeyringError

CREDENTIAL_SERVICE: Final = "asteroid-vla"
DEFAULT_GEMINI_PROVIDER: Final = "google.gemini-robotics-er-2"
SECURE_BACKEND_MODULES: Final = (
    "keyring.backends.SecretService",
    "keyring.backends.libsecret",
    "keyring.backends.kwallet",
    "keyring.backends.macOS",
    "keyring.backends.Windows",
)


class CredentialStoreError(RuntimeError):
    """The operating-system credential store could not be used."""


def _is_supported_backend(backend: KeyringBackend) -> bool:
    if isinstance(backend, ChainerBackend):
        children = backend.backends
        return bool(children) and all(_is_supported_backend(child) for child in children)

    backend_module = type(backend).__module__
    return any(
        backend_module == prefix or backend_module.startswith(prefix + ".")
        for prefix in SECURE_BACKEND_MODULES
    )


def _secure_keyring() -> KeyringBackend:
    try:
        backend = keyring.get_keyring()
    except KeyringError as error:
        raise CredentialStoreError(
            "The operating-system credential manager is unavailable."
        ) from error
    if not isinstance(backend, KeyringBackend) or not _is_supported_backend(backend):
        raise CredentialStoreError(
            "No supported operating-system credential backend is active. "
            "Configure Secret Service or another supported OS keyring; Asteroid "
            "will not use a file-based credential backend."
        )
    return backend


def store_api_key(provider_id: str, api_key: str) -> None:
    value = api_key.strip()
    if not value or len(value) > 4096:
        raise CredentialStoreError(
            "Enter a non-empty API key no longer than 4096 characters."
        )
    try:
        _secure_keyring().set_password(CREDENTIAL_SERVICE, provider_id, value)
    except KeyringError as error:
        raise CredentialStoreError(
            "The operating-system credential manager is unavailable or locked. "
            "Asteroid will not save the key to a file."
        ) from error


def get_api_key(provider_id: str) -> str | None:
    backend = _secure_keyring()
    try:
        return backend.get_password(CREDENTIAL_SERVICE, provider_id)
    except KeyringError as error:
        raise CredentialStoreError(
            "The operating-system credential manager is unavailable or locked."
        ) from error
