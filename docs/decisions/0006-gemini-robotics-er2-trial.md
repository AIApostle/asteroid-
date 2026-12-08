# Decision 0006: Gemini Robotics ER 2 as the first public model trial

**Status:** Superseded for provider transport and credential handling by
[Decision 0008](0008-gemini-er2-streaming-host-adapter.md); its former skill
proposal contract is superseded by [Decision 0009](0009-humanoid-platform-actions.md)
**Date:** 2026-12-08

## Context

Asteroid needed a concrete provider for its replaceable model integration. The
former contract accepted installed skills and returned skill goals; Decision
0009 replaced that product contract with the profile-matched built-in action
API.

Google distinguishes Gemini Robotics ER 2, an embodied-reasoning model, from
Gemini Robotics 2.5, a VLA that produces motor control. ER 2 is in public
preview through Google AI Studio and Gemini API. As of 2026-12-08, Google
DeepMind lists Gemini Robotics 2.5 as early access via a waitlist; Asteroid
has neither model access nor a 2.5 action adapter. ER 2 is the practical fit
for Asteroid's current high-level action-proposal boundary; it is not the active
action-generating VLA policy.

## Decision

This historical decision selected an initial ER 2 provider prototype. The
active streaming provider and credential path are specified by Decision 0008;
its permitted output is governed by Decision 0009 and the built-in action API.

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
