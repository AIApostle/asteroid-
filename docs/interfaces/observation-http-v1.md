# MuJoCo Test Observation Service HTTP v1

**Scope:** Test-only Observation Service in `testing/mujoco/asteroidbot`
**Default bind:** `127.0.0.1:7780`
**Endpoint:** `GET /v1/observation`

The service loads the active robot profile and MuJoCo model, reads current joint
and gripper feedback through the simulator wire protocol, applies that measured
state to a read-only MuJoCo scene, and renders the configured observation
camera. It does not command the simulator or replace the QNX Hardware Service.

The response is a JSON object:

```json
{
  "schema_version": 1,
  "robot_profile_id": "unitree.h1.reference",
  "observation": {
    "images": [{
      "camera_id": "simulator-scene",
      "media_type": "image/png",
      "data_base64": "..."
    }],
    "state": {
      "coordinate_frame": "base",
      "timestamp_monotonic_ns": 123456789,
      "joints": [{
        "name": "left_elbow",
        "position_rad": 0.0,
        "velocity_rad_per_sec": 0.0
      }],
      "gripper": {"opening_meters": 0.044, "effort_newtons": 0.0}
    }
  }
}
```

The image is PNG encoded with the standard library and base64 encoded. Render
dimensions are bounded to 1600 × 1200. `GET /health` returns a small health
response. The service binds to loopback by default and rejects non-loopback
bind addresses because this development endpoint has no authentication or TLS.
Do not expose it on a shared or public network.

`timestamp_monotonic_ns` is sampled on the host after simulator feedback is
read and before rendering. Because the broker only accepts this loopback
service, both use the same host monotonic clock. Before inference and dispatch,
the broker rejects source timestamps that are in the future, from a different
clock domain, or older than `--max-observation-age-ms`. Dispatch from a
pre-supplied observation likewise requires a fresh host monotonic timestamp.

The broker can capture an observation immediately before provider inference:

```sh
testing/mujoco/asteroid-observe --bridge-host 127.0.0.1 --bridge-port 7777 --port 7780
tools/asteroid_task_broker.py task-request.json \
  --profile unitree.h1.reference \
  --profile-config testing/mujoco/asteroidbot/robot_profile.json \
  --observation-url http://127.0.0.1:7780/v1/observation --dispatch
```

The broker checks that the observation profile matches the selected robot
profile. If provider inference takes longer than `--max-observation-age-ms`, it
does not dispatch the goal. The current Observation Service is simulator-only;
physical camera adapters, calibration, image privacy policy, and remote
authenticated transport remain future work.
