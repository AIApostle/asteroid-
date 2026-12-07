# ADR 0007: Multi-service supervision

**Status:** Proposed; implementation requires approval
**Date:** 2026-11-20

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

## Proposed direction

Choose option 1. Keep each service in its own process and retain QNX native IPC.
Add a bounded, versioned local configuration format listing service name,
executable, arguments, dependencies, and restart policy. The first version
should support dependency-ordered startup, aggregate status, reverse-order
shutdown, and `never` restart only. Add automatic restart only after per-service
failure behavior and fail-safe state have target runtime evidence.

The `never` initial policy avoids silently restarting a process after an
unknown hardware or Safety failure. A later policy can be selected explicitly
for services whose restart behavior is understood.

## Consequences

- Existing single-child command mode remains available during migration.
- Service IPC names, payloads, identities, and process boundaries do not
  change.
- The configuration format becomes a supported platform interface and needs
  strict parsing, duplicate-key rejection, and versioning.
- Dependency failure propagation and shutdown order become explicit behavior
  that must be validated on QNX.
- No automatic restart is introduced by this proposal's first implementation.

## Approval needed

Approve or revise the multi-service Supervisor direction and the initial
`never` restart policy before implementation changes the Supervisor topology.
