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
physical safety depends, nor does it approve boot-time autostart. The current
Supervisor is one process and has no independent guardian. If it crashes, its
children may continue running; it cannot report their state, shut them down, or
reconcile them after a restart. No parent-death cleanup or actuator-inhibit
behavior is currently implemented or verified.

The `never` initial policy avoids silently restarting a process after an
unknown hardware or Safety failure. A later policy can be selected explicitly
for services whose restart behavior is understood.

## Required production fault-containment design

Before enabling boot-time service startup or using this topology with physical
actuators, a separate decision and QNX-target evidence are required for an
out-of-process guardian. The guardian must not be another peer that races to
own the same services. Its design must establish:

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

The guardian may use a QNX-native boot/process-management facility or another
independent mechanism, but its availability and failure semantics must be
verified on the supported QNX 8.0 target before selecting it. Do not assume
that restarting the Supervisor alone recovers the platform safely.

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
- Boot-time autostart is blocked until the guardian and Supervisor-crash
  behavior are decided, implemented, and tested.

Option 1 and the initial `never` restart policy were selected for the initial
coordinator on 2026-12-08. The bounded declarative config and multi-service
startup/shutdown have since been exercised in QEMU. The production guardian,
crash recovery, physical actuator watchdog, and boot integration remain
unimplemented and unverified.
