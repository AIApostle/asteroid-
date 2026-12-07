# Native skill manager v1

**Service:** `asteroid-skill-manager`  
**Runtime:** QNX 8.0 x86_64, native C++ process per skill  
**Manager control:** Asteroid IPC envelope v2; privileged operations require a local UID with `skill.manage`

Start the manager under the account that owns skill control and package storage:

```sh
cd /data/asteroid/bin
./asteroid_supervisor --identity-policy /etc/asteroid/identities.conf \
  asteroid.skill-manager asteroid-skill-manager ./asteroid_skill_manager \
  --root /data/asteroid/skills --identity-policy /etc/asteroid/identities.conf
```

Run credentialed services from a directory traversable by their target QNX
identities. The repository's QNX deployment staging script installs binaries
and the example package under `/data/asteroid` for this reason.

`asteroid_skillctl` provides `install <package-dir>`, `remove <id[@version]>`,
`list`, `catalog`, `start <id[@version]>`, `stop <id>`, `status <id>`,
`goal <skill-id> <goal-id> <action>`, `goal-json <skill-id> <goal-id> <action>
<arguments-json>`, and `goal-status <skill-id> <goal-id>`. V1 dispatch uses IPC
operation 26 and forwards operation 28 to the running skill. V2 dispatch uses
operation 31 and forwards operation 32. Status uses operations 27 and 29.
Manager operations require the local `skill.manage` permission. Goal IDs are
lowercase alphanumeric tokens with dots or dashes, up to 48 characters. V1
carries only a skill ID, goal ID, and named action. V2 carries those identifiers
plus one JSON object of task arguments limited to 768 UTF-8 bytes; the full
manager IPC payload must fit in 1023 bytes. The manager checks that the operation
matches the skill's declared goal API version and checks the action against the
package manifest. It also validates strict JSON syntax, rejects duplicate keys,
and blocks actuator-level fields before forwarding. The skill validates its own
action schema and routes movement through Safety.
A skill goal cannot bypass the existing capability and Safety request paths.

`catalog [next_after_skill_id]` uses manager operation 30 and returns a
versioned JSON page of currently running, compatible, goal-capable skills,
including each goal API version, declared actions, and required capability versions. It requires
`skill.manage`, like goal dispatch. For example:

```json
{
  "schema_version": 1,
  "skills": [{
    "id": "asteroid.humanoid-wave",
    "version": "0.1.0",
    "goal_api_version": 2,
    "actions": ["wave"],
    "goal_schema_json": "{\"wave\":{\"type\":\"object\",\"properties\":{\"repetitions\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":3}},\"required\":[\"repetitions\"],\"additionalProperties\":false}}",
    "required_capabilities": ["joint_state_feedback@1", "motion.request@1"],
    "required_joints": ["left_shoulder_pitch", "left_elbow"]
  }],
  "next_after": null
}
```

Pages fit the 1024-byte IPC response envelope and include a `next_after` skill
ID cursor or `null`; pass that ID to fetch the next page. The result is a
consistent view at the time of each request, not a snapshot across pages, so
callers should repeat discovery if skills change mid-scan.

Install validates
the manifest and executable, checks the declared runtime range, checks exact
hardware capability versions, verifies installed dependencies, rejects
symbolic links, then stages and renames the package into
`<root>/<id>/<version>`. Start repeats compatibility checks, starts the native
binary as a separate process, and waits up to five seconds for its skill IPC
endpoint and health response. A startup timeout sends SIGTERM, waits one
second, then sends SIGKILL if needed and reaps the child. Stop requests
controlled shutdown and waits up to five seconds, then follows the same bounded
SIGTERM/SIGKILL escalation. The manager applies this lifecycle to each child on
its own controlled shutdown.

## Manifest schema v1

`skill.manifest` is UTF-8 line-oriented `key=value`; `#` begins a comment.
Singleton fields must appear once; list fields may repeat:

```text
schema_version=1
id=asteroid.status
version=0.1.0
description=Native lifecycle example
executable=bin/status-skill
runtime_min_version=0.1.0
runtime_max_version=0.1.999
required_capability=joint_state_feedback@1
safety_requirement=does_not_command_hardware
memory_limit_mb=32
cpu_limit_percent=10
```

Optional repeated fields are `required_capability=id@version`,
`required_joint=<joint-name>`, `permission=<token>`, `dependency=id@version`,
and `safety_requirement=<token>`. Required joints are checked against live
Hardware joint feedback when a skill is installed, started, and listed in the
goal catalog. This lets a skill express embodiment-specific joints in addition
to versioned capabilities; the H1 wave skill requires `left_shoulder_pitch`
and `left_elbow` and is not catalogued for the six-axis arm profile.
Goal-capable skills may declare the singleton `goal_api_version=1` or `2`;
omission means the package does not accept goal dispatch. Goal-capable skills
must declare one or more repeated `goal_action=<token>` entries. The manager
rejects actions absent from that installed manifest before forwarding them to
the skill. V1 skills receive only an action. V2 skills receive the remaining
goal fields as a JSON object and must validate them before acting. The manager
bounds and validates JSON syntax and actuator field exclusions, but does not
validate action-specific schemas. V2
manifests include `goal_schema_json=<JSON object>`, mapping every action to a
supported JSON Schema subset. The broker validates proposals against that
schema before dispatch. The H1 wave package declares v2 and limits
`repetitions` to the range 1–3.
IDs are lowercase dot/dash identifiers. Versions are three numeric semantic
components. Executable paths must be relative to the package and cannot contain
parent traversal. Package symlinks are rejected.

The example skill exposes only health and controlled shutdown under the
documented interface: it receives the service name as argv[1] and must reply to
the common IPC `health` and `shutdown` operations with its own PID. Its package
is generated under `build/qnx-x86_64-debug/packages/asteroid.status`.

The manager maps the package ID to a trusted identity policy principal, requires
the package's declared permissions to exactly match that principal's grants,
and starts its process under that UID/GID. Hardware and safety APIs enforce the
caller credentials. The manager itself needs trusted administrative access to
install packages and set child credentials; keep it and its identity policy
protected. Package signatures, dependency acquisition, configuration APIs,
CPU/memory limits, and per-skill QNX ability restrictions remain future work.
See [`identity-policy-v1.md`](identity-policy-v1.md).
