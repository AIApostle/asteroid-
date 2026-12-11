# Decision 0011: Asteroid Developer is a host GUI over existing platform tools

**Status:** Superseded by Decision 0012 for the desktop GUI, 2026-12-11.

## Context

The QNX runtime already has native service, Hardware, Safety, and action
boundaries. The Ubuntu host CLI manages QNX/QEMU, SSH identity, and the
virtual reference. The only existing GUI is a Tk credential wizard. Replacing
those paths with a second deployment stack would split authority and make
status harder to verify.

## Decision

Asteroid Developer starts as a Python/Tk desktop application shipped with the
existing `.deb`. Its project metadata references the existing robot profile
and Safety policy. Validation invokes the existing profile validator. The
managed virtual session invokes the existing CLI, and action controls send
catalog commands through that session. The GUI reports online only after
observing Asteroid's ready output. QNX services, Safety, and hardware
abstraction remain the authoritative target-side boundaries.

## Consequences

This reuses working QNX/QEMU and Safety behavior and avoids a new frontend
dependency. Tk can support the current project and monitoring shell; richer
telemetry and long-running operation control may need a dedicated structured
host API later. The virtual reference has no physics. The separate MuJoCo H1
fixture must be packaged and managed deliberately before a full simulator
demonstration can be promised.
