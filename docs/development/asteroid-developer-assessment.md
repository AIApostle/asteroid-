# Asteroid Developer implementation assessment

**Checkpoint:** 2026-12-11. The GUI brief is a new host product surface; QNX
runtime and Safety boundaries remain the platform authority.

| Area | Current repository | Developer work |
| --- | --- | --- |
| Desktop UI | Tk credential wizard only | Add a Tk workspace and launcher; reuse the packaged Python runtime. |
| Projects | Isolated virtual robot `robot.json` for CLI | Add persistent developer project metadata linked to existing profiles and policies. |
| Configuration | Versioned robot profile and Safety policy, `asteroid-profile validate` | Show actual compute, joints, declared sensors, adapter, and policy limits; validate with existing tool. |
| Build and deploy | CMake/QNX image build, QEMU boot, pinned SSH, service supervision in CLI | Expose these through a GUI backend with real progress and failure state. Packaged reference has a prebuilt image; building new QNX images requires an authorized SDP. |
| Simulation | Separate MuJoCo H1 fixture and test-only TCP adapter | Preserve this separation; package and manage the fixture before promising a one-click H1 demo. |
| Intelligence | Gemini provider and credential wizard | A deterministic local demo selector now maps a few fixed phrases to advertised catalog actions; it is not a VLA model. |
| Monitoring | QNX probes, observation client, logs | Read through Asteroid interfaces, then present actual state in GUI. |
| Packaging | `.deb` includes CLI, QNX reference image, profiles, Python dependencies | Add desktop launcher, GUI entry point, and icon. Reassess MuJoCo assets and QNX redistribution rights before packaging an H1 demo. |

The first increment implements project persistence, configuration inspection,
real profile validation, and the desktop shell. Build, deploy, simulation,
monitoring, and Safety demonstration remain follow-on increments until each
can report observed runtime state. The current virtual reference changes joint
state immediately and has no physics; it cannot satisfy the requested visible
simulated movement on its own.
