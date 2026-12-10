# Simulator wire protocol v1

**Status:** Initial development interface
**Transport:** TCP over the QNX guest and Ubuntu host network
**Byte order:** Network byte order (big-endian)

The MuJoCo bridge is a host-side development service. The target-side adapter
connects to it; the simulator is not part of a deployed Asteroid runtime. This
protocol exposes capability discovery, measured state, and bounded joint
target trajectories from the QNX hardware adapter. Clients must use the QNX
hardware and Safety Services.

## Frame

Each request and response is one frame:

| Field | Width | Meaning |
|---|---:|---|
| Magic | 4 bytes | ASCII `ASTR` |
| Version | u16 | `1` |
| Message type | u16 | Request type, or request type with response bit `0x8000` |
| Payload size | u32 | Number of payload bytes, maximum 4 MiB |
| Payload | variable | Message-specific content |

The server closes malformed or truncated connections. Every response payload
starts with a u16 status (`0` means success). An error response then contains a
short UTF-8 diagnostic; a successful response contains the message body.

## Requests

| Type | Name | Request body | Successful response body |
|---:|---|---|---|
| 1 | `GET_CAPABILITIES` | empty | schema u16, count u16, then count entries (`id[32]`, interface version u16) |
| 2 | `READ_JOINT_STATE` | empty | coordinate frame `name[32]`, count u16, then entries (`joint name[32]`, position f64, velocity f64) |
| 3 | `READ_GRIPPER_STATE` | empty | opening meters f64, effort newtons f64 |
| 4 | `COMMAND_JOINT_TARGETS` | duration ns u64, count u16, then entries (`joint name[32]`, target position f64, target velocity f64) | empty |
| 5 | `COMMAND_GRIPPER` | duration ns u64, target opening meters f64 | empty |
| 6 | `READ_CAMERA_FRAME` | empty | camera id `name[32]`, image size u32, PNG bytes |

Names are ASCII, null-padded to 32 bytes, and must fit in 31 bytes. Joint-state
positions are radians and velocities are radians per second. The gripper's
opening is meters. The reference model has no force sensor; it reports zero
effort and does not claim that effort was measured.

The test H1 profile advertises `camera.frame@1`. Its 320 × 240 scene camera is
rendered by the MuJoCo simulation loop and returned as a bounded PNG frame.
The QNX Hardware Service caches one returned frame briefly and serves it to
Asteroid clients through fixed-size, permission-checked IPC chunks; image bytes
do not bypass QNX on their way to the host observation broker.

Command requests require a duration from 1 ms through 60 s and exactly the 19
humanoid joint names in profile order. Targets must fit the MuJoCo model's joint
ranges. The QNX Safety Service checks caller UID, request age, feedback age,
configured position, velocity, acceleration and robot-state gates before it
forwards a command through `asteroid-hardware`. The hardware service separately
checks the caller's trusted `asteroid.safety` principal and `hardware.command`
grant. TCP itself is
not an authorization boundary; bind this bridge only on a trusted development
network. The reference policy defaults to rejecting all motion.

Gripper commands use the same duration bounds and express target opening in
meters. The simulator maps the opening to both finger joints and interpolates
with a smoothstep trajectory. The Safety Service checks the measured opening,
request/state age, configured opening limits, and peak velocity/acceleration
estimated for that trajectory. Gripper feedback does not contain measured
velocity, so the acceleration estimate assumes a zero-velocity start. This is a
simulation control check, not a physical safety guarantee.

The QNX adapter timestamps each received state using the QNX monotonic clock.
Host and guest monotonic clocks are not compared across the network.
