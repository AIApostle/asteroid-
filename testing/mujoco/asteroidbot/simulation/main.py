from __future__ import annotations

import argparse
import math
import socket
import socketserver
import threading
import time
from pathlib import Path

import mujoco
import mujoco.viewer

from . import profile, protocol
from .imaging import encode_png

PROJECT_ROOT = Path(__file__).resolve().parents[1]
PROFILE_PATH = PROJECT_ROOT / "robot_profile.json"
DEFAULT_MODEL_PATH = PROJECT_ROOT / "models/humanoid/scene.xml"
MODEL_PATH = DEFAULT_MODEL_PATH  # retained for callers that select the reference scene
CAMERA_REFRESH_INTERVAL_NS = 200_000_000


class MuJoCoRobot:
    """Thread-safe adapter from the reference model to Asteroid state contracts."""

    def __init__(self, model_path: Path, profile_path: Path) -> None:
        self.profile = profile.load_robot_profile(profile_path)
        configured_model = self.profile.get("model")
        model_path = PROJECT_ROOT / configured_model if configured_model else model_path
        self.model_path = model_path
        self.model = mujoco.MjModel.from_xml_path(str(model_path))
        self.data = mujoco.MjData(self.model)
        self.lock = threading.RLock()
        camera_config = self.profile.get("observation_camera", {})
        if not isinstance(camera_config, dict):
            raise ValueError("profile observation_camera must be an object")
        self.camera_id = camera_config.get("id", "simulator-scene")
        lookat = camera_config.get("lookat", [1.2, 0.0, 0.85])
        if (not isinstance(self.camera_id, str) or not self.camera_id or
                not isinstance(lookat, list) or len(lookat) != 3):
            raise ValueError("profile observation camera configuration is invalid")
        self.camera = mujoco.MjvCamera()
        mujoco.mjv_defaultCamera(self.camera)
        self.camera.lookat[:] = lookat
        self.camera.distance = float(camera_config.get("distance", 5.4))
        self.camera.azimuth = float(camera_config.get("azimuth", 140.0))
        self.camera.elevation = float(camera_config.get("elevation", -18.0))
        self.renderer = mujoco.Renderer(self.model, height=240, width=320)
        self.camera_image = b""
        self.camera_rendered_at_ns = 0
        simulation_control = self.profile.get("simulation_control", {})
        if not isinstance(simulation_control, dict):
            raise ValueError("profile simulation_control must be an object")
        self.position_kp = simulation_control.get("position_kp_nm_per_rad", 70.0)
        self.position_kd = simulation_control.get("position_kd_nm_s_per_rad", 2.5)
        if (isinstance(self.position_kp, bool) or not isinstance(self.position_kp, (int, float)) or
                not math.isfinite(self.position_kp) or self.position_kp <= 0 or
                isinstance(self.position_kd, bool) or not isinstance(self.position_kd, (int, float)) or
                not math.isfinite(self.position_kd) or self.position_kd <= 0):
            raise ValueError("simulation controller gains must be finite positive numbers")

        controlled_joints = self.profile.get("controlled_joints")
        gripper_joints = self.profile.get("gripper_joints", [])
        if not isinstance(controlled_joints, list) or not isinstance(gripper_joints, list):
            raise ValueError("profile controlled_joints and gripper_joints must be arrays")
        self.controlled_joints = list(controlled_joints)
        self.gripper_joints = list(gripper_joints)
        if not 1 <= len(self.controlled_joints) <= protocol.MAX_JOINTS:
            raise ValueError(f"profile must define between 1 and {protocol.MAX_JOINTS} controlled joints")
        if self.gripper_joints and len(self.gripper_joints) != 2:
            raise ValueError("the current gripper contract requires two actuated fingers")
        if any(not isinstance(name, str) or not name for name in
               self.controlled_joints + self.gripper_joints):
            raise ValueError("profile joint names must be non-empty strings")
        if len(set(self.controlled_joints + self.gripper_joints)) != (
                len(self.controlled_joints) + len(self.gripper_joints)):
            raise ValueError("profile joint names must be unique")

        capability_entries = self.profile.get("capabilities")
        if (not isinstance(capability_entries, list) or
                len(capability_entries) > protocol.MAX_CAPABILITIES):
            raise ValueError(f"profile must declare at most {protocol.MAX_CAPABILITIES} capabilities")
        provided_capabilities: set[tuple[str, int]] = set()
        for capability in capability_entries:
            if (not isinstance(capability, dict) or
                    not isinstance(capability.get("id"), str) or
                    not capability["id"] or any(
                        char not in "abcdefghijklmnopqrstuvwxyz0123456789._-"
                        for char in capability["id"]
                    ) or
                    isinstance(capability.get("interface_version"), bool) or
                    not isinstance(capability.get("interface_version"), int) or
                    not 0 < capability["interface_version"] <= 0xFFFF):
                raise ValueError("profile contains an invalid capability declaration")
            entry = (capability["id"], capability["interface_version"])
            if any(current[0] == entry[0] for current in provided_capabilities):
                raise ValueError("profile repeats a capability declaration")
            provided_capabilities.add(entry)
        self.provided_capabilities = provided_capabilities
        has_gripper_capability = ("gripper", 1) in provided_capabilities
        has_gripper_command = ("gripper.command", 1) in provided_capabilities
        if bool(self.gripper_joints) != has_gripper_capability:
            raise ValueError("gripper joints and gripper@1 capability must be declared together")
        if has_gripper_command and not has_gripper_capability:
            raise ValueError("gripper.command@1 requires gripper@1")

        actuator_by_joint: dict[int, int] = {}
        for actuator_id, transmission in enumerate(self.model.actuator_trnid):
            joint_id = int(transmission[0])
            if joint_id >= 0:
                actuator_by_joint[joint_id] = actuator_id

        self.joint_ids: dict[str, int] = {}
        self.actuator_ids: dict[str, int] = {}
        self.trajectories: dict[str, tuple[float, float, int, int]] = {}
        self.gripper_trajectory: tuple[float, float, float, float, int, int] | None = None
        keyframe_id = mujoco.mj_name2id(self.model, mujoco.mjtObj.mjOBJ_KEY, "home")
        if keyframe_id >= 0:
            mujoco.mj_resetDataKeyframe(self.model, self.data, keyframe_id)
        mujoco.mj_forward(self.model, self.data)
        self.position_targets: dict[str, float] = {}
        for name in self.controlled_joints + self.gripper_joints:
            joint_id = mujoco.mj_name2id(self.model, mujoco.mjtObj.mjOBJ_JOINT, name)
            if joint_id < 0:
                raise ValueError(f"joint from robot profile is missing in model: {name}")
            actuator_id = actuator_by_joint.get(joint_id)
            if actuator_id is None:
                raise ValueError(f"joint has no actuator in model: {name}")
            self.joint_ids[name] = joint_id
            self.actuator_ids[name] = actuator_id
            if name in self.controlled_joints:
                qpos_index = int(self.model.jnt_qposadr[joint_id])
                self.position_targets[name] = float(self.data.qpos[qpos_index])
        self._refresh_camera(force=True)

    def capabilities(self) -> list[tuple[str, int]]:
        return [(item["id"], int(item["interface_version"]))
                for item in self.profile["capabilities"]]

    def camera_frame(self) -> tuple[str, bytes]:
        if ("camera.frame", 1) not in self.provided_capabilities:
            raise protocol.ProtocolError("this robot profile has no camera.frame@1 capability")
        with self.lock:
            if not self.camera_image:
                raise protocol.ProtocolError("simulator camera has not produced a frame")
            return self.camera_id, self.camera_image

    def _refresh_camera(self, *, force: bool = False) -> None:
        now = time.monotonic_ns()
        if not force and now - self.camera_rendered_at_ns < CAMERA_REFRESH_INTERVAL_NS:
            return
        self.renderer.update_scene(self.data, camera=self.camera)
        self.camera_image = encode_png(self.renderer.render())
        self.camera_rendered_at_ns = now

    def joint_state(self) -> bytes:
        samples: list[protocol.JointSample] = []
        with self.lock:
            for name in self.controlled_joints:
                joint_id = self.joint_ids[name]
                qpos_index = int(self.model.jnt_qposadr[joint_id])
                qvel_index = int(self.model.jnt_dofadr[joint_id])
                samples.append(protocol.JointSample(
                    name,
                    float(self.data.qpos[qpos_index]),
                    float(self.data.qvel[qvel_index]),
                ))
        return protocol.encode_joint_state(self.profile["coordinate_frame"], samples)

    def gripper_state(self) -> bytes:
        if len(self.gripper_joints) != 2:
            raise protocol.ProtocolError("this robot profile has no supported gripper")
        with self.lock:
            left_id, right_id = (self.joint_ids[name] for name in self.gripper_joints)
            left = float(self.data.qpos[int(self.model.jnt_qposadr[left_id])])
            right = float(self.data.qpos[int(self.model.jnt_qposadr[right_id])])
        opening = float(self.profile["gripper_nominal_gap_m"]) + left + right
        # The model has no force sensor, so effort is intentionally reported as zero.
        return protocol.encode_gripper_state(max(opening, 0.0), 0.0)

    def step(self) -> None:
        with self.lock:
            now = time.monotonic_ns()
            for name, (start, target, started, duration) in list(self.trajectories.items()):
                fraction = min(max((now - started) / duration, 0.0), 1.0)
                self.position_targets[name] = start + (target - start) * fraction
                if fraction >= 1.0:
                    del self.trajectories[name]
            for name in self.controlled_joints:
                joint_id = self.joint_ids[name]
                qpos_index = int(self.model.jnt_qposadr[joint_id])
                qvel_index = int(self.model.jnt_dofadr[joint_id])
                actuator_id = self.actuator_ids[name]
                effort = self.position_kp * (
                    self.position_targets[name] - float(self.data.qpos[qpos_index])) \
                    - self.position_kd * float(self.data.qvel[qvel_index])
                low, high = self.model.actuator_ctrlrange[actuator_id]
                self.data.ctrl[actuator_id] = min(max(effort, float(low)), float(high))
            if self.gripper_trajectory is not None:
                start_left, start_right, target_left, target_right, started, duration = (
                    self.gripper_trajectory)
                fraction = min(max((now - started) / duration, 0.0), 1.0)
                smooth_fraction = fraction * fraction * (3.0 - 2.0 * fraction)
                for name, start, target in (
                    (self.gripper_joints[0], start_left, target_left),
                    (self.gripper_joints[1], start_right, target_right),
                ):
                    self.data.ctrl[self.actuator_ids[name]] = (
                        start + (target - start) * smooth_fraction)
                if fraction >= 1.0:
                    self.gripper_trajectory = None
            mujoco.mj_step(self.model, self.data)
            self._refresh_camera()

    def command_joint_targets(self, duration_ns: int,
                              targets: list[protocol.JointSample]) -> None:
        if [target.name for target in targets] != self.controlled_joints:
            raise protocol.ProtocolError("joint names/order differ from the humanoid profile")
        if not 1_000_000 <= duration_ns <= 60_000_000_000:
            raise protocol.ProtocolError("trajectory duration is outside the supported range")
        with self.lock:
            now = time.monotonic_ns()
            for target in targets:
                joint_id = self.joint_ids[target.name]
                qpos_index = int(self.model.jnt_qposadr[joint_id])
                low, high = self.model.jnt_range[joint_id]
                if not float(low) <= target.position <= float(high):
                    raise protocol.ProtocolError(f"target is outside model limits: {target.name}")
            for target in targets:
                joint_id = self.joint_ids[target.name]
                qpos_index = int(self.model.jnt_qposadr[joint_id])
                measured_position = float(self.data.qpos[qpos_index])
                self.trajectories[target.name] = (
                    measured_position, target.position, now, duration_ns)

    def command_gripper(self, duration_ns: int, opening_meters: float) -> None:
        if (len(self.gripper_joints) != 2 or
                ("gripper.command", 1) not in self.provided_capabilities):
            raise protocol.ProtocolError("this robot profile does not provide gripper.command@1")
        if not 1_000_000 <= duration_ns <= 60_000_000_000:
            raise protocol.ProtocolError("gripper trajectory duration is outside the supported range")
        if not math.isfinite(opening_meters) or opening_meters < 0.0:
            raise protocol.ProtocolError("target gripper opening is invalid")
        with self.lock:
            target_position = (opening_meters - float(self.profile["gripper_nominal_gap_m"])) / 2.0
            joint_ids = [self.joint_ids[name] for name in self.gripper_joints]
            for joint_id in joint_ids:
                low, high = self.model.jnt_range[joint_id]
                if not float(low) <= target_position <= float(high):
                    raise protocol.ProtocolError("gripper opening is outside model limits")
            left_id, right_id = joint_ids
            start_left = float(self.data.qpos[int(self.model.jnt_qposadr[left_id])])
            start_right = float(self.data.qpos[int(self.model.jnt_qposadr[right_id])])
            now = time.monotonic_ns()
            self.gripper_trajectory = (
                start_left, start_right, target_position, target_position, now, duration_ns)


class SimulatorRequestHandler(socketserver.BaseRequestHandler):
    def handle(self) -> None:
        connection: socket.socket = self.request
        robot: MuJoCoRobot = self.server.robot  # type: ignore[attr-defined]
        while True:
            try:
                message_type, payload = protocol.recv_frame(connection)
                if message_type & protocol.RESPONSE_BIT:
                    raise protocol.ProtocolError("client sent a response frame")
                if payload and message_type not in (
                    protocol.COMMAND_JOINT_TARGETS, protocol.COMMAND_GRIPPER):
                    raise protocol.ProtocolError("request payload must be empty")

                if message_type == protocol.GET_CAPABILITIES:
                    body = protocol.encode_capabilities(robot.capabilities())
                elif message_type == protocol.READ_JOINT_STATE:
                    body = robot.joint_state()
                elif message_type == protocol.READ_GRIPPER_STATE:
                    body = robot.gripper_state()
                elif message_type == protocol.READ_CAMERA_FRAME:
                    camera_id, image = robot.camera_frame()
                    body = protocol.encode_camera_frame(camera_id, image)
                elif message_type == protocol.COMMAND_JOINT_TARGETS:
                    duration, targets = protocol.decode_joint_command(payload)
                    robot.command_joint_targets(duration, targets)
                    body = b""
                elif message_type == protocol.COMMAND_GRIPPER:
                    duration, opening = protocol.decode_gripper_command(payload)
                    robot.command_gripper(duration, opening)
                    body = b""
                else:
                    connection.sendall(protocol.pack_response(
                        message_type, b"unknown message type", status=2))
                    continue

                connection.sendall(protocol.pack_response(message_type, body))
            except EOFError:
                return
            except (OSError, protocol.ProtocolError, ValueError) as error:
                try:
                    connection.sendall(protocol.pack_response(
                        0x7FFF, str(error).encode("utf-8")[:256], status=1))
                except OSError:
                    pass
                return


class SimulatorTCPServer(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True

    def __init__(self, address: tuple[str, int], robot: MuJoCoRobot) -> None:
        self.robot = robot
        super().__init__(address, SimulatorRequestHandler)


def run(args: argparse.Namespace) -> None:
    robot = MuJoCoRobot(DEFAULT_MODEL_PATH, args.profile)
    server = SimulatorTCPServer((args.listen_host, args.port), robot)
    server_thread = threading.Thread(target=server.serve_forever, daemon=True)
    server_thread.start()

    print(f"Asteroid MuJoCo bridge listening on {args.listen_host}:{args.port}", flush=True)
    print(f"Model: {robot.model_path}", flush=True)
    print(f"Robot profile: {robot.profile['robot_id']}", flush=True)
    print(f"Controlled joints ({len(robot.controlled_joints)}): "
          f"{', '.join(robot.controlled_joints)}", flush=True)
    environment = robot.profile.get("environment")
    if environment:
        print(f"Environment: {environment}", flush=True)

    try:
        if args.headless:
            while True:
                robot.step()
                time.sleep(robot.model.opt.timestep)
        else:
            with mujoco.viewer.launch_passive(robot.model, robot.data) as viewer:
                while viewer.is_running():
                    robot.step()
                    viewer.sync()
                    time.sleep(robot.model.opt.timestep)
    except KeyboardInterrupt:
        pass
    finally:
        server.shutdown()
        server.server_close()
        server_thread.join(timeout=2.0)
        robot.renderer.close()


def main() -> None:
    parser = argparse.ArgumentParser(description="Asteroid MuJoCo simulator bridge")
    parser.add_argument("--profile", type=Path, default=PROFILE_PATH,
                        help="robot profile JSON (defaults to the H1 reference profile)")
    parser.add_argument("--listen-host", default="0.0.0.0")
    parser.add_argument("--port", type=int, default=7777)
    parser.add_argument("--headless", action="store_true",
                        help="run physics without opening the interactive viewer")
    args = parser.parse_args()
    if not 1 <= args.port <= 65535:
        parser.error("--port must be between 1 and 65535")
    run(args)


if __name__ == "__main__":
    main()
