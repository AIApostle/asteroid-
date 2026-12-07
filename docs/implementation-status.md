# Asteroid implementation status

**Checkpoint:** 2026-11-20  
**Product baseline:** `PRD.md` 0.1 with the H1, Asteroid Playground, and replaceable VLA requirements  
**Engineering baseline:** `TECH.md`

Asteroid is in foundational vertical-slice development. It has QNX-native
processes and IPC, a simulator-backed hardware service, a Safety Service, and a
native skill manager. The H1 humanoid and expanded QNX interfaces have been
exercised in QEMU. During the latest runtime session, QEMU booted from a
temporary copy of the QNX image, the MuJoCo viewer and bridge ran, and the QNX
Hardware, Safety, and Skill Manager services were active. The goal API v1
Skill Manager, CLI, H1 wave package, and Hardware Service with reconnect
support were installed in that guest. That temporary VM has since stopped, and
its disk clone is no longer present; the original QNX image was not modified.

## Milestone position

| Area | State | Evidence and remaining work |
|---|---|---|
| QNX build and deployment | Host and QNX x86_64 builds pass; staging supports validated robot profile/policy pairs | Host and full QNX builds passed. The QNX tree was staged and transferred into a temporary QNX image copy. Runtime evidence below comes from that guest, which is now stopped. The deployment staging script validates the selected robot profile against its Safety policy and stages non-default profile/policy files under `/etc/asteroid`; both H1 defaults and the six-axis arm pair have been staged. A repeatable QEMU image update and standard guest networking setup remain. |
| Local service IPC | Implemented, envelope v2 | QNX native request/reply and the Supervisor, Hardware, Safety, and Skill Manager work with the expanded 1024-byte envelope. All clients and services must be rebuilt/deployed as a set. |
| Supervisor lifecycle | Single-child startup, periodic health, status, and bounded shutdown implemented; multi-service topology proposed | The Supervisor launches one service, verifies its health/PID at startup and every five seconds, and turns a failed health check, `SIGINT`, `SIGTERM`, stdin close, or `stop` into graceful IPC shutdown with bounded `SIGTERM`/`SIGKILL` escalation and child reaping. Dependency ordering, service registry, platform-wide status, and restart policy remain future lifecycle work. Proposed multi-service design and initial no-restart policy are documented in ADR 0007 and await approval before implementation changes the Supervisor topology. Current lifecycle changes have build evidence but no QNX runtime revalidation. |
| Hardware and Safety | H1 profile selects QNX backend; adapter capability set and Safety policy are checked against it | `asteroid_hardware_probe` read all 19 named joints, five advertised capabilities, and gripper feedback through QNX IPC. Previous QEMU runtime evidence verified MuJoCo adapter communication and reconnect after established connection loss. The Hardware Service parses the bounded, duplicate-key-rejecting profile and requires the connected adapter's capability set to match the profile exactly. The Safety Service rejects policy joint count/order or gripper-limit mismatches before registering. Host profile validation and both MuJoCo profile loaders reject duplicate JSON keys and non-standard numeric constants. Both services build for QNX; profile/policy staging passed. These newest startup checks need QEMU runtime validation. `mujoco.tcp@1` is the sole supported backend; physical adapters remain future work. The Safety policy remains fail-closed (`robot_enabled=false`, `emergency_stop_active=true`). Earlier accepted wave motion used a temporary simulation-only policy. This is simulator evidence, not hardware safety certification. |
| MuJoCo and profile extensibility | H1 runtime validated; a six-axis arm profile and matching Safety policy are supplied | Menagerie Unitree H1 assets are vendored with BSD-3-Clause license and attribution. The active H1 profile has 19 controlled joints, a two-finger gripper, and profile-specific MuJoCo PD gains. A six-axis arm profile now uses the existing arm model and declares matching gripper, capability, and Safety contracts; `asteroid-profile validate` accepts the pair. H1 remains the only profile with MuJoCo/QNX runtime evidence; the arm profile is not runtime-validated. Balance, locomotion, and obstacle traversal are not implemented. |
| Host simulator adapter path | Runtime validated against the H1 MuJoCo bridge | The portable C++ TCP adapter and `asteroid_simulator_probe` build on host and QNX. The host probe connected to the running bridge and read all 19 named joints, five advertised capabilities, and gripper state. The bridge now runs with the interactive viewer and serves the same state to the QNX guest. |
| Profile-to-Safety validation | Host CLI implemented for MuJoCo profile/policy pairs | `asteroid-profile validate` checks declared robot profile, Safety joint order and bounds, optional gripper configuration, model file presence, and fail-safe settings. The H1 pair validates. MuJoCo loading is still required to verify named joints and actuators; physical adapter validation is outside this tool. |
| Asteroid Playground | Initial host catalog/download client implemented | Supports local and HTTPS catalog listing/search, local development publishing, SHA-256 verified download, identity/version match, and safe archive extraction. `asteroid.humanoid-wave@0.1.0` was published, downloaded, transferred, and installed in QEMU. Hosted catalog and publisher signatures remain. |
| Skill lifecycle | QNX install/start/stop and goal API v1 runtime-verified; v2 and required-joint matching implemented | The historic QEMU guest verified v1 routing. V2 adds bounded JSON arguments, advertises each skill's API version and schema, validates JSON syntax, duplicate keys, and actuator-level field exclusions at the manager, and checks API version/action. Manifests can declare required joints; the Skill Manager checks them against live Hardware state during install/start/catalog discovery, and the broker includes the requirements in provider context. The H1 wave skill declares its shoulder and elbow requirements. A new `asteroid.gripper-set` skill instead depends on `gripper@1` and `gripper.command@1`, requests opening and duration as a structured goal, forwards motion only through Safety, and waits for gripper feedback to reach the target. Its QNX binary builds and packages successfully; staging includes it with both H1 and six-axis arm profile/policy pairs. The new skill and v2 structured dispatch still need QEMU runtime validation. The H1 skill validates `repetitions` from 1 to 3. Catalog pagination and v2 dispatch still need QEMU runtime validation. Skill start/stop cleanup uses bounded SIGTERM/SIGKILL escalation and reaping; newest lifecycle changes are build-verified but not runtime-revalidated. Earlier runtime evidence confirms v1 undeclared action rejection, fail-closed Safety rejection, and controlled stop. Resource enforcement, signatures, update/rollback, and stronger package controls remain. |
| VLA-to-skill task brokerage | Host-side single-step and bounded closed-loop orchestration implemented; QNX runtime integration not yet verified | The broker reads strict JSON for provider responses, catalogs, profile configuration, and observations; duplicate keys and non-standard numeric constants fail closed. It supplies compatible skills/actions/capabilities and v2 schemas to the provider, defaults to proposal-only, validates v2 schemas and arguments itself, dispatches to an already-running skill, and polls goal status. Closed-loop mode refreshes observation after each completed skill, supplies bounded task history to the provider, and ends only when it returns a completion decision or reaches the action limit. `tools/asteroid-qnx-ssh` forwards only catalog, goal, structured goal, and goal-status commands to target `asteroid_skillctl`; QNX services retain native IPC. V1 carries action only; v2 forwards bounded JSON arguments. The manager checks API version/action; the skill validates task arguments. SSH credentials, host keys, and network reachability must be provisioned by deployment. |
| Observation capture | Host MuJoCo Observation Service and broker integration implemented; rendering/runtime integration not yet verified | The loopback HTTP service reads joint/gripper feedback from the simulator bridge, applies it to the selected model, renders a PNG, and returns state plus image. The broker validates profile identity and host monotonic source timestamp, rejects stale/future or mismatched-clock observations, and can refuse dispatch when inference outlasts the configured age. This is a simulator scene camera, not a physical camera adapter. |
| Replaceable model providers | Gemini ER 2 high-level proposal adapter configured; live inference not yet available | `asteroid-vla` accepts per-skill actions and action-specific schemas, validates proposals and arguments, and supplies goal argument fields to Gemini function calling. The active registry selects `gemini-robotics-er-2-preview` as an `embodied_reasoner`. No `GEMINI_API_KEY` is present, so no live model call has been made. Gemini ER 2 is a task-reasoning model, not the action-generating Gemini Robotics VLA. Physical observation capture and direct-action VLA support remain unimplemented. |

## Architectural alignment

- The Supervisor, Hardware, Safety, simulator adapter, and Skill Manager process
  boundaries remain. The local envelope expanded to protocol v2 and joint arrays
  to 20 entries to hold the H1's 19 actuated joints.
- Asteroid Playground is a host-side distribution client. The QNX package
  manager continues to install local/offline package directories.
- The VLA client runs outside the QNX motion loop. It proposes an installed
  skill and structured goal. Skills use Asteroid interfaces, and motion remains
  Safety-validated.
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

The next engineering milestone is runtime validation of the MuJoCo observation
capture and H1 v2 structured dispatch, then settling a standard Ubuntu-to-QNX
broker transport. Multi-service Supervisor implementation follows the
architecture approval requested in ADR 0007. Physical cameras and goal
consumption beyond the H1 `wave` action remain missing.
Automotive support is a later profile/adapter family; this repository has no
vehicle profile or driverless car stack. Obstacle traversal still requires
balance, locomotion, and sensing interfaces.

## Completion rule

These labels describe implementation coverage, not certification. A milestone
needs its documented interface, failure behavior, and target-scope evidence.
The product still lacks physical robot adapters, a perception service,
authenticated publishers, signed package updates, production VLA
lifecycle controls, and the broader compatibility/security work in the PRD.
