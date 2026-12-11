# Asteroid Developer Qt migration inventory

**Checkpoint:** 2026-12-11. The C++/Qt application replaces the Tk desktop
surface. Existing QNX runtime and host CLI paths remain authoritative.

| Feature | Existing implementation | Migration |
| --- | --- | --- |
| Projects | Python `developer_projects.py`, JSON in XDG state | C++ Qt manager reads and writes the same schema and directory. |
| GUI | Python `developer.py` with Tk, desktop launcher script | Qt Quick/QML views with C++ backend and native executable. |
| Demo tasks | Python fixed phrase selector | C++ selector validates against advertised action IDs; CLI still owns dispatch and Safety. |
| QEMU launch/stop | `asteroid start` / `robot_control`, guest stop in `main.py` | Qt `QProcess` manages the existing CLI session asynchronously. |
| QNX boot/readiness | CLI image provision, QEMU PID, guest SSH, action catalog | Preserve CLI implementation; GUI reports online only after ready and catalog output. |
| Build/deployment | CMake/QNX preset, image builder, QEMU and SSH in CLI | Qt will invoke the existing build and deployment commands, with observed completion. No QNX toolchain rewrite. |
| Simulator | Separate MuJoCo H1 test fixture and bridge | Preserve fixture boundary; packaged GUI cannot claim H1 simulation until fixture and QNX test image are packaged. |
| Networking | Pinned guest SSH, host observation endpoint | Preserve CLI/host services; GUI does not bypass Asteroid for telemetry. |
| Logs | CLI/Supervisor output and service log files | QProcess output displayed in the Qt Logs/Target views. |
| Packaging | `.deb` bundles Python CLI and QNX image | Add native Qt binary and Qt/QML runtime dependencies; keep Python CLI as backend tooling. |
| Tests | Python host tests and QNX virtual checks | Add C++ project/session checks and a Qt desktop smoke check where available. |

The existing QNX SDK and QEMU image are left untouched. Migration work is
host-only and built in a separate CMake tree so the QNX target build does not
gain a Qt dependency.
