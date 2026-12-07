# ADR 0002: Add a separate versioned gripper command capability

**Status:** Accepted for the reference MuJoCo embodiment  
**Date:** 2026-11-19

## Context

The hardware contract exposed gripper state but no gripper command. The planned
Pick and Place slice needs to open and close a gripper through Asteroid APIs.
Changing the existing `gripper@1` meaning would make read-only consumers appear
to support an actuator operation they never declared.

## Decision

- Keep state feedback under `gripper@1` and advertise actuator support
  separately as `gripper.command@1`.
- Carry a target opening in meters and a trajectory duration. The simulator
  maps the opening symmetrically to its two finger joints and uses a smoothstep
  reference trajectory.
- Route the operation through the existing Safety Service and Hardware Service.
  The Safety Service checks the caller's `motion.request` grant, fresh gripper
  feedback, robot state gates, configured opening bounds, and velocity and
  acceleration limits. The Hardware Service accepts the forwarded command only
  from the `asteroid.safety` principal with `hardware.command`.
- Add operation IDs to the existing v1 envelopes without changing existing
  request layouts. Simulator wire v1 adds message type 5.

## Consequences

Read-only gripper adapters remain valid because the base adapter returns
`unsupported_capability` unless it implements the new command. Skills must
declare `gripper.command@1` before requesting actuation. Existing gripper state
wire layouts remain unchanged.

Gripper state does not currently report measured velocity. The validator
estimates smoothstep peak speed and acceleration from the measured opening and
requested duration, assuming the gripper starts at rest. This is suitable only
for the reference simulation. A physical adapter must provide measured velocity
and a robot-specific safety analysis before this capability is used on hardware.

The service topology is unchanged: motion validation and forwarding remain in
the current Safety Service path. A separate Motion Service remains a future
topology decision described in `TECH.md`.
