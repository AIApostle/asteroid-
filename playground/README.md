# Asteroid Playground

Playground is the host-side skill discovery and download client. It works with a
versioned JSON catalog hosted over HTTPS or a local catalog during development.
The device's existing Skill Manager still validates capability compatibility
and installs packages offline.

```sh
./tools/asteroid-playground --catalog https://playground.example/catalog.json list
./tools/asteroid-playground --catalog https://playground.example/catalog.json search humanoid
./tools/asteroid-playground --catalog https://playground.example/catalog.json \
  download asteroid.status --output ./downloaded-skills
```

A downloaded directory contains the package layout accepted by
`asteroid_skillctl install`. Copy it to the device and install it there. The
client checks catalog schema, package id/version, a catalog-provided SHA-256,
HTTPS transport, and archive paths before unpacking. SHA-256 detects transfer or
catalog mismatches; it does not authenticate a publisher. Signed packages,
publisher identity, and the hosted catalog service remain later security and
product work.

## Catalog entry

Each `skills` entry uses this shape:

```json
{
  "id": "asteroid.status",
  "version": "0.1.0",
  "description": "Native lifecycle example",
  "archive": "packages/asteroid.status-0.1.0.tar.gz",
  "sha256": "<64 lowercase hexadecimal characters>",
  "required_capabilities": [
    {"id": "joint_state_feedback", "interface_version": 1}
  ]
}
```

The archive contains `skill.manifest` at its root, plus its executable and any
other package files. A local catalog can point to a package archive below the
catalog directory for offline development. Remote catalogs and archives must
use HTTPS.
