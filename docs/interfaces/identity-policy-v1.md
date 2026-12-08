# QNX identity and permission policy v1

`runtime/security/identities.conf` is the trusted system policy shared by the
QNX Supervisor, legacy Skill Manager, built-in action services, Safety Service,
and Hardware Service. It is not part of an installable skill package. The
parser accepts `schema_version=1`,
unique `principal=name,uid,gid` entries, and repeated `grant=name,permission`
entries. A UID may map to only one principal. Unknown principals, duplicate
grants, malformed IDs, or incomplete policies prevent service startup.

The policy file must be a root-owned regular file and cannot be group- or
world-writable. Protect the parent directory as well. Copy it to the target,
then set ownership and mode before starting services:

```sh
chown root:root /etc/asteroid/identities.conf
chmod 644 /etc/asteroid/identities.conf
```

## Enforcement points

| Permission | Enforced by | Effect |
|---|---|---|
| `skill.manage` | Legacy Skill Manager, Safety Service shutdown | install/start/stop/remove and controlled manager shutdown |
| `service.manage` | Hardware Service shutdown, Supervisor credentialed launch | manage system services |
| `hardware.capabilities.read` | Hardware Service | capability discovery |
| `joint_state.read` | Hardware Service | joint feedback |
| `gripper.read` | Hardware Service | gripper feedback |
| `motion.request` | Safety Service | submit validated motion requests |
| `hardware.command` | Hardware Service | command forwarding, additionally restricted to principal `asteroid.safety` |

For the legacy package path, the skill ID must match its principal name. Before
install/start, the Skill Manager checks that the package's permission list
exactly matches the grants for that principal. It launches the skill with the principal's UID/GID using
QNX `posix_spawnattr_setcred` and `POSIX_SPAWN_SETCRED`. The service APIs query
the sending connection's QNX credentials with `ConnectClientInfo`; caller
payloads cannot name or claim an identity.

The privileged Supervisor can select a target service identity using:

```sh
asteroid_supervisor --identity-policy /etc/asteroid/identities.conf \
  <principal> <service-name> <executable> [args...]
```

In the reference policy, `asteroid.skill-manager` is UID/GID 0 for the QEMU
development image, `asteroid.safety` is 1001, `asteroid.status` is 1002,
`asteroid.hardware` is 1003, `asteroid.motion-test` is 1004 for QEMU-only
authorization checks, `asteroid.gripper-set` is 1006, and the built-in wave
and gripper services are 1007 and 1008. Production must
provision dedicated OS identities, keep the Supervisor trusted, and assign
only the grants required by each service. The legacy development manager runs
as root because QNX credentialed spawn requires the privilege to set child
credentials. The H1 action prototype accepts requests only from UID 0; replace
this with an explicit least-privilege action-client identity before physical
deployment.

This enforces UID-level API permissions. It does not yet apply CPU/memory
limits, QNX abilities per service, signed legacy packages, or resource
containment.
