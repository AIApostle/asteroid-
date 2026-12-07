# Hardware Service local IPC v1

**Service name:** `asteroid-hardware`
**Transport:** QNX local message passing using `name_attach`, `name_open`,
`MsgReceive`, `MsgSend`, and `MsgReply`
**Common envelope protocol:** 2  
**Hardware payload interface version:** 1

The QNX process is launched with `--profile <robot-profile.json>`, the bridge
host and port, and the identity-policy path. At startup it parses the bounded
profile document, rejects duplicate keys and unsupported profile or adapter
interface versions, then selects the adapter declared by `hardware_adapter`.
The current QNX build supports `mujoco.tcp@1`. Once connected, the Hardware
Service requires the adapter's advertised capabilities to match the profile's
declared capability set exactly; a mismatch prevents service registration or
terminates a degraded service when the backend later connects. The deployment
installs the H1 profile at `/etc/asteroid/robot_profile.json`; the same profile
should be used by the host simulator bridge.

Every request uses the common versioned Asteroid IPC envelope. Read and
lifecycle requests have empty payloads. Joint command uses `JointCommandPayload`.
A response has an explicit
status and payload length; clients reject responses with mismatched versions,
request IDs, service PIDs, or payload sizes.

| Operation | Value | Successful response payload |
|---|---:|---|
| Health | 3 | UTF-8 `healthy` or a degraded-state description |
| Discover capabilities | 10 | `CapabilityList` |
| Read joint state | 11 | `JointStatePayload` |
| Read gripper state | 12 | `GripperStatePayload` |
| Command joint targets | 14 | `JointCommandPayload` request; UTF-8 `command accepted by adapter` response |
| Command gripper opening | 15 | `GripperCommandPayload`; UTF-8 `gripper command accepted by adapter` |
| Shutdown | 2 | UTF-8 `stopping` |

The hardware service registers even when the configured adapter is unreachable.
In that state, health succeeds with a `degraded: ... reconnect pending` payload,
while capability discovery, state reads, and commands return
`service_unavailable`. The service retries adapter connection with bounded
backoff, allowing system services to start independently of the simulator.
Health reports `healthy` only after a joint-state read succeeds through the
adapter.

The payload structures and their compile-time sizes are defined in
`services/hardware/include/asteroid/hardware/qnx_payloads.hpp`. They use fixed
width integer fields, fixed 32-byte ASCII identifiers, fixed-size arrays, and
IEEE-754 doubles. No process-local pointers are sent. The common envelope was
raised to v2 for the whole-body joint payload; it supports up to 20 named
controlled joints. The active H1 profile uses 19. Clients and services must be
rebuilt together. Payload interface version remains 1. `reserved` and
alignment fields are zero-filled.

Robot profiles declare their controlled joint names and capabilities. The
MuJoCo adapter requires `joint_state_feedback@1` and `motion.request@1`; it
does not assume H1-specific joint names. Gripper operations require the
corresponding declared gripper capability and return IPC
`unsupported_operation` for profiles without a compatible gripper. Joint target
commands likewise require the adapter to advertise `motion.request@1`. The host
and QNX hardware probes skip gripper reads when `gripper@1` is not advertised.

The command carries an interface version, up to 20 named targets, desired
position and velocity, and trajectory duration (nanoseconds). The hardware
service validates the fixed layout and forwards it through the adapter; the
Safety Service is responsible for limits and request/feedback freshness first.
The gripper command carries interface version 1, a zero reserved field,
trajectory duration (nanoseconds), and target opening (meters). The adapter
must advertise `gripper.command@1`; unsupported adapters reject it. The
Hardware Service accepts actuator commands only from the trusted
`asteroid.safety` identity with `hardware.command`.

Joint position and velocity units are radians and radians per second. Joint
ordering comes from the returned names. Each state is stamped with the QNX
monotonic clock when the adapter receives the host response. Gripper opening is
meters. Effort is zero for the reference model because it has no effort sensor.
The v1 gripper feedback payload does not report gripper velocity.

The hardware service checks caller credentials against the trusted identity
policy. Reads require their matching `hardware.capabilities.read`,
`joint_state.read`, or `gripper.read` grant. Commands require both the
`hardware.command` grant and principal name `asteroid.safety`; service shutdown
requires `service.manage`. See
[`identity-policy-v1.md`](identity-policy-v1.md). The QNX name itself is not an
authorization boundary.
