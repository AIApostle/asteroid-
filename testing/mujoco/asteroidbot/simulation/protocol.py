"""Versioned binary transport shared with the QNX simulator adapter."""

from __future__ import annotations

import math
import socket
import struct
from dataclasses import dataclass

MAGIC = b"ASTR"
VERSION = 1
RESPONSE_BIT = 0x8000
MAX_PAYLOAD = 4 * 1024 * 1024
MAX_JOINTS = 20
MAX_CAPABILITIES = 8
NAME_BYTES = 32

GET_CAPABILITIES = 1
READ_JOINT_STATE = 2
READ_GRIPPER_STATE = 3
COMMAND_JOINT_TARGETS = 4
COMMAND_GRIPPER = 5
READ_CAMERA_FRAME = 6

HEADER = struct.Struct("!4sHHI")
STATUS = struct.Struct("!H")
CAPABILITIES_HEADER = struct.Struct("!HH")
CAPABILITY = struct.Struct(f"!{NAME_BYTES}sH")
JOINT_STATE_HEADER = struct.Struct(f"!{NAME_BYTES}sH")
JOINT_RECORD = struct.Struct(f"!{NAME_BYTES}sdd")
GRIPPER_STATE = struct.Struct("!dd")
GRIPPER_COMMAND = struct.Struct("!Qd")
JOINT_COMMAND_HEADER = struct.Struct("!QH")
JOINT_TARGET = struct.Struct(f"!{NAME_BYTES}sdd")
CAMERA_FRAME_HEADER = struct.Struct(f"!{NAME_BYTES}sI")


class ProtocolError(ValueError):
    """Raised for malformed or unsupported simulator transport data."""


@dataclass(frozen=True)
class JointSample:
    name: str
    position: float
    velocity: float


def _pack_name(name: str) -> bytes:
    try:
        encoded = name.encode("ascii")
    except UnicodeEncodeError as error:
        raise ProtocolError("wire identifiers must be ASCII") from error
    if not encoded or len(encoded) >= NAME_BYTES or b"\0" in encoded:
        raise ProtocolError("wire identifier length is invalid")
    return encoded.ljust(NAME_BYTES, b"\0")


def encode_camera_frame(camera_id: str, image: bytes) -> bytes:
    if not image or len(image) > MAX_PAYLOAD - CAMERA_FRAME_HEADER.size - STATUS.size:
        raise ProtocolError("camera frame size is invalid")
    if not image.startswith(b"\x89PNG\r\n\x1a\n"):
        raise ProtocolError("camera frame must be a PNG image")
    return CAMERA_FRAME_HEADER.pack(_pack_name(camera_id), len(image)) + image


def decode_camera_frame(payload: bytes) -> tuple[str, bytes]:
    if len(payload) <= CAMERA_FRAME_HEADER.size:
        raise ProtocolError("camera frame payload is truncated")
    raw_camera_id, image_size = CAMERA_FRAME_HEADER.unpack_from(payload)
    if image_size == 0 or len(payload) != CAMERA_FRAME_HEADER.size + image_size:
        raise ProtocolError("camera frame payload size is invalid")
    image = payload[CAMERA_FRAME_HEADER.size:]
    if not image.startswith(b"\x89PNG\r\n\x1a\n"):
        raise ProtocolError("camera frame payload is not PNG")
    return _unpack_name(raw_camera_id), image


def _unpack_name(raw: bytes) -> str:
    if len(raw) != NAME_BYTES:
        raise ProtocolError("wire identifier field has an invalid size")
    name_bytes, separator, padding = raw.partition(b"\0")
    if not separator or not name_bytes or any(padding):
        raise ProtocolError("wire identifier terminator or padding is invalid")
    if any(not (byte == 45 or byte == 46 or byte == 95 or
                48 <= byte <= 57 or 65 <= byte <= 90 or 97 <= byte <= 122)
           for byte in name_bytes):
        raise ProtocolError("wire identifier contains an invalid character")
    try:
        return name_bytes.decode("ascii")
    except UnicodeDecodeError as error:
        raise ProtocolError("wire identifier is not ASCII") from error


def pack_frame(message_type: int, payload: bytes = b"") -> bytes:
    if message_type <= 0 or message_type >= RESPONSE_BIT:
        raise ProtocolError("request message type is invalid")
    if len(payload) > MAX_PAYLOAD:
        raise ProtocolError("message payload exceeds protocol limit")
    return HEADER.pack(MAGIC, VERSION, message_type, len(payload)) + payload


def recv_exact(connection: socket.socket, size: int) -> bytes:
    chunks = bytearray()
    while len(chunks) < size:
        chunk = connection.recv(size - len(chunks))
        if not chunk:
            raise EOFError("peer closed the simulator connection")
        chunks.extend(chunk)
    return bytes(chunks)


def recv_frame(connection: socket.socket) -> tuple[int, bytes]:
    raw_header = recv_exact(connection, HEADER.size)
    magic, version, message_type, payload_size = HEADER.unpack(raw_header)
    if magic != MAGIC:
        raise ProtocolError("invalid simulator protocol magic")
    if version != VERSION:
        raise ProtocolError("unsupported simulator protocol version")
    if message_type <= 0 or payload_size > MAX_PAYLOAD:
        raise ProtocolError("invalid simulator message header")
    return message_type, recv_exact(connection, payload_size)


def pack_response(message_type: int, payload: bytes = b"", status: int = 0) -> bytes:
    body = STATUS.pack(status) + payload
    if len(body) > MAX_PAYLOAD:
        raise ProtocolError("response payload exceeds protocol limit")
    return HEADER.pack(MAGIC, VERSION, message_type | RESPONSE_BIT, len(body)) + body


def decode_response(message_type: int, payload: bytes) -> bytes:
    if message_type & RESPONSE_BIT == 0:
        raise ProtocolError("malformed simulator response type")
    if len(payload) < STATUS.size:
        raise ProtocolError("simulator response has no status field")
    (status,) = STATUS.unpack_from(payload)
    if status != 0:
        reason = payload[STATUS.size :].decode("utf-8", errors="replace")
        raise ProtocolError(f"simulator rejected request ({status}): {reason}")
    return payload[STATUS.size :]


def encode_gripper_state(opening_meters: float, effort_newtons: float) -> bytes:
    if not math.isfinite(opening_meters) or opening_meters < 0.0:
        raise ProtocolError("gripper opening is invalid")
    if not math.isfinite(effort_newtons) or effort_newtons < 0.0:
        raise ProtocolError("gripper effort is invalid")
    return GRIPPER_STATE.pack(opening_meters, effort_newtons)


def decode_gripper_state(payload: bytes) -> tuple[float, float]:
    if len(payload) != GRIPPER_STATE.size:
        raise ProtocolError("gripper state payload size is invalid")
    opening_meters, effort_newtons = GRIPPER_STATE.unpack(payload)
    if (not math.isfinite(opening_meters) or opening_meters < 0.0 or
            not math.isfinite(effort_newtons) or effort_newtons < 0.0):
        raise ProtocolError("gripper state values are invalid")
    return opening_meters, effort_newtons


def encode_gripper_command(duration_ns: int, opening_meters: float) -> bytes:
    if not 1_000_000 <= duration_ns <= 60_000_000_000:
        raise ProtocolError("gripper trajectory duration is invalid")
    if not math.isfinite(opening_meters) or opening_meters < 0.0:
        raise ProtocolError("gripper target opening is invalid")
    return GRIPPER_COMMAND.pack(duration_ns, opening_meters)


def decode_gripper_command(payload: bytes) -> tuple[int, float]:
    if len(payload) != GRIPPER_COMMAND.size:
        raise ProtocolError("gripper command payload size is invalid")
    duration_ns, opening_meters = GRIPPER_COMMAND.unpack(payload)
    if not 1_000_000 <= duration_ns <= 60_000_000_000:
        raise ProtocolError("gripper trajectory duration is invalid")
    if not math.isfinite(opening_meters) or opening_meters < 0.0:
        raise ProtocolError("gripper target opening is invalid")
    return duration_ns, opening_meters


def encode_capabilities(capabilities: list[tuple[str, int]]) -> bytes:
    if len(capabilities) > MAX_CAPABILITIES:
        raise ProtocolError("too many capabilities")
    packed = bytearray(CAPABILITIES_HEADER.pack(1, len(capabilities)))
    seen: set[str] = set()
    for name, interface_version in capabilities:
        if name in seen or not 0 < interface_version <= 0xFFFF:
            raise ProtocolError("capability name or interface version is invalid")
        seen.add(name)
        packed.extend(CAPABILITY.pack(_pack_name(name), interface_version))
    return bytes(packed)


def decode_capabilities(payload: bytes) -> list[tuple[str, int]]:
    if len(payload) < CAPABILITIES_HEADER.size:
        raise ProtocolError("capability response is truncated")
    schema_version, count = CAPABILITIES_HEADER.unpack_from(payload)
    expected_size = CAPABILITIES_HEADER.size + count * CAPABILITY.size
    if schema_version != 1 or count > MAX_CAPABILITIES or len(payload) != expected_size:
        raise ProtocolError("capability schema or payload size is invalid")
    result: list[tuple[str, int]] = []
    seen: set[str] = set()
    offset = CAPABILITIES_HEADER.size
    for _ in range(count):
        raw_name, interface_version = CAPABILITY.unpack_from(payload, offset)
        name = _unpack_name(raw_name)
        if name in seen or interface_version == 0:
            raise ProtocolError("capability entry is invalid")
        seen.add(name)
        result.append((name, interface_version))
        offset += CAPABILITY.size
    return result


def encode_joint_state(coordinate_frame: str, samples: list[JointSample]) -> bytes:
    if not samples or len(samples) > MAX_JOINTS:
        raise ProtocolError("joint count is invalid")
    packed = bytearray(JOINT_STATE_HEADER.pack(_pack_name(coordinate_frame), len(samples)))
    seen: set[str] = set()
    for sample in samples:
        if sample.name in seen or not math.isfinite(sample.position) or not math.isfinite(sample.velocity):
            raise ProtocolError("joint sample is invalid")
        seen.add(sample.name)
        packed.extend(JOINT_RECORD.pack(_pack_name(sample.name), sample.position, sample.velocity))
    return bytes(packed)


def decode_joint_state(payload: bytes) -> tuple[str, list[JointSample]]:
    if len(payload) < JOINT_STATE_HEADER.size:
        raise ProtocolError("joint state response is truncated")
    raw_frame, count = JOINT_STATE_HEADER.unpack_from(payload)
    expected_size = JOINT_STATE_HEADER.size + count * JOINT_RECORD.size
    if count == 0 or count > MAX_JOINTS or len(payload) != expected_size:
        raise ProtocolError("joint state count or payload size is invalid")
    coordinate_frame = _unpack_name(raw_frame)
    samples: list[JointSample] = []
    seen: set[str] = set()
    offset = JOINT_STATE_HEADER.size
    for _ in range(count):
        raw_name, position, velocity = JOINT_RECORD.unpack_from(payload, offset)
        name = _unpack_name(raw_name)
        if name in seen or not math.isfinite(position) or not math.isfinite(velocity):
            raise ProtocolError("joint state sample is invalid")
        seen.add(name)
        samples.append(JointSample(name, position, velocity))
        offset += JOINT_RECORD.size
    return coordinate_frame, samples


def encode_joint_command(duration_ns: int, targets: list[JointSample]) -> bytes:
    if not 0 < duration_ns <= 60_000_000_000:
        raise ProtocolError("trajectory duration is invalid")
    if not targets or len(targets) > MAX_JOINTS:
        raise ProtocolError("joint command count is invalid")
    packed = bytearray(JOINT_COMMAND_HEADER.pack(duration_ns, len(targets)))
    seen: set[str] = set()
    for target in targets:
        if target.name in seen or not math.isfinite(target.position) or not math.isfinite(target.velocity):
            raise ProtocolError("joint command target is invalid")
        seen.add(target.name)
        packed.extend(JOINT_TARGET.pack(_pack_name(target.name), target.position, target.velocity))
    return bytes(packed)


def decode_joint_command(payload: bytes) -> tuple[int, list[JointSample]]:
    if len(payload) < JOINT_COMMAND_HEADER.size:
        raise ProtocolError("joint command is truncated")
    duration_ns, count = JOINT_COMMAND_HEADER.unpack_from(payload)
    expected = JOINT_COMMAND_HEADER.size + count * JOINT_TARGET.size
    if (not 0 < duration_ns <= 60_000_000_000 or
            not 0 < count <= MAX_JOINTS or len(payload) != expected):
        raise ProtocolError("joint command size or metadata is invalid")
    targets: list[JointSample] = []
    seen: set[str] = set()
    offset = JOINT_COMMAND_HEADER.size
    for _ in range(count):
        raw_name, position, velocity = JOINT_TARGET.unpack_from(payload, offset)
        name = _unpack_name(raw_name)
        if name in seen or not math.isfinite(position) or not math.isfinite(velocity):
            raise ProtocolError("joint command target is invalid")
        seen.add(name)
        targets.append(JointSample(name, position, velocity))
        offset += JOINT_TARGET.size
    return duration_ns, targets
