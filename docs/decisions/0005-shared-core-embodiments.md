# Decision 0005: One Asteroid core, embodiment-specific profiles and adapters

**Status:** Superseded for product scope by
[Decision 0009](0009-humanoid-platform-actions.md); retained as future
architecture context
**Date:** 2026-11-19

## Context

The earlier platform vision considered several robotic embodiments. The current
product scope is humanoid-only; mobile and automotive deployments require
separate product decisions and are not implied by this record.

## Decision

Keep one Asteroid core runtime and service architecture for supported
humanoids. Each supported robot deployment supplies a versioned profile plus a
hardware adapter. The profile declares configuration, capabilities, frames,
units, and per-robot limits. The adapter maps physical or simulated device
interfaces into platform capabilities. Built-in actions declare profile,
capability, and Safety requirements; the runtime exposes them only when those
requirements are met.

The then-proposed broader embodiment roadmap is not current product scope.

## Consequences

- Integrators have a defined porting path: profile, adapter, compatible built-in actions,
  and reviewed per-robot Safety configuration.
- Profiles cannot emulate missing device support; a declared capability must
  have a working adapter implementation.
- The current simulator/HAL path supports profiles with 1–20 controlled joints
  and optional gripper capabilities. H1 is the only runtime-validated profile;
  a six-axis arm profile and Safety policy are supplied as a configuration
  example, but have not been exercised in MuJoCo or QNX.
- Mobile and automotive control contracts are outside the current humanoid
  product direction.
