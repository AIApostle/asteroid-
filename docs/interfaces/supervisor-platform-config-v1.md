# Supervisor platform service configuration v1

**Status:** Implemented and exercised in QEMU

The QNX `asteroid_supervisor` accepts a declarative service list and owns each
configured child process. Services remain separate processes and retain their
existing QNX IPC names and protocols.

## Invocation

```sh
/data/asteroid/bin/asteroid_supervisor \
  --platform-config /etc/asteroid/services.conf \
  --identity-policy /etc/asteroid/identities.conf
```

The caller must have `service.manage` in the identity policy. The config must
be a regular file owned by root, not writable by group or others, and no larger
than 16 KiB. It is read through one open file descriptor. The identity policy
continues to define service UIDs and GIDs.

## Format

The UTF-8/ASCII-compatible file is whitespace-delimited. Blank lines and lines
whose first non-whitespace character is `#` are ignored. Quoting, escaped
whitespace, and inline comments are not supported. Executable paths and
arguments must each be a single token.

```text
schema_version 1
service hardware asteroid.hardware asteroid-hardware /data/asteroid/bin/asteroid_hardware_service - never --profile /etc/asteroid/robot_profile.json --host <mujoco-host> --port 7777 --identity-policy /etc/asteroid/identities.conf
service safety asteroid.safety asteroid-safety /data/asteroid/bin/asteroid_safety_service hardware never --policy /etc/asteroid/safety_policy.conf --profile /etc/asteroid/robot_profile.json --identity-policy /etc/asteroid/identities.conf
service action-wave asteroid.action.wave asteroid-action-wave /data/asteroid/bin/asteroid_humanoid_wave_action hardware,safety never asteroid-action-wave 0 /etc/asteroid/robot_profile.json
service action-gripper asteroid.action.gripper asteroid-action-gripper /data/asteroid/bin/asteroid_gripper_action hardware,safety never asteroid-action-gripper 0 /etc/asteroid/robot_profile.json
service action-profile-motion asteroid.action.profile-motion asteroid-action-profile-motion /data/asteroid/bin/asteroid_profile_motion_action hardware,safety never asteroid-action-profile-motion 0 /etc/asteroid/robot_profile.json
```

The wave and gripper services are the built-in reference actions. The
profile-motion service runs only fixed, bounded gestures from a simulation
profile, as described by [humanoid-action-api-v1.md](humanoid-action-api-v1.md).

Replace `<mujoco-host>` with the host address reachable from the QNX guest; it
is a documentation placeholder, not a literal accepted argument. Service
records have this shape:

```text
service <id> <principal> <ipc-name> <absolute-executable> <dependencies|-> never [arguments...]
```

Configuration is bounded to 16 services, 32 arguments per service, 255 bytes
per token, and 1024 bytes per line. IDs, principals, and IPC names are
validated; IDs and IPC names must be unique. Dependency names must resolve,
must not repeat, and must form an acyclic graph. The parser returns services in
dependency order. Unknown directives, duplicate schema declarations,
unsupported versions, and restart policies other than `never` are rejected.

## Lifecycle behavior

- Each service is started only after its declared dependencies register and
  answer a health request with the expected child PID.
- A startup failure stops the failed child and all already-started services in
  reverse dependency order.
- The Supervisor checks child exit and health every five seconds. Health loss
  stops the remaining platform services; automatic restart is intentionally
  disabled.
- `status` prints health for each configured service. `stop`, EOF, `SIGINT`,
  and `SIGTERM` request reverse-order shutdown, first through IPC and then
  bounded `SIGTERM`/`SIGKILL` escalation.
- The existing single-service command and identity-policy invocation remain
  available.

This interface does not yet install a QNX boot hook or provide a detached
service-control endpoint. The Supervisor must currently be launched in the
foreground; boot integration and an operator-facing CLI workflow are separate
follow-up work.

## Optional guardian prototype

`asteroid_guardian` launches the Supervisor as a root-owned process group and
terminates remaining processes in that group when the Supervisor exits or
stops heartbeating. Heartbeats are emitted by the Supervisor's lifecycle loop;
the guardian declares it unresponsive after three seconds without one. On
timeout it sends `SIGTERM`, waits five seconds, then sends `SIGKILL` and waits
up to two more seconds. This watchdog is not part of boot startup; use it only
for isolated QNX integration testing:

```sh
/data/asteroid/bin/asteroid_guardian \
  /data/asteroid/bin/asteroid_supervisor \
  --platform-config /etc/asteroid/services.conf \
  --identity-policy /etc/asteroid/identities.conf
```

It assumes managed descendants remain in the process group, cannot guarantee
cleanup if a process escapes that group, and does not inhibit physical
actuators or replace an independent hardware watchdog/E-stop. CPU starvation
or a system pause longer than the heartbeat timeout can cause a containment
shutdown. The installed `qnx-guardian-smoke.sh` verifies Supervisor SIGKILL
cleanup, stopped-heartbeat cleanup, and graceful guardian shutdown in the
isolated QNX 8.0 x86_64 QEMU guest. This is not hardware or production
fault-tolerance evidence. Boot-time autostart and physical motion remain
blocked.
