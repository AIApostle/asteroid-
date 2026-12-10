from __future__ import annotations

import socket
import threading
import time
import unittest

from simulation import protocol
from simulation.main import MODEL_PATH, PROFILE_PATH, MuJoCoRobot, SimulatorTCPServer


class SimulatorProtocolTest(unittest.TestCase):
    def test_joint_state_round_trip_and_fragmented_header(self) -> None:
        samples = [
            protocol.JointSample("left_hip_yaw", 0.25, -0.5),
            protocol.JointSample("left_hip_roll", -1.25, 0.75),
        ]
        body = protocol.encode_joint_state("base", samples)
        frame = protocol.pack_response(protocol.READ_JOINT_STATE, body)
        sender, receiver = socket.socketpair()
        try:
            sender.sendall(frame[:3])
            sender.sendall(frame[3:])
            message_type, response_payload = protocol.recv_frame(receiver)
        finally:
            sender.close()
            receiver.close()

        self.assertEqual(message_type, protocol.READ_JOINT_STATE | protocol.RESPONSE_BIT)
        payload = protocol.decode_response(message_type, response_payload)
        coordinate_frame, decoded = protocol.decode_joint_state(payload)
        self.assertEqual(coordinate_frame, "base")
        self.assertEqual(decoded, samples)

    def test_malformed_joint_payload_is_rejected(self) -> None:
        with self.assertRaises(protocol.ProtocolError):
            protocol.decode_joint_state(b"short")

    def test_nonzero_identifier_padding_is_rejected(self) -> None:
        payload = bytearray(protocol.encode_joint_state(
            "base", [protocol.JointSample("joint1_base", 0.0, 0.0)]))
        payload[protocol.NAME_BYTES - 1] = ord("x")
        with self.assertRaises(protocol.ProtocolError):
            protocol.decode_joint_state(bytes(payload))

    def test_capability_schema_and_versions_round_trip(self) -> None:
        expected = [("manipulator", 1), ("joint_state_feedback", 1), ("gripper", 1),
                    ("motion.request", 1)]
        self.assertEqual(protocol.decode_capabilities(protocol.encode_capabilities(expected)), expected)

    def test_gripper_values_are_finite_and_nonnegative(self) -> None:
        state = protocol.encode_gripper_state(0.054, 0.0)
        self.assertEqual(protocol.decode_gripper_state(state), (0.054, 0.0))
        with self.assertRaises(protocol.ProtocolError):
            protocol.encode_gripper_state(-0.01, 0.0)


class MuJoCoBridgeIntegrationTest(unittest.TestCase):
    def test_reference_model_is_exposed_over_tcp(self) -> None:
        robot = MuJoCoRobot(MODEL_PATH, PROFILE_PATH)
        server = SimulatorTCPServer(("127.0.0.1", 0), robot)
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            with socket.create_connection(server.server_address, timeout=2.0) as connection:
                connection.sendall(protocol.pack_frame(protocol.GET_CAPABILITIES))
                message_type, response_payload = protocol.recv_frame(connection)
                self.assertEqual(message_type, protocol.GET_CAPABILITIES | protocol.RESPONSE_BIT)
                capabilities = protocol.decode_capabilities(
                    protocol.decode_response(message_type, response_payload))
                self.assertEqual(
                    capabilities,
                    [("manipulator", 1), ("joint_state_feedback", 1), ("gripper", 1),
                     ("gripper.command", 1), ("motion.request", 1), ("camera.frame", 1)],
                )

                # QNX services may remain registered while waiting for a client.
                # An idle but live bridge connection must remain usable.
                time.sleep(5.2)
                connection.sendall(protocol.pack_frame(protocol.READ_JOINT_STATE))
                message_type, response_payload = protocol.recv_frame(connection)
                frame, joints = protocol.decode_joint_state(
                    protocol.decode_response(message_type, response_payload))
                self.assertEqual(frame, "base")
                self.assertEqual(len(joints), 19)
                self.assertEqual(joints[0].name, "left_hip_yaw")

                connection.sendall(protocol.pack_frame(protocol.READ_GRIPPER_STATE))
                message_type, response_payload = protocol.recv_frame(connection)
                opening, effort = protocol.decode_gripper_state(
                    protocol.decode_response(message_type, response_payload))
                self.assertAlmostEqual(opening, 0.044)
                self.assertEqual(effort, 0.0)

                connection.sendall(protocol.pack_frame(protocol.READ_CAMERA_FRAME))
                message_type, response_payload = protocol.recv_frame(connection)
                camera_id, png = protocol.decode_camera_frame(
                    protocol.decode_response(message_type, response_payload))
                self.assertEqual(camera_id, "simulator-scene")
                self.assertTrue(png.startswith(b"\x89PNG\r\n\x1a\n"))
        finally:
            server.shutdown()
            server.server_close()
            thread.join(timeout=2.0)


if __name__ == "__main__":
    unittest.main()
