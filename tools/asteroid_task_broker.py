#!/usr/bin/env python3
"""Connect Gemini or another VLA provider to Asteroid's built-in action API."""
from __future__ import annotations

import argparse
import json
import ipaddress
import math
import re
import subprocess
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
import uuid
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parents[1]
ACTIONCTL = ROOT / "build/qnx-x86_64-debug/asteroid_actionctl"
VLA = ROOT / "tools/asteroid_vla.py"
ACTION_ID = re.compile(r"^[a-z][a-z0-9._-]{0,63}$")
CAPABILITY_ID = re.compile(r"^[a-z][a-z0-9._-]{0,63}$")
CAPABILITY = re.compile(r"^[a-z][a-z0-9._-]{0,63}@[1-9][0-9]*$")
MAX_OBSERVATION_BYTES = 16 * 1024 * 1024
GOAL_SCHEMA_TYPES = {"object", "array", "string", "integer", "number", "boolean", "null"}
FORBIDDEN_GOAL_KEYS = {"joint_targets", "joint_positions", "target_position_rad",
                       "actuators", "motors", "torques", "torque_nm",
                       "velocity_rad_per_sec", "raw_commands"}


class BrokerError(Exception):
    pass


def _unique_json_object(pairs: list[tuple[str, Any]]) -> dict[str, Any]:
    value: dict[str, Any] = {}
    for key, item in pairs:
        if key in value:
            raise ValueError(f"duplicate JSON key: {key}")
        value[key] = item
    return value


def _reject_json_constant(value: str) -> None:
    raise ValueError(f"non-standard JSON constant: {value}")


def strict_json_loads(value: str | bytes) -> Any:
    return json.loads(value, object_pairs_hook=_unique_json_object,
                      parse_constant=_reject_json_constant)


class _NoRedirectHandler(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, request: Any, fp: Any, code: int, msg: str,
                         headers: Any, newurl: str) -> None:
        return None


def validate_observation_timestamp(observation: dict[str, Any], max_age_ms: int) -> int:
    state = observation.get("state")
    timestamp = state.get("timestamp_monotonic_ns") if isinstance(state, dict) else None
    if isinstance(timestamp, bool) or not isinstance(timestamp, int) or timestamp <= 0:
        raise BrokerError("observation must include a positive host monotonic timestamp")
    now = time.monotonic_ns()
    if timestamp > now:
        raise BrokerError("observation timestamp is in the future or from a different clock domain")
    age_ns = now - timestamp
    if age_ns > max_age_ms * 1_000_000:
        raise BrokerError(f"observation source data is stale ({age_ns // 1_000_000} ms old)")
    return timestamp


def fetch_observation(url: str, profile_id: str, timeout: float,
                      max_age_ms: int) -> tuple[dict[str, Any], int]:
    parsed = urllib.parse.urlparse(url)
    if parsed.scheme not in ("http", "https") or not parsed.hostname or parsed.username:
        raise BrokerError("observation URL must be HTTP(S) without embedded credentials")
    try:
        loopback = parsed.hostname.lower() == "localhost" or ipaddress.ip_address(parsed.hostname).is_loopback
    except ValueError:
        loopback = False
    if not loopback:
        raise BrokerError("the current Observation Service must be reached over loopback")
    opener = urllib.request.build_opener(_NoRedirectHandler)
    request = urllib.request.Request(url, headers={"Accept": "application/json",
                                                   "User-Agent": "Asteroid-Task-Broker/0.1"})
    try:
        with opener.open(request, timeout=timeout) as response:
            body = response.read(MAX_OBSERVATION_BYTES + 1)
    except urllib.error.HTTPError as error:
        raise BrokerError(f"Observation Service returned HTTP {error.code}") from error
    except (urllib.error.URLError, TimeoutError, OSError) as error:
        raise BrokerError(f"Observation Service request failed: {error}") from error
    if len(body) > MAX_OBSERVATION_BYTES:
        raise BrokerError("Observation Service response exceeds 16 MiB")
    try:
        envelope = strict_json_loads(body)
    except (UnicodeDecodeError, ValueError) as error:
        raise BrokerError("Observation Service returned invalid JSON") from error
    if (not isinstance(envelope, dict) or envelope.get("schema_version") != 1 or
            envelope.get("robot_profile_id") != profile_id or
            not isinstance(envelope.get("observation"), dict)):
        raise BrokerError("Observation Service returned a profile or schema mismatch")
    observation = envelope["observation"]
    if (not isinstance(observation.get("images"), list) or not observation["images"] or
            not isinstance(observation.get("state"), dict)):
        raise BrokerError("Observation Service response lacks camera images or robot state")
    capture_time = validate_observation_timestamp(observation, max_age_ms)
    return observation, capture_time


def run_command(argv: list[str], timeout: float) -> str:
    try:
        result = subprocess.run(argv, check=False, capture_output=True, text=True,
                                timeout=timeout)
    except (OSError, subprocess.TimeoutExpired) as error:
        raise BrokerError(f"could not run {argv[0]}: {error}") from error
    if result.returncode != 0:
        detail = result.stderr.strip() or result.stdout.strip() or f"exit {result.returncode}"
        raise BrokerError(f"{argv[0]} failed: {detail}")
    return result.stdout.strip()


def check_goal_schema(schema: Any, path: str = "goal schema", depth: int = 0) -> None:
    if depth > 8 or not isinstance(schema, dict) or schema.get("type") not in GOAL_SCHEMA_TYPES:
        raise BrokerError(f"{path} is not a supported schema object")
    allowed = {"type", "properties", "required", "additionalProperties", "items", "enum",
               "minimum", "maximum", "minLength", "maxLength", "minItems", "maxItems"}
    if set(schema) - allowed:
        raise BrokerError(f"{path} uses an unsupported schema keyword")
    if schema["type"] == "object":
        properties = schema.get("properties", {})
        required = schema.get("required", [])
        if (not isinstance(properties, dict) or len(properties) > 32 or
                not isinstance(required, list) or
                any(not isinstance(key, str) or key not in properties for key in required) or
                len(set(required)) != len(required) or schema.get("additionalProperties") is not False):
            raise BrokerError(f"{path} has invalid closed object properties")
        for key, child in properties.items():
            if not isinstance(key, str) or not key or len(key) > 64:
                raise BrokerError(f"{path} has an invalid property name")
            if key.lower() in FORBIDDEN_GOAL_KEYS:
                raise BrokerError(f"{path} contains a prohibited actuator field")
            check_goal_schema(child, f"{path}.{key}", depth + 1)
    elif schema["type"] == "array":
        if "items" not in schema:
            raise BrokerError(f"{path} array schema has no items schema")
        check_goal_schema(schema["items"], f"{path}[]", depth + 1)
    enum = schema.get("enum")
    if enum is not None and (not isinstance(enum, list) or not enum):
        raise BrokerError(f"{path} enum must be a non-empty array")
    for key in ("minimum", "maximum"):
        if key in schema and (isinstance(schema[key], bool) or
                              not isinstance(schema[key], (int, float)) or
                              not math.isfinite(schema[key])):
            raise BrokerError(f"{path}.{key} must be finite numeric data")
    if schema.get("minimum", -math.inf) > schema.get("maximum", math.inf):
        raise BrokerError(f"{path} has reversed numeric bounds")
    for key in ("minLength", "maxLength", "minItems", "maxItems"):
        if key in schema and (isinstance(schema[key], bool) or
                              not isinstance(schema[key], int) or schema[key] < 0):
            raise BrokerError(f"{path}.{key} must be a non-negative integer")
    if schema.get("minLength", 0) > schema.get("maxLength", math.inf):
        raise BrokerError(f"{path} has reversed string length bounds")
    if schema.get("minItems", 0) > schema.get("maxItems", math.inf):
        raise BrokerError(f"{path} has reversed item count bounds")


def validate_goal_value(schema: dict[str, Any], value: Any, path: str = "goal.arguments") -> None:
    kind = schema["type"]
    matches = ((kind == "object" and isinstance(value, dict)) or
               (kind == "array" and isinstance(value, list)) or
               (kind == "string" and isinstance(value, str)) or
               (kind == "integer" and isinstance(value, int) and not isinstance(value, bool)) or
               (kind == "number" and isinstance(value, (int, float)) and not isinstance(value, bool)) or
               (kind == "boolean" and isinstance(value, bool)) or
               (kind == "null" and value is None))
    if not matches:
        raise BrokerError(f"{path} must have type {kind}")
    if "enum" in schema and value not in schema["enum"]:
        raise BrokerError(f"{path} is outside its declared enum")
    if kind == "object":
        properties = schema.get("properties", {})
        missing = set(schema.get("required", [])) - set(value)
        extra = set(value) - set(properties)
        if missing or extra:
            raise BrokerError(f"{path} has missing fields {sorted(missing)} or unsupported fields {sorted(extra)}")
        for key, child in value.items():
            if key.lower() in FORBIDDEN_GOAL_KEYS:
                raise BrokerError(f"{path}.{key} is a prohibited actuator field")
            validate_goal_value(properties[key], child, f"{path}.{key}")
    elif kind == "array":
        if len(value) < schema.get("minItems", 0) or len(value) > schema.get("maxItems", 1_000_000):
            raise BrokerError(f"{path} has an invalid item count")
        for index, item in enumerate(value):
            validate_goal_value(schema["items"], item, f"{path}[{index}]")
    elif kind == "string":
        if len(value) < schema.get("minLength", 0) or len(value) > schema.get("maxLength", 1_000_000):
            raise BrokerError(f"{path} has an invalid string length")
    elif kind in ("integer", "number"):
        if (not math.isfinite(value) or value < schema.get("minimum", -math.inf) or
                value > schema.get("maximum", math.inf)):
            raise BrokerError(f"{path} is outside its numeric bounds")


def reject_low_level_goal_fields(value: Any, path: str = "arguments") -> None:
    if isinstance(value, dict):
        for key, child in value.items():
            if not isinstance(key, str) or key.lower() in FORBIDDEN_GOAL_KEYS:
                raise BrokerError(f"{path}.{key} is a prohibited actuator field")
            reject_low_level_goal_fields(child, f"{path}.{key}")
    elif isinstance(value, list):
        for index, child in enumerate(value):
            reject_low_level_goal_fields(child, f"{path}[{index}]")


def discover_actions(
    actionctl: str, timeout: float
) -> tuple[str, list[dict[str, Any]], list[str]]:
    try:
        catalog = strict_json_loads(run_command([actionctl, "catalog"], timeout))
    except ValueError as error:
        raise BrokerError("Asteroid Action API returned invalid catalog JSON") from error
    if (
        not isinstance(catalog, dict)
        or catalog.get("schema_version") != 1
        or not isinstance(catalog.get("robot_profile_id"), str)
        or not ACTION_ID.fullmatch(catalog["robot_profile_id"])
        or not isinstance(catalog.get("actions"), list)
    ):
        raise BrokerError("Asteroid Action API returned an unsupported catalog")

    actions: list[dict[str, Any]] = []
    capabilities: set[str] = set()
    seen: set[str] = set()
    for action in catalog["actions"]:
        if (
            not isinstance(action, dict)
            or not isinstance(action.get("id"), str)
            or not ACTION_ID.fullmatch(action["id"])
            or action["id"] in seen
            or not isinstance(action.get("description"), str)
            or not action["description"]
            or len(action["description"]) > 2048
        ):
            raise BrokerError("Asteroid Action API returned a malformed action")
        required = action.get("required_capabilities")
        if (
            not isinstance(required, list)
            or any(not isinstance(value, str) or not CAPABILITY.fullmatch(value) for value in required)
            or len(set(required)) != len(required)
        ):
            raise BrokerError(f"Asteroid Action API returned invalid capabilities for {action['id']}")
        schema = action.get("arguments_schema")
        try:
            check_goal_schema(schema, f"{action['id']}.arguments_schema")
        except BrokerError as error:
            raise BrokerError(f"Asteroid Action API returned an invalid schema for {action['id']}: {error}") from error
        if schema.get("type") != "object":
            raise BrokerError(f"Asteroid Action API returned a non-object schema for {action['id']}")
        action["required_capabilities"] = required
        action["arguments_schema"] = schema
        seen.add(action["id"])
        capabilities.update(required)
        actions.append(action)
    actions.sort(key=lambda action: action["id"])
    return catalog["robot_profile_id"], actions, sorted(capabilities)


def wait_for_action(actionctl: str, action_id: str, goal_id: str,
                    operation_timeout: float, goal_timeout: float) -> str:
    deadline = time.monotonic() + goal_timeout
    while True:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise BrokerError(
                f"action goal {goal_id} did not finish within {goal_timeout:g} seconds; "
                "check it with action-status"
            )
        status = run_command(
            [actionctl, "status", action_id, goal_id],
            min(operation_timeout, remaining),
        )
        fields = status.rsplit(" ", 1)
        if (
            len(fields) != 2
            or fields[0] != goal_id
            or fields[1] not in ("running", "completed", "failed")
        ):
            raise BrokerError(
                f"Asteroid Action API returned invalid status for goal {goal_id}: {status!r}"
            )
        if fields[1] != "running":
            return fields[1]
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise BrokerError(
                f"action goal {goal_id} is still running after {goal_timeout:g} seconds; "
                "check it with action-status"
            )
        time.sleep(min(0.25, remaining))


def infer(request: dict[str, Any], vla: str, timeout: float) -> dict[str, Any]:
    import tempfile
    with tempfile.TemporaryDirectory(prefix="asteroid-task-") as temporary:
        request_path = Path(temporary) / "request.json"
        request_path.write_text(json.dumps(request), encoding="utf-8")
        output = run_command([sys.executable, vla, "infer", str(request_path),
                              "--timeout", str(timeout)], timeout + 5)
    try:
        proposal = strict_json_loads(output)
    except ValueError as error:
        raise BrokerError("VLA client returned invalid proposal JSON") from error
    if not isinstance(proposal, dict) or proposal.get("schema_version") != 1:
        raise BrokerError("VLA client returned an unsupported task decision")
    return proposal


def make_action_request(
    template: dict[str, Any],
    profile_id: str,
    actions: list[dict[str, Any]],
    capabilities: list[str],
) -> dict[str, Any]:
    if not isinstance(template, dict) or template.get("schema_version") != 1:
        raise BrokerError("input request must use schema_version 1")
    if not isinstance(template.get("instruction"), str) or not template["instruction"].strip():
        raise BrokerError("input request needs a non-empty instruction")
    if not isinstance(template.get("observation"), dict):
        raise BrokerError("input request needs an observation object")
    template["robot"] = {
        "profile_id": profile_id,
        "capabilities": capabilities,
        "available_actions": actions,
    }
    return template


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("request", type=Path, help="JSON containing instruction and observation")
    parser.add_argument("--profile", required=True, help="active Asteroid robot profile ID")
    parser.add_argument("--profile-config", type=Path,
                        help="active robot_profile.json used for the full capability set")
    parser.add_argument("--actionctl", default=str(ACTIONCTL),
                        help="Asteroid action CLI or executable wrapper that can reach the QNX device")
    parser.add_argument("--vla", default=str(VLA), help="asteroid_vla.py executable")
    parser.add_argument("--timeout", type=float, default=120.0,
                        help="maximum seconds for each Action API operation and inference")
    parser.add_argument("--goal-timeout", type=float, default=120.0,
                        help="maximum seconds to wait for a dispatched action goal to finish")
    parser.add_argument("--observation-url",
                        help="loopback Observation Service URL (overrides input observation)")
    parser.add_argument("--max-observation-age-ms", type=int, default=120_000,
                        help="maximum age allowed for dispatch after observation capture")
    parser.add_argument("--dispatch", action="store_true",
                        help="dispatch the selected built-in action to its running QNX service")
    parser.add_argument("--observe-only", action="store_true",
                        help="ask the model to describe the observation without robot motion")
    parser.add_argument("--closed-loop", action="store_true",
                        help="repeat observe, infer, execute, and observe until the model completes the task")
    parser.add_argument("--max-actions", type=int, default=8,
                        help="maximum completed actions in a closed-loop task")
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    try:
        if not 1 <= args.timeout <= 300:
            raise BrokerError("timeout must be between 1 and 300 seconds")
        if not 1 <= args.goal_timeout <= 1800:
            raise BrokerError("goal timeout must be between 1 and 1800 seconds")
        if not 1_000 <= args.max_observation_age_ms <= 300_000:
            raise BrokerError("maximum observation age must be between 1000 and 300000 ms")
        if not 1 <= args.max_actions <= 32:
            raise BrokerError("maximum actions must be between 1 and 32")
        if args.observe_only and (args.dispatch or args.closed_loop):
            raise BrokerError("observe-only mode cannot dispatch robot actions")
        if args.closed_loop and (not args.dispatch or not args.observation_url):
            raise BrokerError("closed-loop mode requires --dispatch and --observation-url")
        if not args.profile or len(args.profile) > 96:
            raise BrokerError("profile ID must contain 1 to 96 characters")
        try:
            template = strict_json_loads(args.request.read_text(encoding="utf-8"))
        except (OSError, UnicodeDecodeError, ValueError) as error:
            raise BrokerError(f"cannot read request: {error}") from error
        if not isinstance(template, dict) or template.get("schema_version") != 1:
            raise BrokerError("input request must be an object using schema_version 1")
        if not isinstance(template.get("instruction"), str) or not template["instruction"].strip():
            raise BrokerError("input request needs a non-empty instruction")
        if args.observe_only:
            template["observe_only"] = True
        catalog_profile_id, actions, capabilities = discover_actions(
            args.actionctl, args.timeout
        )
        if catalog_profile_id != args.profile:
            raise BrokerError(
                f"Action API profile {catalog_profile_id!r} does not match --profile {args.profile!r}"
            )
        if not actions:
            raise BrokerError("no profile-compatible built-in actions are available")
        if args.profile_config:
            try:
                profile = strict_json_loads(args.profile_config.read_text(encoding="utf-8"))
            except (OSError, UnicodeDecodeError, ValueError) as error:
                raise BrokerError(f"cannot read robot profile: {error}") from error
            profile_capabilities = profile.get("capabilities") if isinstance(profile, dict) else None
            if (not isinstance(profile, dict) or profile.get("schema_version") != 1 or
                    profile.get("robot_id") != args.profile or not isinstance(profile_capabilities, list)):
                raise BrokerError("robot profile must be schema_version 1 and match --profile")
            capability_values: set[str] = set()
            for capability in profile_capabilities:
                if not isinstance(capability, dict):
                    raise BrokerError("robot profile has malformed capabilities")
                name, version = capability.get("id"), capability.get("interface_version")
                if (not isinstance(name, str) or not CAPABILITY_ID.fullmatch(name) or
                        isinstance(version, bool) or not isinstance(version, int) or version < 1):
                    raise BrokerError("robot profile has malformed capabilities")
                value = f"{name}@{version}"
                if value in capability_values:
                    raise BrokerError("robot profile has duplicate capabilities")
                capability_values.add(value)
            capabilities = sorted(capability_values)
            missing = {
                capability
                for action in actions
                for capability in action["required_capabilities"]
            } - set(capabilities)
            if missing:
                raise BrokerError("robot profile omits catalog requirements: " + ", ".join(sorted(missing)))
        observation_capture_ns: int | None = None
        if args.observation_url:
            observation, observation_capture_ns = fetch_observation(
                args.observation_url, args.profile, args.timeout,
                args.max_observation_age_ms)
            template["observation"] = observation
        elif not isinstance(template.get("observation"), dict):
            raise BrokerError("input request needs an observation object or --observation-url")
        elif args.dispatch:
            observation_capture_ns = validate_observation_timestamp(
                template["observation"], args.max_observation_age_ms)
        request = make_action_request(template, args.profile, actions, capabilities)
        history: list[dict[str, Any]] = []
        request["robot"]["task_history"] = history
        completed_actions: list[dict[str, Any]] = []
        for _ in range(args.max_actions if args.closed_loop else 1):
            proposal = infer(request, str(args.vla), args.timeout)
            decision = proposal.get("decision", "act")
            if decision == "complete":
                confidence = proposal.get("confidence")
                explanation = proposal.get("explanation", "")
                if (isinstance(confidence, bool) or not isinstance(confidence, (int, float)) or
                        not 0.0 <= confidence <= 1.0 or not isinstance(explanation, str) or
                        len(explanation) > 2048 or
                        "action_id" in proposal or "arguments" in proposal):
                    raise BrokerError("VLA task completion decision is malformed")
                print(json.dumps({"schema_version": 1, "state": "completed",
                                  "actions": completed_actions, "decision": proposal}, indent=2))
                return 0
            if args.observe_only:
                raise BrokerError(
                    "observe-only request returned an action proposal; no action was dispatched"
                )
            action_id = proposal.get("action_id")
            arguments = proposal.get("arguments")
            if decision != "act" or not isinstance(action_id, str) or not isinstance(arguments, dict):
                raise BrokerError("VLA proposal is missing a supported action_id or arguments object")
            action = next((item for item in actions if item["id"] == action_id), None)
            if action is None:
                raise BrokerError("VLA proposal selected an action outside the current built-in catalog")
            reject_low_level_goal_fields(arguments)
            try:
                validate_goal_value(action["arguments_schema"], arguments)
            except (KeyError, TypeError) as error:
                raise BrokerError(f"built-in action arguments could not be checked: {error}") from error
            required = proposal.get("required_capabilities", [])
            if (not isinstance(required, list) or
                    required != action["required_capabilities"] or
                    any(capability not in capabilities for capability in required)):
                raise BrokerError("VLA proposal capabilities do not match the selected action contract")
            if not args.dispatch:
                print(json.dumps({"schema_version": 1, "dispatched": False,
                                  "proposal": proposal}, indent=2))
                return 0
            if (observation_capture_ns is not None and
                    time.monotonic_ns() - observation_capture_ns > args.max_observation_age_ms * 1_000_000):
                raise BrokerError("observation became stale before dispatch; capture again and retry")
            goal_id = "vla-" + uuid.uuid4().hex[:24]
            arguments_json = json.dumps(arguments, separators=(",", ":"), ensure_ascii=False)
            if len(arguments_json.encode("utf-8")) > 768:
                raise BrokerError("built-in action arguments exceed the 768-byte limit")
            payload_size = len(f"{goal_id}|{arguments_json}".encode("utf-8"))
            if payload_size >= 1024:
                raise BrokerError("built-in action arguments exceed Action API IPC capacity")
            command = [args.actionctl, "execute", action_id, goal_id, arguments_json]
            result = run_command(command, args.timeout)
            state = wait_for_action(
                args.actionctl, action_id, goal_id, args.timeout, args.goal_timeout
            )
            action_result = {
                "action_id": action_id,
                "goal_id": goal_id,
                "arguments": arguments,
                "state": state,
            }
            completed_actions.append(action_result)
            if state == "failed":
                raise BrokerError(f"built-in action goal {goal_id} failed; last dispatch response: {result}")
            if not args.closed_loop:
                print(json.dumps({"schema_version": 1, "dispatched": True, "state": state,
                                  **action_result, "result": result,
                                  "proposal": proposal}, indent=2))
                return 0
            history.append({**action_result, "explanation": proposal.get("explanation", "")})
            observation, observation_capture_ns = fetch_observation(
                args.observation_url, args.profile, args.timeout,
                args.max_observation_age_ms)
            request["observation"] = observation
        print(json.dumps({"schema_version": 1, "state": "action_limit",
                          "actions": completed_actions,
                          "message": "task is not complete; run again with a fresh observation"}, indent=2))
        return 2
    except BrokerError as error:
        print(f"asteroid-task-broker: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
