# Built-in humanoid action API v1

**Status:** Simulation-only prototype; physical robot actions are unsupported

This API exposes Asteroid-owned actions and bounded gestures declared in a
simulation robot profile. Actions are not installable packages. The model
receives only actions that match the selected profile and whose QNX service is
running.

## Initial profile and actions

Built-in wave and gripper actions are restricted to the reference H1 MuJoCo
profile. Profile-defined gestures are accepted only for `mujoco.tcp` and
`asteroid.virtual.reference`; a profile with any other adapter cannot contain
these actions. No physical humanoid adapter is supported.

| Action ID | Required profile capabilities | Arguments |
|---|---|---|
| `humanoid.wave` | `joint_state_feedback@1`, `motion.request@1`; left shoulder pitch and elbow joints | `{"repetitions": 1..3}` |
| `humanoid.gripper.set_opening` | `gripper@1`, `gripper.command@1`; profile gripper joints | `{"opening_meters": 0.044..0.09, "duration_ms": 100..60000}` |
| `humanoid.wave.right`, `humanoid.arms.raise`, `humanoid.arms.open`, `humanoid.arms.tuck` | Profile-declared joints plus `joint_state_feedback@1` and `motion.request@1` | `{}` |

The wave action changes only the left shoulder pitch and elbow by a small,
fixed offset from measured state, then requests return to that measured pose.
It is a simulation gesture, not a balance, walking, or manipulation controller.
The gripper bounds match the reference H1 Safety policy. Every motion request
is submitted to the deterministic Safety Service; Safety rejection fails the
action.

The four profile gestures use small, fixed joint offsets (at most 0.2 radians
per joint), affect up to four declared joints, run for 1–15 seconds, and return
to the measured starting pose. Developers may add gestures to a simulation
profile with `motion_actions`; they are not generic joint-control commands.
These gestures do not implement walking, balance, grasp planning, or a
robot-specific controller.

## QNX service configuration

Add these services after Hardware and Safety in the Supervisor configuration:

```text
service action-wave asteroid.action.wave asteroid-action-wave /data/asteroid/bin/asteroid_humanoid_wave_action hardware,safety never asteroid-action-wave 0 /etc/asteroid/robot_profile.json
service action-gripper asteroid.action.gripper asteroid-action-gripper /data/asteroid/bin/asteroid_gripper_action hardware,safety never asteroid-action-gripper 0 /etc/asteroid/robot_profile.json
service action-profile-motion asteroid.action.profile-motion asteroid-action-profile-motion /data/asteroid/bin/asteroid_profile_motion_action hardware,safety never asteroid-action-profile-motion 0 /etc/asteroid/robot_profile.json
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

At the interactive host prompt, `actions` prints the active catalog, including
each action's argument schema. Call an action with its catalog ID and JSON
arguments, for example `humanoid.wave {"repetitions":2}` or
`action humanoid.wave {"repetitions":2}`. An action is available only when the
active profile declares the required capabilities and its QNX service is
running. Developers should discover the catalog rather than assume that every
robot supports every action; the versioned IDs and schemas are the integration
contract.

The default H1 policy remains fail-closed. A configured Gemini key, successful
model connection, profile match, or catalog entry does not enable motion.
Physical use remains blocked until there is a vendor adapter, a validated
controller for the proposed action, appropriate E-stop/enable feedback,
independent hardware watchdog behavior, and hardware-specific Safety limits.

Actions are built into Asteroid, profile-aware, and guarded by deterministic
Safety; they are not user-installed packages. Profile gestures remain
simulation-only. QEMU action execution and physical hardware validation must
be verified separately; no hardware readiness is implied by a catalog entry.
