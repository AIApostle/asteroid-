# Decision 0010: Keep MuJoCo in a separate test fixture

**Status:** Accepted  
**Date:** 2026-12-09

## Context

Asteroid is the integrated humanoid platform built on the licensed QNX base
operating system. MuJoCo is useful for development evidence, but it is not part
of the robot platform or a production dependency. The existing CLI and QNX
image build coupled the simulator adapter and test profile to the Asteroid
runtime.

## Decision

- Keep all MuJoCo models, the Python simulator bridge, observation service,
  C++ QNX hardware service, adapter/probe sources, and fixture tests under
  `testing/mujoco/`.
- Exclude MuJoCo fixture code and configuration from the default Asteroid build.
  `ASTEROID_ENABLE_MUJOCO_TEST_ADAPTER` defaults to `OFF`; only the isolated
  QEMU test-image workflow enables it.
- Provide `asteroid test mujoco <robot-id>` as a separate foreground process
  that starts and owns the host simulator and observation service.
- Require the QNX guest to be booted before starting the fixture because it
  derives the host network address from the guest.
- Keep `asteroid robot control <robot-id>` focused on Asteroid: it connects to
  the already-running test bridge, starts the QNX platform services, and does
  not launch or stop MuJoCo or its observation service.
- Do not install the host simulator, model assets, observation service, or
  test-only adapter in a physical robot image.

## Consequences

- The QNX/QEMU test workflow uses two host terminals: one for the fixture and
  one for the Asteroid control CLI. The fixture process is stopped separately.
- A QEMU test image can exercise the existing `mujoco.tcp@1` adapter, but that
  adapter does not establish physical robot support.
- Production humanoid hardware still requires a vendor/hardware adapter,
  device-specific profiles and Safety limits, and hardware validation.
- QNX remains the licensed underlying OS. Asteroid combines with the supplied
  QNX base system as a platform distribution; this decision does not authorize
  redistribution of QNX or its SDK.

## References

- [Decision 0009: Built-in humanoid actions](0009-humanoid-platform-actions.md)
- [Asteroid product requirements](../../PRD.md)
- [Asteroid technical contract](../../TECH.md)
- [Virtual QNX robot workflow](../development/virtual-robot.md)
