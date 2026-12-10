from __future__ import annotations

import io
import json
import os
import threading
from pathlib import Path
from types import SimpleNamespace

import pytest
from typer.testing import CliRunner

from asteroid_cli import host_audio as host_audio_module
from asteroid_cli import main

runner = CliRunner()


def _write_h1_profile(tmp_path: Path) -> Path:
    profile = tmp_path / "profile.json"
    profile.write_text(
        json.dumps(
            {
                "schema_version": 1,
                "robot_id": "unitree.h1.reference",
                "hardware_adapter": {"id": "mujoco.tcp", "interface_version": 1},
            }
        ),
        encoding="utf-8",
    )
    return profile


def test_robot_id_rejects_path_traversal() -> None:
    with pytest.raises(main.CommandError, match="Robot ID"):
        main._validate_robot_id("../escape")


def test_ai_configure_opens_setup_gui(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    opened: list[str] = []
    monkeypatch.setattr(main, "run_setup_gui", lambda provider_id: opened.append(provider_id))

    result = runner.invoke(main.app, ["ai", "configure"])

    assert result.exit_code == 0, result.output
    assert opened == ["google.gemini-robotics-er-2"]


@pytest.mark.parametrize("include_registry", [False, True])
def test_packaged_setup_checks_ai_and_audio_runtime(
    monkeypatch: pytest.MonkeyPatch,
    tmp_path: Path,
    include_registry: bool,
) -> None:
    runtime = tmp_path / "runtime"
    output = runtime / "output"
    output.mkdir(parents=True)
    for filename in ("ifs.bin", "disk-qemu.vmdk", "disk-qemu"):
        (output / filename).touch()
    if include_registry:
        registry = tmp_path / "ai/vla/providers.json"
        registry.parent.mkdir(parents=True)
        registry.write_text('{"schema_version": 1, "providers": []}', encoding="utf-8")

    monkeypatch.setattr(main, "PACKAGE_MODE", True)
    monkeypatch.setattr(main, "ROOT", tmp_path)
    monkeypatch.setattr(main, "PACKAGED_RUNTIME", runtime)
    monkeypatch.setattr(main.os, "access", lambda *_args: True)
    monkeypatch.setattr(main.shutil, "which", lambda _name: "/usr/bin/tool")
    monkeypatch.setattr(main, "_runtime_import_available", lambda _module: True)
    monkeypatch.setitem(
        main.sys.modules,
        "sounddevice",
        SimpleNamespace(RawInputStream=lambda: None),
    )

    result = runner.invoke(main.app, ["setup"])

    assert ("Gemini provider registry: available" in result.output) is include_registry
    assert "Gemini SDK: available" in result.output
    assert "Secure credential support: available" in result.output
    assert "Desktop setup support: available" in result.output
    assert "Host microphone support: available" in result.output
    assert "Host speech output: available" in result.output
    assert result.exit_code == (0 if include_registry else 1)


def test_robot_actions_prints_the_profile_catalog(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    catalog = {
        "schema_version": 1,
        "robot_profile_id": "unitree.h1.reference",
        "actions": [
            {
                "id": "humanoid.wave",
                "description": "Raise and return the left arm.",
            }
        ],
    }
    monkeypatch.setattr(main, "_robot_action_catalog", lambda _robot_id: catalog)

    result = runner.invoke(main.app, ["robot", "actions", "sim-h1"])

    assert result.exit_code == 0, result.output
    assert json.loads(result.output) == catalog


def test_robot_actions_reports_catalog_errors(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    def fail(_robot_id: str) -> dict[str, object]:
        raise main.CommandError("Action API is unavailable")

    monkeypatch.setattr(main, "_robot_action_catalog", fail)

    result = runner.invoke(main.app, ["robot", "actions", "sim-h1"])

    assert result.exit_code == 1
    assert "Action API is unavailable" in result.output


def test_catalog_action_invocation_validates_and_dispatches_profile_action(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    catalog = {
        "actions": [
            {
                "id": "humanoid.wave",
                "description": "Raise and return the left arm.",
                "arguments_schema": {
                    "type": "object",
                    "properties": {
                        "repetitions": {
                            "type": "integer",
                            "minimum": 1,
                            "maximum": 3,
                        }
                    },
                    "required": ["repetitions"],
                    "additionalProperties": False,
                },
            }
        ]
    }
    dispatched: list[tuple[str, dict[str, object]]] = []
    monkeypatch.setattr(
        main,
        "_dispatch_cli_action",
        lambda _robot, action_id, arguments: dispatched.append((action_id, arguments)),
    )

    main._dispatch_catalog_action(
        "asteroid-dev", catalog, "humanoid.wave", '{"repetitions":2}'
    )

    assert dispatched == [("humanoid.wave", {"repetitions": 2})]
    with pytest.raises(main.CommandError, match="catalog-defined bounds"):
        main._dispatch_catalog_action(
            "asteroid-dev", catalog, "humanoid.wave", '{"repetitions":4}'
        )
    with pytest.raises(main.CommandError, match="missing fields"):
        main._dispatch_catalog_action("asteroid-dev", catalog, "humanoid.wave", "{}")


def test_catalog_action_ids_are_accepted_as_prompt_commands(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    catalog = {
        "actions": [
            {
                "id": "humanoid.arms.raise",
                "description": "Raise both arms.",
                "arguments_schema": {
                    "type": "object",
                    "properties": {},
                    "additionalProperties": False,
                },
            }
        ]
    }
    calls: list[tuple[str, str]] = []
    monkeypatch.setattr(
        main,
        "_dispatch_catalog_action",
        lambda _robot, _catalog, action_id, arguments: calls.append(
            (action_id, arguments)
        ),
    )

    assert main._handle_catalog_action_command(
        "asteroid-dev",
        catalog,
        "humanoid.arms.raise {}",
        ["humanoid.arms.raise", "{}"],
    )
    assert main._handle_catalog_action_command(
        "asteroid-dev",
        catalog,
        "action humanoid.arms.raise {}",
        ["action", "humanoid.arms.raise", "{}"],
    )
    assert not main._handle_catalog_action_command(
        "asteroid-dev", catalog, "unlisted.action {}", ["unlisted.action", "{}"]
    )
    assert calls == [
        ("humanoid.arms.raise", "{}"),
        ("humanoid.arms.raise", "{}"),
    ]


def test_catalog_action_invocation_rejects_duplicate_or_unknown_actions() -> None:
    catalog = {
        "actions": [
            {
                "id": "humanoid.wave",
                "description": "Raise and return the left arm.",
                "arguments_schema": {
                    "type": "object",
                    "properties": {},
                    "additionalProperties": False,
                },
            }
        ]
    }

    with pytest.raises(main.CommandError, match="duplicate JSON key"):
        main._dispatch_catalog_action(
            "asteroid-dev", catalog, "humanoid.wave", '{"x":1,"x":2}'
        )
    with pytest.raises(main.CommandError, match="not active"):
        main._dispatch_catalog_action(
            "asteroid-dev", catalog, "humanoid.wave.right", "{}"
        )


def test_interactive_help_explains_action_ids_and_uses_active_catalog(
    capsys: pytest.CaptureFixture[str],
) -> None:
    main._print_interactive_help(
        {
            "actions": [
                {
                    "id": "humanoid.arms.raise",
                    "description": "Raise both arms.",
                    "arguments_schema": {
                        "type": "object",
                        "properties": {},
                        "additionalProperties": False,
                    },
                }
            ]
        },
        vision_available=True,
    )

    output = capsys.readouterr().out
    assert "action <id> <JSON object>" in output
    assert "humanoid.arms.raise: Raise both arms." in output
    assert "wave [1-3]" not in output
    assert "see" in output
    assert "latest camera view" in output


def test_profile_vision_availability_comes_from_camera_capability(
    tmp_path: Path,
) -> None:
    profile = tmp_path / "profile.json"
    profile.write_text(
        json.dumps(
            {
                "schema_version": 1,
                "robot_id": "asteroid.humanoid.reference",
                "capabilities": [{"id": "camera.frame", "interface_version": 1}],
            }
        ),
        encoding="utf-8",
    )

    assert main._profile_has_capability(profile, "camera.frame")
    assert not main._profile_has_capability(profile, "vision.read")


def test_gemini_wait_shows_spinner_on_interactive_terminal(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    class Terminal(io.StringIO):
        def isatty(self) -> bool:
            return True

    terminal = Terminal()
    monkeypatch.setattr(main.sys, "stderr", terminal)

    def delayed_run(
        command: list[str], **_kwargs: object
    ) -> main.subprocess.CompletedProcess[str]:
        threading.Event().wait(0.15)
        return main.subprocess.CompletedProcess(command, 0, "done", "")

    monkeypatch.setattr(main.subprocess, "run", delayed_run)

    result = main._run_with_terminal_spinner(
        ["fake-gemini-broker"], cwd=Path.cwd(), env={}
    )

    assert result.stdout == "done"
    assert "Asteroid is waiting for Gemini" in terminal.getvalue()


def test_platform_services_config_connects_qnx_to_host_mujoco() -> None:
    config = main._platform_services_config(
        "192.168.122.1", "/tmp/asteroid-safety-policy.conf"
    )

    assert "service hardware asteroid.hardware" in config
    assert "--host 192.168.122.1 --port 7777" in config
    assert "--policy /tmp/asteroid-safety-policy.conf" in config
    assert "asteroid_humanoid_wave_action" in config
    assert "asteroid_gripper_action" in config
    assert "asteroid_profile_motion_action" in config


def test_virtual_services_config_does_not_depend_on_mujoco() -> None:
    config = main._virtual_platform_services_config(
        "/tmp/asteroid-safety-policy-reference-only.conf"
    )

    assert "asteroid_virtual_hardware_service" in config
    assert "asteroid_hardware_service" not in config
    assert "7777" not in config
    assert "--policy /tmp/asteroid-safety-policy-reference-only.conf" in config
    assert "asteroid_profile_motion_action" in config


def test_microphone_capture_uses_mono_16khz_pcm(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    captured: dict[str, object] = {}

    class Stream:
        def __enter__(self) -> Stream:
            return self

        def __exit__(self, *_args: object) -> None:
            return None

        def read(self, frames: int) -> tuple[bytes, bool]:
            captured["frames"] = frames
            return b"\x00\x00" * frames, False

    fake_audio = SimpleNamespace(
        RawInputStream=lambda **kwargs: captured.update(kwargs) or Stream(),
        PortAudioError=RuntimeError,
    )
    fake_stdin = SimpleNamespace(isatty=lambda: True, readline=lambda: "\n")
    monkeypatch.setitem(main.sys.modules, "sounddevice", fake_audio)
    monkeypatch.setattr(main.sys, "stdin", fake_stdin)
    monkeypatch.setattr("builtins.input", lambda _prompt: "")
    monkeypatch.setattr(
        host_audio_module.select, "select", lambda *_args: ([fake_stdin], [], [])
    )

    audio = main._capture_microphone_audio()

    assert captured["samplerate"] == 16_000
    assert captured["channels"] == 1
    assert captured["dtype"] == "int16"
    assert captured["frames"] == 1_600
    assert len(audio) == 3_200


def test_gemini_voice_request_omits_observation_service_and_encodes_pcm(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    config = main.RobotConfig(
        robot_id="asteroid-dev",
        profile=tmp_path / "profile.json",
        safety_policy=tmp_path / "safety.conf",
        ssh_public_key=tmp_path / "id_ed25519.pub",
        profile_id="asteroid.humanoid.reference",
    )
    captured: dict[str, object] = {}

    def fake_run(
        command: list[str], **_kwargs: object
    ) -> main.subprocess.CompletedProcess[str]:
        captured["command"] = command
        captured["request"] = json.loads(
            Path(command[2]).read_text(encoding="utf-8")
        )
        return main.subprocess.CompletedProcess(command, 0, "{}", "")

    monkeypatch.setattr(main.subprocess, "run", fake_run)
    pcm = b"\x00\x01" * 1600

    main._run_gemini_request(
        config,
        "192.0.2.10",
        "Interpret the spoken instruction.",
        observation_service=False,
        audio_bytes=pcm,
    )

    request = captured["request"]
    assert request["audio"] == {
        "mime_type": "audio/pcm;rate=16000",
        "data_base64": main.base64.b64encode(pcm).decode("ascii"),
    }
    assert request["observation"]["state"]["source"] == "virtual_reference_no_physics"
    assert "--observation-url" not in captured["command"]


def test_observe_only_request_uses_camera_service_without_dispatch(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    config = main.RobotConfig(
        robot_id="h1-dev",
        profile=tmp_path / "profile.json",
        safety_policy=tmp_path / "safety.conf",
        ssh_public_key=tmp_path / "id_ed25519.pub",
        profile_id="unitree.h1.reference",
    )
    captured: dict[str, object] = {}

    def fake_run(
        command: list[str], **_kwargs: object
    ) -> main.subprocess.CompletedProcess[str]:
        captured["command"] = command
        captured["request"] = json.loads(
            Path(command[2]).read_text(encoding="utf-8")
        )
        return main.subprocess.CompletedProcess(command, 0, "{}", "")

    monkeypatch.setattr(main.subprocess, "run", fake_run)

    main._run_gemini_request(
        config,
        "192.0.2.10",
        "Describe the camera view.",
        observation_service=True,
        observe_only=True,
    )

    command = captured["command"]
    request = captured["request"]
    assert request["observe_only"] is True
    assert "--observation-url" in command
    assert "--observe-only" in command
    assert "--dispatch" not in command


def test_speech_output_uses_host_tts_without_shell(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    captured: dict[str, object] = {}

    def fake_run(command: list[str], **kwargs: object) -> main.subprocess.CompletedProcess[str]:
        captured["command"] = command
        captured.update(kwargs)
        return main.subprocess.CompletedProcess(command, 0, "", "")

    monkeypatch.setattr(main.shutil, "which", lambda name: "/usr/bin/espeak-ng")
    monkeypatch.setattr(main.subprocess, "run", fake_run)

    main._speak_task_result(
        json.dumps(
            {
                "schema_version": 1,
                "state": "completed",
                "action_id": "humanoid.wave",
                "proposal": {
                    "explanation": "A bounded wave is available.",
                },
            }
        )
    )

    assert captured["command"] == ["/usr/bin/espeak-ng", "--stdin"]
    assert captured["input"] == "A bounded wave is available. Asteroid reports humanoid.wave completed."
    assert captured["capture_output"] is True


def test_typed_ask_speaks_the_gemini_result(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    profile = tmp_path / "profile.json"
    profile.write_text(
        json.dumps(
            {
                "schema_version": 1,
                "robot_id": "asteroid.humanoid.reference",
                "hardware_adapter": {"id": "asteroid.virtual.reference"},
            }
        ),
        encoding="utf-8",
    )
    workspace = tmp_path / "robots/asteroid-dev"
    image_workspace = workspace / "image"
    output = image_workspace / "output"
    output.mkdir(parents=True)
    (output / "disk-qemu.vmdk").touch()
    config = main.RobotConfig(
        robot_id="asteroid-dev",
        profile=profile,
        safety_policy=tmp_path / "safety.conf",
        ssh_public_key=tmp_path / "id_ed25519.pub",
        profile_id="asteroid.humanoid.reference",
    )
    catalog = {
        "schema_version": 1,
        "robot_profile_id": "asteroid.humanoid.reference",
        "actions": [],
    }
    requests: list[dict[str, object]] = []
    commands = iter(("ask wave once", "quit"))

    monkeypatch.setattr(main, "PACKAGE_MODE", False)
    monkeypatch.setattr(
        main,
        "_read_robot_config",
        lambda _robot_id: (config, workspace, image_workspace),
    )
    monkeypatch.setattr(main, "_require_qnx_environment", lambda: ({}, Path("/qnx")))
    monkeypatch.setattr(main, "_boot_guest", lambda _robot_id: None)
    monkeypatch.setattr(main, "_robot_ip", lambda _robot_id: "192.0.2.10")
    monkeypatch.setattr(main, "_wait_for_guest_ssh", lambda *_args: None)
    monkeypatch.setattr(main, "_start_qnx_services", lambda *_args: None)
    monkeypatch.setattr(main, "_wait_for_actions", lambda *_args: catalog)
    monkeypatch.setattr(main, "_cleanup_control_files", lambda _robot_id: None)
    monkeypatch.setattr(main, "_stop_guest", lambda _robot_id: None)
    monkeypatch.setattr(main, "get_api_key", lambda _provider_id: "test-key")
    monkeypatch.setattr(
        main,
        "_run_gemini_request",
        lambda *_args, **kwargs: requests.append(kwargs),
    )
    monkeypatch.setattr("builtins.input", lambda _prompt: next(commands))

    main.robot_control("asteroid-dev")

    assert len(requests) == 1
    assert requests[0]["speak_result"] is True
    assert requests[0]["observation_service"] is False


def test_qnx_service_startup_log_is_printed_before_interactive_prompt(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    robot_id = "asteroid-dev"
    monkeypatch.setattr(main, "ROBOT_ROOT", tmp_path / "robots")
    log_path = main.ROBOT_ROOT / robot_id / "services.control.log"
    log_path.parent.mkdir(parents=True)
    log_path.write_text(
        "timestamp=now service=supervisor severity=INFO event=all healthy\n"
        "Managed 5 services. Commands: status, stop\n",
        encoding="utf-8",
    )
    process = SimpleNamespace(poll=lambda: None)

    main._show_qnx_service_startup_log(robot_id, process)

    assert capsys.readouterr().out.endswith(
        "Managed 5 services. Commands: status, stop\n"
    )


def test_qnx_service_output_is_redirected_from_the_terminal(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    config = main.RobotConfig(
        robot_id="asteroid-dev",
        profile=tmp_path / "profile.json",
        safety_policy=tmp_path / "safety.conf",
        ssh_public_key=tmp_path / "id_ed25519.pub",
        profile_id="asteroid.humanoid.reference",
    )
    workspace = tmp_path / "robots/asteroid-dev"
    workspace.mkdir(parents=True)
    monkeypatch.setattr(main, "ROBOT_ROOT", tmp_path / "robots")
    monkeypatch.setattr(main, "_scp_to_guest", lambda *_args: None)
    monkeypatch.setattr(main, "_ssh_base", lambda *_args: ["ssh"])
    captured: dict[str, object] = {}

    def fake_popen(command, **kwargs):
        captured.update(kwargs)
        return SimpleNamespace(command=command)

    monkeypatch.setattr(main.subprocess, "Popen", fake_popen)

    main._start_qnx_services(
        config, "192.0.2.10", "", None, "asteroid.virtual.reference"
    )

    log_path = workspace / "services.control.log"
    assert captured["stdout"].name == str(log_path)
    assert captured["stderr"] == main.subprocess.STDOUT
    assert log_path.stat().st_mode & 0o777 == 0o600


def test_mujoco_test_command_runs_complete_h1_session_and_cleans_up(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    config = SimpleNamespace(robot_id="h1-dev")
    workspace = tmp_path / "h1-dev"
    image_workspace = workspace / "image"
    image_workspace.mkdir(parents=True)
    started: list[str] = []
    stopped: list[object] = []
    events: list[str] = []

    class Process:
        returncode = 0

        def poll(self) -> int | None:
            return None

        def wait(self, timeout: float | None = None) -> None:
            del timeout

    simulator = Process()
    observation = Process()
    monkeypatch.setattr(main, "PACKAGE_MODE", False)
    monkeypatch.setattr(main, "_require_qnx_environment", lambda: ({}, Path("/qnx")))
    monkeypatch.setattr(
        main,
        "_ensure_mujoco_robot",
        lambda robot_id: (
            events.append(f"configure:{robot_id}") or config,
            workspace,
            image_workspace,
        ),
    )

    def build_image(robot_id: str) -> None:
        events.append(f"build:{robot_id}")
        output = image_workspace / "output"
        output.mkdir()
        (output / "disk-qemu.vmdk").touch()

    monkeypatch.setattr(main, "_image_build", build_image)
    monkeypatch.setattr(
        main, "_boot_guest", lambda robot_id: events.append(f"boot:{robot_id}")
    )
    monkeypatch.setattr(main, "_robot_ip", lambda _robot_id: "192.0.2.10")
    monkeypatch.setattr(
        main,
        "_wait_for_guest_ssh",
        lambda robot_id, address: events.append(f"ssh:{robot_id}:{address}"),
    )
    monkeypatch.setattr(
        main, "_host_address_for_guest", lambda _address: "192.0.2.1"
    )
    monkeypatch.setattr(
        main,
        "_start_mujoco",
        lambda *_args: started.append("mujoco") or simulator,
    )
    monkeypatch.setattr(
        main,
        "_start_observation_service",
        lambda *_args: started.append("observation") or observation,
    )
    monkeypatch.setattr(
        main,
        "robot_control",
        lambda robot_id, simulation_motion: events.append(
            f"control:{robot_id}:{simulation_motion}"
        ),
    )
    monkeypatch.setattr(main, "_stop_process", stopped.append)
    monkeypatch.setattr(
        main, "_stop_guest", lambda robot_id: events.append(f"stop:{robot_id}")
    )

    result = runner.invoke(main.app, ["test", "mujoco"])

    assert result.exit_code == 0, result.output
    assert started == ["mujoco", "observation"]
    assert events == [
        "configure:h1-dev",
        "build:h1-dev",
        "boot:h1-dev",
        "ssh:h1-dev:192.0.2.10",
        "control:h1-dev:True",
        "stop:h1-dev",
    ]
    assert stopped == [observation, simulator]


def test_ensure_mujoco_robot_creates_profile_and_local_ssh_identity(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    root = tmp_path / "source"
    fixture = root / "testing/mujoco/asteroidbot"
    fixture.mkdir(parents=True)
    profile = fixture / "robot_profile.json"
    profile.write_text("{}", encoding="utf-8")
    safety_policy = fixture / "safety_policy.conf"
    safety_policy.write_text("fail-closed\n", encoding="utf-8")
    robot_root = tmp_path / "state/robots"
    workspace = robot_root / "h1-dev"
    commands: list[list[str]] = []
    configurations: list[tuple[object, ...]] = []
    config = SimpleNamespace(robot_id="h1-dev")

    def fake_run(command: list[str], **_kwargs: object) -> None:
        commands.append(command)
        private_key = Path(command[-1])
        private_key.write_text("private", encoding="utf-8")
        private_key.with_suffix(".pub").write_text("public\n", encoding="utf-8")

    def fake_create(*args: object, **kwargs: object) -> None:
        configurations.append((*args, kwargs))
        (workspace / "robot.json").write_text("{}", encoding="utf-8")

    monkeypatch.setattr(main, "ROOT", root)
    monkeypatch.setattr(main, "ROBOT_ROOT", robot_root)
    monkeypatch.setattr(main, "PACKAGE_MODE", False)
    monkeypatch.setattr(main, "_run", fake_run)
    monkeypatch.setattr(main, "_create_robot_configuration", fake_create)
    monkeypatch.setattr(
        main,
        "_read_robot_config",
        lambda _robot_id: (config, workspace, workspace / "image"),
    )

    result = main._ensure_mujoco_robot("h1-dev")

    assert result == (config, workspace, workspace / "image")
    assert commands[0][0:4] == ["ssh-keygen", "-q", "-t", "ed25519"]
    assert configurations == [
        (
            "h1-dev",
            profile,
            safety_policy,
            workspace / "id_ed25519.pub",
            {"allow_generated_key_workspace": True},
        )
    ]


def test_mujoco_test_leaves_a_previously_running_guest_running(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    config = SimpleNamespace(robot_id="h1-dev")
    workspace = tmp_path / "h1-dev"
    image_workspace = workspace / "image"
    output = image_workspace / "output"
    output.mkdir(parents=True)
    (output / "disk-qemu.vmdk").touch()
    (output / "qemu.pid").write_text(str(os.getpid()), encoding="ascii")
    manifest = image_workspace / "local/snippets/data_files.custom"
    manifest.parent.mkdir(parents=True)
    manifest.write_text(
        "[type=file] asteroid/bin/asteroid_observationctl=/build/asteroid_observationctl\n",
        encoding="utf-8",
    )
    stopped_processes: list[object] = []

    class Process:
        returncode = 0

        def poll(self) -> int | None:
            return None

        def wait(self, timeout: float | None = None) -> None:
            del timeout

    process = Process()
    monkeypatch.setattr(main, "PACKAGE_MODE", False)
    monkeypatch.setattr(main, "_require_qnx_environment", lambda: ({}, Path("/qnx")))
    monkeypatch.setattr(
        main,
        "_ensure_mujoco_robot",
        lambda _robot_id: (config, workspace, image_workspace),
    )
    monkeypatch.setattr(
        main, "_boot_guest", lambda _robot_id: pytest.fail("guest should be reused")
    )
    monkeypatch.setattr(
        main, "_robot_ip", lambda _robot_id: "192.0.2.10"
    )
    monkeypatch.setattr(main, "_wait_for_guest_ssh", lambda *_args: None)
    monkeypatch.setattr(main, "_host_address_for_guest", lambda _address: "192.0.2.1")
    monkeypatch.setattr(main, "_start_mujoco", lambda *_args: process)
    monkeypatch.setattr(main, "_start_observation_service", lambda *_args: process)
    monkeypatch.setattr(main, "robot_control", lambda *_args, **_kwargs: None)
    monkeypatch.setattr(main, "_stop_process", stopped_processes.append)
    monkeypatch.setattr(
        main, "_stop_guest", lambda _robot_id: pytest.fail("existing guest must remain")
    )

    result = runner.invoke(main.app, ["test", "mujoco"])

    assert result.exit_code == 0, result.output
    assert "Reusing running QEMU process" in result.output
    assert stopped_processes == [process, process]


def test_robot_control_connects_to_fixture_without_starting_it(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    profile = _write_h1_profile(tmp_path)
    config = main.RobotConfig(
        robot_id="h1-local",
        profile=profile,
        safety_policy=tmp_path / "safety.conf",
        ssh_public_key=tmp_path / "id_ed25519.pub",
        profile_id="unitree.h1.reference",
    )
    image_workspace = tmp_path / "image"
    output = image_workspace / "output"
    output.mkdir(parents=True)
    (output / "disk-qemu.vmdk").touch()
    (output / "qemu.pid").write_text("123\n", encoding="ascii")
    connected: list[tuple[object, ...]] = []
    stdin = SimpleNamespace(write=lambda _value: None, flush=lambda: None, close=lambda: None)
    supervisor = SimpleNamespace(
        poll=lambda: None,
        stdin=stdin,
        wait=lambda timeout: None,
        terminate=lambda: None,
        kill=lambda: None,
    )
    catalog = {
        "robot_profile_id": "unitree.h1.reference",
        "actions": [{"id": "humanoid.wave", "description": "Wave."}],
    }

    monkeypatch.setattr(
        main,
        "_read_robot_config",
        lambda _robot_id: (config, tmp_path, image_workspace),
    )
    monkeypatch.setattr(main, "_require_qnx_environment", lambda: (None, None))
    monkeypatch.setattr(main.os, "kill", lambda _pid, _signal: None)
    monkeypatch.setattr(main, "_robot_ip", lambda _robot_id: "192.0.2.10")
    monkeypatch.setattr(main, "_wait_for_guest_ssh", lambda *_args: tmp_path / "known_hosts")
    monkeypatch.setattr(
        main, "_host_address_for_guest", lambda _address: "192.0.2.1"
    )
    monkeypatch.setattr(
        main,
        "_wait_for_external_tcp",
        lambda *args: connected.append(args),
    )
    monkeypatch.setattr(
        main, "_start_mujoco", lambda *_args: pytest.fail("control must not start MuJoCo")
    )
    monkeypatch.setattr(main, "_start_qnx_services", lambda *_args: supervisor)
    monkeypatch.setattr(main, "_wait_for_actions", lambda *_args: catalog)
    monkeypatch.setattr(main, "_cleanup_control_files", lambda _robot_id: None)
    monkeypatch.setattr(
        main, "_qnx_command", lambda *_args, **_kwargs: pytest.fail("QEMU is already running")
    )

    result = runner.invoke(main.app, ["robot", "control", "h1-local"], input="quit\n")

    assert result.exit_code == 0, result.output
    assert connected == [("192.0.2.1", 7777, "MuJoCo test bridge")]
    assert "Asteroid ready" in result.output


def test_simulation_policy_is_explicitly_enabled_only_in_generated_copy(
    tmp_path: Path,
) -> None:
    profile = _write_h1_profile(tmp_path)
    policy = tmp_path / "safety.conf"
    policy.write_text(
        "schema_version=1\nrobot_enabled=false\nemergency_stop_active=true\n",
        encoding="utf-8",
    )
    config = main.RobotConfig(
        robot_id="h1-local",
        profile=profile,
        safety_policy=policy,
        ssh_public_key=tmp_path / "id_ed25519.pub",
        profile_id="unitree.h1.reference",
    )

    generated = main._simulation_motion_policy(config, tmp_path)
    original_text = policy.read_text(encoding="utf-8")
    generated_text = generated.read_text(encoding="utf-8")

    assert "robot_enabled=false" in original_text
    assert "emergency_stop_active=true" in original_text
    assert "robot_enabled=true" in generated_text
    assert "emergency_stop_active=false" in generated_text
    assert "Never use on physical hardware" in generated_text


def test_simulation_policy_refuses_non_fail_closed_source(tmp_path: Path) -> None:
    profile = _write_h1_profile(tmp_path)
    policy = tmp_path / "safety.conf"
    policy.write_text(
        "schema_version=1\nrobot_enabled=true\nemergency_stop_active=false\n",
        encoding="utf-8",
    )
    config = main.RobotConfig(
        robot_id="h1-local",
        profile=profile,
        safety_policy=policy,
        ssh_public_key=tmp_path / "id_ed25519.pub",
        profile_id="unitree.h1.reference",
    )

    with pytest.raises(main.CommandError, match="requires a policy"):
        main._simulation_motion_policy(config, tmp_path)


def test_control_action_dispatch_reports_terminal_completion(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    states = iter(("running", "completed"))
    calls: list[list[str]] = []

    def fake_ssh(_robot_id: str, command: list[str]) -> SimpleNamespace:
        calls.append(command)
        if command[1] == "execute":
            return SimpleNamespace(stdout=f"running {command[4]}")
        return SimpleNamespace(stdout=f"{command[3]} {next(states)}")

    monkeypatch.setattr(
        main,
        "_ssh",
        fake_ssh,
    )
    monkeypatch.setattr(main.time, "sleep", lambda _seconds: None)

    main._dispatch_cli_action(
        "h1-local", "humanoid.wave", {"repetitions": 1}
    )

    assert calls[0][1] == "execute"
    assert calls[1][1] == "status"


def test_ssh_quotes_json_arguments_for_remote_shell(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    config = main.RobotConfig(
        robot_id="h1-local",
        profile=tmp_path / "profile.json",
        safety_policy=tmp_path / "safety.conf",
        ssh_public_key=tmp_path / "id_ed25519.pub",
        profile_id="unitree.h1.reference",
    )
    commands: list[list[str]] = []
    run_options: list[dict[str, object]] = []

    def fake_run(command: list[str], **kwargs: object) -> SimpleNamespace:
        commands.append(command)
        run_options.append(kwargs)
        return SimpleNamespace(stdout="accepted")

    monkeypatch.setattr(
        main, "_read_robot_config", lambda _robot_id: (config, tmp_path, tmp_path)
    )
    monkeypatch.setattr(main, "_robot_ip", lambda _robot_id: "192.0.2.2")
    monkeypatch.setattr(
        main, "_trust_guest_host_key", lambda _robot_id, _address: tmp_path / "known_hosts"
    )
    monkeypatch.setattr(
        main,
        "_run",
        fake_run,
    )

    result = main._ssh(
        "h1-local",
        [
            "/data/asteroid/bin/asteroid_actionctl",
            "execute",
            "humanoid.wave",
            "goal-1",
            '{"repetitions":1}',
        ],
    )

    assert result.stdout == "accepted"
    assert run_options[0]["stdin"] == main.subprocess.DEVNULL
    assert commands[0][-1] == (
        "/data/asteroid/bin/asteroid_actionctl execute humanoid.wave goal-1 "
        "'{\"repetitions\":1}'"
    )


def test_control_waits_until_profile_actions_are_registered(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    empty_catalog = {
        "schema_version": 1,
        "robot_profile_id": "unitree.h1.reference",
        "actions": [],
    }
    active_catalog = {
        **empty_catalog,
        "actions": [{"id": "humanoid.wave", "description": "Raise and return the arm."}],
    }
    catalogs = iter((empty_catalog, active_catalog))
    calls = 0

    def get_catalog(_robot_id: str) -> dict[str, object]:
        nonlocal calls
        calls += 1
        return next(catalogs)

    monkeypatch.setattr(main, "_robot_action_catalog", get_catalog)
    monkeypatch.setattr(main.time, "sleep", lambda _seconds: None)
    process = SimpleNamespace(poll=lambda: None)

    result = main._wait_for_actions("h1-local", process)

    assert result == active_catalog
    assert calls == 2


def test_control_waits_for_guest_ssh_to_start(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    calls = 0

    def trust_guest(_robot_id: str, _address: str) -> Path:
        nonlocal calls
        calls += 1
        if calls == 1:
            raise main.CommandError(
                "Command failed with exit code 1: ssh-keyscan"
            )
        return tmp_path / "known_hosts"

    monkeypatch.setattr(main, "_trust_guest_host_key", trust_guest)
    monkeypatch.setattr(main.time, "sleep", lambda _seconds: None)

    result = main._wait_for_guest_ssh("h1-local", "192.0.2.2")

    assert result == tmp_path / "known_hosts"
    assert calls == 2


def test_usable_ipv4_rejects_non_host_addresses() -> None:
    assert main._is_usable_ipv4("192.168.122.187")
    assert not main._is_usable_ipv4("0.0.0.0")
    assert not main._is_usable_ipv4("127.0.0.1")
    assert not main._is_usable_ipv4("255.255.255.255")


def test_guest_boot_wait_ignores_stale_pid_while_qemu_starts(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    output = tmp_path / "output"
    output.mkdir()
    (output / "qemu.pid").write_text("1234\n", encoding="ascii")
    (output / "qemu.out").write_text("", encoding="utf-8")
    clock = iter((0.0, 0.0, 1.0))
    monkeypatch.setattr(main.time, "monotonic", lambda: next(clock))
    monkeypatch.setattr(main.time, "sleep", lambda _: None)

    def missing_process(_pid: int, _signal: int) -> None:
        raise ProcessLookupError

    monkeypatch.setattr(main.os, "kill", missing_process)
    with pytest.raises(main.CommandError, match="did not report startup"):
        main._wait_for_guest_boot(tmp_path, timeout=0.5, previous_pid=1234)


def test_neighbor_address_matches_configured_qemu_mac() -> None:
    neighbors = (
        "192.168.1.1 dev wlp1s0 lladdr 18:b0:a4:e4:08:86 REACHABLE\n"
        "192.168.122.187 dev virbr0 lladdr 52:54:00:a2:e6:a4 DELAY\n"
        "192.168.122.190 dev virbr0 lladdr 52:54:00:aa:bb:cc FAILED\n"
    )

    assert main._neighbor_ipv4_addresses(neighbors, "52:54:00:a2:e6:a4") == [
        "192.168.122.187"
    ]


def test_image_manifest_includes_files_and_directories(tmp_path: Path) -> None:
    source = tmp_path / "source"
    nested = source / "bin"
    nested.mkdir(parents=True)
    executable = nested / "service"
    executable.write_text("binary", encoding="utf-8")
    executable.chmod(0o755)
    config = source / "settings.conf"
    config.write_text("value=1\n", encoding="utf-8")

    entries = main._image_file_manifest(source, "asteroid")

    assert "[type=dir uid=0 gid=0 dperms=0755] asteroid/bin" in entries
    assert f"[type=file uid=0 gid=0 perms=0755] asteroid/bin/service={executable}" in entries
    assert f"[type=file uid=0 gid=0 perms=0644] asteroid/settings.conf={config}" in entries


def test_image_manifest_rejects_symlinks(tmp_path: Path) -> None:
    source = tmp_path / "source"
    source.mkdir()
    link = source / "outside"
    link.symlink_to(tmp_path / "not-in-image")

    with pytest.raises(main.CommandError, match="symlinks"):
        main._image_file_manifest(source, "asteroid")


def test_image_file_lists_place_qnx_config_under_writable_etc_target(
    tmp_path: Path,
) -> None:
    deployment = tmp_path / "deployment"
    (deployment / "data/asteroid/bin").mkdir(parents=True)
    (deployment / "data/asteroid/bin/service").write_text("binary", encoding="utf-8")
    (deployment / "etc/asteroid").mkdir(parents=True)
    config = deployment / "etc/asteroid/identities.conf"
    config.write_text("schema_version=1\n", encoding="utf-8")

    image_workspace = tmp_path / "image"
    main._write_image_file_lists(image_workspace, deployment)

    data_files = (image_workspace / "local/snippets/data_files.custom").read_text(
        encoding="utf-8"
    )
    system_files = (image_workspace / "local/snippets/system_files.custom").read_text(
        encoding="utf-8"
    )
    assert f"var/etc/asteroid/identities.conf={config}" in data_files
    assert "etc/asteroid/identities.conf" not in system_files


def test_robot_create_persists_profile_and_key(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    profile = tmp_path / "profile.json"
    profile.write_text(json.dumps({"robot_id": "unitree.h1.reference"}), encoding="utf-8")
    policy = tmp_path / "policy.conf"
    policy.write_text("schema_version=1\n", encoding="utf-8")
    key = tmp_path / "id_ed25519.pub"
    key.write_text("ssh-ed25519 test-key\n", encoding="utf-8")
    key.with_suffix("").write_text("private-key", encoding="utf-8")
    workspace_root = tmp_path / "robots"
    monkeypatch.setattr(main, "ROBOT_ROOT", workspace_root)
    monkeypatch.setattr(main, "_validate_profile_pair", lambda *_: None)

    result = runner.invoke(
        main.app,
        [
            "robot",
            "create",
            "h1-local",
            "--profile",
            str(profile),
            "--safety-policy",
            str(policy),
            "--ssh-public-key",
            str(key),
        ],
    )

    assert result.exit_code == 0, result.output
    saved = json.loads((workspace_root / "h1-local/robot.json").read_text(encoding="utf-8"))
    assert saved["robot_profile_id"] == "unitree.h1.reference"
    assert saved["ssh_public_key"] == str(key)


def test_start_creates_reference_workspace_builds_and_opens_cli(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    robot_root = tmp_path / "robots"
    built: list[str] = []
    opened: list[tuple[str, bool]] = []
    events: list[str] = []
    saved_key: str | None = None

    def fake_run(args: list[str], **kwargs: object) -> main.subprocess.CompletedProcess[str]:
        del kwargs
        private_key = Path(args[-1])
        private_key.write_text("local test private key", encoding="utf-8")
        private_key.with_suffix(".pub").write_text(
            "ssh-ed25519 local-test\n", encoding="utf-8"
        )
        return main.subprocess.CompletedProcess(args, 0, "", "")

    def fake_setup_gui(provider_id: str) -> None:
        nonlocal saved_key
        assert provider_id == main.DEFAULT_GEMINI_PROVIDER
        events.append("setup")
        saved_key = "saved-test-key"

    monkeypatch.setattr(main, "ROBOT_ROOT", robot_root)
    monkeypatch.setattr(main, "_run", fake_run)
    monkeypatch.setattr(main, "_validate_profile_pair", lambda *_args: None)
    monkeypatch.setattr(main, "get_api_key", lambda _provider_id: saved_key)
    monkeypatch.setattr(main, "run_setup_gui", fake_setup_gui)
    monkeypatch.setattr(main, "_image_build", lambda robot_id: built.append(robot_id))
    monkeypatch.setattr(
        main,
        "robot_control",
        lambda robot_id, simulation_motion: (
            events.append("control"),
            opened.append((robot_id, simulation_motion)),
        ),
    )

    result = runner.invoke(main.app, ["start"])

    assert result.exit_code == 0, result.output
    assert events == ["setup", "control"]
    assert built == ["asteroid-dev"]
    assert opened == [("asteroid-dev", True)]
    saved = json.loads(
        (robot_root / "asteroid-dev/robot.json").read_text(encoding="utf-8")
    )
    assert saved["robot_profile_id"] == "asteroid.humanoid.reference"
    assert (robot_root / "asteroid-dev/id_ed25519").is_file()
    assert (robot_root / "asteroid-dev/id_ed25519.pub").is_file()


def test_start_continues_if_first_run_gemini_setup_is_skipped(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    robot_root = tmp_path / "robots"
    events: list[str] = []

    def fake_run(args: list[str], **_kwargs: object) -> main.subprocess.CompletedProcess[str]:
        private_key = Path(args[-1])
        private_key.write_text("local test private key", encoding="utf-8")
        private_key.with_suffix(".pub").write_text(
            "ssh-ed25519 local-test\n", encoding="utf-8"
        )
        return main.subprocess.CompletedProcess(args, 0, "", "")

    monkeypatch.setattr(main, "ROBOT_ROOT", robot_root)
    monkeypatch.setattr(main, "get_api_key", lambda _provider_id: None)
    monkeypatch.setattr(main, "run_setup_gui", lambda _provider_id: None)
    monkeypatch.setattr(main, "_run", fake_run)
    monkeypatch.setattr(main, "_validate_profile_pair", lambda *_args: None)
    monkeypatch.setattr(main, "_image_build", lambda _robot_id: None)
    monkeypatch.setattr(
        main,
        "robot_control",
        lambda _robot_id, simulation_motion: events.append(
            "control" if simulation_motion else "unexpected"
        ),
    )

    result = runner.invoke(main.app, ["start"])

    assert result.exit_code == 0, result.output
    assert "continuing without AI commands" in result.output
    assert events == ["control"]


@pytest.mark.parametrize("update_key", [False, True])
def test_start_offers_to_update_an_existing_gemini_key(
    monkeypatch: pytest.MonkeyPatch, update_key: bool
) -> None:
    prompts: list[tuple[str, bool]] = []
    opened: list[str] = []
    monkeypatch.setattr(main, "get_api_key", lambda _provider_id: "saved-test-key")
    monkeypatch.setattr(
        main.sys, "stdin", SimpleNamespace(isatty=lambda: True)
    )
    monkeypatch.setattr(
        main.typer,
        "confirm",
        lambda message, default: prompts.append((message, default)) or update_key,
    )
    monkeypatch.setattr(
        main,
        "run_setup_gui",
        lambda provider_id: opened.append(provider_id),
    )

    main._ensure_gemini_configured_for_start()

    assert prompts == [
        ("Gemini is already configured. Update the API key now?", False)
    ]
    assert opened == ([main.DEFAULT_GEMINI_PROVIDER] if update_key else [])


def test_existing_robot_config_resolves_moved_mujoco_profile_paths(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    fixture = tmp_path / "testing/mujoco/asteroidbot"
    fixture.mkdir(parents=True)
    profile = fixture / "robot_profile.json"
    profile.write_text("{}", encoding="utf-8")
    policy = fixture / "safety_policy.conf"
    policy.write_text("policy\n", encoding="utf-8")
    workspace = tmp_path / "robots/h1-local"
    workspace.mkdir(parents=True)
    (workspace / "robot.json").write_text(
        json.dumps(
            {
                "schema_version": 1,
                "robot_id": "h1-local",
                "robot_profile_id": "unitree.h1.reference",
                "profile": str(tmp_path / "simulation/asteroidbot/robot_profile.json"),
                "safety_policy": str(tmp_path / "simulation/asteroidbot/safety_policy.conf"),
                "ssh_public_key": str(tmp_path / "id_ed25519.pub"),
            }
        ),
        encoding="utf-8",
    )
    monkeypatch.setattr(main, "ROOT", tmp_path)
    monkeypatch.setattr(main, "ROBOT_ROOT", tmp_path / "robots")

    config, _, _ = main._read_robot_config("h1-local")

    assert config.profile == profile
    assert config.safety_policy == policy


def test_robot_reset_requires_explicit_confirmation(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    config = {
        "schema_version": 1,
        "robot_id": "h1-local",
        "robot_profile_id": "unitree.h1.reference",
        "profile": str(tmp_path / "profile.json"),
        "safety_policy": str(tmp_path / "policy.conf"),
        "ssh_public_key": str(tmp_path / "id_ed25519.pub"),
    }
    workspace = tmp_path / "robots/h1-local"
    workspace.mkdir(parents=True)
    (workspace / "robot.json").write_text(json.dumps(config), encoding="utf-8")
    monkeypatch.setattr(main, "ROBOT_ROOT", tmp_path / "robots")

    result = runner.invoke(main.app, ["robot", "reset", "h1-local"])

    assert result.exit_code == 2
    assert "deletes guest disk state" in result.output
