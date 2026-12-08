# Asteroid implementation status

**Checkpoint:** 2026-12-08
**Product baseline:** `PRD.md` 0.1, with humanoid platform actions and removal
of installable skills governed by
[Decision 0009](decisions/0009-humanoid-platform-actions.md)
**Engineering baseline:** `TECH.md`

Asteroid is in foundational vertical-slice development. It has QNX-native
processes and IPC, a simulator-backed hardware service, a Safety Service, and a
legacy native skill manager. The latest QEMU run booted the project-isolated
H1 image,
started Hardware, Safety, and Skill Manager through the multi-service
Supervisor, read 19 H1 joint states and gripper feedback through QNX IPC, and
reported all three services healthy while connected to the host MuJoCo bridge.
Reverse-order shutdown and rollback after a later service spawn failure were
also verified. The project's isolated VM image is under ignored `build/`;
the installed QNX SDK and its existing images were not modified.

## Milestone position

| Area | State | Evidence and remaining work |
|---|---|---|
| QNX build and deployment | Host and QNX x86_64 builds pass; isolated image build/boot and dynamic networking verified | The CLI builds the project-isolated H1 QNX image, discovers the DHCP guest IP by QEMU MAC, pins the guest SSH key against the image's embedded public key, and connects with strict host-key checking. Asteroid config files are packaged at the image's writable `/etc` target. H1 profile and Safety policy staging validated. Physical deployment and a supported production boot policy remain. |
| Local service IPC | Implemented, envelope v2 | QNX native request/reply and the Supervisor, Hardware, Safety, and Skill Manager work with the expanded 1024-byte envelope. All clients and services must be rebuilt/deployed as a set. |
| Supervisor lifecycle | Multi-service coordinator and QNX guardian heartbeat watchdog exercised in QEMU; production fault containment remains open | A bounded v1 config parser rejects invalid versions, duplicate IDs/names/dependencies, unknown dependencies, cycles, and restart policies other than `never`; the QNX Supervisor starts services in dependency order under configured identities, checks aggregate health, and shuts down in reverse order. Host tests and the QNX x86_64 cross-build pass. QEMU verified Hardware → Safety → Skill Manager against MuJoCo, aggregate health, reverse shutdown, and rollback after a child spawn failure. The guardian isolates the Supervisor in a process group; its QNX 8.0 x86_64 smoke test passed SIGKILL cleanup, stalled-heartbeat cleanup, and graceful shutdown. It cannot contain processes that escape the group or inhibit actuators; guardian failure and physical actuator watchdog behavior are unresolved. Boot-time autostart and physical actuator use remain blocked. See ADR 0007 and `docs/interfaces/supervisor-platform-config-v1.md`. |
| Hardware and Safety | H1 simulator adapter and fail-closed Safety service run in QEMU | The QNX Hardware probe read all 19 named joints and gripper feedback while the Hardware Service was connected to the host MuJoCo bridge. Supervisor health checks passed for Hardware and Safety. The Hardware Service validates profile/adapter capability agreement; Safety validates policy/profile consistency. `mujoco.tcp@1` is the only supported backend; physical adapters remain future work. The default policy remains fail-closed (`robot_enabled=false`, `emergency_stop_active=true`). This is simulator evidence, not hardware safety certification. |
| MuJoCo and profile extensibility | H1 runtime validated; a six-axis arm profile and matching Safety policy are supplied | Menagerie Unitree H1 assets are vendored with BSD-3-Clause license and attribution. The active H1 profile has 19 controlled joints, a two-finger gripper, and profile-specific MuJoCo PD gains. A six-axis arm profile now uses the existing arm model and declares matching gripper, capability, and Safety contracts; `asteroid-profile validate` accepts the pair. H1 remains the only profile with MuJoCo/QNX runtime evidence; the arm profile is not runtime-validated. Balance, locomotion, and obstacle traversal are not implemented. |
| Host simulator adapter path | Host and QNX runtime validated against the H1 MuJoCo bridge | The portable C++ TCP adapter and `asteroid_simulator_probe` build on host and QNX. Both the host simulator probe and QNX Hardware probe read all 19 named joints and gripper state from the host bridge. The headless bridge is suitable for the QEMU integration path. |
| Profile-to-Safety validation | Host CLI implemented for MuJoCo profile/policy pairs | `asteroid-profile validate` checks declared robot profile, Safety joint order and bounds, optional gripper configuration, model file presence, and fail-safe settings. The H1 pair validates. MuJoCo loading is still required to verify named joints and actuators; physical adapter validation is outside this tool. |
| Asteroid Playground | Initial host catalog/download client implemented | Supports local and HTTPS catalog listing/search, local development publishing, SHA-256 verified download, identity/version match, and safe archive extraction. `asteroid.humanoid-wave@0.1.0` was published, downloaded, transferred, and installed in QEMU. Hosted catalog and publisher signatures remain. |
| Skill lifecycle | QNX install/start/stop and goal API v1 runtime-verified; v2 and required-joint matching implemented | The historic QEMU guest verified v1 routing. V2 adds bounded JSON arguments, advertises each skill's API version and schema, validates JSON syntax, duplicate keys, and actuator-level field exclusions at the manager, and checks API version/action. Manifests can declare required joints; the Skill Manager checks them against live Hardware state during install/start/catalog discovery, and the broker includes the requirements in provider context. The H1 wave skill declares its shoulder and elbow requirements. A new `asteroid.gripper-set` skill instead depends on `gripper@1` and `gripper.command@1`, requests opening and duration as a structured goal, forwards motion only through Safety, and waits for gripper feedback to reach the target. Its QNX binary builds and packages successfully; staging includes it with both H1 and six-axis arm profile/policy pairs. The new skill and v2 structured dispatch still need QEMU runtime validation. The H1 skill validates `repetitions` from 1 to 3. Catalog pagination and v2 dispatch still need QEMU runtime validation. Skill start/stop cleanup uses bounded SIGTERM/SIGKILL escalation and reaping; newest lifecycle changes are build-verified but not runtime-revalidated. Earlier runtime evidence confirms v1 undeclared action rejection, fail-closed Safety rejection, and controlled stop. Resource enforcement, signatures, update/rollback, and stronger package controls remain. |
| VLA-to-skill task brokerage | Host-side single-step and bounded closed-loop orchestration implemented; QNX runtime integration not yet verified | The broker reads strict JSON for provider responses, catalogs, profile configuration, and observations; duplicate keys and non-standard numeric constants fail closed. It supplies compatible skills/actions/capabilities and v2 schemas to the provider, defaults to proposal-only, validates v2 schemas and arguments itself, dispatches to an already-running skill, and polls goal status. Closed-loop mode refreshes observation after each completed skill, supplies bounded task history to the provider, and ends only when it returns a completion decision or reaches the action limit. `tools/asteroid-qnx-ssh` forwards only catalog, goal, structured goal, and goal-status commands to target `asteroid_skillctl`; QNX services retain native IPC. V1 carries action only; v2 forwards bounded JSON arguments. The manager checks API version/action; the skill validates task arguments. SSH credentials, host keys, and network reachability must be provisioned by deployment. |
| Observation capture | Host MuJoCo Observation Service and broker integration implemented; rendering/runtime integration not yet verified | The loopback HTTP service reads joint/gripper feedback from the simulator bridge, applies it to the selected model, renders a PNG, and returns state plus image. The broker validates profile identity and host monotonic source timestamp, rejects stale/future or mismatched-clock observations, and can refuse dispatch when inference outlasts the configured age. This is a simulator scene camera, not a physical camera adapter. |
| Replaceable model providers | Gemini ER 2 Streaming Preview SDK adapter and launchable host setup GUI implemented; live inference not yet verified | `./tools/asteroid-setup` opens a host wizard to test connectivity against the Gemini Live WebSocket endpoint and save the key in the OS credential manager; it can test saved credentials without re-entry and copy key-redacted error details. A completed Live turn with no text now reports connectivity separately from usable text output. Provider files contain no key. The active registry selects `gemini-robotics-er-2-streaming-preview` through Google's `google-genai` Live API. The adapter sends one task request and at most one supplied image in a stateful session, accepts only a blocking high-level skill proposal/completion call, and applies the existing strict provider validation. Automated tests mock the SDK; no live API test was run. Google documents only blocking function calls as supported for this robotics endpoint. The broker reopens a session per decision, persistent camera streaming remains future work, and ER 2 is not a direct-action VLA. |
| Humanoid action migration | Target architecture accepted; implementation not started | Decision 0009 replaces installable skills with a built-in, profile-aware humanoid action API. The QNX image, model adapter, and broker still use the legacy skill path. First build and test an H1 simulation action vertical slice; migrate Gemini and deployment; then remove the Skill Manager, package format, Playground distribution, and skill-specific examples. Walking, balance, and physical actuation remain unsupported. |

## Architectural alignment

- The Supervisor, Hardware, Safety, and simulator adapter are retained platform
  boundaries. The Skill Manager remains only as legacy runtime during the
  migration. The local envelope expanded to protocol v2 and joint arrays to 20
  entries to hold the H1's 19 actuated joints.
- Asteroid Playground is a host-side distribution client. The QNX package
  manager continues to install local/offline package directories.
- The current VLA client runs outside the QNX motion loop and proposes a legacy
  installed skill goal. The target action API will expose only platform-owned,
  profile-supported high-level actions; motion must remain Safety-validated.
- The H1 obstacle course is a simulation target, not evidence of walking,
  balance, obstacle avoidance, or perception.
- Playground SHA-256 checking detects package/catalog mismatch but does not
  authenticate publishers. VLA endpoint configuration likewise does not yet
  provide a managed trust store or sandbox.
- The default H1 simulation policy disables motion and marks E-stop active.
  The permissive policy was a temporary QEMU-only file under `/tmp`, used only
  for the motion experiment; `/etc/asteroid/safety_policy.conf` remains
  fail-closed and the active Safety Service has been restarted from it.
- The QNX Hardware Service resets its TCP adapter after transport loss and
  reconnects with backoff. In the QEMU check, cached capability discovery still
  succeeded before the state read surfaced the disconnect; state and command
  operations fail unavailable until the new adapter connects.

## Next engineering milestone

The next product migration milestone is a built-in, versioned humanoid action
API and a tested H1 simulation vertical slice that reaches Hardware only
through Safety. Then migrate Gemini and deployment to that API before deleting
the legacy skill subsystem. Separately, runtime validation of MuJoCo
observation capture, broker transport, service failure/communication loss,
and safe QNX boot integration remains. Physical cameras, walking, balance,
locomotion, and physical humanoid adapters are not implemented. Automotive is
outside the current humanoid product scope.

## Completion rule

These labels describe implementation coverage, not certification. A milestone
needs its documented interface, failure behavior, and target-scope evidence.
The product still lacks physical robot adapters, a perception service,
authenticated publishers, signed package updates, production VLA
lifecycle controls, and the broader compatibility/security work in the PRD.
