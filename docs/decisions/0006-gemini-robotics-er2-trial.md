# Decision 0006: Gemini Robotics ER 2 as the first public model trial

**Status:** Superseded for provider transport and credential handling by
[Decision 0008](0008-gemini-er2-streaming-host-adapter.md)
**Date:** 2026-12-08

## Context

Asteroid needs a concrete provider for its replaceable VLA/model integration.
The current Asteroid VLA contract accepts images, robot profile/capabilities,
and installed skills, then expects a structured high-level skill goal. It does
not accept low-level action chunks.

Google distinguishes Gemini Robotics ER 2, an embodied-reasoning model, from
Gemini Robotics 2.5, a VLA that produces motor control. ER 2 is in public
preview through Google AI Studio and Gemini API. As of 2026-12-08, Google
DeepMind lists Gemini Robotics 2.5 as early access via a waitlist; Asteroid
has neither model access nor a 2.5 action adapter. ER 2 is the practical fit
for Asteroid's current high-level skill-goal boundary; it is not the active
action-generating VLA policy.

## Decision

Select `gemini-robotics-er-2-preview` as Asteroid's first provider prototype.
Call it through the official Gemini API using a key supplied by the developer
in `GEMINI_API_KEY`. Use a constrained `propose_skill_goal` function declaration
whose skill ID and capability enums come from the request. Validate the
function arguments with the Asteroid provider contract. Treat the result as an
untrusted task proposal; only an installed compatible skill may translate it
into Asteroid capability calls, and every motion request remains subject to
the Safety Service.

This trial does not enable Gemini Robotics 2.5 motor outputs or a model-owned
control loop. Those outputs are embodiment-specific and do not match Asteroid's
versioned high-level goal contract. A future action-policy adapter would need
its own profile mapping and deterministic validation boundary.

## Consequences

- A public Gemini endpoint can be tried without placing the model in QNX's
  deterministic runtime. The Gemini adapter is configured as the active
  provider, but live inference requires a developer API key.
- This host currently has no `GEMINI_API_KEY`; live API inference has not been
  run or validated.
- Gemini Robotics 2.5 can be evaluated behind a distinct adapter if Asteroid
  obtains partner access and the model's robot-action contract can be validated.
- The provider contract and selected provider remain replaceable. NVIDIA GR00T
  is a separate candidate for humanoid-specific policy integration, not a
  required platform dependency.

## References

- [Gemini Robotics model family](https://deepmind.google/models/gemini-robotics/)
- [Gemini API model availability and pricing](https://ai.google.dev/gemini-api/docs/pricing)
- [Gemini Robotics ER 2 tool-calling example](https://ai.google.dev/gemini-api/docs/robotics-streaming)
- [Gemini Robotics 2.5 partner rollout announcement](https://deepmind.google/blog/gemini-robotics-2-5-accelerates-real-world-physical-intelligence/)
- [Gemini Robotics 2.5 access page](https://deepmind.google/models/gemini-robotics/vla/)
- [NVIDIA Isaac GR00T model family](https://www.nvidia.com/en-us/industries/robotics/isaac-groot/)
