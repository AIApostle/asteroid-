# Decision 0004: Replaceable VLA providers

**Status:** Accepted  
**Date:** 2026-11-19

## Context

Asteroid's product definition calls for multiple AI providers and deployment
locations, but its technical plan deferred model serving and did not define how
developers replace one VLA with another. A humanoid robot needs high-level
perception and task intelligence, but model inference has variable latency and
must not become part of deterministic actuator control.

## Decision

Provide a host/companion-side `asteroid-vla` client with a versioned JSON HTTP
provider contract and a configurable registry/active-provider selection.
Providers can wrap different embodied-reasoning models, vendor APIs, or serving
runtimes without changing Asteroid core services. Providers return a structured
proposal for a profile-matched built-in action and bounded arguments; they
cannot return raw actuator or joint commands. Provider output is untrusted.
The broker validates the proposal, and every motion request continues through
the Safety Service. Decision 0009 supersedes this ADR's former skill-goal
contract.

Use HTTPS for remote providers, permit HTTP only on loopback during development,
keep credentials in environment variables rather than registry files, reject
redirects, and bound request/response sizes and timeouts. The VLA client is not
part of QNX's hard real-time runtime.

## Consequences

- Developers can select a different endpoint/model service with configuration
  rather than changing the core runtime.
- No VLA weights, vendor SDK, cloud account, GPU runtime, or inference service is
  bundled; deployments configure an endpoint they trust.
- The current repo has a host observation service and action broker, but target
  QNX/QEMU action execution remains a separate validation gate.
- Provider execution, registry changes, credential storage, privacy controls,
  availability, and model-specific validation need production policy and
  isolation. The initial client does not sandbox an external provider.
- VLA output cannot be treated as safe or as a command; deterministic
  capability validation and Safety remain mandatory.
