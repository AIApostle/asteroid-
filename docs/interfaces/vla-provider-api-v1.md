# VLA Provider API v1

Asteroid calls VLA inference outside QNX's deterministic motion and Safety path.
The host/companion integration client is `tools/asteroid-vla`; providers may run
on the same host, a robot companion computer, a local network, or remotely.

## Provider registry

`ai/vla/providers.json` contains a `schema_version: 1` object with a `providers`
array. Each provider entry has:

```json
{
  "id": "vendor.model-name",
  "api_version": 1,
  "adapter": "asteroid-json-http",
  "model_role": "embodied_reasoner",
  "model_id": "vendor/model-name",
  "model_version": "2026-01",
  "description": "Hosted model that proposes Asteroid platform actions",
  "endpoint": "https://vla.example.net/asteroid/v1/infer",
  "auth_env": "ASTEROID_VLA_TOKEN"
}
```

`adapter` selects `asteroid-json-http` (the default Asteroid provider contract),
`google-gemini-er` (the legacy Gemini Robotics ER generate-content API), or
`google-gemini-er-live` (Gemini Robotics ER 2 Streaming Preview through Google's
Live API and Gen AI SDK).
This API version accepts structured proposals for Asteroid's built-in action
catalog. Its only named model role is `embodied_reasoner`; direct VLA action-chunk policies do
not yet have an adapter in this API. `auth_env` is
optional and names an environment variable whose value is sent as
an HTTP Bearer token for the generic adapter. The legacy Google Gemini adapter
sends the environment value in Google's `x-goog-api-key` header; the Live
adapter retrieves credentials from the host OS keyring. The registry stores no
secret. Remote endpoints require
HTTPS. Plain HTTP is accepted only for `localhost` or a loopback IP. Redirects
are rejected to prevent credential forwarding. Provider selection is stored in
`ai/vla/active-provider.json`, which can be overridden with `--active` for a
per-robot configuration.

Use `./tools/asteroid-vla --registry <providers.json> [--active <active.json>]`
with `list`, `configure`, `select <provider-id>`, `remove <provider-id>`, or
`infer <request.json>`. `configure` adds a provider or updates its model ID,
version, endpoint, description, and optional credential environment-variable
name. `--adapter google-gemini-er` selects the native Gemini Robotics ER
generate-content adapter; the default `asteroid-json-http` adapter expects the
Asteroid request/response contract directly. Reconfigure an existing ID to upgrade/change its model version while
keeping the same provider slot; configure a second ID to keep two models
available and switch between them with `select`. Configuration writes use an
atomic replacement. The active provider cannot be removed until another one is
selected. The generic provider receives one JSON POST and must return one JSON
response. Inference requests are limited to 16 MiB, responses to 1 MiB, and the
default timeout to 60 seconds (configurable between 1 and 300 seconds).

Example setup for a local model server:

```sh
./tools/asteroid-vla configure local-h1-vla \
  --model-id org/h1-vla --model-version 1.2.0 \
  --endpoint http://127.0.0.1:8080/asteroid/v1/infer \
  --description "Local H1 VLA"
./tools/asteroid-vla select local-h1-vla
./tools/asteroid-vla list
```

To change the model behind that provider, run `configure local-h1-vla` again
with its new `--model-id`, `--model-version`, and `--endpoint`. To keep both
versions available, configure the new version with a different provider ID and
select it. Use an HTTPS endpoint for any non-loopback server.

## Gemini Robotics ER 2 Streaming Live adapter

`google.gemini-robotics-er-2` is configured to use
`gemini-robotics-er-2-streaming-preview` through the official `google-genai`
SDK and Live API. Run `./tools/asteroid-setup` or `asteroid ai configure` to
open the host setup window. It masks the key, can test it by opening a Gemini
Live WebSocket session, and stores it in the operating-system credential
manager associated with the provider ID. The value is not written to the
registry, source tree, environment, or QNX image. `asteroid ai status` checks
for the credential without displaying it. If no secure OS credential backend
is available, setup fails closed. The window can test an already-saved key
without showing it again. Test failures provide a bounded copyable diagnostic
with the entered key redacted. A completed Live turn with no text is reported
as connected, but does not claim that usable text inference was verified.

The adapter opens a stateful Live API session for one inference call, sends the
task context and at most one supplied image, then accepts exactly one
`propose_action` or `complete_task` function call. The Live API requires
`BLOCKING` function-call declarations for robotics. The adapter returns its
validated proposal promptly; it does not wait for robot motion inside the Live
session. The host broker then submits the action to the QNX action service,
which acknowledges the goal asynchronously while its worker executes through
Safety. The broker polls the goal before requesting another model decision.
Action arguments are validated against the installed platform catalog and
low-level actuator fields are rejected.

The current broker closed loop starts a new Live API session for each model
decision. A persistent session spanning repeated camera frames, action execution,
and results is not yet implemented. Physical cameras and their authenticated
transport are also not implemented. The current development observation source
is MuJoCo.

The configured ER 2 model is an embodied-reasoning model, not a robot-specific
direct-action policy. The current host environment has no Gemini API key, and
no live model inference has been run.

The legacy `google-gemini-er` adapter still calls the standard ER 2
generate-content endpoint and reads its key from the configured environment
variable. New setups should use the Live adapter and OS credential manager.
Google DeepMind currently describes Gemini Robotics 2.5 as its VLA and lists
early access through a waitlist. Asteroid has no access or action adapter for
it. Gemini Robotics On-Device 2 is a separate model and is not bundled. Do not
treat ER 2 as direct VLA motor control. See the [Gemini Robotics model overview](https://deepmind.google/models/gemini-robotics/),
[Gemini Robotics 2.5 access page](https://deepmind.google/models/gemini-robotics/vla/),
[Gemini Robotics ER 2 page](https://deepmind.google/models/gemini-robotics/embodied-reasoning/),
[ER 2 streaming guide](https://ai.google.dev/gemini-api/docs/robotics-streaming),
and [Gemini Robotics On-Device 2 model card](https://deepmind.google/models/model-cards/gemini-robotics-on-device-2/).

## Local providers

The `asteroid-json-http` adapter can call a local model gateway over loopback
HTTP or any provider over HTTPS. A local gateway must implement the Asteroid
JSON request/response contract and return a constrained built-in action proposal.
This is a provider integration, not a bundled local model: model weights,
inference runtime, robot-specific action decoding, and direct-action VLA
support are not included. Provider selection is interchangeable, but all model
output remains untrusted and must pass Asteroid validation and Safety.

NVIDIA Isaac GR00T is a viable alternative for an embodiment-specific VLA
adapter. Its open VLA model emits action chunks from image, language, and robot
state inputs; those outputs must be mapped and constrained by Asteroid's robot
profile, Safety Service, and hardware adapter before they can affect motion.
GR00T 1.7 is described by NVIDIA as early access, so it is not the active
provider in this repository. See the [Isaac GR00T overview](https://developer.nvidia.com/isaac/gr00t).

## Request

```json
{
  "schema_version": 1,
  "instruction": "Pick up the red cup and place it on the marked table",
  "robot": {
    "profile_id": "unitree.h1.reference",
    "capabilities": ["joint_state_feedback@1", "motion.request@1", "gripper@1"],
    "available_actions": [
      {
        "id": "humanoid.gripper.set_opening",
        "description": "Move a supported gripper to a bounded opening and verify feedback.",
        "required_capabilities": ["gripper@1", "gripper.command@1"],
        "arguments_schema": {
          "type": "object",
          "properties": {
            "opening_meters": {"type": "number", "minimum": 0.044, "maximum": 0.09},
            "duration_ms": {"type": "integer", "minimum": 100, "maximum": 60000}
          },
          "required": ["opening_meters", "duration_ms"],
          "additionalProperties": false
        }
      }
    ]
  },
  "observation": {
    "images": [{"media_type": "image/jpeg", "data_base64": "..."}],
    "state": {"frame": "base", "timestamp_monotonic_ns": 123456789}
  }
}
```

The host MuJoCo development stack includes an Observation Service at
[`observation-http-v1.md`](observation-http-v1.md). The broker can fetch one
fresh scene image and simulator state from it with `--observation-url`; it
checks the returned profile ID and can reject observations that aged during
provider inference. This is a simulator-only camera source. Physical camera
drivers, calibration, sensor clocks, and remote authenticated transport remain
unimplemented. Inline image data is suitable for remote model endpoints; local
file references are only suitable when the selected provider shares the
filesystem. Providers must not treat paths or instructions as authorization to
access robot control endpoints.

## Response

```json
{
  "schema_version": 1,
  "decision": "act",
  "action_id": "humanoid.gripper.set_opening",
  "arguments": {"opening_meters": 0.05, "duration_ms": 2000},
  "required_capabilities": ["gripper@1", "motion.request@1"],
  "confidence": 0.91,
  "explanation": "The cup is visible beside the table marker"
}
```

For a task that needs multiple actions, a provider may instead return a
completion decision after inspecting the latest observation and `robot.task_history`:

```json
{"schema_version": 1, "decision": "complete", "confidence": 0.94,
 "explanation": "The requested object is on the target surface."}
```

Omitting `decision` is treated as `act` for existing providers. Completion is a
model judgment based on the supplied evidence, not a certified task-success
signal.

Asteroid parses strict JSON, rejecting duplicate object keys and non-standard
numeric constants. It validates the action ID, per-action JSON schema,
capability contract, confidence range, response size, and rejects low-level
actuator fields such as joint targets, raw commands, motor values, and joint
velocities. The provider cannot add actions to the platform catalog.

`tools/asteroid_task_broker.py` reads the current catalog from
`asteroid_actionctl catalog`, verifies the robot profile and its capability
requirements, and supplies those built-in actions to the provider. By default
it prints the validated proposal without dispatching. With `--dispatch`, it
sends the action ID and bounded argument object through `asteroid_actionctl
execute`; the action service validates the request again and submits any motion
through Safety. The broker polls `status` until the goal reports `completed` or
`failed`; `--goal-timeout` bounds this wait (default 120 seconds). On timeout
the goal may still be running and can be inspected by its returned goal ID.
`--actionctl` can point to the QNX CLI or an executable device-access wrapper;
the broker does not itself implement Ubuntu-to-QNX networking.

For a multi-action task, `--closed-loop` requires `--dispatch` and
`--observation-url`. It waits for each action to finish, captures a fresh
observation, adds the result to `robot.task_history`, then asks the provider
again until it declares completion or `--max-actions` is reached. The loop is
bounded to 1–32 actions (default 8). Reaching the limit returns
`state: action_limit` and does not claim task success.
Motion requests continue through the Safety Service. The provider client rejects
timeouts, HTTP failures, malformed results, and incompatible capability
requirements before any motion is issued.

The v1 client is an integration adapter, not a VLA model or a sandbox. Provider
processes and servers are external dependencies and require deployment-specific
trust, credential, privacy, and availability controls.
