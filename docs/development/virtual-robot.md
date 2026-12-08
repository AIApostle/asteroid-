# Local QNX virtual humanoid

The host-side `asteroid` CLI builds the QNX target, stages the Asteroid
deployment into an isolated QNX SDP image workspace, and manages named QEMU
guests. It uses the installed QNX SDP 8.0 `mkqnximage` utility. It does not
modify the SDK's existing `images/qemu` workspace or image.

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

Create a robot profile and its matching Safety policy, then build the image:

```sh
uv run --project tools/asteroid-cli asteroid robot create h1-dev \
  --profile simulation/asteroidbot/robot_profile.json \
  --safety-policy simulation/asteroidbot/safety_policy.conf \
  --ssh-public-key "$HOME/.ssh/id_ed25519.pub"
uv run --project tools/asteroid-cli asteroid image build --robot h1-dev
```

`robot create` validates the profile/policy pair and records configuration
under the ignored `build/asteroid/robots/h1-dev` directory. Image building
cross-compiles the QNX targets, stages the install tree, and creates a QNX
QEMU disk image containing `/data/asteroid` and `/etc/asteroid`. The image
metadata records the source revision, target, robot ID, and profile ID. SDK
image inputs, generated images, and private SSH keys are not committed.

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
safety. The image still does not auto-start services; QNX boot integration and
CLI start/stop controls remain pending. See the
[Supervisor configuration interface](../interfaces/supervisor-platform-config-v1.md).

The built-in action CLI and action services cross-build with the QNX SDP 8.0
toolchain. The H1 QEMU runtime exposed wave and gripper in the action catalog,
rejected wave under the default E-stop policy, and completed a bounded gripper
action under a temporary simulation-only policy. The image does not auto-start
services, and these checks do not validate physical hardware.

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
