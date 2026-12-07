# Decision 0005: One Asteroid core, embodiment-specific profiles and adapters

**Status:** Accepted  
**Date:** 2026-11-19

## Context

Asteroid is intended to run on different robotic embodiments. The current
vertical slice is a Unitree H1 humanoid in MuJoCo with QNX services running in
QEMU. The product direction also includes mobile robots and automotive systems.
The first implementation had H1 assumptions that made the boundary between a
reference profile and a platform limit unclear.

## Decision

Keep one Asteroid core runtime and service architecture. Each supported robot
deployment supplies a versioned robot profile plus a hardware adapter. The
profile declares the body/configuration, capabilities, frames, units, and
per-robot limits. The adapter maps physical or simulated device interfaces into
the platform capabilities. Skills declare capability and safety requirements;
the runtime checks compatibility before installation or execution.

Product variants are supported profile/adapter bundles, not forks of the
Asteroid core. H1 is the first supported development embodiment. Automotive is
a later integration family that requires vehicle-specific capabilities,
hardware adapters, and safety validation. Asteroid has no current vehicle
profile, drive-by-wire adapter, or driverless-car stack.

## Consequences

- Developers have a defined porting path: profile, adapter, compatible skills,
  and reviewed per-robot Safety configuration.
- Profiles cannot emulate missing device support; a declared capability must
  have a working adapter implementation.
- The current simulator/HAL path supports profiles with 1–20 controlled joints
  and optional gripper capabilities. H1 is the only runtime-validated profile;
  a six-axis arm profile and Safety policy are supplied as a configuration
  example, but have not been exercised in MuJoCo or QNX.
- Automotive control contracts and safety requirements remain separate future
  engineering decisions. A VLA change does not replace the vehicle adapter or
  its deterministic control and safety path.
