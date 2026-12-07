# ADR 0001: QNX local service naming

**Status:** Accepted for the initial local service lifecycle
**Date:** 2026-11-19

## Context

The first IPC example required clients to know a service process ID and channel
ID. That is useful for checking `MsgSend`/`MsgReceive`, but it makes a local
Supervisor depend on parsing process output or external configuration merely to
connect to a child it started. The QNX SDP 8.0 C library provides `name_attach`
and `name_open` as a path-to-channel mapping over native message passing.

## Decision

Use a fixed local service name (`asteroid-ipc`) for the initial service. The
service still receives requests with `MsgReceive` and replies with `MsgReply`;
clients resolve the name to a QNX connection using `name_open`. The Supervisor
starts the service as an independent process and checks its versioned health
operation before accepting commands.

## Consequences

- Clients and the Supervisor no longer require a manually copied PID/channel ID.
- The implementation remains local to a QNX node and uses QNX-native IPC.
- This is a single-service bootstrap mechanism, not the final service registry.
- QNX local name attachment does not authenticate the server or restrict which
  local process can attach a name. No security boundary is claimed. Protected
  services will need an explicit authorization design and likely a different
  registration mechanism or system security policy.
- Distributed discovery and a versioned registry contract remain open decisions.

## Evidence

QNX SDP 8.0 documents `name_attach` as registering a name under
`/dev/name/local/` and creating a channel, and `name_open` as opening the name to
obtain a side-channel connection. The installed QNX headers expose these APIs.
