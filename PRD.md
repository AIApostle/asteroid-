ASTEROID

PRODUCT REQUIREMENTS DOCUMENT

A robotics operating environment and platform

> **Direction update:** The original installable-skill and marketplace model
> is superseded for the humanoid MVP by
> [Decision 0009](docs/decisions/0009-humanoid-platform-actions.md). The
> repository still contains that legacy implementation while the built-in
> humanoid action API is designed and validated; it has not yet been removed.

The humanoid product goal is for Asteroid to bridge supported robot hardware
and AI models: manufacturers provide or validate the hardware integration,
Asteroid discovers and configures that supported profile, and Gemini receives
only the high-level actions available on that robot. Robot owners should not
need to write the control software themselves. This is not universal
plug-and-play for arbitrary hardware; each physical robot still needs a
validated adapter, profile, and Safety configuration.

## 1. Executive Summary

Asteroid is a robotics operating environment and development platform designed to simplify how robots are built, programmed, deployed, managed, and extended.

It provides a unified software layer between the underlying operating system, robotic hardware, applications, AI systems, and developers.

Asteroid is built on top of QNX, leveraging its real-time operating system capabilities, process isolation, message-passing architecture, and reliability characteristics.

Rather than requiring robotics developers to build every robot application, hardware interface, communication mechanism, and operational service from scratch, Asteroid provides a standardized environment in which these capabilities can be developed, deployed, and managed.

At its core, Asteroid introduces:

- A C++ runtime responsible for coordinating system services and robotic applications.

- A hardware abstraction layer for interacting with different robotic embodiments.

- A safety and control architecture for managing robot operations.

- A skill system that allows capabilities to be packaged, installed, executed, and removed.

- A developer platform for building, testing, debugging, and deploying robotic software.

- An extensible architecture for integrating AI models and autonomous agents.

- A simulation environment for developing and validating robotic applications before physical deployment.

The long-term objective is to establish Asteroid as a foundational software platform for robotics, similar in ambition to how general-purpose operating systems provide standardized environments for computers.

Asteroid does not aim to replace the underlying operating system or physics engines. It provides the robotics-specific infrastructure that sits above them.

## 2. Product Vision

Make robots programmable, extensible, and interoperable through a unified operating environment.

Today, robotics development is fragmented. Different robots have different hardware interfaces, software architectures, control systems, development environments, and deployment procedures.

Developers frequently need to understand the internal implementation of a particular robot before they can build applications for it. Even when two robots have similar capabilities, software developed for one may require substantial modification before it can run on the other.

Asteroid aims to reduce this fragmentation by introducing a common software environment for robotic systems.

The vision is that a developer should be able to:

1. Develop a robotic capability once.

1. Package it as an installable skill.

1. Declare the hardware and software requirements it needs.

1. Validate it against compatible robotic embodiments.

1. Install it on a supported robot running Asteroid.

1. Execute and manage it through the Asteroid runtime.

The platform should eventually support a broad ecosystem of robotic applications, hardware integrations, AI models, and developer-created capabilities.

## 3. Problem Statement

### 3.1 Fragmented development environments

Robotics developers often work with different frameworks, middleware, operating systems, hardware interfaces, and deployment processes. There is no universally adopted application environment that standardizes how robotic capabilities are packaged and deployed across different robot platforms.

### 3.2 Hardware dependency

Applications are frequently coupled to specific motors, sensors, actuators, communication protocols, and robot configurations. This makes software reuse and portability difficult.

### 3.3 Difficult deployment

Moving robotic software from a development computer or simulator to a physical robot can involve substantial configuration, dependency management, compilation, and hardware-specific changes.

### 3.4 Lack of standardized capability distribution

Robotic applications are not consistently packaged and distributed as independent, installable units with declared requirements, dependencies, permissions, and compatibility information.

### 3.5 AI and robotics integration

AI models are increasingly capable of interpreting environments, understanding instructions, planning tasks, and making decisions. However, integrating these models into reliable robotic systems remains difficult. AI-generated decisions must interact with deterministic control systems, hardware interfaces, and safety mechanisms.

Asteroid aims to provide an architecture in which intelligent planning and deterministic execution can coexist without compromising system safety.

## 4. Product Principles

### 4.1 System integrity

Asteroid must preserve the underlying operating system's process isolation, scheduling, and resource-management capabilities. Core components should operate as independently managed processes wherever appropriate.

### 4.2 Modularity

System services, hardware integrations, and robotic skills must be modular. A failure in one non-critical component should not unnecessarily compromise unrelated system services.

### 4.3 Hardware abstraction

Applications should interact with standardized robot capabilities rather than being tightly coupled to specific hardware implementations.

### 4.4 Portability

Skills should be portable across compatible robot embodiments through defined interfaces and hardware adapters. Portability must be based on declared capabilities and verified compatibility, not assumed universal compatibility.

### 4.5 Safety by architecture

Safety must be enforced by trusted system components and deterministic control mechanisms. AI models and third-party skills must not be trusted to independently enforce safety-critical constraints.

### 4.6 Extensibility

Developers must be able to extend Asteroid through services, hardware adapters, skills, integrations, and developer tooling.

### 4.7 Long-term maintainability

The architecture must support versioning, upgrades, testing, documentation, observability, and backward compatibility. Asteroid must not be designed solely around a single robot, simulator, demonstration, or hardware manufacturer.

## 5. Target Users

### 5.1 Robotics developers

Developers building applications and capabilities for robotic systems.

- Standardized development interfaces.

- Hardware abstraction.

- Reusable application components.

- Testing and debugging tools.

- Reliable deployment mechanisms.

### 5.2 Robotics hardware manufacturers

Companies developing robotic arms, mobile robots, humanoids, autonomous machines, and other robotic embodiments.

- Integration interfaces.

- Hardware drivers and adapters.

- A standardized application environment.

- A platform for distributing compatible capabilities.

### 5.3 AI and autonomy developers

Developers building perception, planning, navigation, manipulation, and autonomous decision-making systems.

- Model integration.

- Runtime communication interfaces.

- Access to robot capabilities.

- Simulation and validation environments.

- Safe execution boundaries.

### 5.4 Robotics researchers and institutions

Universities, research laboratories, and research organizations building experimental robotic systems.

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

Developers must be able to port Asteroid software to new robot hardware through
a declared robot profile and hardware adapter. The profile describes the
embodiment, exposed capabilities, coordinate frames, units, limits, and enabled
devices. The adapter translates the manufacturer's buses and APIs into those
capabilities. A profile without a compatible adapter is not a working hardware
port. Skills declare capability requirements so the Skill Manager can reject
software that does not match the target robot.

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

### 6.4 Skill Runtime

The skill runtime provides the execution environment for installable robotic capabilities. A skill represents a packaged capability that a robot can perform.

- Pick and place.

- Object detection.

- Navigation.

- Sorting.

- Grasping.

- Inspection.

- Object tracking.

- Manipulation.

Skills must be independently packaged and managed. The runtime must support discovery, installation and removal, dependency management, compatibility verification, configuration, execution, lifecycle management, permission enforcement, logging, and version management. Skills must communicate with system services through defined interfaces and must not receive unrestricted access to critical hardware or safety mechanisms.

### 6.5 Communication Services

Asteroid must provide standardized communication mechanisms between internal system services, robotic skills, hardware adapters, external computers, simulation environments, AI inference services, and developer tools.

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
and task planning or generates embodiment-specific action policies. A reasoning
model may select an installed skill and provide its structured goal. An action
policy must be bound to a compatible robot profile and pass through a
deterministic, independently validated control and Safety path; it must not
write actuators directly.

Developers must be able to configure, select, replace, and version the active
VLA provider without changing Asteroid core services or compatible skills. A
provider integration must declare its API version, model/provider identity,
deployment endpoint, and authentication configuration. VLA output is an
untrusted high-level task or skill goal; it must not carry raw actuator or joint
commands. Robot skills translate accepted goals into Asteroid capability calls,
and every motion request passes through the deterministic Safety Service.
Provider unavailability, timeout, malformed output, or incompatible capability
requirements must produce a visible failure and no motion command.

The provider may run onboard, on a companion computer, or as a remote service.
Asteroid must connect its observations and robot profile to that provider, then
carry the validated skill goal through the task broker, Skill Manager, Safety,
Motion, and the selected hardware adapter. The same software boundary should
support simulated and physical robots; embodiment-specific action mapping and
hardware behavior belong to profiles, skills, and adapters rather than a fork
of Asteroid core. A direct-action VLA may be added only through a provider
adapter that maps its output to a supported embodiment and preserves the
deterministic Safety boundary.

### 6.7 Developer Platform

Asteroid must provide tools that allow developers to create, package, test, deploy, and debug robotic applications.

- Asteroid CLI.

- Software development kit.

- Skill development framework.

- Hardware adapter development framework.

- Robot profile and hardware adaptation tooling.

- Simulation integration.

- Logging and diagnostics.

- Package validation.

- Deployment tools.

- Documentation.

Python should be supported for AI development, simulation, automation, and developer tooling. C++ should remain the primary language for core runtime services and performance-sensitive system components.

### 6.8 Skill Distribution Platform

Asteroid Playground is the skill discovery and distribution experience. Its first
implementation should let users inspect skill compatibility, download a versioned
package, and hand that package to the on-device Skill Manager for validation and
installation.

- Skill discovery.

- Package downloads.

- Version information.

- Compatibility information.

- Publisher identity.

- Package signatures.

- Dependency metadata.

- Documentation.

- Release management.

The Playground distribution service is separate from the on-device package manager.
Robots must be able to install and manage previously downloaded or locally supplied
packages without depending on continuous internet connectivity.

## 7. System Architecture

Asteroid will use a layered architecture.

### Layer 1: Underlying Operating System

Initial target: QNX 8.0. QNX provides the kernel and process management, memory protection, scheduling, native IPC, networking, device management, filesystem support, and hardware-level operating system services. Asteroid must use these facilities rather than duplicate them unnecessarily.

### Layer 2: Asteroid Core

Contains the runtime supervisor, service registry, IPC interfaces, configuration management, logging and diagnostics, and system lifecycle management.

### Layer 3: System Services

Contains the hardware abstraction service, control service, safety supervisor, communication service, telemetry service, skill manager, and skill runtime.

### Layer 4: Applications and Skills

Contains robotic capabilities, task execution applications, perception applications, navigation applications, manipulation applications, and AI integrations.

### Layer 5: External Ecosystem

Contains developer tools, simulation environments, AI inference systems, skill distribution platform, fleet management integrations, and cloud services.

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

Core services and third-party skills should run with the minimum privileges necessary. The architecture must support independent processes, controlled communication, resource limits where available, process supervision, fault detection, and controlled restart policies.

### 8.5 Performance and Real-Time Behavior

Asteroid must distinguish between hard real-time, soft real-time, and best-effort workloads. Safety monitoring and supported low-level control loops require appropriately engineered real-time behavior. Perception and planning may operate with soft real-time constraints. Logging, package management, and cloud communication are generally best-effort workloads.

The platform must not promise hard real-time guarantees for workloads that cannot meet them. Performance requirements must eventually be quantified for each supported hardware profile.

## 9. Skill Package Specification

A skill must be a structured package, not simply a prompt or an executable file. Each skill should contain:

- Unique identifier.

- Name and description.

- Publisher information.

- Version.

- Supported Asteroid runtime versions.

- Required hardware capabilities.

- Required system services.

- Dependencies.

- Configuration schema.

- Execution entry point.

- Permissions.

- Safety requirements.

- Resource requirements.

- Validation tests.

- Documentation.

Example conceptual manifest:

manifest_version: 1

skill:
  id: asteroid.manipulation.pick-and-place
  name: Pick and Place
  version: 0.1.0

runtime:
  minimum_version: 0.1.0

requirements:
  capabilities:
    - manipulator
    - gripper
    - joint_state_feedback

permissions:
  - hardware.read
  - motion.request
  - vision.read

execution:
  entrypoint: pick_and_place

safety:
  requires_validation: true
  requires_emergency_stop: true

This is an illustrative format. The final manifest specification must be formally defined and versioned.

### Skill compatibility

A skill must declare the capabilities it requires. Asteroid should evaluate whether the target robot provides those capabilities before allowing installation or execution. For example, a pick-and-place skill requiring a manipulator and gripper should not be considered compatible with a mobile robot that has neither. Hardware adapters may allow the same skill to operate across different supported robotic arms, provided their capabilities and control interfaces satisfy the skill's requirements.

## 10. Simulation Environment

Simulation is a first-class part of Asteroid's development architecture. It is not a substitute for physical hardware validation.

The initial simulation environment will use MuJoCo.

The proposed development arrangement is:

- Ubuntu acts as the development and simulation host.

- QEMU runs the QNX virtual machine.

- Asteroid system services execute inside QNX.

- MuJoCo simulates the robot on Ubuntu.

- A defined communication interface connects the simulated robot to Asteroid.

The simulation adapter should expose the same conceptual hardware interfaces that physical robot adapters expose. This allows skills and system services to be tested against simulated embodiments before physical deployment. Future simulation integrations should be possible without redesigning the core runtime.

## 11. Security and Safety Requirements

Security and safety are foundational requirements, not optional features.

### Security

- Authenticated service communication where appropriate.

- Least-privilege process execution.

- Signed skill packages.

- Package integrity verification.

- Secure update mechanisms.

- Permission-controlled hardware access.

- Audit logs.

- Secure configuration management.

- Protection against unauthorized skill installation.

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

### Phase 4: Skill System

Objective: Enable installable and independently managed robotic capabilities.

Deliverables:

- Skill manifest specification.

- Package format.

- Skill manager.

- Installation and removal.

- Dependency validation.

- Compatibility checking.

- Skill runtime.

- Permissions.

- Execution lifecycle.

Exit criteria: A developer can package a robotic skill; Asteroid can install and validate it; the skill executes through standardized interfaces; incompatible packages are rejected; skills can be updated and removed safely.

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

- Skill templates.

- Development environment.

- Packaging tools.

- Testing framework.

- Deployment tooling.

- Debugging and diagnostics.
- A versioned SDK interface for replaceable VLA providers and structured task goals.

Exit criteria: An external developer can create, package, test, and deploy a skill
without modifying Asteroid core source code, and configure a compatible VLA
provider without changing the skill or QNX runtime.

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

### Phase 8: Ecosystem

Objective: Establish Asteroid as an extensible robotics platform.

Deliverables:

- Skill distribution platform.

- Developer accounts and publisher identities.

- Package signing and verification.

- Skill discovery.

- Version and dependency management.

- Hardware compatibility catalogue.

- Developer community.

- Fleet and enterprise integrations.

Exit criteria: A trusted and growing ecosystem supports discovery, distribution, compatibility, and management of robotic skills.

## 13. Initial Engineering Release

The first release must prove the foundations of the platform rather than attempt to implement the entire product.

### Shared platform across robot types

Asteroid has one shared runtime and service architecture. Humanoid, mobile
robot, and automotive deployments are profile-and-adapter configurations of
that platform, not separate forks of the Asteroid core. Each deployment still
needs embodiment-specific drivers, capability mappings, limits, skills, and
validation. A software package is portable only where its declared capability
and safety requirements match the target profile.

The first engineering target is the simulated Unitree H1 humanoid in MuJoCo,
running Asteroid services in QNX/QEMU. Automotive support is a later vertical
after the common platform and adapter interfaces have been proven. Asteroid does
not currently include a vehicle profile, drive-by-wire adapter, or driverless
car stack. A car deployment would need vehicle-specific interfaces for steering,
braking, propulsion, localization, sensors, and independently validated safety
behavior; selecting a different VLA alone does not make a vehicle autonomous.

The initial reference embodiment is a simulated Unitree H1 humanoid with 19
actuated joints, a simple hand gripper, and an obstacle-course environment in
MuJoCo. The arm reference model is retained only as historical prototype code;
new hardware and skill interfaces target the humanoid profile.

The initial engineering release should demonstrate:

1. QNX boots on the supported QEMU development configuration.

1. Asteroid's C++ runtime starts inside QNX.

1. Independent system services run as separate QNX processes.

1. Services communicate using native QNX IPC.

1. The hardware abstraction layer exposes the simulated robot.

1. A safety service validates motion requests.

1. A compatible humanoid skill can be downloaded through Asteroid Playground,
   installed offline, and executed through the Safety Service.

1. The humanoid performs an approved task in the MuJoCo obstacle environment.

1. Invalid commands are rejected by the safety layer.

1. Logs and execution states can be inspected.

This release is a foundation for continued product development, not the definition of the final product.

## 14. Non-Goals

- Replacing the QNX kernel.

- Building a new general-purpose operating system kernel.

- Supporting every robot manufacturer.

- Supporting every robotic embodiment immediately.

- Developing a proprietary physics engine.

- Building a proprietary foundation model.

- Running large AI models directly inside the QNX runtime.

- Providing universal hardware compatibility.

- Claiming production or safety certification prematurely.

- Building a large public marketplace before local compatibility, package integrity,
  and installation behavior are stable.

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

The project should maintain automated tests and reproducible builds from the beginning.

## 16. Product Success Metrics

Asteroid's success should be evaluated through measurable engineering and ecosystem outcomes.

### Initial metrics

- Number of independently running Asteroid services.

- IPC reliability and latency.

- Service recovery behavior.

- Runtime startup time.

- Hardware abstraction coverage.

- Number of validated robot adapters.

- Number of installable skills.

- Skill installation and execution success rate.

- Simulation-to-hardware interface consistency.

- Automated test coverage.

- Reproducibility of builds and deployments.

### Long-term metrics

- Number of supported robotic embodiments.

- Number of active skill developers.

- Number of published skills.

- Number of deployed Asteroid systems.

- Developer adoption and retention.

- Reliability across supported deployments.

Specific numerical targets should be established after baseline measurements and target hardware profiles are defined.

## 17. Key Technical Risks

## 18. Open Architectural Decisions

These decisions must be investigated and resolved through engineering work rather than assumed prematurely.

1. Should the runtime supervisor be a single privileged process or a set of coordinated core services?

1. What service discovery and registration mechanism should Asteroid use?

1. What should the canonical hardware abstraction interfaces look like?

1. Should skills primarily run as native processes, managed Python processes, or support both?

1. What package format and manifest specification should be adopted?

1. How should resource limits and permissions be enforced for third-party skills on QNX?

1. What transport should connect QNX to external simulation and AI systems?

1. How should real-time control interfaces be separated from high-level task planning?

1. What is the minimum supported hardware profile for the first physical deployment?

1. What compatibility guarantees should exist between runtime and skill versions?

Every major decision should be documented in an Architecture Decision Record (ADR).

## 19. Definition of Product Maturity

Asteroid should not be considered production-ready simply because it boots or executes a robotic skill.

A mature release must demonstrate:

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

Production readiness must be evaluated for each supported hardware and deployment configuration.

## 20. Product Direction

Asteroid is intended to become a foundational software platform for robotics.

Its long-term value will not come merely from providing a runtime that launches robotic applications. It will come from establishing a standardized environment in which robotic hardware, software, AI capabilities, developers, and installable skills can work together.

The core platform must therefore be designed with a long-term perspective:

- A stable runtime.

- A standardized hardware interface.

- A reliable safety architecture.

- A reusable skill ecosystem.

- A developer platform.

- A growing hardware compatibility layer.

The first engineering release should be deliberately narrow, but the underlying architecture must be designed to grow.

Asteroid's ambition is to make building software for robots feel more like developing applications for a standardized computing platform, rather than rebuilding the entire software stack for every new robot.

## Document Status and Next Specification

This PRD is an initial product definition (version 0.1). It establishes product intent, scope, principles, requirements, roadmap, and open decisions. It does not replace detailed interface specifications, safety analyses, threat models, or architecture decision records.

The recommended next document is the Asteroid System Architecture Specification (SAS), which will define process boundaries, service responsibilities, IPC contracts, hardware abstraction interfaces, skill execution and packaging, security boundaries, and the development/deployment topology.



| Document version | 0.1 |

| --- | --- |

| Status | Initial Product Definition |

| Product category | Robotics Operating Environment and Platform |

| Primary target platform | QNX 8.0 |

| Core implementation language | C++ |

| Supporting languages | Python |

| Product stage | Architecture and foundational development |



| Area | Language |

| --- | --- |

| Core runtime | C++ |

| System services | C++ |

| Hardware abstraction | C++ |

| Safety and control | C++ |

| Skill development | C++ and Python |

| AI development | Python |

| Developer tooling | Python initially |

| Simulation integration | Python |



| Risk | Mitigation |

| --- | --- |

| Hardware fragmentation | Standardized capability interfaces and adapters. |

| QNX platform constraints | Build against documented QNX facilities and validate target configurations. |

| Real-time performance | Separate deterministic control workloads from best-effort workloads. |

| AI unpredictability | Place AI behind structured interfaces and trusted safety enforcement. |

| Skill incompatibility | Explicit manifests, capability requirements, and compatibility validation. |

| Third-party skill security | Process isolation, permissions, signed packages, and auditing. |

| Simulation-to-reality differences | Hardware-in-the-loop and physical validation. |

| Runtime complexity | Modular services, explicit contracts, and staged development. |
