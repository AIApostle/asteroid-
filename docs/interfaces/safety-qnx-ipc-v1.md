# Safety Service local IPC v1

**Service name:** `asteroid-safety`  
**Transport:** QNX native message passing  
**Envelope protocol:** common Asteroid IPC v2 (safety payload interface remains v1)
**Target ABI:** QNX 8.0 x86_64

| Operation | Value | Payload | Result |
|---|---:|---|---|
| Health | 3 | Empty | UTF-8 `healthy` |
| Shutdown | 2 | Empty | UTF-8 `stopping`; requires `service.manage` |
| Validate motion | 13 | `MotionRequestPayload` | `ValidationResultPayload` |
| Validate gripper command | 16 | `GripperRequestPayload` | `ValidationResultPayload` |

The request and result layouts are defined in
`services/safety/include/asteroid/safety/qnx_payloads.hpp`. The request carries
up to 20 named joints, a request ID, monotonic creation time, trajectory
duration, target positions (radians), and target velocities (radians/second).
The result's rejection code uses the declaration order of `RejectionCode` in
`motion_validator.hpp`; code zero means validation passed and the hardware
adapter accepted its trajectory command.
Validation results are data in an `ok` envelope, so a rejected request is a
valid service response. Transport or hardware feedback failures use an IPC
error status instead.

The service loads a policy file and robot profile at startup. The H1 test
fixture's policy is
`testing/mujoco/asteroidbot/safety_policy.conf`: `schema_version`, maximum request
and feedback ages in nanoseconds, `robot_enabled`, `emergency_stop_active`,
and one `joint_limit=name,min,max,max_velocity,max_acceleration` entry for
each controlled joint in the robot's active profile (1–20 entries). Joint
entries are ordered to match feedback and motion requests. A
`gripper_limit=min,max,max_velocity,max_acceleration` entry is optional and is
required only when the profile exposes gripper motion. Startup fails for
missing required, duplicate, malformed, unknown, or incomplete entries. The
sample H1 config intentionally disables the robot and marks emergency stop
active, so its default outcome is rejection. The service checks the profile's
controlled joint count/order and gripper joints against the policy before it
registers; deployment also runs `asteroid-profile validate` as a preflight.

The service obtains caller credentials through QNX `ConnectClientInfo` and
requires the `motion.request` grant in the shared identity policy. The request
cannot assert its own permission. Shutdown requires `service.manage`. The service
itself must run as the `asteroid.safety` principal so the Hardware Service
accepts it as the only trajectory-command caller. See
[`identity-policy-v1.md`](identity-policy-v1.md).

The current hardware interface does not expose robot enable state or an
emergency-stop input. Those two policy fields are therefore startup inputs,
not live hardware truth. The enabled configuration used in simulation smoke
checks is not suitable for a physical robot. The response reports that the
simulation adapter accepted the trajectory; it does not mean the trajectory
has completed. This is not a functional-safety certification.

Gripper requests use the same `motion.request` permission, safety-state gates,
and freshness checks. Their configured smoothstep trajectory is checked against
opening, peak velocity, and peak acceleration limits before the Safety Service
forwards the request to the Hardware Service. Gripper feedback has no measured
velocity, so acceleration validation assumes a zero-velocity start and must not
be treated as a physical safety guarantee.
