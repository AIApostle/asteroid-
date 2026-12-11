# Asteroid 0.1.1 Quickstart

Asteroid is an early-stage robotics platform. This installer runs its QNX
virtual reference in QEMU; it does not control physical robot hardware.

## Requirements

- Ubuntu 24.04, amd64
- Hardware virtualization available to your user through `/dev/kvm`
- Internet access to download the package and its system dependencies

You do not need to clone the repository or install the QNX SDK to use this
packaged reference.

## Install

Download `asteroid_0.1.1_amd64.deb` from the GitHub Release, open a terminal in
the download folder, and install it with APT:

```sh
cd ~/Downloads
sudo apt install ./asteroid_0.1.1_amd64.deb
```

APT installs the package's declared dependencies. Then run Asteroid as your
normal logged-in desktop user, not with `sudo`:

```sh
asteroid setup
asteroid start
```

The package also installs **Asteroid Developer** in the application launcher.
Open it there, or run `asteroid-developer`, to create a robot project, inspect
its configuration, validate its profile and Safety policy, and manage the
QNX/QEMU virtual reference from the GUI. The existing `asteroid` CLI remains
available for advanced workflows.

Installer SHA-256:

```text
c6ff83e4a7516b4f629d92d55e338e998edcbd6895452a73808e7fd5fa160465
```

This rebuilt package includes the webcam vision integration described below.

`asteroid setup` checks the host prerequisites. On first start, a secure
Gemini setup window appears. Save a key to enable `ask` and `listen`; close the
window without saving to start with direct actions only. The key is stored in
the desktop credential manager and is not copied into the QNX guest.

## Try it

At the `asteroid>` prompt:

```text
help
actions
status
see
wave
open
close
ask wave once
quit
```

Direct actions such as `wave`, `open`, and `close` do not require a Gemini key.
`ask` requires a saved key and internet access. `listen` also requires a host
microphone; speech output uses the host speakers. `see` uses the host webcam
and asks Gemini to describe the view without moving. Asteroid transfers the
webcam frame through QNX's Hardware Service before it reaches Gemini. Use
`quit` to end the session and stop the QEMU guest started by Asteroid.

## What this installer includes

The package contains the Asteroid host CLI and a prebuilt QNX x86_64 reference
image. Asteroid starts QNX in QEMU and manages its platform services. This
reference has no MuJoCo physics, balance controller, or physical actuators;
joint and gripper state changes are immediate. Its camera source is the host
webcam. The separate H1
MuJoCo integration test is for source-checkout developers and is not included
in this installer.

For details, troubleshooting, and developer workflows, see the
[project README](https://github.com/AIApostle/asteroid-#readme) and
[virtual robot documentation](https://github.com/AIApostle/asteroid-/blob/main/docs/development/virtual-robot.md).
