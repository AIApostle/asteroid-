# Asteroid implementation status

## Asteroid Developer host GUI increment (2026-12-11)

A native C++17/Qt 6/QML desktop workspace is packaged as `asteroid-developer` with a desktop
launcher. It stores per-project metadata, displays the selected virtual robot
profile and Safety policy, runs the existing profile validator, and manages a
project-isolated QNX/QEMU virtual reference session. Playground commands and
the deterministic local demo selector use the runtime's advertised actions and
existing Safety path. The selector is a fixed command mapper, not a VLA model.
Host tests and a source GUI smoke check passed. An isolated QNX/QEMU session
booted five services, completed a wave action, and shut down; the new GUI
package has not been installed or exercised on a clean Ubuntu machine.
The package launchers now select the system Python minor version and matching
bundled native dependencies for Python 3.12–3.14. The extracted package's
imports passed with all three versions; the native Qt GUI starts independently of Python. APT declares Qt/QML, QEMU, QEMU utilities, and SSH dependencies. The separate CLI credential wizard still uses `python3-tk`.
MuJoCo packaging, actual humanoid physics, editable hardware configuration,
image building from the GUI, detailed telemetry, and a GUI Safety rejection
demo remain outstanding. See
`docs/development/asteroid-developer-assessment.md` and
`docs/development/asteroid-developer.md`.

**Checkpoint:** 2026-12-09
**Product baseline:** `PRD.md` 0.1, with humanoid platform actions governed by
[Decision 0009](decisions/0009-humanoid-platform-actions.md) and the separate
simulator fixture governed by [Decision 0010](decisions/0010-separate-mujoco-test-fixture.md)
**Engineering baseline:** `TECH.md`

Asteroid is in foundational vertical-slice development. Its QNX-native
processes and IPC, deterministic Safety, and built-in humanoid actions are
separate from the simulator-backed test adapter. A no-MuJoCo QNX virtual
reference adapter and `asteroid start` workflow now boot in QEMU and complete
bounded wave/gripper actions through Safety. The MuJoCo fixture remains under
`testing/mujoco/` and its adapter is enabled only for the H1 test image. CLI
tests, host CTest, QNX cross-build, and the virtual-reference QEMU session pass.
Host webcam capture, microphone capture, and speech output are built-in
capabilities routed through Asteroid; webcam/QNX runtime behavior still needs
end-to-end verification. Host audio uses Gemini Live and TTS, requiring a
physical host microphone and configured Gemini credential. The default checked-in Safety policies remain
fail-closed. No physical humanoid adapter, robot-mounted audio, walking,
balance, or production-ready autonomy is claimed.

## Milestone position

| Area | State | Evidence and remaining work |
|---|---|---|
| QNX build and deployment | Existing platform builds and isolated image/boot flow verified; action targets cross-build | The CLI builds the project-isolated H1 QNX image, discovers the DHCP guest IP by QEMU MAC, pins the guest SSH key against the image's embedded public key, and connects with strict host-key checking. Asteroid config files are packaged at the image's writable `/etc` target. H1 profile and Safety policy staging validated. Physical deployment and a supported production boot policy remain. |
| Local service IPC | Implemented, envelope v2 | QNX native request/reply and the Supervisor, Hardware, Safety, and action services work with the expanded 1024-byte envelope. All clients and services must be rebuilt/deployed as a set. |
| Supervisor lifecycle | Multi-service coordinator and QNX guardian heartbeat watchdog exercised in QEMU; production fault containment remains open | A bounded v1 config parser rejects invalid versions, duplicate IDs/names/dependencies, unknown dependencies, cycles, and restart policies other than `never`; the QNX Supervisor starts services in dependency order under configured identities, checks aggregate health, and shuts down in reverse order. Host tests cover action-service config ordering. QEMU verified the action catalog and action execution path. The guardian's QNX 8.0 x86_64 smoke test passed SIGKILL cleanup, stalled-heartbeat cleanup, and graceful shutdown. It cannot contain processes that escape the group or inhibit actuators; guardian failure and physical actuator watchdog behavior are unresolved. Boot-time autostart and physical actuator use remain blocked. See ADR 0007 and `docs/interfaces/supervisor-platform-config-v1.md`. |
| Hardware and Safety | QNX virtual-reference adapter and H1 simulator adapter implemented; QEMU reference action routing verified | `asteroid.virtual.reference@1` supplies synthetic joint/gripper feedback, accepts host webcam frames through the `camera.frame@1` contract, and stores commands only after the Safety service approves them. The host webcam bridge has not yet been cross-built or verified in QEMU. QEMU verified the virtual action catalog plus bounded wave/gripper completion; the adapter has no physics. `mujoco.tcp@1` remains test-only, and physical QNX adapters remain future work. Checked-in policies remain fail-closed (`robot_enabled=false`, `emergency_stop_active=true`). This is integration evidence, not hardware safety certification. |
| MuJoCo test fixture | Separated under `testing/mujoco/`; host fixture tests pass | Menagerie Unitree H1 assets and the six-axis arm profile are kept in the test fixture, not the Asteroid runtime. Six fixture unit/integration tests pass, including the reference model TCP contract. H1 is the only profile with prior MuJoCo/QNX runtime evidence; the arm profile is not runtime-validated. Balance, locomotion, and obstacle traversal are not implemented. |
| Host simulator adapter path | Test-only host adapter and probe build with explicit option | The C++ TCP adapter and `asteroid_simulator_probe` build on host when `ASTEROID_ENABLE_MUJOCO_TEST_ADAPTER=ON`. The default host build omits the adapter and probe. QNX test-image cross-build also succeeds with the option enabled; the post-move QEMU runtime is pending. |
| Profile-to-Safety validation | Hardware-adapter-independent host validator | `asteroid-profile validate` checks the generic robot profile and Safety joint order/bounds, optional gripper configuration, and fail-safe settings. It accepts a vendor adapter without any simulator model. The MuJoCo fixture separately validates model-specific joints and actuators; this tool does not certify physical adapters. |
| Built-in action API | Existing wave/gripper path verified; profile gestures implemented but QNX verification pending | Simulation profiles now declare up to 16 small, fixed gestures, routed through a dedicated action service and Safety; profile validation rejects physical adapters and bounds joint offsets, joints, and duration. Four arm gestures are configured for the virtual and H1 simulation profiles. The QNX cross-build and end-to-end execution of this new service remain unverified in this environment. No physical hardware validation, walking/balance support, or safety certification is implied. |
| Interactive robot control CLI | `asteroid start` virtual-reference flow verified in QEMU; separate MuJoCo CLI retained | `asteroid start` creates a reference workspace and development SSH key, builds the QNX image on first use, boots QEMU, starts the virtual hardware/Safety/action services, and opens the CLI. End-to-end QEMU run completed catalog discovery, wave, and gripper actions, then shut services and QEMU down. The no-physics profile uses a temporary permissive policy only inside this QEMU session. `asteroid test mujoco` remains a separate optional fixture workflow. |
| VLA-to-action task brokerage | Host-side single-step and bounded closed-loop orchestration implemented and tested; end-to-end live model runtime not verified | The broker reads the profile-matched built-in action catalog, validates each closed JSON argument schema, defaults to proposal-only, rejects low-level actuator fields, and dispatches through `asteroid_actionctl`. It polls asynchronous goals and can refresh observations between completed actions. `tools/asteroid-qnx-ssh` routes catalog, execute, and status commands. Host tests verify catalog validation, action-only dispatch, argument preservation, and status polling. No live Gemini inference test was run. |
| Observation capture | QNX hardware-camera contract, host webcam bridge, and broker integration implemented in source; QNX build/runtime verification pending | MuJoCo exposes a camera frame through `camera.frame@1`; the virtual-reference profile now captures a host webcam still and transfers it over pinned SSH to the QNX adapter. In both paths, the Hardware Service returns bounded IPC chunks and the observation client retrieves frame plus joint/gripper state. The host loopback endpoint stamps the result in the host monotonic domain before the broker sends it to the provider. The new host-webcam/QNX path is not yet cross-build or QEMU validated; physical QNX cameras, calibration, and live Gemini validation remain pending. |
| Replaceable model providers and host audio | Gemini ER 2 Streaming Preview SDK adapter and host microphone/TTS path implemented; package dependencies are installed with the Debian package; live inference not verified | Provider credentials are held by the host OS credential manager. Gemini proposals must match the profile catalog and pass broker validation before QNX actions are dispatched. `listen` captures at most 30 seconds of mono 16 kHz PCM from the host microphone and streams it to Gemini Live; typed and spoken-instruction results are read by local eSpeak NG. The model returns text rather than native speech. The software dependencies are packaged; microphone hardware, a saved key, and network access are runtime requirements. Tests mock the SDK and verify audio constraints/streaming shape; no live Gemini call or actual audio-device test was run. This does not implement a robot-mounted microphone/speaker, continuous audio, or speech/audio generation from ER 2. |
| Humanoid action API | Simulation scope verified | The retired package installer and manager are removed. QNX action targets and image build passed; QEMU verified catalog discovery, E-stop rejection under default policy, and bounded gripper completion under a temporary simulation policy. Remaining work includes production boot integration, fault/communication-loss coverage, physical hardware adapters, validated locomotion and balance, and live Gemini end-to-end testing. |

## Architectural alignment

- The Supervisor, Hardware, and Safety services remain platform boundaries.
  MuJoCo's adapter implementation is a separate optional test fixture that
  implements the Hardware adapter contract. The default build also includes a
  no-physics virtual-reference adapter for local QNX/QEMU integration tests.
  The local envelope is protocol v2 and joint arrays support 20 entries to
  hold the H1's 19 actuated joints.
- The VLA client runs outside the QNX motion loop and proposes only a
  profile-supported platform action; motion must remain Safety-validated.
- The H1 obstacle course is a simulation target, not evidence of walking,
  balance, obstacle avoidance, or perception.
- The default H1 simulation policy disables motion and marks E-stop active.
  The permissive policy was a temporary QEMU-only file under `/tmp`, used only
  for the motion experiment; `/etc/asteroid/safety_policy.conf` remains
  fail-closed and the active Safety Service has been restarted from it.
- The QNX Hardware Service resets its TCP adapter after transport loss and
  reconnects with backoff. In the QEMU check, cached capability discovery still
  succeeded before the state read surfaced the disconnect; state and command
  operations fail unavailable until the new adapter connects.

## Next engineering milestone

The next product milestone is validating live Gemini connectivity/audio
devices, then covering broker transport, service failure/communication loss,
and safe QNX boot integration for supported hardware. The virtual-reference
workflow is only an integration harness. Physical cameras, robot-mounted audio,
walking, balance, locomotion, and physical humanoid adapters are not
implemented. Automotive is outside the current humanoid product scope.

## Completion rule

These labels describe implementation coverage, not certification. A milestone
needs its documented interface, failure behavior, and target-scope evidence.
The product still lacks physical robot adapters, a perception service,
authenticated platform updates, production VLA
lifecycle controls, and the broader compatibility/security work in the PRD.
