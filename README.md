# Asteroid

Asteroid is a robotics platform above QNX. The PRD defines the product and
`TECH.md` defines the initial engineering stack and constraints.

The humanoid MVP is moving from installable skills to platform-owned actions;
see [Decision 0009](docs/decisions/0009-humanoid-platform-actions.md). The
current runtime still contains the legacy skill subsystem while its safe
replacement is implemented and validated.

## Current implementation

The repository contains a QNX hello executable, a MuJoCo model/viewer and TCP
bridge, a QNX hardware service exposing simulated capabilities and state, a
QNX Safety Service that validates requests against configured limits and fresh
feedback, a versioned native QNX IPC service, and a minimal process supervisor.
The simulator adapter accepts joint trajectories only from the QNX hardware
service after safety validation. Local QNX service names are
bootstrap discovery, not a secured general registry.

## Build on Ubuntu

Requirements: CMake 3.21 or newer and a C++17 compiler. The presets use the
standard Unix Makefiles generator; Ninja can be selected locally if installed.

For the isolated QNX/QEMU virtual-humanoid workflow using Ninja and the
`asteroid` host CLI, see
[`docs/development/virtual-robot.md`](docs/development/virtual-robot.md).

```sh
cmake --preset host-debug
cmake --build --preset host-debug
./build/host-debug/asteroid_hello
```

## Cross-build for QNX 8.0 x86_64

Install QNX SDP 8.0 and initialize its environment in the current shell. The
default installation described by `TECH.md` is `~/qnx800`:

```sh
source ~/qnx800/qnxsdp-env.sh
cmake --preset qnx-x86_64-debug
cmake --build --preset qnx-x86_64-debug
tools/scripts/stage-qnx-deployment.sh \
  build/qnx-x86_64-debug /tmp/asteroid-qnx-deployment
tar -C /tmp/asteroid-qnx-deployment \
  -czf /tmp/asteroid-qnx-deployment.tar.gz .
```

The staging script creates the QNX filesystem tree under
`/tmp/asteroid-qnx-deployment`, including `/data/asteroid/bin`, the example
skill package, and `/etc/asteroid` configuration. Transfer that tree to the
QNX guest and extract it at `/` as root. Launch credentialed services from
`/data/asteroid/bin`; the configured non-root identities need searchable
parent directories to execute their binaries.

The staging script uses the H1 profile and Safety policy by default. To stage
another validated robot configuration, pass both files after the staging
directory:

```sh
tools/scripts/stage-qnx-deployment.sh build/qnx-x86_64-debug \
  /tmp/asteroid-qnx-custom simulation/robot/robot_profile.json \
  simulation/robot/safety_policy.conf
```

The selected pair is checked by `asteroid-profile validate` before packaging
and replaces the default files under `/etc/asteroid`.

```sh
# On QNX, after transferring the staged files to /data/home/root:
tar -xzf /data/home/root/asteroid-qnx-deployment.tar.gz -C /
chown -R root:root /data/asteroid /etc/asteroid
chmod 755 /data/asteroid /data/asteroid/bin
chmod 644 /etc/asteroid/identities.conf /etc/asteroid/safety_policy.conf
cd /data/asteroid/bin
```

Run the IPC smoke check with `./qnx-ipc-smoke.sh` to check ping/reply, health,
rejected operations, controlled shutdown, and Supervisor lifecycle. To run the
service directly:

```sh
# Shell 1:
./asteroid_ipc_server

# Shell 2:
./asteroid_ipc_client ping "hello Asteroid"
./asteroid_ipc_client health
./asteroid_ipc_client shutdown
```

The client applies a two-second QNX send/reply timeout. Cross-compilation alone
does not validate runtime IPC; both processes must be exercised inside QNX.
To run the supervised service, use
`./asteroid_supervisor asteroid-ipc ./asteroid_ipc_server` and enter `status` or
`stop`. End-of-input also requests controlled shutdown.
The QNX toolchain file uses `qcc` and `q++` from the initialized environment;
it does not embed a developer-specific SDK path. The local-name decision and
its security limit are recorded in
[`docs/decisions/0001-qnx-local-service-naming.md`](docs/decisions/0001-qnx-local-service-naming.md).

## QNX hardware service and simulator connection

Start the MuJoCo TCP bridge on the Ubuntu host as described below. The staged
deployment includes `identities.conf` and `safety_policy.conf` in `/etc/asteroid`.
The identity policy must remain root-owned and not writable by group or others:

```sh
mkdir -p /etc/asteroid
chown root:root /etc/asteroid/identities.conf
chmod 644 /etc/asteroid/identities.conf
```

In a QNX shell, start the hardware adapter as its dedicated principal:

```sh
cd /data/asteroid/bin
./asteroid_supervisor --identity-policy /etc/asteroid/identities.conf \
  asteroid.hardware asteroid-hardware ./asteroid_hardware_service \
  --profile /etc/asteroid/robot_profile.json --host <bridge-host> --port 7777 \
  --identity-policy /etc/asteroid/identities.conf
```

`--profile` selects the target-side backend through `hardware_adapter.id` in
the robot profile. The service rejects duplicate JSON keys, unsupported profile
schema or adapter interface versions, and unknown adapter IDs. `mujoco.tcp@1`
is currently the only QNX implementation; physical adapter IDs will be added
as their drivers are implemented.

The QEMU development manager identity can use `asteroid_hardware_probe` to verify
capabilities, joint feedback, and gripper state. Use `status` and `stop` in the
Supervisor shell for service management. The hardware service contract is in
[`docs/interfaces/hardware-qnx-ipc-v1.md`](docs/interfaces/hardware-qnx-ipc-v1.md).

For host-side inspection of the same bridge and C++ hardware adapter, build and
run the simulator probe while MuJoCo is serving the selected profile:

```sh
cmake --preset host-debug
cmake --build --preset host-debug --target asteroid_simulator_probe
./build/host-debug/asteroid_simulator_probe 127.0.0.1 7777
```

This verifies the MuJoCo TCP protocol and profile-sized state contract. The
QNX hardware service and Safety Service still need to be run in the guest to
validate the QNX IPC and approval path.

## Hardware capability contracts

The portable hardware contract types are in
`services/hardware/include/asteroid/hardware/capabilities.hpp`. Joint positions
are radians, velocities are radians per second, gripper opening is meters, and
effort is newtons. Joint values are paired with an explicit ordered list of
joint names, a coordinate frame, and a monotonic sample timestamp. Capability
requirements match the declared interface version exactly. The QNX hardware
service exposes capability discovery, permission-checked state reads, and
identity-restricted joint and gripper commands through local IPC. The simulator
advertises the separate `gripper.command@1` capability; the MuJoCo adapter
supplies the reference embodiment implementation.

The deterministic motion validator is in
`services/safety/include/asteroid/safety/motion_validator.hpp`. It checks a
trusted authorization context, emergency-stop and enabled state, request and
feedback age, joint ordering, position bounds, velocity, and acceleration.
The QNX service is named `asteroid-safety`; it loads
`simulation/asteroidbot/safety_policy.conf`, checks the caller's `motion.request`
grant, and reads state through `asteroid-hardware`. Start it under its trusted
`asteroid.safety` identity:

```sh
cd /data/asteroid/bin
./asteroid_supervisor --identity-policy /etc/asteroid/identities.conf \
  asteroid.safety asteroid-safety ./asteroid_safety_service \
  --policy /etc/asteroid/safety_policy.conf \
  --profile /etc/asteroid/robot_profile.json \
  --identity-policy /etc/asteroid/identities.conf
```

At startup, the Safety Service verifies the policy's joint names/order, joint
count, and gripper-limit presence against the selected robot profile. A
mismatch prevents the Safety Service from registering.

The sample policy disables the robot and marks emergency stop active, so any
authorized motion request is rejected. The current hardware interface has no live
robot-enable or emergency-stop signal; setting those policy fields to allow
motion is suitable only for simulation validation. Joint and gripper requests
pass through this service; for example, run
`asteroid_safety_probe --gripper-open 0.004` to request a validated gripper
opening in meters. Gripper acceleration
limits use a smoothstep trajectory estimate because the current feedback
contract has no measured gripper velocity. The service forwards accepted
trajectories to the hardware adapter. This is software-level validation, not a
certified functional-safety system. The wire
and policy contracts are described in
[`docs/interfaces/safety-qnx-ipc-v1.md`](docs/interfaces/safety-qnx-ipc-v1.md).
Caller grants and process identities are documented in
[`docs/interfaces/identity-policy-v1.md`](docs/interfaces/identity-policy-v1.md).

## Built-in humanoid action API

Decision 0009 replaces installable robot skills with platform-owned actions.
The first QNX action services are restricted to the reference H1 MuJoCo profile:
wave and bounded gripper opening. They accept only high-level arguments and
route every motion request through Safety. The sample Safety policy remains
disabled, and the actions are not physical-hardware support.

The QNX CLI exposes the active profile-compatible catalog and action goal
status. After adding the action services to `/etc/asteroid/services.conf`, use
the host CLI to inspect the running robot's actions:

```sh
asteroid robot actions <virtual-robot-id>
```

See the [built-in action interface](docs/interfaces/humanoid-action-api-v1.md)
for the service configuration and request bounds. Gemini routing and deployment
are still transitioning from the legacy skill implementation.

## Native skill lifecycle

> **Legacy migration path:** This package manager and its examples are not part
> of Asteroid's target humanoid product model. They remain temporarily while
> the built-in action API is validated and Gemini/deployment are migrated.

The QNX native Skill Manager validates and installs directory packages,
checks exact capability versions and dependencies, and manages each native
skill as a separate process. Build output includes an example package at
`build/qnx-x86_64-debug/packages/asteroid.status`. The QNX staging script
installs the example packages and manager tools. Start the manager in one shell,
then use `asteroid_skillctl` from a second shell:

```sh
cd /data/asteroid/bin
./asteroid_supervisor --identity-policy /etc/asteroid/identities.conf \
  asteroid.skill-manager asteroid-skill-manager ./asteroid_skill_manager \
  --root /data/asteroid/skills \
  --identity-policy /etc/asteroid/identities.conf
./asteroid_skillctl install /data/asteroid/packages/asteroid.status
./asteroid_skillctl list
./asteroid_skillctl start asteroid.status
./asteroid_skillctl status asteroid.status
./asteroid_skillctl catalog
./asteroid_skillctl stop asteroid.status
./asteroid_skillctl remove asteroid.status
```

The `asteroid.gripper-set` package demonstrates a capability-based skill that
can be installed on any active profile advertising `gripper@1` and
`gripper.command@1`. It accepts a structured `set-opening` goal and sends the
request through the Safety Service; it reads feedback and reports completion
only after the requested opening settles. For example, with the skill running
and a simulation-only policy that permits motion:

```sh
./asteroid_skillctl install /data/asteroid/packages/asteroid.gripper-set
./asteroid_skillctl start asteroid.gripper-set
./asteroid_skillctl goal-json asteroid.gripper-set grip-1 set-opening \
  '{"opening_meters":0.05,"duration_ms":2000}'
./asteroid_skillctl goal-status asteroid.gripper-set grip-1
```

The default policy intentionally rejects movement while disabled or in
emergency-stop state. The skill is QNX-build and deployment-staging verified;
it has not yet been exercised in the QNX/MuJoCo runtime.

Goal-capable skills can be started as services and invoked separately. The H1
wave skill declares `goal_api_version=2` and accepts a bounded repetition count:

```sh
./asteroid_skillctl start asteroid.humanoid-wave
./asteroid_skillctl goal-json asteroid.humanoid-wave demo-wave-001 wave '{"repetitions":2}'
./asteroid_skillctl goal-status asteroid.humanoid-wave demo-wave-001
```

The task broker can route validated provider goals through the Skill Manager.
Gemini inference still requires a configured API key and observations. Motion
passes through the Safety Service; the shipped H1 policy remains fail-closed
until deliberately configured for a simulation run.

The sample package requires `joint_state_feedback@1`, so `asteroid-hardware`
must be connected when installing and starting it. Manifest grants are matched
to a trusted identity, and the manager launches the skill under that UID/GID.
The manager and Supervisor are privileged trusted components; the QEMU policy
uses UID 0 for them. Production deployments must minimize their QNX abilities.
CPU/memory limits and package signatures remain future work. See
[`docs/interfaces/skill-manager-qnx-ipc-v1.md`](docs/interfaces/skill-manager-qnx-ipc-v1.md)
for the package schema and current boundaries.

## Replaceable VLA providers

Developers can switch the active action-reasoning provider without changing
the QNX services or built-in action catalog. The provider API does not accept
direct VLA action chunks. The configured cloud prototype is Google's
`gemini-robotics-er-2-streaming-preview`, which proposes a high-level
action from the instruction, active robot profile, built-in action catalog,
and optional image observations.
It is an embodied-reasoning model, not Gemini's direct-action VLA. Its output
does not directly move the robot. The broker routes selected built-in actions
through Asteroid's deterministic Safety Service. Asteroid uses Google's
`google-genai` SDK and the Live API; the host-side setup window stores the API
key in the operating-system credential manager, not in provider configuration,
project files, or the QNX image.

```sh
uv sync --project tools/asteroid-cli
./tools/asteroid-setup
uv run --project tools/asteroid-cli asteroid ai status
./tools/asteroid-vla list
./tools/asteroid-vla infer ./task-request.json
```

The setup window masks the key, can test it against the Gemini Live WebSocket
endpoint, and saves it to the OS credential manager. It does not save to a
project file. If the key is already saved, the test button can use it without
re-entering it. Failed tests show a copyable, key-redacted diagnostic. The Live
API adapter opens a stateful session for each provider inference, sends one
supplied image with the task context, and returns one validated action proposal.
The host responds to Gemini promptly, then submits the QNX action goal outside
the Live session and polls its asynchronous status. The current closed loop
opens a new model session for each decision, so a persistent
observe/act/result session remains future work. Live model inference has not
been verified.

Google identifies Gemini Robotics 2.5 as the direct-action VLA for robots,
including humanoids. As of 2026-12-08, Google DeepMind lists it as early access
via a waitlist; Asteroid has neither access nor its model-specific action
adapter. Do not substitute ER 2 or ordinary Gemini models and call them a VLA.
The current usable cloud path is ER 2 proposing constrained Asteroid platform
actions; the action service and Safety Service retain control. See the official
[Gemini Robotics models](https://deepmind.google/models/gemini-robotics/),
[Gemini Robotics 2.5 access page](https://deepmind.google/models/gemini-robotics/vla/),
and [Gemini Robotics ER 2 page](https://deepmind.google/models/gemini-robotics/embodied-reasoning/).

Use `asteroid ai configure` on the Ubuntu host or companion computer to enter
the key in the masked setup window. `asteroid ai status` reports only whether a
credential exists. If secure OS credential storage is unavailable or locked,
setup fails rather than falling back to plaintext. Rotate any API key pasted
into a chat or other shared system before configuring it.

To bind a request to the robot's live built-in action catalog and dispatch a
goal after reviewing provider output:

```sh
./tools/asteroid_task_broker.py ./task-request.json --profile unitree.h1.reference \
  --profile-config simulation/asteroidbot/robot_profile.json
./tools/asteroid_task_broker.py ./task-request.json --profile unitree.h1.reference \
  --profile-config simulation/asteroidbot/robot_profile.json --dispatch
```

The broker needs `asteroid_actionctl` to reach the target QNX action services.
For an SSH-connected QNX guest, configure `ASTEROID_QNX_HOST` and use the
included device wrapper:

```sh
export ASTEROID_QNX_HOST=root@192.0.2.10
./tools/asteroid_task_broker.py ./task-request.json \
  --profile unitree.h1.reference \
  --profile-config simulation/asteroidbot/robot_profile.json \
  --actionctl ./tools/asteroid-qnx-ssh --dispatch
```

The wrapper uses OpenSSH batch mode and the target binary at
`/data/asteroid/bin/asteroid_actionctl` by default; override that path with
`ASTEROID_QNX_ACTIONCTL`. Provision SSH authentication, host-key verification,
and network access for the deployment. The wrapper exposes only action catalog,
execute, and status operations. The action service validates each argument
against its compiled schema and sends motion requests through Safety. After
dispatch, the broker polls goal status and reports completion or failure;
`--goal-timeout` (default 120 seconds) bounds the wait. A timed-out goal can
still be running, so retain its goal ID for `asteroid_actionctl status`.

The active Gemini provider is configured in `ai/vla/providers.json` and uses
`gemini-robotics-er-2-streaming-preview`. Do not add a key to that file. The
older generate-content adapter remains available only for compatibility; it
uses a separate API contract.

For a **local model server** implementing Asteroid's generic JSON provider
contract, use `--adapter asteroid-json-http` and supply a loopback endpoint,
then select it to switch from the cloud provider. This provides a local
integration point, but Asteroid does not bundle local VLA weights or a local
inference server. Local and cloud providers still produce constrained
high-level proposals; direct action-chunk policies need a separate adapter and
robot-specific validation. The `select` command switches providers, and `list`
shows the active model/version. The provider API, model access limits, response
shape, and safety boundary are in the
[provider contract](docs/interfaces/vla-provider-api-v1.md).
The host credential is saved, but live inference has not been verified because
the setup window's connection test failed; its key-redacted diagnostic is
needed to identify the cause. The setup window is a host-side credential
onboarding step, not a bundled desktop installer; QNX SDP/QEMU redistribution
and an end-user platform installer remain separate packaging work.

The provider returns a structured action ID and arguments. Asteroid checks
them against the active profile's built-in catalog and rejects actuator-level
fields; the platform action service retains execution, and all motion remains
Safety-validated. The VLA provider protocol is in
[`docs/interfaces/vla-provider-api-v1.md`](docs/interfaces/vla-provider-api-v1.md).
No model weights or hosted provider are bundled. The host-side task broker
connects proposals to the live action catalog; simulator observation capture is
available through the loopback service, while physical cameras and standard
QNX broker transport remain under development.

## Robot profile and Safety configuration

When porting Asteroid to a simulated robot, keep its capability profile and
Safety policy together and validate their joint ordering before launching the
bridge:

```sh
./tools/asteroid-profile validate \
  --profile simulation/asteroidbot/robot_profile.json \
  --safety-policy simulation/asteroidbot/safety_policy.conf
```

The command checks the profile schema, capability declarations, model file,
joint list, per-joint Safety limits, optional gripper declaration, simulation
controller gains, and fail-safe settings. MuJoCo still validates that named
joints and actuators exist when the bridge loads the model. Simulation gains
do not configure a physical robot. Physical adapters require their own
hardware-level validation; this command does not certify them.

## Asteroid Playground

Playground is the host-side catalog and skill-download client. To publish a
locally built package into a development catalog, then search and download it:

```sh
./tools/asteroid-playground --catalog playground/catalog.json \
  publish build/qnx-x86_64-debug/packages/asteroid.status
./tools/asteroid-playground --catalog playground/catalog.json list
./tools/asteroid-playground --catalog playground/catalog.json \
  download asteroid.status --output ./downloaded-skills
```

The same client reads HTTPS catalogs and downloads HTTPS packages. The
downloaded directory uses the existing `skill.manifest` format and can be
copied to the robot for `asteroid_skillctl install`. Catalog checksums and safe
archive extraction are implemented; publisher signatures and a hosted catalog
service are not. The QNX `asteroid.humanoid-wave` ability exercises a bounded
arm motion, but target-pose convergence still needs controller work before its
task can be considered complete.

Run the host-side contract check with:

```sh
ctest --test-dir build/host-debug --output-on-failure
```

## Simulation prototype

The MuJoCo prototype lives under `simulation/asteroidbot`. The primary model
is the Menagerie Unitree H1 with a left-hand gripper and an obstacle course.
Its model and viewer are host-side; a versioned TCP bridge exposes the H1
humanoid's capabilities and state to QNX. The QNX adapter is
`services/hardware/src/mujoco_tcp_adapter.cpp` and the diagnostic client is
`asteroid_simulator_probe`.

Start the host bridge from the simulation project directory to open the
interactive MuJoCo viewer:

```sh
cd simulation/asteroidbot
uv run --locked python -m simulation.main --listen-host 0.0.0.0 --port 7777
```

Add `--headless` only when a visible viewer is not needed.

Start the loopback Observation Service in another shell to capture a rendered
scene image and fresh joint/gripper state from that same bridge:

```sh
tools/asteroid-observe --bridge-host 127.0.0.1 --bridge-port 7777 --port 7780
```

Then pass its endpoint to the task broker. The broker checks the reported robot
profile and source timestamp, and refuses dispatch if the feedback or captured
observation is older than its configured age limit:

```sh
./tools/asteroid_task_broker.py ./task-request.json \
  --profile unitree.h1.reference \
  --profile-config simulation/asteroidbot/robot_profile.json \
  --observation-url http://127.0.0.1:7780/v1/observation --dispatch
```

For a multi-step task, add `--closed-loop`. After each action completes, the
broker fetches a new scene observation and asks the provider for the next action
or an explicit completion decision. The loop stops after 8 actions by default;
set `--max-actions` from 1 to 32 to change the bound. Combine with
`--actionctl ./tools/asteroid-qnx-ssh` and `ASTEROID_QNX_HOST` when the action
services are running in a QNX guest.

Observation HTTP binds to loopback because this development service has no
authentication or TLS. For headless rendering, configure MuJoCo's OpenGL
backend for the host (for example, `MUJOCO_GL=egl` when EGL is available).

With the QNX QEMU guest running, run this from its shell (use the host address
reachable from your QEMU network setup):

```sh
./asteroid_simulator_probe <bridge-host> 7777
```

The bridge returns the model's declared capabilities, including `motion.request@1`,
19 named actuated joint states in radians, and left-hand gripper opening in meters.
The reference model has no force sensor, so gripper effort is explicitly reported as unmeasured. The
motion requests pass through the QNX-hosted Safety Service before command
transport to the simulator. The wire contract is documented in
[`docs/interfaces/simulator-wire-v1.md`](docs/interfaces/simulator-wire-v1.md).

The active H1 profile is `simulation/asteroidbot/robot_profile.json`. The
profile declares `hardware_adapter.id` and interface version; profile
validation includes this backend selection in its output. The QNX Hardware
Service reads the same profile at startup. The bridge accepts
`--profile <path>` for another profile using the same versioned capability and
joint contracts; controlled joints are limited to the 20 slots in the current
QNX payload. Gripper feedback and commands are optional and must be declared by
the profile. The Safety Service must use matching joint limits for the selected
robot profile.

The repository also includes a six-axis manipulator profile and matching
fail-closed Safety policy. To open its model in the viewer and serve its state:

```sh
cd simulation/asteroidbot
uv run --locked python -m simulation.main \
  --profile robot_profile.arm6dof.json --listen-host 0.0.0.0 --port 7777
```

Use `../../tools/asteroid-observe --profile robot_profile.arm6dof.json`
for camera/state capture. From the repository root, stage its QNX configuration
with:

```sh
tools/scripts/stage-qnx-deployment.sh build/qnx-x86_64-debug \
  /tmp/asteroid-qnx-arm6dof simulation/asteroidbot/robot_profile.arm6dof.json \
  simulation/asteroidbot/safety_policy.arm6dof.conf
```

The H1 wave skill declares its
required shoulder and elbow joints, so the Skill Manager excludes it from the
arm's goal catalog even though both profiles expose the same generic
manipulator capabilities. The arm model/profile is supplied and statically
validated; it has not yet been exercised through MuJoCo runtime or QNX.

Run the host protocol and MuJoCo adapter integration checks with:

```sh
cd simulation/asteroidbot
./.venv/bin/python -m unittest discover -s ../../tests/python -v
```
