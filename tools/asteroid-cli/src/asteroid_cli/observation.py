"""Host-side Observation Service that obtains sensor data through QNX Hardware Service."""

from __future__ import annotations

import argparse
import ipaddress
import json
import os
import subprocess
import time
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
from typing import Any

from .host_camera import HostCameraAdapter, HostCameraError


def _unique_json_object(pairs: list[tuple[str, Any]]) -> dict[str, Any]:
    result: dict[str, Any] = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"duplicate JSON key: {key}")
        result[key] = value
    return result


class ObservationSource:
    def __init__(
        self,
        profile_path: Path,
        observer_command: Path,
        timeout: float,
        *,
        host_camera: bool = False,
    ) -> None:
        profile = json.loads(
            profile_path.read_text(encoding="utf-8"),
            object_pairs_hook=_unique_json_object,
        )
        if not isinstance(profile, dict) or profile.get("schema_version") != 1:
            raise ValueError("robot profile must use schema_version 1")
        self.profile_id = profile.get("robot_id")
        if not isinstance(self.profile_id, str) or not self.profile_id:
            raise ValueError("robot profile has no robot_id")
        capabilities = profile.get("capabilities")
        if host_camera and (
            not isinstance(capabilities, list)
            or not any(
                isinstance(capability, dict)
                and capability.get("id") == "camera.frame"
                and isinstance(capability.get("interface_version"), int)
                and not isinstance(capability.get("interface_version"), bool)
                and capability.get("interface_version") == 1
                for capability in capabilities
            )
        ):
            raise ValueError("host camera bridge requires camera.frame@1 in the profile")
        self.observer_command = observer_command
        self.timeout = timeout
        self.host_camera = host_camera
        self.camera = HostCameraAdapter() if host_camera else None

    def _run_observer(
        self, command: str, *, input_bytes: bytes | None = None
    ) -> subprocess.CompletedProcess[bytes]:
        try:
            result = subprocess.run(
                [str(self.observer_command), command],
                check=False,
                capture_output=True,
                input=input_bytes,
                timeout=self.timeout,
                env=os.environ.copy(),
            )
        except (OSError, subprocess.SubprocessError) as error:
            raise RuntimeError(f"QNX Observation Service request failed: {error}") from error
        if result.returncode:
            detail = result.stderr.decode("utf-8", errors="replace").strip()[:256]
            raise RuntimeError(
                f"QNX Observation Service failed: {detail or f'exit {result.returncode}'}"
            )
        return result

    def capture(self) -> dict[str, Any]:
        if self.camera is not None:
            try:
                frame = self.camera.capture_png()
            except HostCameraError as error:
                raise RuntimeError(str(error)) from error
            self._run_observer("camera-frame", input_bytes=frame)

        result = self._run_observer("observe")
        try:
            envelope = json.loads(
                result.stdout.decode("utf-8"),
                object_pairs_hook=_unique_json_object,
            )
        except (UnicodeDecodeError, json.JSONDecodeError, ValueError) as error:
            raise RuntimeError("QNX Observation Service returned invalid JSON") from error
        if (
            not isinstance(envelope, dict)
            or envelope.get("schema_version") != 1
            or envelope.get("robot_profile_id") != self.profile_id
            or not isinstance(envelope.get("observation"), dict)
        ):
            raise RuntimeError(
                "QNX Observation Service returned a profile or schema mismatch"
            )
        observation = envelope["observation"]
        images = observation.get("images")
        state = observation.get("state")
        if (
            not isinstance(images, list)
            or not images
            or not isinstance(state, dict)
            or not isinstance(state.get("joints"), list)
        ):
            raise RuntimeError("QNX Observation Service returned incomplete sensor data")
        for image in images:
            if (
                not isinstance(image, dict)
                or image.get("media_type")
                not in {"image/png", "image/jpeg", "image/webp"}
                or not isinstance(image.get("camera_id"), str)
                or not isinstance(image.get("data_base64"), str)
            ):
                raise RuntimeError(
                    "QNX Observation Service returned a malformed camera frame"
                )
        observation["state"]["timestamp_monotonic_ns"] = time.monotonic_ns()
        return envelope


class ObservationHandler(BaseHTTPRequestHandler):
    source: ObservationSource

    def do_GET(self) -> None:
        if self.path == "/health":
            self._reply(200, {"schema_version": 1, "status": "healthy"})
            return
        if self.path != "/v1/observation":
            self._reply(404, {"error": "not found"})
            return
        try:
            self._reply(200, self.source.capture())
        except (OSError, RuntimeError, ValueError) as error:
            self._reply(503, {"error": str(error)[:256]})

    def _reply(self, status: int, body: dict[str, Any]) -> None:
        encoded = json.dumps(body, separators=(",", ":")).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(encoded)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(encoded)

    def log_message(self, format: str, *args: Any) -> None:
        return


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--profile", type=Path, required=True)
    parser.add_argument("--observer-command", type=Path, required=True)
    parser.add_argument("--listen-host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=7780)
    parser.add_argument("--timeout", type=float, default=15.0)
    parser.add_argument("--host-camera", action="store_true")
    args = parser.parse_args()
    if not 1 <= args.port <= 65535:
        parser.error("port must be between 1 and 65535")
    if not 1 <= args.timeout <= 60:
        parser.error("timeout must be between 1 and 60 seconds")
    try:
        listen_is_loopback = args.listen_host.lower() == "localhost" or ipaddress.ip_address(
            args.listen_host
        ).is_loopback
    except ValueError:
        listen_is_loopback = False
    if not listen_is_loopback:
        parser.error("the unauthenticated observation endpoint must bind to loopback")
    source = ObservationSource(
        args.profile,
        args.observer_command,
        args.timeout,
        host_camera=args.host_camera,
    )

    class Handler(ObservationHandler):
        pass

    Handler.source = source
    server = HTTPServer((args.listen_host, args.port), Handler)
    print(
        f"Asteroid Observation Service listening on "
        f"http://{args.listen_host}:{args.port}",
        flush=True,
    )
    camera_source = (
        "host webcam bridged through QNX"
        if args.host_camera
        else "QNX Hardware Service"
    )
    print(
        f"Profile: {source.profile_id}; camera and state source: {camera_source}",
        flush=True,
    )
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()


if __name__ == "__main__":
    main()
