# Asteroid Technical Stack and Engineering Contract

**Document:** `TECH.md`
**Product:** Asteroid  
**Status:** Initial engineering baseline  
**Version:** 0.1  
**Audience:** Codex, software engineers, platform architects  
**Relationship to PRD:** The PRD defines the product and its requirements. This document defines the initial implementation stack, technical boundaries, engineering conventions, and implementation sequence.

---

## 1. Purpose

This document is the technical source of truth for implementing Asteroid.

Asteroid is the integrated humanoid platform distribution built on the licensed
QNX base operating system. The delivered platform combines QNX with Asteroid's
runtime, hardware abstraction, Safety, built-in actions, and configuration
tools; Asteroid does not replace or reimplement the QNX kernel. It configures
supported robot hardware, coordinates platform services, exposes a
profile-matched catalog of built-in actions, and connects replaceable model
providers without allowing model output to bypass Safety.

The analogy is about the product and ecosystem model, not a claim that Asteroid is a new kernel.

- **Asteroid** is the robotics platform and operating environment.
- **QNX 8.0** is the initial underlying operating system.
- **Robots** are the physical devices on which Asteroid runs.
- **Built-in actions** are versioned, allowlisted capabilities shipped and
  controlled by Asteroid.
- **Hardware adapters** provide driver-like integration with robot hardware.
- **Asteroid system services** provide shared platform capabilities.
- **The Asteroid CLI and setup experience** configure, validate, and deploy
  supported platform images.

The core principle is:

> Install Asteroid on supported humanoid hardware. Asteroid owns the
> model-to-hardware path and exposes only validated platform actions.

An action is available only when the robot profile, hardware adapter, service
health, and Safety configuration satisfy its declared requirements.

## 2. Architectural rules

These rules are mandatory unless a future architecture decision explicitly changes them.

1. Asteroid is a platform layer above the underlying OS. Do not attempt to replace or reimplement the QNX kernel.
2. The initial development and validation target is QNX 8.0 on x86_64. The
   supported physical target will be selected with the first humanoid hardware
   partner; AArch64 is planned but unvalidated.
3. Core platform services are written in modern C++.
4. Python is used initially for host-side developer tools, simulation integration, test orchestration, and AI/model experimentation. Do not make the core runtime depend on Python.
5. Core services must be independently executable processes, not one large monolithic executable.
6. On QNX, use native QNX message passing for local service-to-service communication where appropriate.
7. Keep real-time and safety-critical control paths deterministic. Do not put an LLM, VLA, cloud call, or other nondeterministic AI operation in a hard real-time control loop.
8. Models propose only documented high-level platform actions; they never
   issue raw actuator commands.
9. Hardware-specific behavior belongs in validated profiles, hardware
   adapters, and Asteroid-owned action services.
10. The simulator is a separate development/test fixture under
    `testing/mujoco/`. It is not part of the Asteroid runtime, default build, or
    physical-robot image.
11. Do not introduce ROS 2, Kubernetes, or distributed orchestration into
    the first runtime milestone. The QNX runtime must remain usable offline.
12. Treat VLA providers as replaceable external inference services. Model
    inference cannot run inside the deterministic motion or Safety path.
13. Do not silently substitute Linux APIs for QNX APIs in code intended to run on QNX.

## 3. Technology stack

### 3.1 Platform and operating system

| Area | Initial choice | Responsibility |
|---|---|---|
| Underlying OS | QNX SDP 8.0 | Process isolation, scheduling, memory protection, native IPC, device access |
| Initial target architecture | x86_64 | QEMU development and first integration target |
| Planned target architecture | AArch64 | Future robot onboard computers |
| Development host | Ubuntu 24.04 LTS, x86_64 | Cross-compilation, source editing, tests, simulation |
| Virtual target | QNX image in QEMU | Runs the real QNX target image and Asteroid binaries |
| Deployment | QNX target filesystem / IFS image | Delivery to robot computers |

QEMU is a development and validation environment. It is not the production robot hardware.

The current QNX installation is expected at `~/qnx800`, with the environment initialized using:

```bash
source ~/qnx800/qnxsdp-env.sh
```

The initial QNX QEMU image is managed using the installed QNX `mkqnximage` utility. Do not hardcode its location in application code or assume it is in the current working directory.

### 3.2 Core implementation language

**C++17 is the initial baseline for Asteroid core services.**

Use the QNX SDP 8.0 compiler toolchain. The currently validated x86_64 C++ compiler invocation is:

```bash
q++ -Vgcc_ntox86_64_gpp
```

The first target binary was successfully cross-compiled with:

```bash
q++ -Vgcc_ntox86_64_gpp -o asteroid-hello main.cpp
```

Requirements:

- Use standard C++17 unless a specific QNX toolchain limitation requires otherwise.
- Prefer RAII, value semantics, explicit ownership, and strong types.
- Avoid unnecessary third-party dependencies in core services.
- Do not use compiler or standard-library features without confirming support in the QNX SDP 8.0 toolchain.
- Keep platform-specific code behind small interfaces.
- Treat warnings as errors in CI once the initial build is stable.
- Use C++ exceptions only where the service design explicitly supports them; do not allow exceptions to cross process or C ABI boundaries.

C++20 may be evaluated later, but must not be assumed as the baseline.

### 3.3 Python

**Python 3.12 on the Ubuntu development host** is the initial baseline for:

- Simulation orchestration and integration.
- Developer CLI prototypes and build/test automation.
- Model development and AI experimentation.
- Test fixtures and integration test orchestration.
- Future SDK utilities.

Python is not the implementation language for the QNX core runtime in the initial milestone. Do not assume a Python interpreter or Python package ecosystem exists on the QNX target.

### 3.4 Build system and source management

| Tool | Use |
|---|---|
| CMake | Cross-platform project configuration and build generation |
| Ninja | Fast host-side build backend where available |
| QNX `qcc` / `q++` | QNX-target C and C++ compilation |
| Git | Version control |
| CTest | Test discovery and execution through CMake |
| clang-format | C++ formatting |
| clang-tidy | Static analysis where supported by the selected toolchain and compile database |

CMake must support separate host and QNX-target builds. Do not assume a host-built executable can run on QNX or that a QNX-built executable can run on Ubuntu.

The repository must include a QNX CMake toolchain file. It should configure the QNX compiler, target system, target architecture, sysroot, and relevant QNX environment variables. Do not scatter hardcoded compiler paths across individual `CMakeLists.txt` files.

Use a documented build preset or script so a developer can build the same target without reconstructing compiler flags manually.

### 3.5 Inter-process communication

**Inside QNX:** use native QNX message passing for local service communication.

Primary primitives:

- `ChannelCreate()`
- `ConnectAttach()`
- `MsgSend()`
- `MsgReceive()`
- `MsgReply()`
- QNX pulses where asynchronous event notification is appropriate.

Use QNX IPC deliberately. Define request/reply message structures with:

- Protocol or interface version.
- Message type / operation.
- Payload length.
- Explicitly sized fields.
- Defined error/status codes.

Do not pass raw pointers between processes. Do not assume that a pointer or process-local address is meaningful in another process.

Shared memory may be used later for large sensor frames or high-throughput data, but it must have an explicit ownership, synchronization, and lifetime contract. Do not introduce shared memory before a measured need exists.

**Between the QNX guest and the Ubuntu-hosted MuJoCo test fixture:** use TCP/IP.
Keep this test transport behind the Asteroid hardware-adapter interface so
simulation can evolve without changing action contracts or the core capability
model. It is not a production hardware transport.

The first simulator protocol may use a simple versioned message format. Keep
messages structured and validate all incoming data. Do not make
simulator-specific messages the public action API.

### 3.6 Simulation

| Component | Initial choice | Runs where |
|---|---|---|
| Physics simulator | MuJoCo test fixture | Ubuntu host, `testing/mujoco/` |
| QNX-only integration reference | Virtual state adapter; no physics | QNX guest, default platform build |
| Asteroid target | QNX 8.0 | QEMU guest |
| Simulator bridge and observation service | Python | Ubuntu host, test-only |
| Target-side simulator adapter | C++ | QNX guest, optional test-image build |
| Transport | TCP/IP | Host ↔ QNX guest |

The virtual reference adapter allows the default QNX/QEMU developer flow to
exercise service startup, profile matching, Safety-approved action routing,
and state feedback without MuJoCo. It updates virtual joint/gripper state
immediately and is not a physics model, sensor simulation, or physical
hardware adapter. The `asteroid start` host command builds the image when
needed, boots QEMU, starts platform services, and opens the action CLI.

The primary reference embodiment is a simulated Unitree H1 humanoid with 19
actuated joints, a simple hand gripper, and an obstacle-course scene. A
six-axis arm profile is also supplied to exercise profile and capability
compatibility across embodiments; it is a configuration example, not a second
runtime-validated robot. The simulator profile and HAL wire contract can
describe other articulated embodiments with 1–20 controlled joints. Gripper
state and command support is optional and capability-declared.

The optional QEMU test flow is:

```text
Asteroid Action Service
      |
Asteroid Platform API
      |
Motion / Safety / Hardware Services
      |
MuJoCo Test Adapter (QNX, C++)
      |
TCP/IP bridge
      |
MuJoCo Test Bridge (Ubuntu, Python)
      |
MuJoCo physics simulation
```

The fixture translates between the versioned test protocol and MuJoCo. It must
not become the owner of Asteroid's hardware abstraction or action lifecycle.
The source, model assets, host bridge, and observation service live under
`testing/mujoco/`; they are not installed into Asteroid's QNX image. The
`asteroid test mujoco <robot-id>` command starts and manages the host test
processes. `asteroid robot control` connects to the already-running test bridge
and does not start or stop it.

The MuJoCo TCP adapter and diagnostic probe are test-only targets guarded by
`ASTEROID_ENABLE_MUJOCO_TEST_ADAPTER`, which is off by default. The QEMU image
builder enables it to include the simulator adapter and H1 test configuration.
The production-oriented QNX build does not include them. The host probe helps
developers inspect test protocol and capability/state compatibility; it is
diagnostic only and does not replace the QNX runtime path.

Do not make the first milestone depend on a physical robot. The same platform interfaces should later support a physical hardware adapter.

### 3.7 Data formats and configuration

Initial choices:

- JSON for structured service messages and action argument schemas.
- UTF-8 for text.
- Explicit schema/interface versions for externally consumed data.
- YAML may be considered for human-authored configuration later, but do not introduce multiple formats without a clear need.
- Avoid using ad hoc unversioned strings as service protocols.

Each built-in action descriptor must specify its stable ID and version,
supported robot profiles, required capabilities and services, closed argument
schema and bounds, timeout/cancellation behavior, result shape, and Safety
requirements. Descriptors are part of the signed Asteroid release; no package
or model output may register new actions at runtime.

### 3.8 Testing and quality

| Layer | Initial approach |
|---|---|
| C++ unit tests | CTest-integrated test executables; select a framework only after verifying QNX/host compatibility |
| Host tests | Run on Ubuntu |
| QNX integration tests | Run against QNX in QEMU |
| IPC tests | Separate QNX processes exercising request/reply and failure paths |
| Simulator integration | Optional QNX/QEMU test image connected to separate MuJoCo fixture |
| Safety tests | Verify rejection of invalid, out-of-range, stale, or unauthorized commands |
| Static checks | Compiler warnings, clang-format, clang-tidy where practical |
| Regression tests | Preserve tests for every fixed defect |

Do not claim a feature works on QNX based only on a successful Ubuntu host build. QNX-target integration must be tested on QNX.

### 3.9 Logging and diagnostics

Use a logging abstraction so services do not depend directly on a single logging implementation.

- On QNX, integrate with QNX-native system logging facilities (including `slog2` where appropriate).
- On Ubuntu host tools, write structured logs to standard output/error or files.
- Include timestamp, service name, process ID, severity, event/message identifier, and useful context.
- Never log secrets, credentials, or unrestricted sensitive sensor data.
- Logs must help diagnose service startup, IPC failures, action lifecycle,
  hardware errors, model-provider failures, and Safety rejections.

Do not add a heavy logging dependency to the QNX runtime without validating its portability and footprint.

---

## 4. Asteroid platform architecture

Asteroid should be implemented as a collection of cooperating platform services with explicit interfaces.

### 4.1 Initial service boundaries

| Component | Language | Initial responsibility |
|---|---|---|
| Asteroid Supervisor | C++ | Starts, monitors, and coordinates platform services |
| Service Registry / discovery | C++ | Tracks available services and their interfaces |
| Hardware Service | C++ | Exposes robot hardware through standardized capabilities |
| Hardware Adapter | C++ | Maps a specific robot or simulator to Asteroid capability interfaces |
| Safety Service | C++ | Validates and authorizes motion/action requests; enforces safety policy |
| Motion / Safety path | C++ | Validates and executes bounded platform motion requests |
| Built-in Action Services | C++ | Expose profile-aware, versioned humanoid actions shipped with Asteroid |
| Communication Service | C++ | Provides defined external communication interfaces where required |
| MuJoCo Test Fixture | Python/C++ | Separate host test processes and optional QNX test adapter; excluded from the default platform build |
| Model provider client | Python initially, host/companion side | Selects a model endpoint and validates structured action proposals |

These are logical service boundaries. They do not all need to be implemented in the first milestone. Start with the smallest useful set and preserve the boundaries as the platform grows.

### 4.6 Replaceable VLA providers

`asteroid-vla` is a host/companion-computer integration client, not a QNX
real-time service. Operators configure an approved provider endpoint and select
it using a versioned registry. A provider may front an
onboard model, a separate accelerator, a local network server, or a remote
inference service. Provider-specific SDKs and model weights stay outside Asteroid
core; changing the selected endpoint must not change the QNX control or Safety
topology.

The version 1 JSON request carries an instruction, robot profile ID, declared
capabilities, and observation references/state. The response identifies a
catalogued `action_id` and supplies closed-schema arguments, confidence, and
optional explanation. Asteroid rejects malformed output, unsupported API
versions, actions absent from the active profile catalog, and actuator-level
fields such as joint targets. A returned action is only a proposal: the broker
validates it, the built-in action service independently checks it, and every
motion request remains subject to Safety Service validation. Provider failure
or timeout results in no motion request.

Provider selection stores an endpoint and optional environment-variable name
for credentials; secrets are not stored in the registry. Remote endpoints must
use HTTPS. Plain HTTP is allowed only on loopback for local development. The
initial provider client runs the configured model service out of process, but
does not sandbox that external provider or implement a hosted model registry.
Production deployments still need signed provider metadata, secrets management,
policy-controlled provider changes, audit records, and per-robot configuration.

The selected cloud provider is Gemini Robotics ER 2 Streaming Preview. It is an
embodied-reasoning model, not a direct motor-control VLA. It may propose only
the built-in actions Asteroid exposes for the selected profile; it does not add
walking, balance, perception, or hardware support. Model and API availability
must be verified against current provider documentation. See ADR 0006 and
ADR 0008.

### Vision-to-hardware execution path

Asteroid is the humanoid platform boundary between model providers and robot
hardware. A model may run on the robot computer, an onboard companion, or a
remote service. An observation source supplies timestamped camera and robot
state data. The provider returns only a structured proposal selecting a
catalogued Asteroid action and bounded arguments. The broker verifies action
availability, profile capabilities, schema, and observation freshness before
dispatch. A built-in action service invokes platform APIs; Safety validates
each motion request; the active hardware adapter maps approved operations to
the simulated or supported physical embodiment. Model output never writes
device registers or actuator values directly.

```text
Robot cameras and state
        ↓
Observation service → replaceable VLM/VLA provider
        ↓ structured action proposal
Task broker → built-in action service
        ↓ capability request
Safety → Motion → profile-selected hardware adapter
                         ↙                  ↘
              separate test fixture      physical robot
```

This is the target architecture, not a claim that every block is implemented.
The current implementation includes a Gemini ER 2 proposal client, a separate
host MuJoCo test fixture and Observation Service, host-side action brokerage,
H1/reference action services, Safety-validated action routing, a no-physics
QNX virtual reference adapter, and an optional MuJoCo adapter. The host CLI can
capture bounded 16 kHz microphone audio for Gemini Live and speak a short
confirmation with locally installed TTS; this is not robot-mounted audio.
The fixture boundary is defined in
[Decision 0010](docs/decisions/0010-separate-mujoco-test-fixture.md). Host
contract tests and QNX cross-builds are distinct evidence. QEMU has verified
the `asteroid start` virtual-reference workflow, profile action catalog, and
bounded wave/gripper actions through Safety. `asteroid test mujoco` separately
manages the physics fixture; `asteroid robot control` connects to that running
fixture. Live Gemini inference, production hardware adapters, physical camera
capture, robot-mounted audio, walking, and balance remain unverified or
unimplemented.

### Robot profiles and hardware ports

Asteroid has one QNX runtime and service architecture for its supported
humanoid configurations. A robot profile selects the model/configuration and
declares capabilities; the hardware adapter implements those capabilities for
a simulator or vendor device. A hardware integration is supported only after
the profile, adapter, action mapping, and per-robot Safety limits are validated.
A profile alone does not provide device support.

`asteroid-profile validate` checks that the profile and Safety policy agree on
controlled joint ordering, gripper support, capability declarations, and
fail-safe settings. It is hardware-adapter independent and does not validate
simulator model files or certify a hardware integration. The MuJoCo fixture
validates its own model, named joints, actuators, and simulation-specific
controller settings when loading the test profile. Physical adapters need
equivalent adapter-specific checks and runtime evidence.

The current test profile is the Unitree H1 in MuJoCo/QEMU. Other humanoid
hardware profiles and physical adapters require their own implementation and validation.
Mobile robots and automotive systems are outside the current product scope.

### 4.2 Service design requirements

Every service must have:

- A clear single responsibility.
- A documented interface and protocol version.
- Defined startup and shutdown behavior.
- Defined failure behavior and timeouts.
- Explicit configuration.
- Health/status reporting.
- Structured logs.
- Unit and integration tests appropriate to its responsibilities.

Do not create empty services solely to make the architecture diagram look complete. Build real, testable functionality in sequence.

### 4.3 Supervisor and lifecycle

The Supervisor is responsible for platform service lifecycle, not robot task intelligence.

The accepted initial design is one local QNX lifecycle coordinator with
separate service child processes and a bounded, versioned service
configuration. It starts services in dependency order, detects startup and
health failures, reports aggregate status, and shuts services down in reverse
order. Its initial restart policy is `never`.

This process alone is not sufficient fault containment for a physical robot.
An optional out-of-process guardian now watches its heartbeat and, on timeout
or process exit, attempts bounded cleanup of the Supervisor's process group.
This prototype has passed crash/hang cleanup checks in the isolated QNX 8.0
x86_64 QEMU guest; it does not contain processes that escape the group, survive
guardian failure, or ensure a physical actuator safe state. Do not enable
boot-time autostart or use this topology with physical actuators until
Supervisor-crash reconciliation and an independent actuator inhibit/watchdog
are implemented and validated on hardware. The guardian must own recovery
without competing with the Asteroid Supervisor for child ownership. See ADR
0007 and `docs/interfaces/supervisor-platform-config-v1.md`.

Do not build a sophisticated distributed orchestrator for the first milestone. A local QNX process supervisor is sufficient.

### 4.4 Hardware abstraction

Built-in actions must request capabilities, not address motors, serial ports,
or vendor APIs directly.

Initial capability examples:

- `manipulator`
- `gripper`
- `joint_state_feedback`
- `motion.request`
- `vision.read`
- `emergency_stop`

A hardware adapter advertises the capabilities actually supported by its robot.

Capability interfaces must specify units, coordinate frames, timing expectations, error behavior, and supported operations. For example, joint positions must declare their units and the joint ordering must be discoverable rather than assumed.

An action is available only when the active profile and adapter satisfy the
action's declared capability and version requirements.

### 4.5 Safety and control boundary

Safety is a platform responsibility, not an optional feature implemented
independently by an action or model provider.

- The model proposes a bounded action through the broker.
- The built-in action service submits motion intent through Asteroid APIs.
- The Safety Service validates permissions, limits, state, and applicable constraints.
- The Motion Service executes approved operations through the hardware abstraction.
- Hardware-specific adapters implement device-level operations.
- Emergency-stop behavior must not depend on an AI model or cloud connection.

AI may propose goals, plans, or structured task requests. Deterministic platform services must validate and constrain them before execution. AI must not directly own hard real-time actuator loops.

---

## 5. Built-in action model

Actions are capabilities implemented and shipped by Asteroid. They are not
installable applications, third-party packages, scripts, prompts, or arbitrary
executables.

### 5.1 Action descriptor

Each model-callable action must have a versioned descriptor containing:

1. A stable action ID and human-readable purpose.
2. Supported humanoid profile IDs and required adapter capabilities.
3. Required Asteroid services and IPC contract versions.
4. A closed JSON argument schema with exact bounds and no extra fields.
5. Maximum execution time, cancellation, and duplicate-goal behavior.
6. Observation freshness requirements and expected result/status fields.
7. Safety checks, fail-closed behavior, and explicit error outcomes.
8. Focused host, QNX, and simulator tests.

The action catalog is produced only from the platform build, active profile,
adapter, and healthy registered action services. Model responses may select
catalog entries but cannot add, replace, or configure them.

### 5.2 Execution boundary

The model provider produces an untrusted high-level proposal. The host/companion
broker validates its shape, action ID, arguments, and observation age. QNX
action services independently validate their inputs and submit motion only
through Safety. Safety independently evaluates policy, fresh state, limits,
authorization, and emergency-stop state. No model or action process directly
writes actuator registers or bypasses the hardware abstraction.

### 5.3 Compatibility and lifecycle

An action is advertised only when the selected profile, adapter, required
capabilities, and service registrations match. The Supervisor owns service
startup, health, and shutdown. An unavailable dependency, stale observation,
timeout, malformed proposal, Safety rejection, or service failure must be
visible and must not be represented as success.

The current H1 wave and gripper actions are simulation-only prototypes. They
are not balance, walking, grasp-planning, or general manipulation controllers.

---

## 6. Repository structure

Use a modular repository structure. The exact directories may evolve, but keep the boundaries clear.

```text
asteroid/
├── CMakeLists.txt
├── CMakePresets.json
├── README.md
├── PRD.md
├── tech.md
├── docs/
│   ├── architecture/
│   ├── decisions/
│   ├── interfaces/
│   └── safety/
├── cmake/
│   └── toolchains/
│       └── qnx-x86_64.cmake
├── core/
│   ├── common/
│   ├── supervisor/
│   ├── service_registry/
│   └── ipc/
├── services/
│   ├── hardware/
│   ├── safety/
│   ├── motion/
│   ├── actions/
│   └── communication/
├── adapters/
│   └── hardware/
├── actions/
│   └── builtins/
├── testing/
│   └── mujoco/
│       └── asteroidbot/
├── tools/
│   ├── asteroid-cli/
│   └── scripts/
├── tests/
│   ├── unit/
│   ├── integration/
│   └── system/
└── packaging/
```

Do not create every directory as an empty placeholder. Add a directory when its first real component is introduced.

---

## 7. Build and run workflow

The currently validated workflow is:

### 7.1 Initialize QNX environment on Ubuntu

```bash
source ~/qnx800/qnxsdp-env.sh
```

### 7.2 Build a QNX-target executable

The first verified example used:

```bash
cd ~/asteroid/runtime/hello
q++ -Vgcc_ntox86_64_gpp -o asteroid-hello main.cpp
```

For the real repository, use CMake and the QNX toolchain file rather than compiling each service through manually maintained commands.

### 7.3 Start QNX in QEMU

The installed tool was found at:

```text
~/qnx800/host/common/bin/mkqnximage
```

After sourcing the QNX environment, launch the image using:

```bash
mkqnximage --run
```

Keep the QNX terminal running.

### 7.4 Stage and transfer the QNX deployment

For a one-off binary, transfer it to the root account's staging directory. For
the Asteroid service set, use the repository staging script so credentialed
child executables are installed outside the root-only home tree. After building
the QNX preset, stage and archive the deployment on the Ubuntu host:

```bash
tools/scripts/stage-qnx-deployment.sh \
  build/qnx-x86_64-debug /tmp/asteroid-qnx-deployment
tar -C /tmp/asteroid-qnx-deployment \
  -czf /tmp/asteroid-qnx-deployment.tar.gz .
scp /tmp/asteroid-qnx-deployment.tar.gz \
  root@<qnx-host>:/data/home/root/
```

The target address and transfer mechanism depend on the QEMU or device network
setup. Do not hardcode them into Asteroid source code.

### 7.5 Install and execute in QNX

As root in the QNX guest:

```bash
tar -xzf /data/home/root/asteroid-qnx-deployment.tar.gz -C /
chown -R root:root /data/asteroid /etc/asteroid
chmod 755 /data/asteroid /data/asteroid/bin
chmod 644 /etc/asteroid/identities.conf /etc/asteroid/safety_policy.conf
cd /data/asteroid/bin
./asteroid_hello
```

The QNX x86_64 build and staged hello executable have been run in the QEMU
guest. Credentialed services must not be launched from `/data/home/root`:
configured non-root identities cannot traverse that directory. The staged
deployment keeps executable and configuration directories searchable and the identity
policy root-owned and non-writable by group or others.

---

## 8. Implementation sequence for Codex

Codex must implement Asteroid incrementally. Do not attempt to generate the entire platform in one pass.

### Milestone 0 — Repository and build foundation

Deliver:

- Clean CMake project.
- QNX x86_64 toolchain configuration.
- Host build configuration.
- Common types and error conventions.
- Basic logging abstraction.
- Build and run documentation.
- A minimal QNX executable built through the repository's build system.

Acceptance criteria:

- Host build succeeds.
- QNX x86_64 cross-build succeeds.
- QNX binary runs in the QEMU guest.
- Build instructions work from a clean terminal after sourcing the QNX environment.

### Milestone 1 — Native QNX service communication

Deliver:

- Two independent C++ QNX processes.
- A documented request/reply interface.
- A server using `ChannelCreate()` and `MsgReceive()`.
- A client using `ConnectAttach()` and `MsgSend()`.
- Server replies using `MsgReply()`.
- Defined error handling and timeouts.
- Integration test and logs.

Acceptance criteria:

- Both processes run independently inside QNX.
- The client can send a request and receive a valid response.
- Invalid message types and malformed payloads are rejected.
- A stopped or unavailable server does not cause uncontrolled client behavior.

### Milestone 2 — Minimal Asteroid platform services

Deliver:

- A minimal Supervisor.
- One service exposing a versioned platform interface.
- Service health/status.
- Controlled startup and shutdown.
- Structured logging.

Do not add complex discovery or restart policies until the minimal lifecycle is demonstrated.

### Milestone 3 — Hardware capability contract

Deliver:

- Versioned capability definitions.
- A simulated manipulator adapter interface.
- Joint-state representation with explicit units and ordering.
- Gripper state and command interfaces.
- Capability discovery.
- Host-side contract tests.

Acceptance criteria:

- A client can discover what the simulated robot supports.
- Unsupported capabilities are reported clearly.
- No built-in action needs to know the simulator's internal API.

### Milestone 4 — Safety and motion request path

Deliver:

- Motion request schema.
- Safety validation service.
- Configurable limits and validation rules.
- Motion service interface.
- Rejection of invalid, stale, out-of-range, or unauthorized requests.
- Test coverage for rejected as well as accepted requests.

Do not claim certified functional safety. This milestone establishes initial software safety controls, not certification.

### Milestone 5 — Separate MuJoCo test fixture

Deliver under `testing/mujoco/`, outside the Asteroid runtime and default
platform build:

- MuJoCo Menagerie Unitree H1 model and its BSD-3-Clause license/attribution.
- Asteroid scene with visible obstacles and a simple hand gripper.
- Versioned profile-sized joint feedback and motion commands, with per-robot
  safety limits; the supplied H1 profile is the initial reference.
- Python host bridge.
- Versioned TCP/IP protocol.
- Optional QNX-side C++ test adapter, excluded from default builds.
- State feedback and command flow.
- A separate `asteroid test mujoco` process that starts and stops the host
  fixture; `asteroid robot control` connects to it without managing it.

Acceptance criteria:

- QNX-hosted Asteroid services can read simulated state.
- An approved command can produce a visible simulated movement.
- Invalid commands are rejected before reaching the simulator.
- The simulation can be stopped and restarted without corrupting the Asteroid runtime.

### Milestone 6 — Built-in humanoid action lifecycle

Deliver:

- Versioned action descriptor and catalog.
- Native QNX action services for supported actions.
- Profile, capability, argument, and Safety validation.
- Supervisor-owned dependency ordering, health, and shutdown.
- Goal IDs, asynchronous execution, cancellation, and terminal status.

Acceptance criteria:

- Only actions supported by the selected profile and healthy services appear
  in the catalog.
- Unknown actions, malformed arguments, out-of-bounds values, unauthorized
  requests, and unsafe motion are rejected.
- A QNX/QEMU integration test observes the goal through completion or explicit
  failure, then verifies clean service shutdown.

### Milestone 7 — H1 QNX/QEMU vertical slice

Deliver a repeatable H1 MuJoCo test that boots a project-isolated QNX image,
starts the fixture through `asteroid test mujoco` in a separate process,
connects the Asteroid control CLI and host model/observation broker, and
exercises bounded actions.

Acceptance criteria:

- The H1 profile and fail-closed Safety policy are validated before startup.
- The broker proposes only catalogued actions and rejects stale observations.
- Safety rejection, service loss, timeouts, and Supervisor shutdown produce
  visible terminal results with no success-shaped fallback.
- Test logs and exact image/source revisions are retained.
- The test is described as simulator evidence, never physical safety
  certification.

---

## 9. Engineering conventions for Codex

When making changes, Codex must:

1. Read `PRD.md` and this `tech.md` before implementing features.
2. Inspect the existing repository before creating or replacing files.
3. Preserve working code and existing user changes.
4. Implement one milestone or a clearly scoped subtask at a time.
5. Explain the intended change before large architectural modifications.
6. Avoid inventing APIs, QNX functions, compiler flags, or SDK capabilities. Verify against installed headers and QNX documentation available in the environment.
7. Keep QNX-specific implementation separate from host-only code.
8. Build after each meaningful change.
9. Run relevant tests and report exactly which passed, failed, or were not run.
10. Never claim QNX runtime validation when only a host build was performed.
11. Update documentation when interfaces, build steps, or architectural decisions change.
12. Record significant architectural choices in `docs/decisions/` as short Architecture Decision Records (ADRs).
13. Avoid adding dependencies without explaining why they are needed and confirming they work with the target toolchain.
14. Do not replace a real implementation with a mock and then report the feature as complete.
15. Do not build cloud-management features before the local platform
    foundations require them.

### Definition of done

A task is not complete merely because code was generated.

A task is complete when:

- The implementation matches the documented interface.
- The relevant target compiles.
- Relevant tests pass.
- QNX-specific behavior has been tested on QNX when applicable.
- Error and failure paths are considered.
- Documentation is updated.
- Remaining limitations are stated honestly.

---

## 10. Explicitly deferred technologies and decisions

These may become relevant as Asteroid matures, but they are not assumed in the initial implementation:

- ROS 2 integration.
- Cloud control plane and fleet management.
- Public third-party action marketplace.
- Signed platform image and update pipeline until its trust/key lifecycle is
  defined.
- Multi-robot orchestration.
- Distributed service discovery.
- GPU inference runtime selection.
- GPU inference runtime selection and managed model hosting.
- Python control runtime on QNX.
- AArch64 production deployment.
- Physical robot vendor integrations.
- OTA updates and rollback.
- Formal safety certification.

Do not interpret this list as a rejection of these capabilities. It means their requirements and interfaces should be introduced deliberately, after the foundational platform has been validated.

---

## 11. Open decisions that require evidence

Codex must not silently make major product or architecture decisions in these areas:

1. Final service topology and which services require separate processes.
2. Exact QNX process supervision and restart policy.
3. Final IPC schema and interface-definition strategy.
4. Simulator wire protocol beyond the initial development protocol.
5. QNX service identity and least-privilege policy for host/companion action
   clients.
6. Permission enforcement and resource isolation for platform services.
7. Whether and how ROS 2 interoperability should be provided.
8. Physical humanoid reference robot and supported hardware adapters.
9. AI inference deployment model: onboard, companion computer, or remote.
10. Production update, rollback, and fleet-management architecture.

For each decision, document the options, constraints, evidence, chosen approach, and consequences in an ADR.

---

## 12. Final instruction

Asteroid must be built as a coherent robotics platform, not as a collection of unrelated demos.

Prioritize stable interfaces, process isolation, hardware abstraction, Safety
boundaries, profile-aware built-in actions, reproducible builds, and testable
behavior.

The first release is a small but real vertical slice of the larger platform:

**QNX → Asteroid services → humanoid hardware abstraction → Safety-validated built-in action → MuJoCo/QEMU evidence.**

Every component should contribute to that platform architecture. Do not optimize for a quick visual demo at the expense of foundations that the product will need to grow.
