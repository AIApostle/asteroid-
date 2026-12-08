# Decision 0003: H1 humanoid reference and Asteroid Playground

**Status:** Partially retained; Playground/package direction superseded by
[Decision 0009](0009-humanoid-platform-actions.md)
**Date:** 2026-11-19

## Context

The active simulator was a six-joint arm. The then-current product direction
called for a humanoid reference embodiment and installable robot abilities.
Decision 0009 later retired installable abilities and Playground from the
product scope. The local QNX hardware/Safety interfaces were sized for the arm
and could not carry named whole-body commands.

## Decision

Use the Unitree H1 MuJoCo Menagerie model as the primary simulated robot. The
Asteroid scene adds a simple left-hand gripper and an obstacle course. The model
and upstream assets are redistributed with their BSD-3-Clause license and
attribution. Expand the existing named-joint feedback and Safety → Hardware →
simulator path to carry the 19 H1 actuated joints. Increase the local QNX IPC
envelope and set its protocol version to 2 because the binary payload layouts
changed. Keep the existing process boundaries and host-side MuJoCo bridge.

The Playground decision and package-download workflow below are historical
implementation context only. They are not current Asteroid product
requirements; Decision 0009 defines the current built-in action model.

The old arm model remains in the repository for reference, but it is not the
active robot profile.

## Consequences

- H1 joint ordering and limits now drive the simulator, safety policy, and QNX
  message capacity. The fixed QNX joint arrays reserve 20 entries for a 19-joint
  profile.
- Existing gripper safety and transport APIs remain; the reference gripper is
  modeled on the H1's left hand.
- Version 1 local IPC clients are incompatible with the expanded version 2
  message envelope and must be rebuilt together with the services.
- This does not add a locomotion, balance, perception, or obstacle-avoidance
  controller. The environment is a model and test target; crossing it needs a
  humanoid control ability and corresponding sensing/control interfaces.
- Playground SHA-256 checking protects against archive/catalog mismatch but does
  not authenticate publishers. Do not treat the initial downloader as a trusted
  public marketplace.
