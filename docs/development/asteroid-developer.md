# Asteroid Developer (Qt host application)

Asteroid Developer is the Linux host application. It does not execute inside
QNX. It uses the packaged Asteroid profile, Safety policy, virtual target, and
existing CLI session for the operations currently wired into the GUI.

## Run from a source checkout

```sh
cmake -S tools/asteroid-developer -B build/asteroid-developer
cmake --build build/asteroid-developer --parallel
ASTEROID_ROOT="$PWD" build/asteroid-developer/asteroid-developer
```

After building, the source checkout can also use `uv run --project tools/asteroid-cli asteroid
developer`. The host build needs Qt 6 Base, Declarative, and Quick Controls development packages. The Debian package installs a launcher named **Asteroid Developer**
and the `asteroid-developer` command. The package must be rebuilt after changing
the GUI or packaging files.

## Implemented workflow

1. Create a humanoid simulation project. Metadata is stored in
   `$XDG_DATA_HOME/asteroid/developer/projects/` (or
   `~/.local/share/asteroid/developer/projects/`).
2. Inspect the selected Asteroid robot profile and Safety policy. Those files,
   rather than the project metadata, own capability and limit definitions.
3. Open **Validate** to run the existing `asteroid-profile validate` command.
4. Open **Deploy** to start the existing packaged QNX/QEMU virtual reference.
   The session is reported online only after Asteroid prints its ready state.
5. Use **Playground** for wave and gripper commands. The deterministic local
   demo selector recognizes four fixed phrases, requires no API key, and only
   selects an action advertised by the active runtime. It is not a VLA model.
   Commands enter the existing
   Asteroid CLI, action services, and Safety path. **Monitor**, **Logs**, and
   **Target** show the managed session output. **Stop Virtual Robot** sends
   controlled shutdown; closing the application does the same.

This virtual reference has immediate joint state changes and no humanoid
physics. The packaged application does not yet contain the separate MuJoCo H1
fixture, an actual local VLA model, editable actuator configuration,
target image building, detailed telemetry, or a Safety rejection control.
These views say so and must not be presented as completed capabilities.

The source checkout's QNX image build remains the existing `asteroid image
build` pipeline. QNX SDP and redistribution authorization remain separate
requirements; the GUI does not silently modify the SDK or physical targets.
