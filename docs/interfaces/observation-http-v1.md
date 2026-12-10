# Asteroid Observation Service HTTP v1

**Scope:** Asteroid host Observation Service
**Default bind:** `127.0.0.1:7780`
**Endpoint:** `GET /v1/observation`

The host-side HTTP endpoint is an Asteroid broker-facing adapter, not a sensor
source. It invokes the bundled QNX observation client over the robot-scoped,
host-key-pinned SSH connection. That client reads the camera frame and robot
state from the QNX Hardware Service. For the H1 test profile, the QNX MuJoCo
hardware adapter obtains the frame from the simulator's `camera.frame@1`
capability. For the virtual-reference profile, Asteroid captures a host webcam
still and transfers it over pinned SSH to the QNX adapter, which exposes it
through the same permission-checked `camera.frame@1` interface. The simulator
does not receive commands from Gemini or the host Observation Service.

The QNX Hardware Service transfers image bytes to its local client in bounded
chunks over Asteroid IPC. The host service replaces the guest timestamp with a
host monotonic timestamp after the complete observation is returned, so the
broker can validate freshness without comparing clocks across the QEMU guest
and host.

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

The MuJoCo fixture renders a 320 × 240 PNG. Host webcam frames are PNG encoded
and capped at 4 MiB. `GET /health` returns a small health response. The host
service binds to loopback by default and rejects
non-loopback bind addresses because this development endpoint has no
authentication or TLS. Do not expose it on a shared or public network.

`timestamp_monotonic_ns` is sampled on the host after QNX returns the camera
frame and state. Before inference and dispatch, the broker rejects source
timestamps that are in the future or older than `--max-observation-age-ms`.
Dispatch from a pre-supplied observation likewise requires a fresh host
monotonic timestamp.

The managed `make mujoco` workflow starts the simulator, QNX guest, and host
adapter. The broker fetches a fresh observation from the local service before
provider inference:

```sh
tools/asteroid_task_broker.py task-request.json \
  --profile unitree.h1.reference \
  --profile-config testing/mujoco/asteroidbot/robot_profile.json \
  --observation-url http://127.0.0.1:7780/v1/observation --dispatch
```

The broker checks that the observation profile matches the selected robot
profile. If provider inference takes longer than `--max-observation-age-ms`, it
does not dispatch the goal. `camera.frame@1` is an Asteroid hardware
capability; physical adapters must implement the same contract and provide
appropriate calibration, access control, and image privacy policy. The HTTP
endpoint is unauthenticated and must remain bound to loopback.
