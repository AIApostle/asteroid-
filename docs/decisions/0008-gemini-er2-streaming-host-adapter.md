# Decision 0008: Gemini ER 2 Streaming through the host Live API

**Status:** Accepted for MVP integration  
**Date:** 2026-12-08

## Context

Asteroid's provider contract accepts observations and returns constrained
high-level platform actions. The initial Gemini ER adapter used the standard
generate-content endpoint. Google provides a distinct
`gemini-robotics-er-2-streaming-preview` model through a stateful Live API and
the official `google-genai` SDK. ER 2 remains an embodied-reasoning model; it is
not a direct motor-action VLA.

## Decision

Use the streaming-preview model through a host-side SDK adapter and Google's
Live API. Declare `propose_action` and `complete_task` with `BLOCKING` behavior:
the current Robotics Streaming guide says this endpoint supports only blocking
function calls. The adapter returns a validated proposal promptly; it does not
execute robot motion during the Live session. The host broker then dispatches
the selected built-in action as an asynchronous QNX goal and polls its status.
Never expose raw actuator functions to the model. Every motion request remains
subject to Asteroid Safety. Decision 0009 governs the action catalog and the retirement of the legacy
installable-skill system.

Collect the Google API key in the host setup window and store it only in the
operating-system credential manager. Do not write it to source, provider JSON,
environment files, or the QNX image. Fail setup if secure credential storage is
unavailable.

## Consequences

- The selected model uses the dedicated Live API and official Gen AI SDK.
- The current adapter opens one Live session per inference and returns one
  validated decision. The broker's multi-step loop does not yet retain one
  persistent model session across camera frames and action results.
- Tests mock the SDK. A user-saved host credential is present, but the setup
  GUI connection test failed and its diagnostic was not available. Key
  validity, model access, quota, and network behavior are therefore unverified.
- QNX/QEMU bundling and a consumer desktop installer are not part of this
  provider milestone. QNX SDP licensing and redistribution must be resolved
  separately.

## References

- [Gemini Robotics streaming guide](https://ai.google.dev/gemini-api/docs/robotics-streaming)
- [Google Gen AI Python SDK](https://github.com/googleapis/python-genai)
- [Decision 0006: Gemini Robotics ER 2 trial](0006-gemini-robotics-er2-trial.md)
