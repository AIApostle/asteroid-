# Asteroid

Asteroid is an early-stage robotics platform for humanoids, designed to run on
QNX. It adds robot profiles, supervised services, hardware interfaces,
profile-aware actions, a deterministic Safety layer, and host-side developer
tools above the underlying operating system. AI providers can propose actions,
but Asteroid's action catalog and Safety checks remain in control.

The current downloadable build is a **virtual reference**, not a physical
humanoid operating system: it boots a prebuilt QNX x86_64 image in QEMU. QNX
itself is licensed software supplied by the vendor; this repository contains
Asteroid's QNX-targeted code and image/build configuration, not the QNX kernel
source or vendor SDK. Asteroid does not yet include a production robot adapter,
validated walking or balance controller, or hardware safety certification.

For product scope and design decisions, see the [product requirements](PRD.md),
[technical contract](TECH.md), [Decision 0009](docs/decisions/0009-humanoid-platform-actions.md),
and [Decision 0010](docs/decisions/0010-separate-mujoco-test-fixture.md).

## License

Asteroid-authored source code and documentation are licensed under
[Apache-2.0](LICENSE). Third-party components retain their own terms. In
particular, QNX components in distributable images are proprietary and subject
to QNX license and redistribution terms; the Unitree humanoid model assets
carry the separate license in
[`testing/mujoco/asteroidbot/models/humanoid/LICENSE`](testing/mujoco/asteroidbot/models/humanoid/LICENSE).
The Apache license does not grant rights to those third-party materials.

## Current implementation

The repository contains QNX platform services, the Asteroid host CLI, Gemini
Robotics ER 2 Streaming integration, and a profile-restricted built-in action
API. MuJoCo models and host bridge live separately under `testing/mujoco/`;
they are started through a test command and are not part of the Asteroid runtime
or default QNX build. `asteroid start` runs a no-MuJoCo, virtual QNX reference
profile; its host audio stack is installed with the package and `listen` uses it
when requested. The default H1 Safety policy remains fail-closed. No physical
humanoid adapter, walking, balance, robot-mounted audio, or production-ready
autonomy is claimed.

## How Asteroid works

Asteroid is one user-facing platform split across the Linux host and a QNX
guest. The host CLI manages the guest and developer tools; QNX runs the
robot-side services. **QEMU is the virtual machine that runs QNX**. It provides
virtual CPU, disk, and networking; it is not the robot simulator and it does
not add humanoid physics.

The main runtime pieces are:

- **Host:** the `asteroid` CLI, task broker, model-provider client, and host
  audio adapter. Gemini is a remote service, not a model bundled in Asteroid.
- **QNX guest:** the Supervisor starts separate Hardware, Safety, and action
  services. They communicate through permission-checked QNX IPC and use the
  selected robot profile and Safety policy. The Asteroid control session
  starts these services; QNX boot does not yet autostart them. See the
  [Supervisor platform configuration](docs/interfaces/supervisor-platform-config-v1.md).
- **Hardware adapter:** the Hardware Service connects platform services to
  the selected backend. Direct commands and model-proposed actions both use
  Asteroid's action catalog and pass through Safety; a model cannot send
  arbitrary motor commands.

There are two different virtual workflows:

1. **`asteroid start` — virtual reference.** The CLI boots a QNX image in QEMU
   and starts Asteroid's reference services. It has no MuJoCo physics; joint
   and gripper values change immediately. Its camera source is the host webcam,
   which Asteroid transfers through the QNX Hardware Service for model
   observations.
2. **`make mujoco` — H1 integration test.** From a source checkout, Asteroid
   starts MuJoCo on the host and boots a separate QNX guest in QEMU. MuJoCo
   acts as the test hardware through a TCP adapter; the QNX Hardware Service
   remains the path between the simulator and Asteroid's Safety/action
   services. In this workflow, camera frames and robot state pass from MuJoCo
   through the QNX Hardware Service and observation client to the host model
   request. Model proposals return through the broker, QNX action services,
   Safety, and the hardware adapter. This test adapter is not a physical
   robot driver.

Microphone capture and speech output use the **host** microphone and speakers,
not devices attached to the QNX guest. The virtual-reference webcam is also
host-attached and is captured only when Asteroid requests an observation.
Physical QNX camera and audio drivers, a physical robot driver, and hardware
safety qualification are not implemented.

### QNX 8.0 implementation and verification

Asteroid contains QNX-targeted platform code, not just a QNX mention:

- [`cmake/toolchains/qnx-x86_64.cmake`](cmake/toolchains/qnx-x86_64.cmake)
  selects QNX `qcc`/`q++` and `gcc_ntox86_64` from an initialized QNX SDP.
- [`CMakePresets.json`](CMakePresets.json) defines the
  `qnx-x86_64-debug-ninja` cross-build preset.
- QNX-specific code: [native IPC](core/ipc/qnx/),
  [Supervisor](core/supervisor/),
  [Hardware Service](services/hardware/qnx/), and
  [Safety Service](services/safety/qnx/).
- `tools/asteroid-cli/src/asteroid_cli/main.py` invokes the QNX build, stages
  the deployment, and creates a QNX guest image through the SDK's
  `mkqnximage`.

The target demonstrated by this project is **QNX 8.0 x86_64 running in QEMU on
an Ubuntu host**, not a physical robot. The recorded QEMU checks include
Supervisor crash/heartbeat cleanup, graceful shutdown, and profile-compatible
wave/gripper actions with Safety enforcement. The test scope and limitations
are described in the [QNX virtual robot workflow](docs/development/virtual-robot.md).
The MuJoCo H1 fixture is a separate, optional simulator integration; it is not
the default virtual reference runtime.

To reproduce the QNX build and launch the virtual reference from a source
checkout, install Ubuntu build/QEMU tools and an authorized QNX SDP 8.0 for
x86_64. The QNX SDK is licensed separately and is not included in this source
repository:

```sh
sudo apt install build-essential cmake ninja-build qemu-system-x86 qemu-utils \
  openssh-client python3-tk libsecret-1-0 gnome-keyring libportaudio2 espeak-ng
source "$HOME/qnx800/qnxsdp-env.sh"
uv sync --project tools/asteroid-cli
uv run --project tools/asteroid-cli asteroid setup
uv run --project tools/asteroid-cli asteroid start
```

`asteroid start` builds/stages the QNX image on first run, boots it in QEMU, and
starts the virtual reference services. It opens the host Gemini credential
setup on first use. Save a key to enable Gemini; close the window without
saving to continue with direct actions only.

The source checkout's default profile uses the host webcam for `see`, `ask`,
and `listen` observations. Captures occur only when an observation is
requested. If you already built the QNX image before this camera capability
was added, stop that guest and rebuild it with
`asteroid image build --robot asteroid-dev` before restarting. Older Debian
installers also need to be rebuilt from this revision to include vision.

The lower-level cross-build can be run separately with
`cmake --preset qnx-x86_64-debug-ninja` and
`cmake --build --preset qnx-x86_64-debug-ninja`.

For a demonstration submission, record the QNX/QEMU reference actually running
and show the service/action output. Keep the video under three minutes, publish
it publicly on YouTube, and use only footage and audio you have rights to use.
This repository does not yet include a public demonstration video.

## First-time setup on Ubuntu

Asteroid Developer is the Linux desktop workspace for robot projects. The
current GUI supports project creation, inspection of the packaged virtual
profile and Safety policy, real profile validation, managed QNX/QEMU reference
startup, and catalog actions. The virtual reference has no humanoid physics.
See [Asteroid Developer development status](docs/development/asteroid-developer.md)
for implemented and pending workflow details.

For a concise install-and-run guide suitable for GitHub Release downloads, see
the [Asteroid Quickstart](QUICKSTART.md).

The Ubuntu x86_64 installer includes the Asteroid CLI and a prebuilt QNX/QEMU
reference image. You do not need the QNX SDK to use this packaged reference.
This `.deb` targets Ubuntu 24.04 amd64 with working KVM. It bundles Python
dependencies for system Python 3.12, 3.13, and 3.14; the Debian package
uses a native C++/Qt 6 desktop GUI; `python3-tk` remains required for the separate CLI credential wizard.
Other operating systems, CPU architectures, and Debian-family releases are not
validated by this package.
Download the `.deb`, open a terminal in its download directory, and install it:

```sh
sudo apt install ./asteroid_0.1.1_amd64.deb
asteroid setup
asteroid start
```

Replace the example package name with the version you downloaded. APT installs
the package's declared runtime dependencies as part of this command, including
QEMU, SSH, Qt/QML, the desktop credential manager, Tk for the CLI credential wizard, PortAudio, eSpeak NG, and
Asteroid's bundled Python libraries. `asteroid setup` checks the host tools, bundled image, AI registry, audio
software, and webcam library; it does not boot the guest or prove that a
microphone, webcam, or network connection is available.

On the first `asteroid start`, a masked Gemini setup window opens before QNX
boots. Enter the API key, optionally test the connection, and choose **Save key
securely**. The window closes after a successful save, and startup continues in
the terminal. The key is stored in the desktop's operating-system credential
manager, not in a project file or the QNX image. You may close the window
without saving; Asteroid then starts without Gemini, and direct catalog actions
remain available. `ask` and `listen` need a saved key and internet access; set
up Gemini later with `asteroid ai configure`. Successful `ask` and `listen`
results are spoken locally with eSpeak NG; Gemini ER returns text rather than
native spoken audio.

### Rebuild and reinstall

The packaged `.deb` contains the host CLI and a prebuilt QNX/QEMU reference
image. Editing the README or other documentation does not require a binary
rebuild. Changes to the host CLI, package dependencies, provider files, or
the packaged QNX services/image do require a new `.deb` if you want them in
the installed version. From the repository root, with the authorized QNX SDP
environment available, rebuild it with:

```sh
ASTEROID_QNX_REDISTRIBUTION_AUTHORIZED=yes tools/scripts/build-deb.sh
```

This writes `dist/asteroid_0.1.1_amd64.deb`. The release builder creates a
fresh virtual-reference QNX image; it does not include the separate MuJoCo
fixture. It requires the QNX SDK and valid rights to redistribute the QNX
components.
The release build must use Ubuntu 24.04's Qt 6.4 development libraries so the
native Developer app runs on the documented target. The build script rejects
newer Qt symbols in the resulting binary.

To reinstall that package later, run this from the repository root:

```sh
sudo apt install --reinstall ./dist/asteroid_0.1.1_amd64.deb
```

For source-checkout development, `asteroid start` builds its QNX image on the
first run and reuses it afterward. After changing QNX services, profiles, or
other image contents, stop the guest and explicitly rebuild its image, for
example:

```sh
source "$HOME/qnx800/qnxsdp-env.sh"
uv run --project tools/asteroid-cli asteroid robot stop asteroid-dev
uv run --project tools/asteroid-cli asteroid image build --robot asteroid-dev
```

For the H1/MuJoCo test image, use the same explicit image-build command with
`--robot h1-dev`, then run `make mujoco`. Rebuilding a `.deb` and rebuilding
the source-checkout QEMU image are separate operations.

On later starts, Asteroid detects the saved key and asks whether you want to
update it; the default is **No**. You can also open the setup window manually
with `asteroid ai configure`. `asteroid ai status` reports whether a key exists
without printing it.

At the `asteroid>` prompt, use:

```text
help
actions
status
wave
open
close
humanoid.wave {"repetitions":1}
humanoid.arms.raise {}
ask wave once
quit
```

`help` explains the prompt commands. `actions` lists the active profile's
action IDs, descriptions, and argument schemas. To invoke any listed action,
enter its ID followed by a JSON object; for example,
`humanoid.wave {"repetitions":2}`. You can also use
`action humanoid.wave {"repetitions":2}`. The familiar `wave`, `open`, and
`close` commands are shortcuts for the corresponding catalog actions. An
action ID without its required JSON arguments is not a complete command.

`ask` sends an instruction to Gemini, which proposes an available high-level
Asteroid action. It does not send arbitrary motor commands. The packaged
virtual reference has no humanoid physics, balance controller, real sensors, or
physical actuators; its joint and gripper state changes are immediate.

### Credential setup troubleshooting

Asteroid stores credentials only in supported operating-system keyrings; it
will not fall back to a plaintext file. On Ubuntu, run Asteroid as your normal
desktop user inside the logged-in graphical session, not with `sudo`. A
Secret-Service provider such as GNOME Keyring must be installed, running, and
unlocked. If your desktop does not provide one, install the suggested packages:

```sh
sudo apt install libsecret-1-0 gnome-keyring
```

The installer includes the Python microphone package, PortAudio, and eSpeak NG
so the built-in `listen` command has its software dependencies without installing
extras. A host microphone is still required. Then log out and back in so the
desktop credential service starts, and check again with `asteroid ai status`. For a source checkout, install
`libsecret-1-0` and `gnome-keyring` if they are missing. If you saw “No
supported operating-system credential backend is active,” install the updated
Asteroid package; older builds may reject the desktop's secure chained keyring
backend. File-based keyrings are intentionally rejected.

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
```

The plain QNX build includes Asteroid's virtual-reference Hardware Service but
omits the MuJoCo-only test adapter. QEMU test-image builds enable that adapter
only for the H1 fixture; the host simulator and its model assets are never
staged into the QNX image. To stage an H1 test image manually, enable the
adapter and pass its profile and Safety policy:

```sh
cmake --preset qnx-x86_64-debug \
  -DASTEROID_ENABLE_MUJOCO_TEST_ADAPTER=ON
cmake --build --preset qnx-x86_64-debug
tools/scripts/stage-qnx-deployment.sh build/qnx-x86_64-debug \
  /tmp/asteroid-qnx-test \
  testing/mujoco/asteroidbot/robot_profile.json \
  testing/mujoco/asteroidbot/safety_policy.conf
tar -C /tmp/asteroid-qnx-test -czf /tmp/asteroid-qnx-test.tar.gz .
```

The staging script creates the QNX filesystem tree under
`/tmp/asteroid-qnx-test`, including `/data/asteroid/bin`, the test-profile
services, and `/etc/asteroid` configuration. Transfer that tree to the QNX
guest and extract it at `/` as root. Launch credentialed services from
`/data/asteroid/bin`; the configured non-root identities need searchable
parent directories to execute their binaries.

The selected pair is checked by `asteroid-profile validate` before packaging
and replaces the selected test profile files under `/etc/asteroid`.

```sh
# On QNX, after transferring the test deployment to /data/home/root:
tar -xzf /data/home/root/asteroid-qnx-test.tar.gz -C /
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

## QNX hardware service and simulator test adapter

These low-level instructions apply only to the QEMU test image built with
`ASTEROID_ENABLE_MUJOCO_TEST_ADAPTER=ON`. For the managed full-stack workflow,
use the one-command H1 + MuJoCo test above; it starts the QNX services, simulator
bridge, and observation service together. If starting QNX services manually,
first ensure a compatible simulator bridge is listening at the configured
host and port. The staged test deployment includes `identities.conf` and
`safety_policy.conf` in `/etc/asteroid`.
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
is currently the only implemented QNX adapter and is test-only; physical
hardware adapter IDs and drivers are not implemented.

The QEMU development manager identity can use `asteroid_hardware_probe` to verify
capabilities, joint feedback, and gripper state. Use `status` and `stop` in the
Supervisor shell for service management. The hardware service contract is in
[`docs/interfaces/hardware-qnx-ipc-v1.md`](docs/interfaces/hardware-qnx-ipc-v1.md).

For test-only host inspection of the simulator protocol, explicitly enable the
MuJoCo adapter before building its probe:

```sh
cmake --preset host-debug -DASTEROID_ENABLE_MUJOCO_TEST_ADAPTER=ON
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
The QNX service is named `asteroid-safety`; it loads the selected robot's
`/etc/asteroid/safety_policy.conf`, checks the caller's `motion.request`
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

Decision 0009 defines the platform-owned action model. The current QNX action
services expose wave and bounded gripper opening for the H1 MuJoCo and
Asteroid virtual-reference profiles. They accept only high-level arguments and
route every motion request through Safety. The checked-in Safety policies
remain fail-closed; temporary permissive policies are only for QEMU reference
tests, not physical hardware support.

The QNX CLI exposes the active profile-compatible catalog and action goal
status. After adding the action services to `/etc/asteroid/services.conf`, use
the host CLI to inspect the running robot's actions:

```sh
asteroid robot actions <virtual-robot-id>
```

See the [built-in action interface](docs/interfaces/humanoid-action-api-v1.md)
for service configuration, argument bounds, and the current QNX/QEMU validation
results.

For an interactive H1 + MuJoCo test from the source checkout, install the
authorized QNX SDP 8.0 and `uv`, then run this single command from the repo
root:

```sh
make mujoco
```

On first run, Asteroid creates its isolated H1 profile and SSH key, builds the
QNX/QEMU image, boots the guest, and starts MuJoCo plus Asteroid's observation
adapter as managed background processes. The same terminal then opens the Asteroid
action prompt. `quit` or Ctrl-C stops the services; Asteroid also stops the
QNX guest if this command started it. Later runs reuse the generated image.
Use `asteroid test mujoco <robot-id>` to select another isolated workspace.

At the prompt, `help` and `actions` show available actions; `wave`, `open`,
`close`, and `ask <instruction>` exercise the connection. In this MuJoCo
session, `ask` receives the camera frame and state through the QNX Hardware
Service before sending them to Gemini with the task request, and `see` asks
Gemini to describe the view without dispatching motion. The default
`asteroid start` profile also provides `see`; Asteroid captures the host webcam
on demand, transfers the PNG to QNX over the pinned SSH session, and then reads
it back through the permission-checked QNX Hardware Service. `ask` and `listen`
include the image when the active profile provides `camera.frame@1`. A working
host webcam, Gemini credential, and internet access are needed for visual
requests. This is a QEMU simulation-only workflow;
its temporary permissive policy must never be used on physical hardware. See
the [virtual robot workflow](docs/development/virtual-robot.md).

## Replaceable model providers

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

On the first `asteroid start`, Asteroid offers the masked setup window before
booting QNX. Saving a Gemini key enables `ask` and `listen`; closing the
window without saving still allows the direct-action reference to start. On
later starts, Asteroid asks whether you want to update the saved key; the
default is to keep it. `asteroid ai configure` remains available to open the
setup window manually, and `asteroid ai status` reports only whether a
credential exists. If secure OS credential storage is unavailable or locked,
setup fails rather than falling back to plaintext. Rotate any API key pasted
into a chat or other shared system before configuring it.

To bind a request to the robot's live built-in action catalog and dispatch a
goal after reviewing provider output:

```sh
./tools/asteroid_task_broker.py ./task-request.json --profile unitree.h1.reference \
  --profile-config testing/mujoco/asteroidbot/robot_profile.json
./tools/asteroid_task_broker.py ./task-request.json --profile unitree.h1.reference \
  --profile-config testing/mujoco/asteroidbot/robot_profile.json --dispatch
```

The broker needs `asteroid_actionctl` to reach the target QNX action services.
For an SSH-connected QNX guest, configure `ASTEROID_QNX_HOST` and use the
included device wrapper:

```sh
export ASTEROID_QNX_HOST=root@192.0.2.10
./tools/asteroid_task_broker.py ./task-request.json \
  --profile unitree.h1.reference \
  --profile-config testing/mujoco/asteroidbot/robot_profile.json \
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
Successful credential storage does not by itself validate end-to-end live
inference; the setup window's connection test checks provider connectivity.

The provider returns a structured action ID and arguments. Asteroid checks
them against the active profile's built-in catalog and rejects actuator-level
fields; the platform action service retains execution, and all motion remains
Safety-validated. The VLA provider protocol is in
[`docs/interfaces/vla-provider-api-v1.md`](docs/interfaces/vla-provider-api-v1.md).
No model weights or hosted provider are bundled. The host-side task broker connects proposals to the live action catalog.
Observation capture is available through the loopback service; physical QNX
camera drivers and standard QNX broker transport remain under development.

## Robot profile and Safety configuration

When porting Asteroid to a simulated robot, keep its capability profile and
Safety policy together and validate their joint ordering before launching the
bridge:

```sh
./tools/asteroid-profile validate \
  --profile testing/mujoco/asteroidbot/robot_profile.json \
  --safety-policy testing/mujoco/asteroidbot/safety_policy.conf
```

The command checks the platform profile schema, capability declarations,
joint list, per-joint Safety limits, optional gripper declaration, and
fail-safe settings. It is hardware-adapter independent; the MuJoCo fixture
validates its own model-specific settings when it loads the model. Physical
adapters require their own hardware-level validation; this command does not
certify them.

## Ubuntu installer and platform image provisioning

See [First-time setup on Ubuntu](#first-time-setup-on-ubuntu) for installing and
running the packaged reference image. The package includes the host CLI, Gemini provider registry, required Python
modules, audio runtime dependencies, and prebuilt QNX/QEMU image; the QNX SDK
is only needed to build images from source.

### Downloading Asteroid without cloning the repository

Yes. Publish the installer as an asset on a GitHub Release. The repository is
public at <https://github.com/AIApostle/asteroid->, but the generated `.deb` is
under the ignored `dist/` directory and is not automatically uploaded when
source code is pushed. A maintainer with authorized QNX redistribution rights
can build the package with `tools/scripts/build-deb.sh`, create a release (for
example, tag `v0.1.1`), and attach `dist/asteroid_0.1.1_amd64.deb` to it. Include
a SHA-256 checksum and release notes; do not commit generated VM state, SSH
keys, or credentials.

After publishing, link the release from this README and give users the asset
download URL. They can install it without Git:

```sh
sudo apt install ./asteroid_0.1.1_amd64.deb
asteroid setup
asteroid start
```

The repository's visibility does not grant permission to redistribute QNX
components. Confirm the applicable QNX license and redistribution
authorization before uploading any package that contains the QNX image.

The packaged QNX runtime requires hardware virtualization with readable and
writable `/dev/kvm`. Run `asteroid setup` to check availability. If your account
lacks access, add it to the `kvm` group (`sudo usermod -aG kvm "$USER"`) and log
out and back in before starting Asteroid.

The package builder is `tools/scripts/build-deb.sh`. It requires an installed
QNX SDP 8.0, an initialized QNX environment, and explicit QNX redistribution
authorization; it refuses to include local SSH identities or pre-generated
guest host keys. The SDK and license keys are not installed on end-user
machines. QEMU remains a virtual development/test target, not the OS image for
a physical robot; hardware vendors still need a supported BSP and hardware
qualification. See the [virtual robot workflow](docs/development/virtual-robot.md).

Run the host-side contract check with:

```sh
ctest --test-dir build/host-debug --output-on-failure
```

## Separate MuJoCo test fixture

MuJoCo is a development fixture, not an Asteroid runtime component. Its models,
bridge, observation service, and test-only QNX adapter source are isolated in
[`testing/mujoco/`](testing/mujoco/). The default Asteroid build omits the
simulator adapter and MuJoCo-specific QNX Hardware Service. It includes the
separate virtual-reference Hardware Service. The QNX/QEMU image builder enables
the MuJoCo adapter only for the H1 test image.

The single-command test workflow automatically builds and boots the H1 QNX
image, starts the fixture and observation adapter in the background, and opens
the Asteroid prompt:

```sh
make mujoco
```

The test command owns simulator, observation-adapter, and session lifecycle.

The test fixture is not installed on a physical robot and its permissive
simulation policy must never be used on hardware. See the
[virtual robot workflow](docs/development/virtual-robot.md) and the
[simulator wire contract](docs/interfaces/simulator-wire-v1.md).
