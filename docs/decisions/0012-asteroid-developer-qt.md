# Decision 0012: Native Qt frontend over the existing Asteroid host workflow

**Status:** Accepted, 2026-12-11.

## Context

The first Asteroid Developer prototype used Tk. The product direction now
requires C++17, Qt 6, Qt Quick, QML, and CMake. Asteroid's QNX runtime,
Safety path, QEMU management, pinned SSH, and action catalog already exist in
the host CLI and must remain authoritative.

## Decision

Build Asteroid Developer as a separate host-only CMake target. QML owns
presentation; a C++ Qt backend owns project persistence and asynchronous
process orchestration. The backend reads the existing project JSON format,
invokes the existing `asteroid` CLI and profile validator, and derives online
state from observed runtime output. It does not duplicate QNX lifecycle or
Safety implementation. The `.deb` launches the native executable; the CLI
remains installed for advanced use.

## Consequences

The installed GUI no longer needs Python/Tk as its presentation runtime.
The existing Python CLI remains a backend tool and its credential wizard
still uses Tk until credential configuration is migrated. Qt development
packages are needed to build the host application, but QNX target builds are
unchanged. The MuJoCo H1 fixture remains a separate integration task.
