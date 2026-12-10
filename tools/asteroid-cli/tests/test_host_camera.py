from __future__ import annotations

import sys
from types import SimpleNamespace

import pytest

from asteroid_cli import host_camera


def test_host_camera_encodes_and_releases_a_png(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    class Camera:
        def __init__(self) -> None:
            self.released = False

        def isOpened(self) -> bool:
            return True

        def read(self) -> tuple[bool, object]:
            return True, object()

        def release(self) -> None:
            self.released = True

    camera = Camera()
    monkeypatch.setitem(
        sys.modules,
        "cv2",
        SimpleNamespace(
            VideoCapture=lambda _device: camera,
            imencode=lambda _extension, _image: (
                True,
                SimpleNamespace(tobytes=lambda: b"\x89PNG\r\n\x1a\nframe"),
            ),
            error=RuntimeError,
        ),
    )

    frame = host_camera.HostCameraAdapter().capture_png()

    assert frame == b"\x89PNG\r\n\x1a\nframe"
    assert camera.released


def test_host_camera_reports_a_missing_device(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    class Camera:
        def __init__(self) -> None:
            self.released = False

        def isOpened(self) -> bool:
            return False

        def release(self) -> None:
            self.released = True

    camera = Camera()
    monkeypatch.setitem(
        sys.modules,
        "cv2",
        SimpleNamespace(
            VideoCapture=lambda _device: camera,
            error=RuntimeError,
        ),
    )

    with pytest.raises(host_camera.HostCameraError, match="could not open"):
        host_camera.HostCameraAdapter().capture_png()
    assert camera.released
