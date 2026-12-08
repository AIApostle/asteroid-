# Decision 0009: Built-in humanoid actions instead of installable skills

**Status:** Accepted; migration in progress  
**Date:** 2026-12-08

## Context

Asteroid's product role is the software platform for humanoid robots, not a
marketplace or agent framework. The current repository implements an
installable skill package model, including a QNX Skill Manager, package
manifests, a Playground client, and model-to-skill task brokerage. That model
does not match the current product scope.

The Gemini Robotics ER 2 Streaming Preview integration returns function calls
and text, not a humanoid's low-level motor policy. The existing H1 profile and
Safety Service provide useful simulation interfaces, but the repository does
not include a physical humanoid adapter, a validated walking/balance
controller, or evidence that the default fail-closed Safety policy can be
enabled on hardware.

## Decision

- Asteroid's initial product is a humanoid operating platform: Supervisor,
  hardware abstraction, deterministic Safety/control, sensors/state, and
  platform-owned humanoid actions.
- Do not expose installable skills, third-party skill packages, or a skill
  marketplace as part of this product scope.
- Replace model-to-skill proposals with an allowlisted, versioned humanoid
  action API. The action catalog comes from Asteroid's installed platform,
  robot profile, and hardware adapter; it is not supplied by user-installed
  packages.
- Gemini may request only declared high-level actions. It must not issue raw
  joint/torque commands or bypass Asteroid Safety. ER 2 Streaming is an
  embodied-reasoning model, not a direct-action VLA.
- Begin with simulation-only actions that already have prototype behavior
  (wave and gripper positioning). Do not advertise walking, balance,
  autonomous humanoid operation, or physical actuation until their controllers,
  adapters, and failure behavior are implemented and validated.
- Remove the existing skill manager, package format, broker dispatch, examples,
  and docs only after the replacement action interface and deployment path have
  focused tests. Preserve Supervisor, Hardware, Safety, profiles, and simulation.

## Migration status

The current image and runtime still contain the legacy Skill Manager and skill
packages. This decision records the target architecture; removal is not
complete. The next implementation step is the built-in humanoid action
interface and an H1 simulation vertical slice, then migrating Gemini and
deployment before deleting the legacy subsystem.

## Consequences

- Installing Asteroid alone does not make a robot autonomous. A compatible
  hardware adapter, supported actions/controllers, sensors, configuration, and
  independently validated Safety behavior are required.
- A Gemini API key only authenticates calls to the cloud model; it does not
  supply robot drivers, perception, walking, balance, or safety certification.
- Extensions/application distribution is deferred; platform boundaries must
  not depend on third-party skill packages.

## References

- [Decision 0004: Replaceable VLA providers](0004-replaceable-vla-providers.md)
- [Decision 0008: Gemini ER 2 Streaming host adapter](0008-gemini-er2-streaming-host-adapter.md)
- [Asteroid implementation status](../implementation-status.md)
