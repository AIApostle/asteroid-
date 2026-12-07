"""Host-side Observation Service for the MuJoCo reference embodiment."""

from __future__ import annotations

import argparse
import base64
import json
import ipaddress
import socket
import struct
import time
import zlib
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
from typing import Any

import mujoco
import numpy as np

from . import profile, protocol

PROJECT_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_PROFILE = PROJECT_ROOT / "robot_profile.json"


def _png_chunk(kind: bytes, data: bytes) -> bytes:
    body = kind + data
    return struct.pack("!I", len(data)) + body + struct.pack("!I", zlib.crc32(body) & 0xFFFFFFFF)


def encode_png(rgb: np.ndarray) -> bytes:
    if (rgb.dtype != np.uint8 or rgb.ndim != 3 or rgb.shape[2] != 3 or
            not 1 <= rgb.shape[0] <= 1200 or not 1 <= rgb.shape[1] <= 1600):
        raise ValueError("renderer returned an unsupported RGB frame")
    height, width, _ = rgb.shape
    rows = b"".join(b"\0" + rgb[row].tobytes() for row in range(height))
    return (b"\x89PNG\r\n\x1a\n" +
            _png_chunk(b"IHDR", struct.pack("!2I5B", width, height, 8, 2, 0, 0, 0)) +
            _png_chunk(b"IDAT", zlib.compress(rows, level=3)) +
            _png_chunk(b"IEND", b""))


class ObservationSource:
    """Combines fresh simulator state with a rendered scene view."""

    def __init__(self, profile_path: Path, bridge_host: str, bridge_port: int,
                 width: int, height: int) -> None:
        self.profile = profile.load_robot_profile(profile_path)
        self.profile_id = self.profile.get("robot_id")
        if not isinstance(self.profile_id, str) or not self.profile_id:
            raise ValueError("robot profile has no robot_id")
        model_path = PROJECT_ROOT / self.profile["model"]
        self.model = mujoco.MjModel.from_xml_path(str(model_path))
        self.data = mujoco.MjData(self.model)
        home_id = mujoco.mj_name2id(self.model, mujoco.mjtObj.mjOBJ_KEY, "home")
        if home_id >= 0:
            mujoco.mj_resetDataKeyframe(self.model, self.data, home_id)
        camera = self.profile.get("observation_camera", {})
        if not isinstance(camera, dict):
            raise ValueError("observation_camera must be an object")
        self.camera_id = camera.get("id", "simulator-scene")
        if not isinstance(self.camera_id, str) or not self.camera_id:
            raise ValueError("observation camera id is invalid")
        self.lookat = camera.get("lookat", [1.2, 0.0, 0.85])
        if (not isinstance(self.lookat, list) or len(self.lookat) != 3 or
                any(isinstance(value, bool) or not isinstance(value, (int, float)) for value in self.lookat)):
            raise ValueError("observation camera lookat must contain three numbers")
        self.distance = float(camera.get("distance", 5.4))
        self.azimuth = float(camera.get("azimuth", 140.0))
        self.elevation = float(camera.get("elevation", -18.0))
        if (not all(np.isfinite(value) for value in [*self.lookat, self.distance,
                                                      self.azimuth, self.elevation]) or
                self.distance <= 0.0 or not -90.0 <= self.elevation <= 90.0):
            raise ValueError("observation camera configuration is outside valid bounds")
        self.renderer = mujoco.Renderer(self.model, height=height, width=width)
        self.camera = mujoco.MjvCamera()
        mujoco.mjv_defaultCamera(self.camera)
        self.camera.lookat[:] = self.lookat
        self.camera.distance = self.distance
        self.camera.azimuth = self.azimuth
        self.camera.elevation = self.elevation
        self.bridge = (bridge_host, bridge_port)
        self.joint_names = list(self.profile["controlled_joints"])
        self.joint_ids = {
            name: mujoco.mj_name2id(self.model, mujoco.mjtObj.mjOBJ_JOINT, name)
            for name in self.joint_names + list(self.profile.get("gripper_joints", []))
        }
        if any(joint_id < 0 for joint_id in self.joint_ids.values()):
            raise ValueError("profile refers to a joint absent from the MuJoCo model")
        self.gripper_names = list(self.profile.get("gripper_joints", []))
        self.gripper_gap = float(self.profile.get("gripper_nominal_gap_m", 0.0))

    def _read_state(self) -> tuple[list[protocol.JointSample], dict[str, float]]:
        message_types = [protocol.READ_JOINT_STATE]
        if self.gripper_names:
            message_types.append(protocol.READ_GRIPPER_STATE)
        with socket.create_connection(self.bridge, timeout=3.0) as connection:
            connection.settimeout(3.0)
            joints: list[protocol.JointSample] | None = None
            gripper: tuple[float, float] | None = None
            for message_type in message_types:
                connection.sendall(protocol.pack_frame(message_type))
                response_type, payload = protocol.recv_frame(connection)
                if response_type != message_type | protocol.RESPONSE_BIT:
                    raise protocol.ProtocolError("simulator returned a response for a different request")
                body = protocol.decode_response(response_type, payload)
                if message_type == protocol.READ_JOINT_STATE:
                    _, joints = protocol.decode_joint_state(body)
                else:
                    gripper = protocol.decode_gripper_state(body)
        if joints is None:
            raise protocol.ProtocolError("simulator did not return joint feedback")
        expected = set(self.joint_names)
        measured = {sample.name for sample in joints}
        if measured != expected:
            raise protocol.ProtocolError("simulator joints do not match the active robot profile")
        state = {sample.name: sample for sample in joints}
        for name, joint_id in self.joint_ids.items():
            qpos_index = int(self.model.jnt_qposadr[joint_id])
            qvel_index = int(self.model.jnt_dofadr[joint_id])
            if name in state:
                self.data.qpos[qpos_index] = state[name].position
                self.data.qvel[qvel_index] = state[name].velocity
        gripper_state: dict[str, float] = {}
        if gripper is not None and len(self.gripper_names) == 2:
            opening_meters, effort_newtons = gripper
            finger_position = (opening_meters - self.gripper_gap) / 2.0
            for name in self.gripper_names:
                joint_id = self.joint_ids[name]
                self.data.qpos[int(self.model.jnt_qposadr[joint_id])] = finger_position
                self.data.qvel[int(self.model.jnt_dofadr[joint_id])] = 0.0
            gripper_state = {"opening_meters": opening_meters, "effort_newtons": effort_newtons}
        mujoco.mj_forward(self.model, self.data)
        return joints, gripper_state

    def capture(self) -> dict[str, Any]:
        joints, gripper = self._read_state()
        timestamp = time.monotonic_ns()
        self.renderer.update_scene(self.data, camera=self.camera)
        png = encode_png(self.renderer.render())
        return {
            "schema_version": 1,
            "robot_profile_id": self.profile_id,
            "observation": {
                "images": [{
                    "camera_id": self.camera_id,
                    "media_type": "image/png",
                    "data_base64": base64.b64encode(png).decode("ascii"),
                }],
                "state": {
                    "coordinate_frame": self.profile.get("coordinate_frame", "base"),
                    "timestamp_monotonic_ns": timestamp,
                    "joints": [{
                        "name": sample.name,
                        "position_rad": sample.position,
                        "velocity_rad_per_sec": sample.velocity,
                    } for sample in joints],
                    "gripper": gripper,
                },
            },
        }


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
        except (OSError, ValueError, protocol.ProtocolError, RuntimeError) as error:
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
    parser.add_argument("--profile", type=Path, default=DEFAULT_PROFILE)
    parser.add_argument("--bridge-host", default="127.0.0.1")
    parser.add_argument("--bridge-port", type=int, default=7777)
    parser.add_argument("--listen-host", default="127.0.0.1",
                        help="defaults to loopback; remote binds require a trusted network")
    parser.add_argument("--port", type=int, default=7780)
    parser.add_argument("--width", type=int, default=640)
    parser.add_argument("--height", type=int, default=480)
    args = parser.parse_args()
    if not 1 <= args.port <= 65535 or not 1 <= args.bridge_port <= 65535:
        parser.error("ports must be between 1 and 65535")
    if not 1 <= args.width <= 1600 or not 1 <= args.height <= 1200:
        parser.error("render dimensions exceed the supported limit")
    try:
        listen_is_loopback = args.listen_host.lower() == "localhost" or \
            ipaddress.ip_address(args.listen_host).is_loopback
    except ValueError:
        listen_is_loopback = False
    if not listen_is_loopback:
        parser.error("the unauthenticated observation endpoint must bind to loopback")
    source = ObservationSource(args.profile, args.bridge_host, args.bridge_port,
                               args.width, args.height)

    class Handler(ObservationHandler):
        pass

    Handler.source = source
    server = HTTPServer((args.listen_host, args.port), Handler)
    print(f"Asteroid Observation Service listening on http://{args.listen_host}:{args.port}", flush=True)
    print(f"Profile: {source.profile_id}; camera: {source.camera_id}; source: {args.bridge_host}:{args.bridge_port}", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()
        source.renderer.close()


if __name__ == "__main__":
    main()
