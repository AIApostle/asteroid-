# Local QNX virtual humanoid

The host-side `asteroid` CLI builds the QNX target, stages the Asteroid
deployment into an isolated QNX SDP image workspace, and manages named QEMU
guests. It uses the installed QNX SDP 8.0 `mkqnximage` utility. It does not
modify the SDK's existing `images/qemu` workspace or image.

## Installable Ubuntu reference runtime

The x86_64 Debian package installs the CLI and a prebuilt QNX/QEMU virtual
reference image. End users do not need QNX SDP to run the bundled reference
runtime. The host must provide working KVM access (`/dev/kvm` readable and
writable by the user); QNX's SSH service crashes under software emulation.
`asteroid setup` reports whether KVM is available, and `asteroid start` stops
with guidance if it is not. On Ubuntu, add the user to the `kvm` group and log
out and back in if needed:

```sh
sudo apt install ./asteroid_<version>_amd64.deb
asteroid start
```

The package targets amd64 Debian/Ubuntu hosts with Python 3.12 or newer; the
supported end-user target is Ubuntu 24.04+ amd64 with working KVM. Other
operating systems, CPU architectures, and Debian-family releases are not
validated. APT installs the declared runtime dependencies during package
installation, including the Tk GUI, Secret Service/keyring, microphone/
PortAudio, eSpeak NG, QEMU, and SSH. `asteroid setup` checks the software
runtime; a real host microphone, internet access, and an unlocked desktop
credential service depend on the machine and user session.

On first `asteroid start`, the desktop Gemini setup window opens before the
QNX guest boots. Save a key to enable Gemini, or close the window without
saving to start without Gemini. Direct action commands remain available;
`ask` and `listen` report that a key is required until configured. On later
starts, Asteroid asks whether to replace the saved key.
`asteroid ai configure` remains available to open the setup window manually.

For example, if needed, run `sudo usermod -aG kvm "$USER"` before logging out
and back in.

`asteroid start` creates a private per-user workspace under
`~/.local/share/asteroid/robots/asteroid-dev/`, makes a writable VM overlay,
and provisions a unique SSH key and QNX host key through the local QEMU serial
console. The package image contains no shared SSH identity. `asteroid ai
configure` stores the Gemini key in the host credential manager; it is not
copied into the QNX guest. Saving the key closes the setup window and returns
control to the terminal startup flow. The reference profile has no humanoid
physics and does not control physical hardware.

After a package upgrade that changes the bundled QNX image, quit any running
Asteroid session and run `asteroid start` again. Asteroid keeps the previous
per-user QNX image in an `image/output.previous-*` directory and creates a new
overlay from the updated image; the robot profile and host SSH identity remain
in the normal workspace.

The release package is built by a maintainer with authorized QNX SDP 8.0
redistribution rights:

```sh
source "$HOME/qnx800/qnxsdp-env.sh"
ASTEROID_QNX_REDISTRIBUTION_AUTHORIZED=yes tools/scripts/build-deb.sh
```

The builder creates a clean `--ssh-ident=none --sshd-pregen=no` image and
refuses to package local SSH identities or pre-generated host keys. The QNX SDK and license keys are not included in the end-user package.
Advanced image rebuilds/customizations require both an Asteroid source checkout
and a separately installed QNX SDP.

## Developer checkout workflow

The commands below are for working from the Asteroid repository and building
custom QNX images with the local SDK.

## No-MuJoCo reference session

This is the shortest path from a fresh supported Ubuntu host to Asteroid's
interactive virtual-reference CLI.

### 1. Install host tools and QNX

Install CMake, Ninja, QEMU, OpenSSH, Tk, Secret Service, PortAudio, eSpeak NG,
and `uv` if not already present. On Ubuntu, the system packages are:

```sh
sudo apt update
sudo apt install -y cmake ninja-build qemu-system-x86 qemu-utils openssh-client \
  python3-tk libsecret-1-0 gnome-keyring libportaudio2 espeak-ng
```

Install `uv` using its official installation instructions if the command is
missing. Install and license QNX SDP 8.0 for x86_64 separately; QNX is not
bundled with Asteroid and cannot be installed by these commands.

### 2. Install Asteroid's host CLI and check prerequisites

Run these commands from the Asteroid repository root:

```sh
source "$HOME/qnx800/qnxsdp-env.sh"
uv sync --project tools/asteroid-cli --group dev
```

Check the setup before starting:

```sh
uv run --project tools/asteroid-cli asteroid setup
```

The check requires CMake, Ninja, QEMU (`qemu-system-x86_64` and `qemu-img`),
OpenSSH, `uv`, and an initialized QNX 8.0 environment. QEMU networking must be
configured as required by the installed SDK.

### 3. Configure Gemini (when using AI commands)

To use natural-language `ask` commands, configure the Gemini credential on the
host. This opens the setup window; enter the key there, not in the shell:

```sh
uv run --project tools/asteroid-cli asteroid ai configure
uv run --project tools/asteroid-cli asteroid ai status
```

The status command reports whether a key is configured; it does not display
the key. The credential stays in the host OS credential manager and is not
copied into the QNX image. You can close the setup window without saving and
continue with direct catalog actions. The provider SDK is included in the
project dependencies; a key and internet access are runtime requirements only
for `ask` and `listen`.

### 4. Start and use Asteroid

Start the reference system:

```sh
uv run --project tools/asteroid-cli asteroid start
```

On first run, Asteroid generates a development SSH key, builds the QNX image,
boots it in QEMU, starts the Hardware/Safety/action services, and opens the
interactive CLI. Later runs reuse the generated workspace and image. Keep the
ignored directory `build/asteroid/robots/asteroid-dev/` private; it contains
the generated SSH private key and VM state.

At the `asteroid>` prompt, try:

```text
help
actions
status
wave
open
close
humanoid.wave {"repetitions":2}
humanoid.arms.raise {}
ask wave once
quit
```

`help` describes each command. `actions` lists profile-supported action IDs,
descriptions, and argument schemas. Invoke an action by entering its catalog ID
and a JSON object, or `action <id> <JSON object>`; for example,
`humanoid.wave {"repetitions":2}`. The shorter `wave`, `open`, and `close`
commands call the same built-in actions. `ask` and `listen` require a configured
Gemini key and internet access. `quit` stops the Asteroid services and QEMU
guest started by this session.

This QNX guest uses `asteroid.virtual.reference`, not MuJoCo or a physical
hardware adapter. It accepts Safety-approved commands and updates its joint
and single gripper state immediately; it has no physics, walking, balance,
on-robot microphone or speaker, or physical actuators. The profile includes
two-leg and two-arm reference joint names, but only one gripper is currently
commandable. It is an integration/test fixture, not a complete humanoid
runtime or hardware qualification.

### Built-in voice input on the host

Voice capture requires a host microphone; voice output uses local eSpeak NG.
Gemini ER returns text, not generated speech. The Debian package installs all
software audio dependencies. For a source checkout, install the native runtime
packages and Python dependencies as shown in step 1 and step 2 above.

```sh
uv sync --project tools/asteroid-cli --group dev
```

Start Asteroid as in step 4, then type `listen` at the prompt. Press Enter to
begin recording and Enter again to finish (up to 30 seconds). This records
from the **host** microphone, sends the audio to Gemini Live, then speaks a
short confirmation through the host's speakers. It is not the robot's
microphone/speaker stack. Voice can be unused, but its software dependencies
are included and installed with the package. Typed `ask` results are spoken
through the same local eSpeak NG voice; Gemini itself returns text, not audio.

QNX SDP is licensed and is not included in the repository or a public Asteroid
package. Developers must install an authorized local QNX SDP 8.0 and QEMU
environment. Asteroid builds and stages its own QNX guest image from that SDK.

### Stop or inspect a session

Normally `quit` stops the services and guest automatically. To stop the named
guest manually from another terminal, source the QNX environment in that
terminal first:

```sh
source "$HOME/qnx800/qnxsdp-env.sh"
uv run --project tools/asteroid-cli asteroid robot stop asteroid-dev
```

To inspect QEMU's serial log after a failed or completed run:

```sh
uv run --project tools/asteroid-cli asteroid robot logs asteroid-dev
```

## Host requirements

- Ubuntu with CMake, Ninja, QEMU (`qemu-system-x86_64`, `qemu-img`), OpenSSH,
  and `uv`.
- QNX SDP 8.0 for x86_64.
- A local SSH key pair. The public key is provisioned in the virtual guest;
  the private key stays on the host.
- QEMU networking configured as required by the installed QNX SDK. The QNX
  `mkqnximage` QEMU runner uses its configured bridge/network.

Initialize QNX and install the CLI environment:

```sh
source "$HOME/qnx800/qnxsdp-env.sh"
uv sync --project tools/asteroid-cli --group dev
uv run --project tools/asteroid-cli asteroid setup
```

To use the separate MuJoCo integration fixture instead, create a robot from
the test fixture's profile and matching Safety policy, then build its isolated
QNX/QEMU image:

```sh
uv run --project tools/asteroid-cli asteroid robot create h1-dev \
  --profile testing/mujoco/asteroidbot/robot_profile.json \
  --safety-policy testing/mujoco/asteroidbot/safety_policy.conf \
  --ssh-public-key "$HOME/.ssh/id_ed25519.pub"
uv run --project tools/asteroid-cli asteroid image build --robot h1-dev
```

`robot create` validates the profile/policy pair and records configuration
under the ignored `build/asteroid/robots/h1-dev` directory. Image building
cross-compiles the QNX targets, stages the install tree, and creates a QNX
QEMU disk image containing `/data/asteroid` and `/etc/asteroid`. The image
metadata records the source revision, target, robot ID, and profile ID. SDK
image inputs, generated images, and private SSH keys are not committed.
Existing ignored robot configurations that still reference the former
`simulation/asteroidbot/` paths resolve to the moved fixture files without
rewriting the saved configuration.
The image build enables the optional MuJoCo test adapter and includes the
test-only H1 profile and policy. It does not include MuJoCo, its host-side
bridge, or the observation service.

Boot and inspect the guest:

```sh
uv run --project tools/asteroid-cli asteroid robot boot h1-dev
uv run --project tools/asteroid-cli asteroid robot status h1-dev
uv run --project tools/asteroid-cli asteroid robot stop h1-dev
```

The CLI matches the QEMU image's configured MAC address against the host
neighbor table; it does not hardcode a VM IP or depend on the SDK's optional
`arp` utility. Before SSH, it compares the guest's scanned Ed25519 host key
against the public key embedded in that isolated image, then stores a
per-robot `known_hosts` entry and uses strict host key checking. `robot status`
checks SSH and the built-in Action API catalog. The image currently contains
the services but does not auto-start them; this status check reports that
honestly.
A multi-service Supervisor and a versioned service-config format are
implemented and have been exercised in QEMU against the host MuJoCo bridge.
An optional root guardian prototype and QNX crash/shutdown smoke test are
packaged and passed in the isolated QNX 8.0 x86_64 QEMU guest. It covers
Supervisor crash cleanup, heartbeat-timeout cleanup for a stopped Supervisor,
and graceful shutdown. This validates process-group behavior, not physical
safety. The image still does not auto-start services. The interactive control
command starts the platform services for its session; boot-time service
integration remains pending. See the
[Supervisor configuration interface](../interfaces/supervisor-platform-config-v1.md).

The built-in action CLI and action services cross-build with the QNX SDP 8.0
toolchain. The H1 QEMU runtime exposed wave and gripper in the action catalog,
rejected wave under the default E-stop policy, and completed a bounded gripper
action under a temporary simulation-only policy. The image does not auto-start
services, and these checks do not validate physical hardware.

## One-command H1 + MuJoCo test

After installing and licensing QNX SDP 8.0 for x86_64 and installing `uv`, run
this from the repository root:

```sh
make mujoco
```

The command initializes the default `h1-dev` workspace if needed, builds the
QNX/QEMU image on first use, boots the guest, starts the host MuJoCo bridge and
Asteroid observation adapter in the background, and opens the Asteroid action prompt in
the current terminal. `uv run` installs/synchronizes the fixture dependencies
on first use. Use `help`, `actions`, `wave`, `open`, `close`, `see`, or
`ask <instruction>` at the prompt. Both `ask` and `listen` send the latest
QNX Hardware Service camera image to Gemini; `see` requests a visual description and
cannot dispatch robot motion. `ask` requires a Gemini credential; direct
actions do not. The default `asteroid start` profile captures the host webcam
on demand and transfers each PNG frame through the QNX Hardware Service. Its
`see`, `ask`, and `listen` commands require a working host webcam, Gemini
credentials, and network access for model requests.

Enter `quit` or press Ctrl-C to stop the managed processes. The QNX guest is
stopped automatically if this command started it; a guest that was already
running is left running. The generated workspace and QNX image are reused on
later runs. If `h1-dev` already belongs to a different profile, choose another
ID, for example `asteroid test mujoco h1-mujoco`.

The QNX Hardware Service connects to the host MuJoCo bridge over TCP port 7777.
Camera frames and state pass through the QNX Hardware Service and Asteroid's
observation client before reaching the broker; the host HTTP endpoint listens
only on `127.0.0.1:7780`. Motion uses a temporary
permissive policy in this QEMU test session only; it must never be used on
physical hardware. Live Gemini inference remains unverified.

QEMU serial-console output is available with:

```sh
uv run --project tools/asteroid-cli asteroid robot logs h1-dev
```

Reset rebuilds the isolated image and discards changes made to that robot's
guest disk. It requires explicit confirmation:

```sh
uv run --project tools/asteroid-cli asteroid robot reset h1-dev --yes
```

The reset only operates within that named project workspace. It does not
delete or rewrite the installed QNX SDK or any image outside
`build/asteroid/robots/<robot-id>`.

## Current boundaries

- The bundled production-style H1 Safety policy remains fail-closed. A valid
  QEMU image is not permission to enable physical motion.
- Image creation and the QNX cross-build are not proof that the guest boots or
  that services start. Run QEMU integration tests before making those claims.
- This tooling targets the H1 simulation profile first. A physical humanoid
  needs a supported hardware adapter, robot-specific limits, emergency-stop
  integration, hardware-in-the-loop tests, and vendor/system safety review.
- VLA inference remains a host/companion-side provider boundary. Gemini
  credentials are stored in the host OS credential manager, never in the
  provider registry or QNX image.
