# Asteroid Technical Stack and Engineering Contract

**Document:** `tech.md`  
**Product:** Asteroid  
**Status:** Initial engineering baseline  
**Version:** 0.1  
**Audience:** Codex, software engineers, platform architects  
**Relationship to PRD:** The PRD defines the product and its requirements. This document defines the initial implementation stack, technical boundaries, engineering conventions, and implementation sequence.

---

## 1. Purpose

This document is the technical source of truth for implementing Asteroid.

Asteroid is a foundational software platform for physical robotics. Its ambition is comparable, at the platform level, to Windows, macOS, Android, or iOS: a robot should have a coherent software environment in which system services run, hardware capabilities are exposed through standard interfaces, and installable applications extend what the robot can do.

The analogy is about the product and ecosystem model, not a claim that Asteroid is a new kernel.

- **Asteroid** is the robotics platform and operating environment.
- **QNX 8.0** is the initial underlying operating system.
- **Robots** are the physical devices on which Asteroid runs.
- **Robot skills** are installable applications for Asteroid.
- **Hardware adapters** provide driver-like integration with robot hardware.
- **Asteroid system services** provide shared platform capabilities.
- **The Skill SDK and CLI** are developer tools.
- **Asteroid Playground** is the skill discovery and download experience. It
  supplies versioned packages to the independent on-device Skill Manager.

The core principle is:

> Build once. Install on compatible robots. Extend what robots can do.

A skill is not guaranteed to work on every robot. Asteroid must determine compatibility from declared hardware capabilities, software interfaces, runtime requirements, and permissions.

## 2. Architectural rules

These rules are mandatory unless a future architecture decision explicitly changes them.

1. Asteroid is a platform layer above the underlying OS. Do not attempt to replace or reimplement the QNX kernel.
2. The initial production target is QNX 8.0 on x86_64 for development and validation. AArch64 is a planned target.
3. Core platform services are written in modern C++.
4. Python is used initially for host-side developer tools, simulation integration, test orchestration, and AI/model experimentation. Do not make the core runtime depend on Python.
5. Core services must be independently executable processes, not one large monolithic executable.
6. On QNX, use native QNX message passing for local service-to-service communication where appropriate.
7. Keep real-time and safety-critical control paths deterministic. Do not put an LLM, VLA, cloud call, or other nondeterministic AI operation in a hard real-time control loop.
8. Skills interact with platform capabilities through documented Asteroid interfaces. They must not directly depend on robot-specific vendor APIs when an Asteroid capability interface exists.
9. Hardware-specific behavior belongs in hardware adapters, not in portable skills.
10. The simulator is an external development/test system. It is not part of the Asteroid runtime and must not become a mandatory dependency for a deployed robot.
11. Do not introduce ROS 2, Kubernetes, or microservices infrastructure into
    the first runtime milestone. Playground is a separate host-side distribution
    client; the QNX runtime must remain usable offline.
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

**Between the QNX guest and Ubuntu-hosted simulator:** use TCP/IP initially. Keep this transport behind an Asteroid interface so the simulator transport can evolve without changing skill logic or the core capability model.

The first simulator protocol may use a simple versioned message format. Keep messages structured and validate all incoming data. Do not make simulator-specific messages the public skill API.

### 3.6 Simulation

| Component | Initial choice | Runs where |
|---|---|---|
| Physics simulator | MuJoCo | Ubuntu host |
| Asteroid target | QNX 8.0 | QEMU guest |
| Simulator bridge | Python initially | Ubuntu host |
| Target-side adapter | C++ | QNX guest |
| Transport | TCP/IP | Host ↔ QNX guest |

The primary reference embodiment is a simulated Unitree H1 humanoid with 19
actuated joints, a simple hand gripper, and an obstacle-course scene. A
six-axis arm profile is also supplied to exercise profile and capability
compatibility across embodiments; it is a configuration example, not a second
runtime-validated robot. The simulator profile and HAL wire contract can
describe other articulated embodiments with 1–20 controlled joints. Gripper
state and command support is optional and capability-declared.

The intended flow is:

```text
Asteroid Skill
      |
Asteroid Skill Runtime
      |
Asteroid Platform API
      |
Motion / Safety / Hardware Services
      |
Simulator Hardware Adapter (QNX, C++)
      |
TCP/IP bridge
      |
MuJoCo bridge (Ubuntu, Python)
      |
MuJoCo physics simulation
```

The simulator bridge translates between the defined Asteroid simulator protocol and MuJoCo. It must not become the owner of Asteroid's hardware abstraction or skill lifecycle.

The portable MuJoCo TCP hardware adapter and its diagnostic probe are built
for both the QNX guest and the Ubuntu host. The host probe helps developers
inspect simulator protocol and capability/state compatibility before bringing
up the QNX hardware and Safety services. It is diagnostic only and does not
replace the QNX runtime path.

Do not make the first milestone depend on a physical robot. The same platform interfaces should later support a physical hardware adapter.

### 3.7 Data formats and configuration

Initial choices:

- JSON for structured service messages and initial skill manifests.
- UTF-8 for text.
- Explicit schema/interface versions for externally consumed data.
- YAML may be considered for human-authored configuration later, but do not introduce multiple formats without a clear need.
- Avoid using ad hoc unversioned strings as service protocols.

A skill package must contain a manifest that declares, at minimum:

- Unique skill identifier.
- Human-readable name and description.
- Semantic version.
- Manifest schema version.
- Minimum compatible Asteroid runtime version.
- Entrypoint and execution type.
- Required capabilities.
- Optional embodiment-specific required joint names when a skill depends on
  particular joints beyond its capability contract.
- Required permissions.
- Dependencies.
- Resource requirements where relevant.
- Safety declarations and validation requirements.
- Publisher identity and package integrity metadata.

The manifest is the basis for compatibility checks and installation policy. The package format and signing policy must be formalized before distributing third-party skills.

### 3.8 Testing and quality

| Layer | Initial approach |
|---|---|
| C++ unit tests | CTest-integrated test executables; select a framework only after verifying QNX/host compatibility |
| Host tests | Run on Ubuntu |
| QNX integration tests | Run against QNX in QEMU |
| IPC tests | Separate QNX processes exercising request/reply and failure paths |
| Simulator integration | QNX guest connected to MuJoCo host |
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
- Logs must help diagnose service startup, IPC failures, skill lifecycle, hardware errors, and safety rejections.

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
| Motion Service | C++ | Converts validated high-level motion requests into lower-level motion operations |
| Skill Manager | C++ | Installs, validates, starts, stops, and removes skill packages |
| Skill Runtime | C++ initially | Hosts or supervises skill processes and mediates access to platform APIs |
| Communication Service | C++ | Provides defined external communication interfaces where required |
| Simulator Bridge | Python | Connects the Ubuntu MuJoCo simulation to the QNX target protocol |
| VLA provider client | Python initially, host/companion side | Selects a compatible VLA endpoint and validates structured task goals |

These are logical service boundaries. They do not all need to be implemented in the first milestone. Start with the smallest useful set and preserve the boundaries as the platform grows.

### 4.6 Replaceable VLA providers

`asteroid-vla` is a host/companion-computer integration client, not a QNX
real-time service. Developers configure one or more provider endpoints and
select the active provider using a versioned registry. A provider may front an
onboard model, a separate accelerator, a local network server, or a remote
inference service. Provider-specific SDKs and model weights stay outside Asteroid
core; changing the selected endpoint must not require changing a skill or the
QNX service topology.

The version 1 JSON request carries an instruction, robot profile ID, declared
capabilities, and observation references/state. The response identifies a skill
and supplies a structured high-level goal, confidence, explanation, and any
required capabilities. Asteroid rejects malformed output, unsupported API
versions, capabilities absent from the robot profile, and actuator-level fields
such as joint targets. A returned goal is only a proposal: a compatible skill
must map it to Asteroid APIs, and all motion remains subject to Safety Service
validation. Provider failure or timeout results in no motion request.

Provider selection stores an endpoint and optional environment-variable name
for credentials; secrets are not stored in the registry. Remote endpoints must
use HTTPS. Plain HTTP is allowed only on loopback for local development. The
initial provider client runs the configured model service out of process, but
does not sandbox that external provider or implement a hosted model registry.
Production deployments still need signed provider metadata, secrets management,
policy-controlled provider changes, audit records, and per-robot configuration.

The first external provider trial is Gemini Robotics ER 2 Preview as a
high-level embodied-reasoning and skill-goal proposer. This is deliberately not
described as a VLA: Google distinguishes ER 2's text planning output from the
Gemini Robotics 2.5 VLA's motor-control output. As of 2026-11-20, ER 2 is
listed in public preview through Google AI Studio and Gemini API, while Gemini
Robotics 2.5 has been announced and is rolling out to robotics partners. Asteroid
has no 2.5 access or adapter. Start with ER 2 because it matches the implemented
high-level skill-goal API; do not claim direct VLA control. The provider
interface remains replaceable so a compatible action-policy integration can be
evaluated separately. See ADR 0006.

### Vision-to-hardware execution path

Asteroid is the embodiment-independent layer between robot intelligence and
robot hardware. A VLM/VLA may run on the robot computer, an onboard companion,
or a remote service. A perception/observation source supplies timestamped
camera and robot-state data. The provider returns only a structured proposal:
an installed compatible skill plus one of that skill's declared goal actions
and bounded task parameters. A task broker verifies the selected skill,
profile capabilities, action declaration, and freshness/policy requirements
before dispatch. The skill invokes Asteroid capability APIs; Safety validates
each operation; Motion and the active hardware adapter map it to the selected
embodiment. The adapter may target MuJoCo during development or physical buses
and vendor APIs on a supported robot. VLM output never writes device registers
or actuator values directly.

```text
Robot cameras and state
        ↓
Observation service → replaceable VLM/VLA provider
        ↓ structured skill goal
Task broker → installed compatible skill
        ↓ capability request
Safety → Motion → profile-selected hardware adapter
                         ↙                  ↘
                  MuJoCo simulator       physical robot
```

This is the target architecture, not a claim that every block is implemented.
The current code includes a Gemini ER 2 proposal client, a host MuJoCo
Observation Service, bounded broker dispatch to an already-running QNX skill,
a local H1 wave goal API, Safety-validated motion, and a MuJoCo adapter. The
observation and dispatch paths have host implementation evidence, but the
latest observation rendering and H1 v2 dispatch have not been revalidated
together in QNX. Live Gemini inference has not run because no API key is
configured. The configured ER 2 provider proposes skills; it does not generate
motor action chunks. Physical camera capture, production action-policy
adapters, and physical robot adapters remain future engineering work.

### Robot profiles and hardware ports

Asteroid has one shared QNX runtime and service architecture. A robot profile
selects the embodiment's model/configuration and declares its supported
capabilities; the hardware adapter implements those capabilities for a specific
simulator or vendor device. Developers port Asteroid to hardware by supplying
and validating that profile and adapter, then confirming compatible skills and
per-robot Safety limits. A profile alone does not provide device support.

For MuJoCo development, `asteroid-profile validate` checks that the profile
and Safety policy agree on controlled joint ordering, gripper support, model
path, capability declarations, simulation position-controller gains, and
fail-safe settings before the bridge runs. Simulation gains tune only the
MuJoCo torque controller; they do not configure a physical robot adapter.
The current profile's optional `simulation_control` object accepts positive
`position_kp_nm_per_rad` and `position_kd_nm_s_per_rad` values. The simulator
starts each commanded trajectory from measured joint state, not a previous
software target, so commands remain continuous after physical-model drift.
The MuJoCo loader remains responsible for confirming that the declared joints
and actuators exist in the selected model. Physical adapters need equivalent
adapter-specific checks and runtime evidence; the profile validator is not a
hardware certification tool.

The active profile is the Unitree H1 in MuJoCo/QEMU. The next first-class
embodiment after this humanoid vertical slice is not yet a physical deployment.
Automotive is a later profile/adapter family, not a separate Asteroid core or a
current driverless-car product. It requires vehicle-specific interfaces for
steering, braking, propulsion, localization, sensors, and its own safety
validation. VLA provider replacement is independent of this hardware porting
work and does not make a vehicle autonomous.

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

Skills must request capabilities, not address motors, serial ports, or vendor APIs directly.

Initial capability examples:

- `manipulator`
- `gripper`
- `joint_state_feedback`
- `motion.request`
- `vision.read`
- `emergency_stop`

A hardware adapter advertises the capabilities actually supported by its robot.

Capability interfaces must specify units, coordinate frames, timing expectations, error behavior, and supported operations. For example, joint positions must declare their units and the joint ordering must be discoverable rather than assumed.

A robot is compatible with a skill only when its advertised capabilities and versions satisfy the skill's declared requirements.

### 4.5 Safety and control boundary

Safety is a platform responsibility, not an optional feature implemented independently by each skill.

- Skills submit intent or bounded action requests through Asteroid APIs.
- The Safety Service validates permissions, limits, state, and applicable constraints.
- The Motion Service executes approved operations through the hardware abstraction.
- Hardware-specific adapters implement device-level operations.
- Emergency-stop behavior must not depend on an AI model or cloud connection.

AI may propose goals, plans, or structured task requests. Deterministic platform services must validate and constrain them before execution. AI must not directly own hard real-time actuator loops.

---

## 5. Skill application model

A skill is an installable application that extends a robot's capabilities through Asteroid.

### 5.1 Skill package requirements

A skill package must be independently identifiable, versioned, inspectable, installable, removable, and compatibility-checked.

A skill must declare:

1. What it does.
2. Which Asteroid APIs it uses.
3. Which robot capabilities it requires.
4. Which permissions it needs.
5. Which runtime version it supports.
6. Its dependencies and resource requirements.
7. Its safety requirements.
8. How it is configured and started.

### 5.2 Compatibility model

Compatibility is capability-based, not based only on robot model names.

For example, a Pick and Place skill may require:

- A manipulator with a supported motion interface.
- A compatible gripper.
- Joint-state feedback.
- Access to a supported vision capability.
- A valid safety configuration.

A mobile robot without a manipulator must not be offered that skill as installable. A robot with a different arm may support it if its adapter exposes the required compatible interfaces.

### 5.3 Skill isolation and permissions

Skills must not receive unrestricted access to the whole platform.

The Skill Manager and Runtime should eventually enforce:

- Declared permissions.
- Access through platform APIs.
- Process isolation.
- Resource limits where supported.
- Package integrity checks.
- Version and dependency validation.
- Controlled lifecycle operations.

Do not claim a security boundary exists until it is implemented and tested on QNX.

### 5.4 Initial execution model

For the first milestones, implement skills as separately managed processes using a documented Asteroid skill interface. Begin with a native C++ skill so that the first end-to-end path does not depend on an unverified language runtime on QNX.

A Python skill runtime may be evaluated later as a separate execution provider. It must not be assumed to be available on every robot or every QNX target.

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
│   ├── skill_manager/
│   ├── skill_runtime/
│   └── communication/
├── adapters/
│   ├── simulation/
│   └── hardware/
├── skills/
│   └── examples/
├── simulation/
│   ├── mujoco/
│   └── bridge/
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
deployment keeps executable/package directories searchable and the identity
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
- No skill needs to know the simulator's internal API.

### Milestone 4 — Safety and motion request path

Deliver:

- Motion request schema.
- Safety validation service.
- Configurable limits and validation rules.
- Motion service interface.
- Rejection of invalid, stale, out-of-range, or unauthorized requests.
- Test coverage for rejected as well as accepted requests.

Do not claim certified functional safety. This milestone establishes initial software safety controls, not certification.

### Milestone 5 — MuJoCo integration

Deliver:

- MuJoCo Menagerie Unitree H1 model and its BSD-3-Clause license/attribution.
- Asteroid scene with visible obstacles and a simple hand gripper.
- Versioned profile-sized joint feedback and motion commands, with per-robot
  safety limits; the supplied H1 profile is the initial reference.
- Python host bridge.
- Versioned TCP/IP protocol.
- QNX-side C++ simulator adapter.
- State feedback and command flow.
- Reproducible simulation launch instructions.

Acceptance criteria:

- QNX-hosted Asteroid services can read simulated state.
- An approved command can produce a visible simulated movement.
- Invalid commands are rejected before reaching the simulator.
- The simulation can be stopped and restarted without corrupting the Asteroid runtime.

### Milestone 6 — Skill application lifecycle

Deliver:

- Skill manifest schema.
- Example native C++ skill.
- Package validation.
- Capability compatibility check.
- Install/start/stop/uninstall lifecycle.
- Permission declarations and enforcement for implemented APIs.
- Runtime and package version checks.

Acceptance criteria:

- A compatible skill can be installed and started.
- An incompatible skill is rejected with a clear reason.
- A skill cannot call an undeclared or unauthorized platform capability.
- Skill failure does not crash the platform Supervisor.

### Milestone 7 — First end-to-end robotic application

Deliver the first humanoid ability as an installable skill using declared
Asteroid capability interfaces and Safety-approved motion. Playground provides
package discovery/download; the on-device manager remains responsible for
compatibility checks and lifecycle.

The skill must use Asteroid platform interfaces. It must not call MuJoCo APIs directly.

Acceptance criteria:

- The skill discovers required capabilities.
- It requests perception and motion through Asteroid interfaces.
- Safety validation occurs before motion execution.
- The simulated robot completes the defined task.
- Failures and rejected requests are observable in logs.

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
15. Do not build future cloud or marketplace features before the local platform foundations require them.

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
- Public publisher portal and hosted catalog service.
- Cryptographic package signing and key-management infrastructure.
- Multi-robot orchestration.
- Distributed service discovery.
- GPU inference runtime selection.
- GPU inference runtime selection and managed model hosting.
- Python skill execution on QNX.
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
5. Skill package archive format and signing mechanism.
6. Permission enforcement and resource isolation model.
7. Whether and how ROS 2 interoperability should be provided.
8. Physical reference robot and supported hardware adapters.
9. AI inference deployment model: onboard, companion computer, or remote.
10. Production update, rollback, and fleet-management architecture.

For each decision, document the options, constraints, evidence, chosen approach, and consequences in an ADR.

---

## 12. Final instruction

Asteroid must be built as a coherent robotics platform, not as a collection of unrelated demos.

Prioritize stable interfaces, process isolation, hardware abstraction, safety boundaries, skill portability, reproducible builds, and testable behavior.

The first release is a small but real vertical slice of the larger platform:

**QNX → Asteroid services → hardware abstraction → safety-validated motion → installable skill → simulated robot.**

Every component should contribute to that platform architecture. Do not optimize for a quick visual demo at the expense of foundations that the product will need to grow.
