from __future__ import annotations

import json
import re
import socket
import threading
from pathlib import Path

import pytest

from asteroid_cli import main


def _robot_config(tmp_path: Path) -> main.RobotConfig:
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
    return main.RobotConfig(
        robot_id="asteroid-dev",
        profile=profile,
        safety_policy=tmp_path / "safety-policy.conf",
        ssh_public_key=tmp_path / "id_ed25519.pub",
        profile_id="asteroid.humanoid.reference",
    )


def test_packaged_runtime_stages_a_private_overlay(
    monkeypatch, tmp_path: Path
) -> None:
    source = tmp_path / "runtime"
    source_output = source / "output"
    source_output.mkdir(parents=True)
    for name in ("disk-qemu.vmdk", "disk-qemu", "ifs.bin"):
        (source_output / name).write_bytes(name.encode())

    robot_root = tmp_path / "state/robots/asteroid-dev"
    image_workspace = robot_root / "image"
    config = _robot_config(tmp_path)
    monkeypatch.setattr(main, "PACKAGE_MODE", True)
    monkeypatch.setattr(main, "PACKAGED_RUNTIME", source)
    monkeypatch.setattr(
        main,
        "_read_robot_config",
        lambda _robot_id: (config, robot_root, image_workspace),
    )
    commands: list[list[str]] = []

    def fake_run(command, **_kwargs):
        commands.append(command)
        if command[0] == "qemu-img":
            Path(command[-1]).touch()
        return main.subprocess.CompletedProcess(command, 0, "", "")

    monkeypatch.setattr(main, "_run", fake_run)

    main._install_packaged_runtime("asteroid-dev")

    output = image_workspace / "output"
    assert (output / "disk-asteroid.qcow2").is_file()
    assert (output / "ifs.bin").read_bytes() == b"ifs.bin"
    assert (output / "runtime.json").stat().st_mode & 0o777 == 0o600
    metadata = json.loads((output / "runtime.json").read_text(encoding="utf-8"))
    assert metadata["schema_version"] == 1
    assert 1 <= metadata["ssh_port"] <= 65535
    assert isinstance(metadata["template_fingerprint"], str)
    assert commands[0][0:3] == ["qemu-img", "create", "-f"]


def test_packaged_runtime_refreshes_updated_template_without_losing_old_image(
    monkeypatch, tmp_path: Path
) -> None:
    source_output = tmp_path / "runtime/output"
    source_output.mkdir(parents=True)
    for name in ("disk-qemu.vmdk", "disk-qemu", "ifs.bin"):
        (source_output / name).write_bytes(f"old {name}".encode())

    robot_root = tmp_path / "state/robots/asteroid-dev"
    image_workspace = robot_root / "image"
    config = _robot_config(tmp_path)
    monkeypatch.setattr(main, "PACKAGE_MODE", True)
    monkeypatch.setattr(main, "PACKAGED_RUNTIME", source_output.parent)
    monkeypatch.setattr(
        main,
        "_read_robot_config",
        lambda _robot_id: (config, robot_root, image_workspace),
    )
    monkeypatch.setattr(main, "_packaged_qemu_pid", lambda _workspace: None)

    def fake_run(command, **_kwargs):
        if command[0] == "qemu-img":
            Path(command[-1]).touch()
        return main.subprocess.CompletedProcess(command, 0, "", "")

    monkeypatch.setattr(main, "_run", fake_run)
    main._install_packaged_runtime("asteroid-dev")

    output = image_workspace / "output"
    (source_output / "disk-qemu").write_bytes(b"updated disk image")
    main._install_packaged_runtime("asteroid-dev")

    backups = list(image_workspace.glob("output.previous-*"))
    assert len(backups) == 1
    assert (backups[0] / "disk-qemu").read_bytes() == b"old disk-qemu"
    assert (output / "disk-qemu").read_bytes() == b"updated disk image"
    assert (output / "disk-asteroid.qcow2").is_file()
    metadata = json.loads((output / "runtime.json").read_text(encoding="utf-8"))
    assert metadata["template_fingerprint"]


def test_packaged_runtime_refuses_to_refresh_a_running_guest(
    monkeypatch, tmp_path: Path
) -> None:
    source_output = tmp_path / "runtime/output"
    source_output.mkdir(parents=True)
    for name in ("disk-qemu.vmdk", "disk-qemu", "ifs.bin"):
        (source_output / name).write_bytes(f"old {name}".encode())

    robot_root = tmp_path / "state/robots/asteroid-dev"
    image_workspace = robot_root / "image"
    config = _robot_config(tmp_path)
    monkeypatch.setattr(main, "PACKAGE_MODE", True)
    monkeypatch.setattr(main, "PACKAGED_RUNTIME", source_output.parent)
    monkeypatch.setattr(
        main,
        "_read_robot_config",
        lambda _robot_id: (config, robot_root, image_workspace),
    )

    def fake_run(command, **_kwargs):
        if command[0] == "qemu-img":
            Path(command[-1]).touch()
        return main.subprocess.CompletedProcess(command, 0, "", "")

    monkeypatch.setattr(main, "_run", fake_run)
    main._install_packaged_runtime("asteroid-dev")

    (source_output / "disk-qemu").write_bytes(b"updated disk image")
    monkeypatch.setattr(main, "_packaged_qemu_pid", lambda _workspace: 12345)
    with pytest.raises(main.CommandError, match="still running"):
        main._install_packaged_runtime("asteroid-dev")

    output = image_workspace / "output"
    assert (output / "disk-qemu").read_bytes() == b"old disk-qemu"
    assert not list(image_workspace.glob("output.previous-*"))


def test_packaged_qemu_requires_kvm(monkeypatch) -> None:
    monkeypatch.setattr(main.os, "access", lambda _path, _mode: True)
    assert main._packaged_qemu_cpu_args() == ["-enable-kvm", "-cpu", "host"]

    monkeypatch.setattr(main.os, "access", lambda _path, _mode: False)
    with pytest.raises(main.CommandError, match="requires KVM access"):
        main._packaged_qemu_cpu_args()


def test_packaged_guest_provisions_ssh_and_pins_host_key(
    monkeypatch, tmp_path: Path
) -> None:
    workspace = tmp_path / "robots/asteroid-dev"
    output = workspace / "image/output"
    output.mkdir(parents=True)
    config = _robot_config(tmp_path)
    public_key = "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAITestKey asteroid-test"
    config.ssh_public_key.write_text(public_key + "\n", encoding="utf-8")
    image_workspace = workspace / "image"
    monkeypatch.setattr(
        main,
        "_read_robot_config",
        lambda _robot_id: (config, workspace, image_workspace),
    )

    socket_path = tmp_path / "asteroid-dev-serial.sock"
    monkeypatch.setattr(
        main,
        "_packaged_serial_socket",
        lambda _robot_id: socket_path,
    )
    server = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    server.bind(str(socket_path))
    server.listen(1)
    received: list[bytes] = []

    def serve_console() -> None:
        with server, server.accept()[0] as connection:
            connection.sendall(b"Startup complete\r\n")
            command = bytearray()
            while not command.endswith(b"\r"):
                command.extend(connection.recv(4096))
            received.append(bytes(command))
            text = command.decode("utf-8")
            markers = re.findall(r"ASTEROID_HOST_KEY_(?:START|END)_[0-9a-f]+", text)
            start_marker, end_marker = markers
            connection.sendall(
                f"{start_marker}\r\n"
                "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIHostKey asteroid-qnx\r\n"
                f"{end_marker}\r\n".encode()
            )

    thread = threading.Thread(target=serve_console)
    thread.start()
    try:
        main._provision_packaged_guest("asteroid-dev", image_workspace, config)
    finally:
        thread.join(timeout=5)
        socket_path.unlink(missing_ok=True)

    assert not thread.is_alive()
    command = received[0].decode("utf-8")
    assert "slay dhcpcd" in command
    assert "ifconfig vtnet0 10.0.2.15 netmask 255.255.255.0" in command
    assert "route add default 10.0.2.2" in command
    assert public_key in command
    assert "/data/home/root/.ssh/authorized_keys" in command
    host_key_path = output / "ssh_host_ed25519_key.pub"
    assert host_key_path.read_text(encoding="utf-8") == (
        "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIHostKey asteroid-qnx\n"
    )
    assert host_key_path.stat().st_mode & 0o777 == 0o600
