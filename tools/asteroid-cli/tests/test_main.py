from __future__ import annotations

import json
from pathlib import Path

import pytest
from typer.testing import CliRunner

from asteroid_cli import main

runner = CliRunner()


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
