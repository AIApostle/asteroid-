# ADR 0007: Multi-service supervision

**Status:** Accepted for the initial coordinator; production fault-containment decision required
**Date:** 2026-12-08

## Context

The current `asteroid_supervisor` owns one service child. It verifies startup,
checks health every five seconds, reports health on request, and performs
bounded graceful shutdown and child reaping. The platform now has distinct
Hardware, Safety, and Skill Manager processes, so this interface cannot express
dependency-ordered platform startup or aggregate platform status.

`TECH.md` assigns service lifecycle to the local QNX Supervisor and calls for
dependency ordering, health tracking, controlled shutdown, and restart where
safe. It also lists process topology and restart policy as open decisions. Any
expansion must preserve the existing process boundaries and native IPC.

## Options

1. **One multi-service Supervisor process with a declarative service file.**
   It owns all configured children, starts them in dependency order, reports
   aggregate status, stops dependents before dependencies, and applies a
   per-service restart policy. This centralizes lifecycle and status, but adds
   configuration parsing and failure-propagation behavior to a privileged
   process.
2. **Keep one Supervisor per child and add an ordered platform launcher.**
   This preserves the current Supervisor contract and is a smaller change, but
   aggregate status, dependency failure handling, and coordinated shutdown
   belong to another process or script.
3. **Delegate startup to QNX system startup and keep Asteroid Supervisor
   single-child.** This uses platform boot configuration for ordering, but
   leaves Asteroid without a unified runtime status and lifecycle interface.

## Decision

Choose option 1 for the Asteroid lifecycle coordinator. Keep each service in
its own process and retain QNX native IPC. Add a bounded, versioned local
configuration format listing service name, executable, arguments, dependencies,
and restart policy. The first version supports dependency-ordered startup,
aggregate status, reverse-order shutdown, and `never` restart only.

This decision does **not** make the Asteroid Supervisor a single point on which
physical safety depends, nor does it approve boot-time autostart. An optional
guardian prototype now starts it in a separate process group and, on Supervisor
exit or heartbeat timeout, attempts bounded process-group cleanup. The
Supervisor emits heartbeats from its lifecycle loop, and the guardian treats
three seconds without a heartbeat as unresponsive. Descendants can escape the
group, and scheduling pauses can cause a containment shutdown. The installed
crash, hang, and graceful-shutdown smoke test passed in the isolated QNX 8.0
x86_64 QEMU guest; this is not physical-hardware evidence. No
actuator-inhibit behavior is implemented or verified.

The `never` initial policy avoids silently restarting a process after an
unknown hardware or Safety failure. A later policy can be selected explicitly
for services whose restart behavior is understood.

## Required production fault-containment design

Before enabling boot-time service startup or using this topology with physical
actuators, the guardian prototype needs QNX-target evidence and additional
fault-containment design. The guardian must not be another peer that races to
own the same services. The complete design must establish:

- How it detects Supervisor exit or loss of health independently.
- What happens to every child and to actuator authority when the Supervisor
  crashes, is killed, or hangs.
- How a restarted Supervisor discovers, adopts, stops, or safely replaces
  surviving children without duplicate IPC registrations or split ownership.
- Which conditions permit restart, and which require a latched safe state and
  operator intervention.
- How timeouts, guardian failure, and loss of communication are handled.
- How the physical actuator path independently inhibits motion on Safety
  heartbeat loss, process failure, or E-stop. Software supervision alone is
  not a substitute for a hardware E-stop and actuator watchdog.

The prototype uses a QNX POSIX process group to contain managed descendants
and a pipe heartbeat to detect a stalled Supervisor. Its basic QNX 8.0 x86_64
QEMU behavior is verified by the packaged crash/hang/shutdown smoke test;
production failure semantics, guardian crash, process escape, scheduling
behavior, and hardware behavior still require validation. Do not assume that
restarting the Supervisor alone recovers the platform safely.

## Consequences

- Existing single-child command mode remains available during migration.
- The multi-service Supervisor is a lifecycle coordinator, not the root of
  trust or the final safety boundary.
- Service IPC names, payloads, identities, and process boundaries do not
  change.
- The configuration format becomes a supported platform interface and needs
  strict parsing, duplicate-key rejection, and versioning.
- Dependency failure propagation and shutdown order become explicit behavior
  that must be validated on QNX.
- No automatic restart is introduced by this proposal's first implementation.
- Boot-time autostart remains blocked until guardian crash/hang behavior,
  actuator inhibition, and recovery are implemented and tested.

Option 1 and the initial `never` restart policy were selected for the initial
coordinator on 2026-12-08. The bounded declarative config and multi-service
startup/shutdown have since been exercised in QEMU. The guardian prototype
detects missing heartbeats and has a packaged QNX 8.0 x86_64 QEMU test for
crash/hang cleanup and graceful shutdown. Physical actuator watchdog,
guardian-failure recovery, hardware validation, and boot integration remain
unimplemented.
