ASTEROID

PRODUCT REQUIREMENTS DOCUMENT

A robotics operating environment and platform

> **Product direction:** Asteroid is a humanoid robotics operating platform,
> not an agent framework, skills system, or application marketplace.
> [Decision 0009](docs/decisions/0009-humanoid-platform-actions.md) is the
> controlling action-architecture decision. [Decision 0010](docs/decisions/0010-separate-mujoco-test-fixture.md)
> defines the separate simulator test boundary. The retired package/skill
> subsystem is removed and is not part of the product contract.

The humanoid product goal is for Asteroid to bridge supported robot hardware
and AI models: manufacturers provide or validate the hardware integration,
Asteroid discovers and configures that supported profile, and Gemini receives
only the high-level actions available on that robot. Robot owners should not
need to write the control software themselves. This is not universal
plug-and-play for arbitrary hardware; each physical robot still needs a
validated adapter, profile, and Safety configuration.

## 1. Executive Summary

Asteroid is a robotics operating environment and development platform designed
to configure, operate, validate, and maintain supported humanoid robots.

It provides a unified software layer between the underlying operating system, robotic hardware, applications, AI systems, and developers.

The Asteroid platform distribution is built on the licensed QNX base operating
system and combines it with Asteroid's runtime, hardware abstraction, Safety,
built-in actions, and setup/deployment tools. QNX supplies the underlying OS;
Asteroid does not replace or reimplement its kernel.

Rather than requiring robotics developers to build every robot application, hardware interface, communication mechanism, and operational service from scratch, Asteroid provides a standardized environment in which these capabilities can be developed, deployed, and managed.

At its core, Asteroid provides:

- A C++ runtime responsible for coordinating trusted platform services.

- A hardware abstraction layer for interacting with different robotic embodiments.

- A safety and control architecture for managing robot operations.

- A profile-aware catalog of built-in humanoid actions, executed by Asteroid services.

- Developer tools for building, testing, debugging, and deploying platform images.

- A replaceable model-provider boundary for proposing structured, high-level actions.

- A simulation environment for developing and validating platform actions before physical deployment.

The long-term objective is to establish Asteroid as a foundational software platform for robotics, similar in ambition to how general-purpose operating systems provide standardized environments for computers.

Asteroid does not aim to replace the underlying operating system or physics engines. It provides the robotics-specific infrastructure that sits above them.

## 2. Product Vision

Make Asteroid straightforward to install, configure, and operate on supported
humanoid robots through a
unified robotics platform that owns the hardware-to-model boundary.

Today, robotics development is fragmented. Different robots have different hardware interfaces, software architectures, control systems, development environments, and deployment procedures.

Developers frequently need to understand the internal implementation of a particular robot before they can build applications for it. Even when two robots have similar capabilities, software developed for one may require substantial modification before it can run on the other.

Asteroid aims to reduce this fragmentation by introducing a common software environment for robotic systems.

The initial product is humanoid-focused. A manufacturer provides a supported
hardware adapter and robot profile; Asteroid configures the platform services,
loads the profile's supported built-in actions, connects the selected model
provider, and keeps deterministic Safety in control of execution. A model API
key configures cloud inference only; it does not supply hardware integration,
perception, balance, walking, or safety behavior.

## 3. Problem Statement

### 3.1 Fragmented development environments

Robotics developers often work with different frameworks, middleware, operating systems, hardware interfaces, and deployment processes. There is no universally adopted application environment that standardizes how robotic capabilities are packaged and deployed across different robot platforms.

### 3.2 Hardware dependency

Applications are frequently coupled to specific motors, sensors, actuators, communication protocols, and robot configurations. This makes software reuse and portability difficult.

### 3.3 Difficult deployment

Moving robotic software from a development computer or simulator to a physical robot can involve substantial configuration, dependency management, compilation, and hardware-specific changes.

### 3.4 Hardware-specific integration burden

Robot manufacturers and integrators currently need to assemble and maintain
hardware adapters, configuration, deterministic safety, lifecycle management,
and model connectivity as separate systems. Asteroid aims to provide one
validated platform boundary for supported humanoid configurations rather than
an installer for arbitrary third-party robot applications.

### 3.5 AI and robotics integration

AI models are increasingly capable of interpreting environments, understanding instructions, planning tasks, and making decisions. However, integrating these models into reliable robotic systems remains difficult. AI-generated decisions must interact with deterministic control systems, hardware interfaces, and safety mechanisms.

Asteroid aims to provide an architecture in which intelligent planning and deterministic execution can coexist without compromising system safety.

## 4. Product Principles

### 4.1 System integrity

Asteroid must preserve the underlying operating system's process isolation, scheduling, and resource-management capabilities. Core components should operate as independently managed processes wherever appropriate.

### 4.2 Modularity

System services and hardware integrations must be modular. A failure in one
non-critical component should not unnecessarily compromise unrelated platform
services.

### 4.3 Hardware abstraction

Applications should interact with standardized robot capabilities rather than being tightly coupled to specific hardware implementations.

### 4.4 Portability

Built-in actions must be enabled only for robot profiles and adapters that
declare and validate their required capabilities. Portability must be based on
evidence, not assumed compatibility.

### 4.5 Safety by architecture

Safety must be enforced by trusted system components and deterministic control
mechanisms. Models and external providers are untrusted proposal sources and
must not independently enforce or bypass safety constraints.

### 4.6 Extensibility

Asteroid must be extensible through supported hardware adapters, profile-aware
platform services, model-provider integrations, and developer tooling. Arbitrary
installable robot actions are outside the current product scope.

### 4.7 Long-term maintainability

The architecture must support versioning, upgrades, testing, documentation, observability, and backward compatibility. Asteroid must not be designed solely around a single robot, simulator, demonstration, or hardware manufacturer.

## 5. Target Users

### 5.1 Humanoid platform developers and integrators

Developers integrating supported humanoid hardware, profiles, adapters, and
platform-level model connections.

- Standardized development interfaces.

- Hardware abstraction.

- Reusable application components.

- Testing and debugging tools.

- Reliable deployment mechanisms.

### 5.2 Humanoid hardware manufacturers

Companies developing humanoid robots and supported compute, actuator, and
sensor configurations.

- Integration interfaces.

- Hardware drivers and adapters.

- A standardized application environment.

- A stable platform integration boundary for supported humanoid hardware.

### 5.3 Model and perception integrators

Developers integrating perception and model providers with Asteroid's
constrained action proposal interface.

- Model integration.

- Runtime communication interfaces.

- Access to robot capabilities.

- Simulation and validation environments.

- Safe execution boundaries.

### 5.4 Humanoid robotics researchers and institutions

Universities and research organizations validating humanoid platform behavior
in simulation and controlled hardware test environments.

- Reproducible environments.

- Simulation support.

- Extensible interfaces.

- Hardware-independent development tools.

## 6. Product Scope

### 6.1 Asteroid Core Runtime

The core runtime is responsible for coordinating the Asteroid environment.

- Starting and managing Asteroid services.

- Service discovery and registration.

- Inter-process communication.

- Runtime configuration.

- Process health monitoring.

- Logging and diagnostics.

- Service lifecycle management.

- Runtime version management.

The runtime must be implemented primarily in C++. It must integrate with QNX native facilities instead of attempting to recreate functionality already provided by the underlying operating system.

### 6.2 Hardware Abstraction Layer (HAL)

The hardware abstraction layer provides standardized interfaces between Asteroid services and physical robotic hardware.

- Motors and actuators.

- Joint states and positions.

- Encoders.

- Cameras.

- LiDAR and depth sensors.

- IMUs.

- Force and torque sensors.

- Grippers.

- Other supported peripherals.

The HAL must distinguish between common capabilities and hardware-specific functionality. Hardware adapters will translate device-specific communication protocols into standardized Asteroid interfaces. New adapters must be addable without modifying the core runtime.

Hardware vendors and integrators port Asteroid through a declared robot profile
and hardware adapter. The profile describes the humanoid embodiment, exposed
capabilities, coordinate frames, units, limits, and enabled devices. The
adapter translates manufacturer buses and APIs into those capabilities. A
profile without a compatible adapter is not a working hardware port. Asteroid
exposes only built-in actions whose requirements match the validated profile
and adapter.

### 6.3 Control and Safety Services

This layer manages deterministic robot control and safety enforcement.

- Motion command validation.

- Joint position limits.

- Velocity and acceleration limits.

- Torque and force limits where supported.

- Emergency stop handling.

- Safety state management.

- Command authorization.

- Hardware fault reporting.

- Communication-loss handling.

Safety-critical functions must be isolated from untrusted applications and AI-generated commands. The system must define safe states and failure behavior for each supported robot configuration. AI-generated actions must pass through validation and deterministic execution layers before reaching actuators.

### 6.4 Built-in Humanoid Actions

Asteroid owns a versioned, allowlisted set of high-level actions implemented as
platform services. Actions are not user-installed packages, plugins, prompts,
or arbitrary executable code.

- Each action has a stable identifier, versioned argument schema, declared
  capability requirements, bounded parameters, timeout/cancellation behavior,
  and explicit outcomes.
- The catalog is derived from the selected robot profile, adapter, and
  registered action services.
- Model output may select only a catalogued action and provide schema-valid
  arguments. It may not contain joint targets, torques, raw actuator commands,
  or controller configuration.
- Every motion-producing action routes through the deterministic Safety
  Service and reports rejection or failure explicitly.
- Actions must fail closed on stale observations, unavailable dependencies,
  Safety rejection, communication loss, or provider failure.

The initial H1 MuJoCo actions are simulation prototypes. They do not establish
support for physical manipulation, balance, locomotion, or autonomous operation.

### 6.5 Communication Services

Asteroid must provide standardized communication mechanisms between internal
platform services, built-in actions, hardware adapters, external computers,
simulation environments, AI inference services, and developer tools.

- Real-time communication.

- Non-real-time application communication.

- Telemetry.

- Configuration.

- External API communication.

The communication architecture should use QNX-native IPC for appropriate local communication and network protocols for external communication. It must distinguish between workloads with different timing and reliability requirements.

### 6.6 AI Integration Layer

Asteroid must support integration with external and embedded AI systems.

- Vision-language models.

- Vision-language-action models.

- Object recognition.

- Scene understanding.

- Task planning.

- Natural-language instruction.

- Autonomous decision-making.

The AI layer should support multiple model providers and deployment configurations. Models may run on the robot, a separate onboard computer, a local network server, or a remote inference environment. AI systems should issue structured high-level commands through controlled interfaces and must not bypass deterministic control and safety.

Provider integrations must declare whether a model performs embodied reasoning
and task planning or generates embodiment-specific action policies. For this
product phase, providers may propose only an action from Asteroid's
profile-matched built-in catalog with structured arguments. A future action
policy must be bound to a compatible robot profile and pass through a
deterministic, independently validated control and Safety path; it must not
write actuators directly.

Operators must be able to configure, select, replace, and version the active
model provider without changing Asteroid core services. A provider integration
must declare its API version, model/provider identity, deployment endpoint, and
authentication configuration. Model output is an untrusted high-level action
proposal; it must not carry raw actuator or joint commands. Asteroid validates
the proposal against its action catalog and routes accepted actions through
Safety. Provider unavailability, timeout, malformed output, or incompatible
capability requirements must produce a visible failure and no motion command.

The provider may run on a robot companion computer, local network, or cloud
service. Asteroid connects observations and the robot profile to that provider,
then validates the proposed action and dispatches it to the built-in action
service through the platform broker. Embodiment-specific action mapping and
hardware behavior belong to the profile, adapter, and Asteroid action service,
not to model output or a user-installed executable.

### 6.7 Developer and Integration Platform

Asteroid must provide tools to configure supported humanoid hardware, validate
profiles and Safety policies, test built-in actions, deploy authorized platform
images, and diagnose failures.

- Asteroid CLI and guided setup.
- Robot profile and hardware adapter development tooling.
- Built-in action contract and test tooling.
- Simulation and QNX/QEMU integration.
- Logging, diagnostics, and fault-injection tools.
- Authorized platform image, update, and rollback tooling.
- Deployment and operator documentation.

Python should be supported for AI development, simulation, automation, and developer tooling. C++ should remain the primary language for core runtime services and performance-sensitive system components.

### 6.8 Platform Provisioning and Updates

Asteroid must provide a guided, auditable way to configure a supported robot,
validate its hardware profile and Safety policy, install the matching Asteroid
release, and recover or roll back an incomplete update. The platform must work
offline after provisioning. QNX licensing, board-support packages, firmware,
and vendor drivers are supplied through the supported hardware vendor or an
authorized distribution channel; Asteroid must not silently redistribute them.

The setup experience may collect provider credentials through an OS credential
store. Credentials must never be embedded in the robot image, model registry,
logs, or source repository.

## 7. System Architecture

Asteroid will use a layered architecture.

### Layer 1: Underlying Operating System

Initial target: QNX 8.0. QNX provides the kernel and process management, memory protection, scheduling, native IPC, networking, device management, filesystem support, and hardware-level operating system services. Asteroid must use these facilities rather than duplicate them unnecessarily.

### Layer 2: Asteroid Core

Contains the runtime supervisor, service registry, IPC interfaces, configuration management, logging and diagnostics, and system lifecycle management.

### Layer 3: System Services

Contains the hardware abstraction service, Safety Service, platform action
services, task broker, observation interfaces, communication service, and
telemetry.

### Layer 4: Model and Built-in Action Path

Contains the observation interface, replaceable model-provider client, task
broker, and Asteroid-owned, profile-aware humanoid action services. Model
inference proposes actions; it does not own control loops or add runtime
capabilities.

### Layer 5: External Dependencies

Contains developer tools, simulation environments, authorized hardware-vendor
components, and external AI inference services.

### Architectural principle

The core runtime must not become a monolithic application containing every robotics capability. Services should be independently developed, tested, deployed, monitored, and restarted where appropriate. Communication contracts must be explicitly versioned.

## 8. Technical Requirements

### 8.1 Operating System

Initial supported environment: QNX 8.0; x86-64 development target; QNX aarch64 support as a subsequent target. The architecture must account for eventual deployment on supported physical robot computers.

### 8.2 Programming Languages

Language choices must be evaluated against runtime determinism, performance, reliability, deployment complexity, and ecosystem requirements.

### 8.3 Inter-process Communication

The initial IPC implementation should use QNX native message passing:

- MsgSend

- MsgReceive

- MsgReply

- Pulses

- Shared memory

- POSIX message queues where appropriate

- TCP/IP for network communication

The IPC architecture must define message formats, request and response contracts, timeouts, error handling, service availability, version compatibility, and access permissions.

### 8.4 Process Isolation

Core services and external model-provider clients should run with the minimum
privileges necessary. The architecture must support independent processes,
controlled communication, resource limits where available, process
supervision, fault detection, and controlled restart policies.

### 8.5 Performance and Real-Time Behavior

Asteroid must distinguish between hard real-time, soft real-time, and
best-effort workloads. Safety monitoring and supported low-level control loops
require appropriately engineered real-time behavior. Perception and planning
may operate with soft real-time constraints. Logging, platform updates, and
cloud communication are generally best-effort workloads.

The platform must not promise hard real-time guarantees for workloads that
cannot meet them. Performance requirements must eventually be quantified for
each supported hardware profile.

## 9. Built-in Action Contract

Every model-callable action is part of the Asteroid release and is implemented
by a trusted platform service. The versioned action descriptor must define:

- Stable action ID and contract version.
- Human-readable purpose and supported robot-profile constraints.
- Required platform capabilities and service dependencies.
- A closed, typed argument schema with explicit numeric and length bounds.
- Maximum runtime, cancellation, and duplicate-goal behavior.
- Expected observations, result shape, and terminal status values.
- Safety checks, fail-closed behavior, and error reporting.
- Focused host, QNX, and simulator tests appropriate to the action.

The action catalog must be generated from the installed Asteroid build,
selected profile, adapter, and healthy registered action services. Model
responses are untrusted proposals. The broker validates every field and
observation age; the action service independently validates its arguments; the
Safety Service independently validates each motion request. No user-supplied
package or model response may register a new action at runtime.

## 10. Simulation Environment

Simulation is a first-class part of Asteroid's development and test workflow.
It is not a component of the Asteroid runtime or production robot image, and it
is not a substitute for physical hardware validation.

The initial simulation environment will use MuJoCo.

The test arrangement is:

- Ubuntu acts as the development and simulation host.

- QEMU runs the QNX virtual machine.

- Asteroid system services execute inside QNX.

- MuJoCo simulates the robot on Ubuntu.

- A defined communication interface connects the simulated robot to Asteroid.

The MuJoCo fixture is maintained separately under `testing/mujoco/` in the
repository. It includes the host simulator, bridge, observation service, and
test-only adapter. The `asteroid test mujoco` CLI command starts and manages
those processes; `asteroid robot control` connects to the already-running test
bridge and does not launch or stop it. The optional QNX adapter is excluded
from default builds and is included only in the isolated QEMU test image.
Physical robot images do not contain MuJoCo, its models, or host test tools.

The test adapter exposes the same conceptual hardware interfaces that physical
robot adapters should expose. This allows platform services and built-in
actions to be tested against the simulated humanoid before physical deployment.
Future test fixtures should not require redesigning the core runtime.

For a lightweight developer setup, Asteroid also provides a QNX virtual
reference adapter that runs without the MuJoCo fixture. This adapter maintains
synthetic joint and gripper state for action-routing and Safety integration
tests; it does not simulate physics, sensors, balance, locomotion, or physical
hardware behavior. It is not a substitute for MuJoCo or hardware-in-the-loop
validation.

## 11. Security and Safety Requirements

Security and safety are foundational requirements, not optional features.

### Security

- Authenticated service communication where appropriate.

- Least-privilege process execution.

- Signed platform images and updates.

- Image and update integrity verification.

- Secure update mechanisms.

- Permission-controlled hardware access.

- Audit logs.

- Secure configuration management.

- Protection against unauthorized configuration or platform updates.

### Safety

- A trusted safety supervisor.

- Command validation.

- Defined operating states.

- Emergency stop integration.

- Motion and actuator limits.

- Fault detection.

- Watchdogs where appropriate.

- Safe behavior during communication loss.

- Safe behavior during service failure.

The platform must clearly distinguish software-level safeguards from independently certified hardware safety mechanisms. Asteroid must not claim safety certification without completing the relevant engineering, testing, and certification processes.

## 12. Product Roadmap

Development will proceed through engineering releases. The following phases are proposed product-development stages, not hackathon milestones.

### Phase 1: Foundational Runtime

Objective: Establish the technical foundation of Asteroid.

Deliverables:

- C++ project structure.

- QNX cross-compilation workflow.

- Runtime executable.

- Independent C++ system processes.

- Native QNX IPC.

- Basic service registration.

- Logging.

- Process lifecycle management.

- Build and deployment automation.

Exit criteria: Multiple services run independently inside QNX; services discover and communicate with each other; process failure is detected; IPC errors and timeouts are handled; builds are reproducible.

### Phase 2: Hardware Abstraction

Objective: Introduce a standardized interface between Asteroid and robotic hardware.

Deliverables:

- Hardware abstraction specification.

- Joint and actuator interfaces.

- Sensor interfaces.

- Hardware adapter architecture.

- Simulated hardware adapter.

- Device configuration.

- Hardware state reporting.

Exit criteria: Asteroid services interact with a simulated robot through standardized interfaces; hardware-specific details are isolated behind adapters; hardware faults can be reported to the runtime.

### Phase 3: Control and Safety

Objective: Establish deterministic control and safety mechanisms.

Deliverables:

- Motion command interface.

- Joint limit enforcement.

- Velocity and acceleration constraints.

- Safety supervisor.

- Emergency stop interface.

- Robot operating states.

- Fault handling.

- Control-loop performance measurement.

Exit criteria: Invalid commands are rejected; safety constraints are enforced independently of AI applications; fault conditions produce defined responses; control timing is measured and documented.

### Phase 4: Built-in Humanoid Actions

Objective: Deliver a platform-owned, profile-aware action API with independent
validation and deterministic Safety enforcement.

Deliverables:

- Versioned action catalog and closed argument schemas.
- QNX action services launched and monitored by the Supervisor.
- Broker validation, observation freshness checks, asynchronous goals, and
  terminal status reporting.
- Safety rejection, timeout, cancellation, service-loss, and malformed-request
  tests.

Exit criteria: A supported H1 MuJoCo action can be discovered, validated,
dispatched, rejected safely when policy requires, observed to completion or
failure, and shut down through the Supervisor in QNX/QEMU. This does not imply
physical robot support.

### Phase 5: Simulation Integration

Objective: Establish a reliable simulation development workflow.

Deliverables:

- MuJoCo adapter.

- Robot state synchronization.

- Command transport.

- Simulation configuration.

- Test scenarios.

- Automated simulation tests.

Exit criteria: Asteroid services running in QNX control a simulated robot on the host; robot state is communicated back to Asteroid; the same conceptual interfaces can support future physical hardware adapters.

### Phase 6: Developer Platform

Objective: Make Asteroid usable by external developers.

Deliverables:

- Asteroid CLI.

- SDK.

- Documentation.

- Robot-profile and built-in-action development guidance.

- Development environment.

- Reproducible platform-image and update tooling.

- Testing framework.

- Deployment tooling.

- Debugging and diagnostics.
- A versioned SDK interface for replaceable VLA providers and structured task goals.

Exit criteria: A hardware integrator can validate a supported profile and
adapter, configure a model provider, test built-in actions in QEMU, and deploy
an authorized Asteroid image without weakening Safety or modifying the
deterministic runtime.

### Phase 7: Physical Robot Deployment

Objective: Move from simulated embodiments to supported physical robotic platforms.

Deliverables:

- Supported hardware profiles.

- A documented porting workflow for adapting Asteroid software to a new robot
  through a robot profile, hardware adapter, and compatibility validation.

- Physical hardware adapters.

- Installation and provisioning tools.

- Hardware validation.

- Fault recovery.

- Performance benchmarking.

- Deployment documentation.

Exit criteria: Asteroid runs on a supported physical robot computer; core services interact with real hardware; safety and failure handling are validated; simulation and physical hardware use compatible service interfaces.

### Phase 8: Supported Platform Lifecycle

Objective: Establish a secure, maintainable release and support lifecycle for
approved humanoid hardware configurations.

Deliverables:

- Signed platform images and update metadata.
- Supported hardware compatibility matrix.
- Update, rollback, recovery, and audit workflows.
- Fleet and enterprise integrations where required.

Exit criteria: Authorized releases can be verified, installed, monitored, and
rolled back on each supported robot configuration without relying on a public
third-party action marketplace.

## 13. Initial Engineering Release

The first release must prove the foundations of the platform rather than attempt to implement the entire product.

### Humanoid platform scope

The current product is for supported humanoid robots. It uses one shared
runtime with robot-specific profiles, hardware adapters, limits, and built-in
actions. Mobile robots and automotive systems are outside this product release
and require separate product and safety decisions. Selecting a different AI
model does not add hardware support or make a robot autonomous.

The initial reference embodiment is a simulated Unitree H1 humanoid with 19
actuated joints, a simple hand gripper, and an obstacle-course environment in
MuJoCo. Other profiles are not supported runtimes until separately validated.

The initial engineering release should demonstrate:

1. QNX boots on the supported QEMU development configuration.

1. Asteroid's C++ runtime starts inside QNX.

1. Independent system services run as separate QNX processes.

1. Services communicate using native QNX IPC.

1. The hardware abstraction layer exposes the simulated robot.

1. A safety service validates motion requests.

1. A catalogued built-in humanoid action is discovered, validated, dispatched,
   Safety-checked, and observed to a terminal status.

1. The humanoid performs an approved task in the MuJoCo obstacle environment.

1. Invalid commands are rejected by the safety layer.

1. Logs and execution states can be inspected.

This release is a foundation for continued product development, not the definition of the final product.

## 14. Non-Goals

- Replacing the QNX kernel.

- Building a new general-purpose operating system kernel.

- Supporting every robot manufacturer.

- Supporting mobile robots, automotive systems, or every humanoid immediately.

- Developing a proprietary physics engine.

- Building a proprietary foundation model.

- Running large AI models directly inside the QNX runtime.

- Providing universal hardware compatibility.

- Claiming production or safety certification prematurely.

- Building a public third-party action marketplace.

These exclusions do not necessarily represent permanent product limitations.

## 15. Reliability, Testing, and Quality Requirements

Asteroid must be developed with a formal engineering and testing process.

Unit testing: Test individual runtime components, interfaces, parsers, services, and libraries.

Integration testing: Verify communication and behavior across independently running system services.

System testing: Test the complete Asteroid runtime inside the supported QNX environment.

Simulation testing: Validate robotic capabilities in MuJoCo under repeatable conditions.

Fault injection: Test service crashes, communication loss, invalid commands, unavailable hardware, and resource failures.

Performance testing: Measure IPC latency, scheduling behavior, control-loop timing, resource consumption, and service startup times.

Hardware testing: Validate adapters and safety behavior on supported physical robots.

Every action and platform change must have an explicit test scope: host unit and
contract tests, QNX cross-build, QNX/QEMU integration against MuJoCo, and
hardware-in-the-loop tests where the claim involves physical hardware. A host
test or successful cross-build alone is not target-runtime evidence. Maintain
automated tests, reproducible builds, fault-injection scenarios, and a
traceable record of target evidence from the beginning.

## 16. Product Success Metrics

Asteroid's success should be evaluated through measurable reliability and
supported-platform outcomes.

### Initial metrics

- Number of independently running Asteroid services.

- IPC reliability and latency.

- Service recovery behavior.

- Runtime startup time.

- Hardware abstraction coverage.

- Number of validated humanoid profiles and hardware adapters.

- Built-in action success, rejection, cancellation, and recovery rates in
  repeatable QNX/QEMU scenarios.

- Simulation-to-hardware interface consistency.

- Automated test coverage.

- Reproducibility of builds and deployments.

### Long-term metrics

- Number of supported humanoid configurations and maintained releases.

- Developer adoption and retention.

- Reliability across supported deployments.

Specific numerical targets should be established after baseline measurements and target hardware profiles are defined.

## 17. Key Technical Risks

## 18. Open Architectural Decisions

These decisions must be investigated and resolved through engineering work rather than assumed prematurely.

1. Should the runtime supervisor be a single privileged process or a set of coordinated core services?

1. What service discovery and registration mechanism should Asteroid use?

1. What should the canonical hardware abstraction interfaces look like?

1. What transport should connect QNX to external simulation and AI systems?

1. How should real-time control interfaces be separated from high-level task planning?

1. What is the minimum supported hardware profile for the first physical deployment?

1. What compatibility guarantees should exist between platform, action, profile,
   and hardware-adapter versions?

Every major decision should be documented in an Architecture Decision Record (ADR).

## 19. Definition of Product Maturity

Asteroid should not be considered production-ready simply because it boots or
executes a simulated action.

A production release for a specific humanoid configuration must demonstrate:

- Stable and documented system interfaces.

- Reproducible builds.

- Controlled service lifecycles.

- Defined failure behavior.

- Verified hardware compatibility.

- Security controls.

- Safety validation.

- Automated testing.

- Upgrade and rollback mechanisms.

- Developer documentation.

- Supported deployment configurations.

- Ongoing maintenance and versioning.

- A documented QNX/QEMU regression suite and hardware-in-the-loop evidence for
  any physical-operation claim.

Production readiness must be evaluated for each supported hardware and deployment configuration.

## 20. Product Direction

Asteroid is intended to become the foundational software platform for
supported humanoid robots.

Its long-term value will come from a coherent, validated platform boundary
between humanoid hardware and model providers, with Asteroid-owned services
controlling configuration, observation, actions, and deterministic Safety.

The core platform must therefore be designed with a long-term perspective:

- A stable runtime.

- A standardized hardware interface.

- A reliable safety architecture.

- A maintained set of profile-aware built-in actions.

- A developer platform.

- A growing hardware compatibility layer.

The first engineering release should be deliberately narrow, but the underlying architecture must be designed to grow.

Asteroid's ambition is to let humanoid hardware manufacturers integrate a
supported robot with a consistent platform layer, instead of requiring each
manufacturer to build the model-to-hardware orchestration and lifecycle stack
from scratch.

## Document Status and Next Specification

This PRD defines the humanoid product direction, requirements, roadmap, and
open decisions. It does not replace detailed interface specifications, safety
analyses, threat models, or architecture decision records. Requirements that
describe installable skills, third-party action packages, or a marketplace are
retired by Decision 0009 and must not be used as current product requirements.

The System Architecture Specification should define process boundaries,
service responsibilities, IPC contracts, hardware abstraction interfaces,
built-in action lifecycle, security boundaries, and development/deployment
topology.



| Document version | 0.2 |

| --- | --- |

| Status | Humanoid Product Baseline |

| Product category | Humanoid Robotics Operating Platform |

| Primary target platform | QNX 8.0 |

| Core implementation language | C++ |

| Supporting languages | Python |

| Product stage | Foundational humanoid vertical-slice development; not production-ready |



| Area | Language |

| --- | --- |

| Core runtime | C++ |

| System services | C++ |

| Hardware abstraction | C++ |

| Safety and control | C++ |

| Built-in actions | C++ |

| AI development | Python |

| Developer tooling | Python initially |

| Simulation integration | Python |



| Risk | Mitigation |

| --- | --- |

| Hardware fragmentation | Standardized capability interfaces and adapters. |

| QNX platform constraints | Build against documented QNX facilities and validate target configurations. |

| Real-time performance | Separate deterministic control workloads from best-effort workloads. |

| AI unpredictability | Place AI behind structured interfaces and trusted safety enforcement. |

| Action incompatibility | Profile-matched catalogs, closed schemas, and runtime validation. |

| Platform integrity | Least privilege, signed platform images/updates, and auditing. |

| Simulation-to-reality differences | Hardware-in-the-loop and physical validation. |

| Runtime complexity | Modular services, explicit contracts, and staged development. |
