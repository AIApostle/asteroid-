# Built-in humanoid action API v1

**Status:** H1 MuJoCo prototype; QNX cross-build and QEMU action checks passed

This API exposes high-level actions compiled into Asteroid. Actions are not
installable packages. The model receives only actions that match the selected
robot profile and whose QNX action service is running.

## Initial profile and actions

The first implementation is restricted to the `unitree.h1.reference` profile
using the `mujoco.tcp` adapter. Action services refuse to start with another
profile or adapter. No physical humanoid adapter is supported.

| Action ID | Required profile capabilities | Arguments |
|---|---|---|
| `humanoid.wave` | `joint_state_feedback@1`, `motion.request@1`; left shoulder pitch and elbow joints | `{"repetitions": 1..3}` |
| `humanoid.gripper.set_opening` | `gripper@1`, `gripper.command@1`; profile gripper joints | `{"opening_meters": 0.044..0.09, "duration_ms": 100..60000}` |

The wave action changes only the left shoulder pitch and elbow by a small,
fixed offset from measured state, then requests return to that measured pose.
It is a simulation gesture, not a balance, walking, or manipulation controller.
The gripper bounds match the reference H1 Safety policy. Every motion request
is submitted to the deterministic Safety Service; Safety rejection fails the
action.

## QNX service configuration

Add these services after Hardware and Safety in the Supervisor configuration:

```text
service action-wave asteroid.action.wave asteroid-action-wave /data/asteroid/bin/asteroid_humanoid_wave_action hardware,safety never asteroid-action-wave 0 /etc/asteroid/robot_profile.json
service action-gripper asteroid.action.gripper asteroid-action-gripper /data/asteroid/bin/asteroid_gripper_action hardware,safety never asteroid-action-gripper 0 /etc/asteroid/robot_profile.json
```

The QEMU prototype authorizes requests from the root-owned host CLI identity
(`uid=0`). This is not a suitable application authorization design for a
physical robot. The services are not configured for boot-time startup; starting
them through the Supervisor remains an explicit integration step.

## CLI

On QNX, `asteroid_actionctl catalog [robot_profile.json]` returns the actions
supported by the profile whose corresponding IPC services are registered.
`asteroid_actionctl execute <action-id> <goal-id> <arguments-json>` starts one
action, and `asteroid_actionctl status <action-id> <goal-id>` reports its
status. The host command `asteroid robot actions <virtual-robot-id>` queries
that catalog over the configured QEMU SSH connection.

The action ID chooses a fixed platform implementation. Arguments are bounded
JSON objects; joint targets, torques, raw actuator commands, or controller
parameters are not accepted. The QNX action workers independently parse their
action arguments and submit motion only through Safety.

The default H1 policy remains fail-closed. A configured Gemini key, successful
model connection, profile match, or catalog entry does not enable motion.
Physical use remains blocked until there is a vendor adapter, a validated
controller for the proposed action, appropriate E-stop/enable feedback,
independent hardware watchdog behavior, and hardware-specific Safety limits.

Actions are built into Asteroid, profile-aware, and guarded by deterministic
Safety; they are not user-installed packages. QEMU confirmed the action catalog,
default-policy E-stop rejection, and a bounded gripper action under a temporary
simulation-only policy. Fault-path and physical hardware validation remain open.
