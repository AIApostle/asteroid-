from __future__ import annotations

import base64
import concurrent.futures
import hashlib
import ipaddress
import json
import math
import os
import re
import shlex
import shutil
import socket
import stat
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
import uuid
from dataclasses import dataclass
from pathlib import Path
from typing import Annotated, Any

import typer

from .ai_config import (
    DEFAULT_GEMINI_PROVIDER,
    CredentialStoreError,
    get_api_key,
)
from .setup_gui import run_setup_gui
from .host_audio import HostAudioAdapter, HostAudioError

ROOT = Path(os.environ.get("ASTEROID_ROOT", Path(__file__).resolve().parents[4]))
PACKAGE_MODE = os.environ.get("ASTEROID_PACKAGE_MODE") == "1"
BUILD_ROOT = ROOT / "build"
ROBOT_ROOT = (
    Path(
        os.environ.get(
            "ASTEROID_STATE_DIR",
            Path(os.environ.get("XDG_DATA_HOME", Path.home() / ".local/share"))
            / "asteroid",
        )
    )
    / "robots"
    if PACKAGE_MODE
    else BUILD_ROOT / "asteroid" / "robots"
)
DEFAULT_PROFILE = ROOT / "profiles/virtual-humanoid/robot_profile.json"
DEFAULT_SAFETY_POLICY = ROOT / "profiles/virtual-humanoid/safety_policy.conf"
PACKAGED_RUNTIME = ROOT / "runtime/qnx-reference"
ROBOT_ID_PATTERN = re.compile(r"^[a-zA-Z0-9][a-zA-Z0-9_-]{0,47}$")

app = typer.Typer(
    name="asteroid",
    help="Build Asteroid and manage isolated QNX virtual humanoids.",
    no_args_is_help=True,
)
robot_app = typer.Typer(no_args_is_help=True)
image_app = typer.Typer(no_args_is_help=True)
ai_app = typer.Typer(no_args_is_help=True)
test_app = typer.Typer(no_args_is_help=True)
app.add_typer(robot_app, name="robot")
app.add_typer(image_app, name="image")
app.add_typer(ai_app, name="ai")
app.add_typer(test_app, name="test")
host_audio = HostAudioAdapter()


@app.command("developer")
def developer() -> None:
    """Open the Asteroid Developer desktop workspace."""
    executable = shutil.which("asteroid-developer")
    if executable is None:
        source_binary = ROOT / "build/asteroid-developer/asteroid-developer"
        if source_binary.is_file():
            executable = str(source_binary)
    if executable is None:
        typer.echo("Asteroid Developer is not built. Run the Qt/CMake build first.", err=True)
        raise typer.Exit(1)
    try:
        raise typer.Exit(subprocess.call([executable]))
    except OSError as error:
        typer.echo(f"Could not open Asteroid Developer: {error}", err=True)
        raise typer.Exit(1) from error


@dataclass(frozen=True)
class RobotConfig:
    robot_id: str
    profile: Path
    safety_policy: Path
    ssh_public_key: Path
    profile_id: str


class CommandError(RuntimeError):
    """A required external command failed or is unavailable."""


@ai_app.command("configure")
def ai_configure(
    provider_id: Annotated[
        str,
        typer.Option(help="Provider ID whose API key should be stored securely."),
    ] = DEFAULT_GEMINI_PROVIDER,
) -> None:
    """Open the desktop wizard and store a provider key in the OS credential manager."""
    try:
        run_setup_gui(provider_id)
    except CredentialStoreError as error:
        typer.echo(str(error), err=True)
        raise typer.Exit(1) from error


@ai_app.command("status")
def ai_status(
    provider_id: Annotated[
        str,
        typer.Option(help="Provider ID whose credential status should be checked."),
    ] = DEFAULT_GEMINI_PROVIDER,
) -> None:
    """Check whether a provider key exists without displaying it."""
    try:
        configured = bool(get_api_key(provider_id))
    except CredentialStoreError as error:
        typer.echo(str(error), err=True)
        raise typer.Exit(1) from error
    typer.echo(f"{provider_id}: {'configured' if configured else 'not configured'}")


def _ensure_gemini_configured_for_start() -> None:
    try:
        configured = bool(get_api_key(DEFAULT_GEMINI_PROVIDER))
    except CredentialStoreError as error:
        typer.echo(
            f"Gemini credential storage is unavailable: {error}\n"
            "Continuing without Gemini; direct Asteroid actions remain available.",
            err=True,
        )
        return

    if not configured:
        typer.echo(
            "Gemini is not configured. Set up a key now, or close the window "
            "to continue without Gemini."
        )
        try:
            run_setup_gui(DEFAULT_GEMINI_PROVIDER)
        except CredentialStoreError as error:
            typer.echo(
                f"Gemini setup could not be opened: {error}\n"
                "Continuing without Gemini; configure it later with "
                "`asteroid ai configure`.",
                err=True,
            )
            return
        try:
            configured = bool(get_api_key(DEFAULT_GEMINI_PROVIDER))
        except CredentialStoreError as error:
            typer.echo(
                f"Gemini credential storage is unavailable: {error}\n"
                "Continuing without Gemini; configure it later with "
                "`asteroid ai configure`.",
                err=True,
            )
            return
        if not configured:
            typer.echo(
                "Gemini was not configured; continuing without AI commands. "
                "Run `asteroid ai configure` later to enable `ask` and `listen`."
            )
        return

    if sys.stdin.isatty() and typer.confirm(
        "Gemini is already configured. Update the API key now?", default=False
    ):
        try:
            run_setup_gui(DEFAULT_GEMINI_PROVIDER)
        except CredentialStoreError as error:
            typer.echo(
                f"Could not open Gemini setup; continuing with the saved key: {error}",
                err=True,
            )


def _run(
    args: list[str],
    *,
    cwd: Path = ROOT,
    env: dict[str, str] | None = None,
    capture_output: bool = False,
    stdin: int | None = None,
) -> subprocess.CompletedProcess[str]:
    try:
        result = subprocess.run(
            args,
            cwd=cwd,
            env=env,
            check=False,
            text=True,
            capture_output=capture_output,
            stdin=stdin,
        )
    except FileNotFoundError as error:
        raise CommandError(f"Required command not found: {args[0]}") from error
    if result.returncode:
        details = result.stderr.strip() if result.stderr else ""
        raise CommandError(
            f"Command failed with exit code {result.returncode}: {' '.join(args)}"
            + (f"\n{details}" if details else "")
        )
    return result


def _require_qnx_environment() -> tuple[dict[str, str], Path]:
    env = os.environ.copy()
    missing = [key for key in ("QNX_HOST", "QNX_TARGET") if not env.get(key)]
    if missing:
        raise CommandError(
            "QNX environment is not initialized. Run "
            f"`source {Path.home() / 'qnx800/qnxsdp-env.sh'}` before this command."
        )
    qnx_host = Path(env["QNX_HOST"])
    mkqnximage = qnx_host.parent.parent / "common/bin/mkqnximage"
    if not mkqnximage.is_file():
        raise CommandError(f"QNX image utility was not found: {mkqnximage}")
    return env, mkqnximage


def _validate_robot_id(robot_id: str) -> None:
    if not ROBOT_ID_PATTERN.fullmatch(robot_id):
        raise CommandError(
            "Robot ID must be 1-48 characters: letters, digits, '_' or '-', "
            "starting with a letter or digit."
        )


def _strict_json_object(path: Path) -> dict[str, Any]:
    def object_without_duplicates(items: list[tuple[str, Any]]) -> dict[str, Any]:
        result: dict[str, Any] = {}
        for key, value in items:
            if key in result:
                raise ValueError(f"duplicate JSON key: {key}")
            result[key] = value
        return result

    def reject_constant(value: str) -> None:
        raise ValueError(f"non-standard JSON number: {value}")

    try:
        value = json.loads(
            path.read_text(encoding="utf-8"),
            object_pairs_hook=object_without_duplicates,
            parse_constant=reject_constant,
        )
    except (OSError, json.JSONDecodeError, ValueError) as error:
        raise CommandError(f"Invalid robot profile {path}: {error}") from error
    if not isinstance(value, dict):
        raise CommandError(f"Robot profile must be a JSON object: {path}")
    return value


def _read_robot_config(robot_id: str) -> tuple[RobotConfig, Path, Path]:
    _validate_robot_id(robot_id)
    workspace = ROBOT_ROOT / robot_id
    config_path = workspace / "robot.json"
    try:
        raw = _strict_json_object(config_path)
        legacy_fixture = (ROOT / "simulation/asteroidbot").resolve()
        current_fixture = ROOT / "testing/mujoco/asteroidbot"

        def relocated_fixture_path(configured: Path) -> Path:
            if configured.is_file():
                return configured
            try:
                relative = configured.resolve().relative_to(legacy_fixture)
            except ValueError:
                return configured
            relocated = current_fixture / relative
            return relocated if relocated.is_file() else configured

        config = RobotConfig(
            robot_id=robot_id,
            profile=relocated_fixture_path(Path(raw["profile"])),
            safety_policy=relocated_fixture_path(Path(raw["safety_policy"])),
            ssh_public_key=Path(raw["ssh_public_key"]),
            profile_id=raw["robot_profile_id"],
        )
    except (OSError, json.JSONDecodeError, KeyError, TypeError) as error:
        raise CommandError(
            f"Robot '{robot_id}' has not been created or its configuration is invalid. "
            f"Run `asteroid robot create {robot_id}` first."
        ) from error
    return config, workspace, workspace / "image"


def _ssh_public_key_default() -> Path:
    for name in ("id_ed25519.pub", "id_rsa.pub"):
        candidate = Path.home() / ".ssh" / name
        if candidate.is_file() and candidate.with_suffix("").is_file():
            return candidate
    raise CommandError(
        "No default SSH public key was found. Generate one with "
        "`ssh-keygen -t ed25519` or pass --ssh-public-key."
    )


def _validate_profile_pair(profile: Path, safety_policy: Path) -> None:
    validator = ROOT / "tools/asteroid-profile"
    _run(
        [
            str(validator),
            "validate",
            "--profile",
            str(profile),
            "--safety-policy",
            str(safety_policy),
        ]
    )


def _profile_adapter_id(profile_path: Path) -> str:
    profile = _strict_json_object(profile_path)
    adapter = profile.get("hardware_adapter")
    adapter_id = adapter.get("id") if isinstance(adapter, dict) else None
    if not isinstance(adapter_id, str):
        raise CommandError(f"Robot profile has no hardware adapter ID: {profile_path}")
    return adapter_id


def _profile_has_capability(profile_path: Path, capability_id: str) -> bool:
    profile = _strict_json_object(profile_path)
    capabilities = profile.get("capabilities")
    if not isinstance(capabilities, list):
        return False
    return any(
        isinstance(capability, dict)
        and capability.get("id") == capability_id
        and isinstance(capability.get("interface_version"), int)
        and not isinstance(capability.get("interface_version"), bool)
        and capability["interface_version"] == 1
        for capability in capabilities
    )


def _build_preset(preset: str, *, mujoco_test_adapter: bool = False) -> None:
    _run(
        [
            "cmake",
            "--preset",
            preset,
            f"-DASTEROID_ENABLE_MUJOCO_TEST_ADAPTER={'ON' if mujoco_test_adapter else 'OFF'}",
        ]
    )
    _run(["cmake", "--build", "--preset", preset])


def _image_file_manifest(source_root: Path, destination_prefix: str) -> list[str]:
    source_root = source_root.resolve(strict=True)
    if not source_root.is_dir():
        raise CommandError(f"Image source is not a directory: {source_root}")
    entries: list[str] = []
    for current, dirs, files in os.walk(source_root, followlinks=False):
        current_path = Path(current)
        dirs.sort()
        files.sort()
        for directory in dirs:
            path = current_path / directory
            if path.is_symlink():
                raise CommandError(f"Image source cannot contain symlinks: {path}")
            relative = path.relative_to(source_root).as_posix()
            entries.append(
                f"[type=dir uid=0 gid=0 dperms=0755] "
                f"{destination_prefix}/{relative}"
            )
        for filename in files:
            path = current_path / filename
            if path.is_symlink():
                raise CommandError(f"Image source cannot contain symlinks: {path}")
            if not path.is_file():
                raise CommandError(f"Image source must contain regular files: {path}")
            relative = path.relative_to(source_root).as_posix()
            mode = "0755" if path.stat().st_mode & stat.S_IXUSR else "0644"
            entries.append(
                f"[type=file uid=0 gid=0 perms={mode}] "
                f"{destination_prefix}/{relative}={path}"
            )
    return entries


def _write_image_file_lists(
    image_workspace: Path,
    deployment: Path,
) -> None:
    local_snippets = image_workspace / "local/snippets"
    local_snippets.mkdir(parents=True, exist_ok=True)
    data_entries = _image_file_manifest(deployment / "data/asteroid", "asteroid")
    data_entries.extend(_image_file_manifest(deployment / "etc", "var/etc"))
    (local_snippets / "data_files.custom").write_text(
        "# Generated by asteroid image build; do not edit.\n"
        + "\n".join(data_entries)
        + "\n",
        encoding="utf-8",
    )
    (local_snippets / "system_files.custom").write_text(
        "# No custom files are installed in the read-only system partition.\n",
        encoding="utf-8",
    )


def _generate_platform_metadata(config: RobotConfig, workspace: Path) -> Path:
    commit = _run(
        ["git", "rev-parse", "--short=12", "HEAD"],
        capture_output=True,
    ).stdout.strip()
    metadata = {
        "schema_version": 1,
        "platform_version": "0.1.0",
        "source_revision": commit,
        "robot_id": config.robot_id,
        "robot_profile_id": config.profile_id,
        "target": "qnx-8.0-x86_64",
    }
    path = workspace / "platform.json"
    path.write_text(json.dumps(metadata, indent=2) + "\n", encoding="utf-8")
    return path


def _image_build(robot_id: str, *, release_template: bool = False) -> Path:
    config, workspace, image_workspace = _read_robot_config(robot_id)
    env, mkqnximage = _require_qnx_environment()
    if not release_template and not config.ssh_public_key.is_file():
        raise CommandError(f"SSH public key does not exist: {config.ssh_public_key}")

    image_workspace.mkdir(parents=True, exist_ok=True)
    _build_preset(
        "qnx-x86_64-debug-ninja",
        mujoco_test_adapter=_profile_adapter_id(config.profile) == "mujoco.tcp",
    )
    with tempfile.TemporaryDirectory(prefix="asteroid-deploy-", dir=workspace) as temp:
        deployment = Path(temp) / "deployment"
        deployment.mkdir()
        _run(
            [
                str(ROOT / "tools/scripts/stage-qnx-deployment.sh"),
                str(BUILD_ROOT / "qnx-x86_64-debug-ninja"),
                str(deployment),
                str(config.profile),
                str(config.safety_policy),
            ],
            env=env,
        )
        _generate_platform_metadata(config, deployment / "data/asteroid")
        _write_image_file_lists(image_workspace, deployment)

        args = [
            str(mkqnximage),
            "--force",
            "--clean",
            "--build=all",
            "--type=qemu",
            "--arch=x86_64",
            "--ip=dhcp",
        ]
        if release_template:
            args.extend(["--ssh-ident=none", "--sshd-pregen=no"])
        else:
            args.append(f"--ssh-ident={config.ssh_public_key}")
        _run(args, cwd=image_workspace, env=env)
    return image_workspace


def _qnx_command(
    robot_id: str,
    *args: str,
    capture_output: bool = False,
    stdin: int | None = None,
) -> subprocess.CompletedProcess[str]:
    _, _, image_workspace = _read_robot_config(robot_id)
    env, mkqnximage = _require_qnx_environment()
    return _run(
        [str(mkqnximage), *args],
        cwd=image_workspace,
        env=env,
        capture_output=capture_output,
        stdin=stdin,
    )


def _packaged_runtime_info(image_workspace: Path) -> dict[str, Any]:
    path = image_workspace / "output/runtime.json"
    try:
        value = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        raise CommandError(f"Packaged QNX runtime metadata is unavailable: {path}") from error
    if not isinstance(value, dict) or not isinstance(value.get("ssh_port"), int):
        raise CommandError(f"Packaged QNX runtime metadata is invalid: {path}")
    return value


def _runtime_template_fingerprint(
    directory: Path, filenames: tuple[str, ...]
) -> str:
    digest = hashlib.sha256()
    for filename in filenames:
        path = directory / filename
        digest.update(filename.encode("utf-8"))
        digest.update(b"\0")
        try:
            with path.open("rb") as image_file:
                while chunk := image_file.read(1024 * 1024):
                    digest.update(chunk)
        except OSError as error:
            raise CommandError(
                f"Could not fingerprint QNX runtime file {path}: {error}"
            ) from error
    return digest.hexdigest()


def _install_packaged_runtime(robot_id: str) -> Path:
    config, _, image_workspace = _read_robot_config(robot_id)
    if not PACKAGE_MODE:
        return image_workspace
    if (
        config.profile_id != "asteroid.humanoid.reference"
        or _profile_adapter_id(config.profile) != "asteroid.virtual.reference"
    ):
        raise CommandError(
            "The Debian package contains only the Asteroid virtual-reference image. "
            "Build other profiles from an Asteroid source checkout with QNX SDP."
        )

    template = PACKAGED_RUNTIME / "output"
    required = ("disk-qemu.vmdk", "disk-qemu", "ifs.bin")
    missing = [name for name in required if not (template / name).is_file()]
    if missing:
        raise CommandError(
            "The packaged QNX runtime is incomplete; missing "
            + ", ".join(missing)
            + f" under {template}."
        )

    output = image_workspace / "output"
    output.mkdir(parents=True, mode=0o700, exist_ok=True)
    output.chmod(0o700)
    overlay = output / "disk-asteroid.qcow2"
    template_fingerprint = _runtime_template_fingerprint(template, required)
    if overlay.exists():
        try:
            runtime_info = _packaged_runtime_info(image_workspace)
        except CommandError:
            runtime_info = {}
        if runtime_info.get("template_fingerprint") != template_fingerprint:
            cached_fingerprint = _runtime_template_fingerprint(output, required)
            if cached_fingerprint != template_fingerprint:
                running_pid = _packaged_qemu_pid(image_workspace)
                if running_pid is not None:
                    raise CommandError(
                        "The packaged QNX image was updated, but this robot is still "
                        f"running (QEMU PID {running_pid}). Quit the Asteroid session, "
                        "then run `asteroid start` again to refresh the guest image."
                    )
                backup = image_workspace / f"output.previous-{time.time_ns()}"
                os.replace(output, backup)
                output.mkdir(mode=0o700)
                output.chmod(0o700)
                overlay = output / "disk-asteroid.qcow2"
            else:
                runtime_info["template_fingerprint"] = template_fingerprint
                (output / "runtime.json").write_text(
                    json.dumps(runtime_info, indent=2) + "\n", encoding="utf-8"
                )
                (output / "runtime.json").chmod(0o600)
    if not overlay.exists():
        for name in required:
            shutil.copy2(template / name, output / name)
        _run(
            [
                "qemu-img",
                "create",
                "-f",
                "qcow2",
                "-F",
                "vmdk",
                "-b",
                str(output / "disk-qemu.vmdk"),
                str(overlay),
            ],
            cwd=output,
            capture_output=True,
        )
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as listener:
            listener.bind(("127.0.0.1", 0))
            ssh_port = listener.getsockname()[1]
        metadata = {
            "schema_version": 1,
            "ssh_port": ssh_port,
            "template_fingerprint": template_fingerprint,
        }
        (output / "runtime.json").write_text(
            json.dumps(metadata, indent=2) + "\n", encoding="utf-8"
        )
        (output / "runtime.json").chmod(0o600)
    return image_workspace


def _packaged_qemu_pid(image_workspace: Path) -> int | None:
    pid_path = image_workspace / "output/qemu.pid"
    try:
        pid = int(pid_path.read_text(encoding="ascii").strip())
    except (OSError, ValueError):
        return None
    try:
        command = Path(f"/proc/{pid}/cmdline").read_bytes()
        state = Path(f"/proc/{pid}/stat").read_text(encoding="ascii").split()[2]
    except OSError:
        return None
    if (
        state == "Z"
        or b"qemu-system-x86_64" not in command
        or b"disk-asteroid.qcow2" not in command
    ):
        return None
    return pid


def _serial_read_until(
    connection: socket.socket,
    buffer: bytearray,
    markers: tuple[str, ...],
    timeout: float,
) -> None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        lines = buffer.decode("utf-8", errors="replace").replace("\r", "").split("\n")
        if all(marker in lines for marker in markers):
            return
        try:
            chunk = connection.recv(4096)
        except socket.timeout:
            continue
        except OSError as error:
            raise CommandError(f"QNX serial connection failed: {error}") from error
        if not chunk:
            raise CommandError("QNX serial connection closed before provisioning completed.")
        buffer.extend(chunk)
    tail = buffer.decode("utf-8", errors="replace")[-1200:]
    raise CommandError(
        "QNX serial console did not complete first-boot provisioning in time.\n" + tail
    )


def _packaged_serial_socket(robot_id: str) -> Path:
    directory = Path(tempfile.gettempdir()) / f"asteroid-{os.getuid()}-{robot_id}"
    directory.mkdir(mode=0o700, parents=True, exist_ok=True)
    directory.chmod(0o700)
    return directory / "serial.sock"


def _packaged_qemu_cpu_args() -> list[str]:
    if not os.access("/dev/kvm", os.R_OK | os.W_OK):
        raise CommandError(
            "The packaged QNX runtime requires KVM access. Ensure /dev/kvm is "
            "available and readable/writable by your account (usually through "
            "the kvm group), then log in again."
        )
    return ["-enable-kvm", "-cpu", "host"]


def _provision_packaged_guest(
    robot_id: str,
    image_workspace: Path,
    config: RobotConfig,
    *,
    wait_for_startup: bool = True,
) -> None:
    _, workspace, _ = _read_robot_config(robot_id)
    socket_path = _packaged_serial_socket(robot_id)
    deadline = time.monotonic() + 15.0
    connection: socket.socket | None = None
    while time.monotonic() < deadline:
        try:
            connection = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            connection.settimeout(0.5)
            connection.connect(str(socket_path))
            break
        except OSError:
            if connection is not None:
                connection.close()
            connection = None
            time.sleep(0.1)
    if connection is None:
        raise CommandError(f"Could not connect to QNX first-boot console: {socket_path}")

    buffer = bytearray()
    try:
        if wait_for_startup:
            _serial_read_until(connection, buffer, ("Startup complete",), 90.0)
        try:
            public_key = config.ssh_public_key.read_text(encoding="utf-8").strip()
        except OSError as error:
            raise CommandError(
                f"Could not read the generated SSH public key: {config.ssh_public_key}"
            ) from error
        key_fields = public_key.split()
        if (
            len(key_fields) < 2
            or key_fields[0] not in {"ssh-ed25519", "ssh-rsa"}
            or "\n" in public_key
        ):
            raise CommandError(f"Invalid SSH public key: {config.ssh_public_key}")

        start_marker = "ASTEROID_HOST_KEY_START_" + uuid.uuid4().hex
        end_marker = "ASTEROID_HOST_KEY_END_" + uuid.uuid4().hex
        authorized_keys = shlex.quote(public_key)
        command = " && ".join(
            [
                "slay dhcpcd >/dev/null 2>&1 || true",
                "ifconfig vtnet0 10.0.2.15 netmask 255.255.255.0",
                "route add default 10.0.2.2",
                "mkdir -p /data/home/root/.ssh",
                f"printf '%s\\n' {authorized_keys} > /data/home/root/.ssh/authorized_keys",
                "chmod 700 /data/home/root/.ssh",
                "chmod 600 /data/home/root/.ssh/authorized_keys",
                f"printf '%s\\n' {shlex.quote(start_marker)}",
                "cat /data/var/ssh/ssh_host_ed25519_key.pub",
                f"printf '%s\\n' {shlex.quote(end_marker)}",
            ]
        )
        connection.sendall(command.encode("utf-8") + b"\r")
        _serial_read_until(connection, buffer, (start_marker, end_marker), 15.0)
        lines = buffer.decode("utf-8", errors="replace").replace("\r", "").split("\n")
        start = lines.index(start_marker)
        end = lines.index(end_marker, start + 1)
        host_key = next(
            (line.strip() for line in lines[start + 1 : end] if line.strip()),
            "",
        )
        host_key_fields = host_key.split()
        if len(host_key_fields) < 2 or host_key_fields[0] != "ssh-ed25519":
            raise CommandError("QNX guest did not return a valid Ed25519 SSH host key.")
        host_key_path = image_workspace / "output/ssh_host_ed25519_key.pub"
        host_key_path.write_text(host_key + "\n", encoding="utf-8")
        host_key_path.chmod(0o600)
        typer.echo(f"Provisioned per-install SSH access for {workspace.name}.")
    finally:
        connection.close()


def _boot_packaged_guest(robot_id: str) -> None:
    config, _, image_workspace = _read_robot_config(robot_id)
    image_workspace = _install_packaged_runtime(robot_id)
    pid = _packaged_qemu_pid(image_workspace)
    if pid is not None:
        host_key_path = image_workspace / "output/ssh_host_ed25519_key.pub"
        if not host_key_path.is_file():
            log_path = image_workspace / "output/qemu.out"
            try:
                started = "Startup complete" in log_path.read_text(
                    encoding="utf-8", errors="replace"
                )
            except OSError:
                started = False
            _provision_packaged_guest(
                robot_id,
                image_workspace,
                config,
                wait_for_startup=not started,
            )
        return

    output = image_workspace / "output"
    metadata = _packaged_runtime_info(image_workspace)
    qemu = shutil.which("qemu-system-x86_64")
    if qemu is None:
        raise CommandError("Required command not found: qemu-system-x86_64")
    cpu_args = _packaged_qemu_cpu_args()
    socket_path = _packaged_serial_socket(robot_id)
    for path in (output / "qemu.pid", socket_path):
        path.unlink(missing_ok=True)
    log_path = output / "qemu.out"
    serial = (
        f"socket,id=asteroid-serial,path={socket_path},"
        f"server=on,wait=off,logfile={log_path},logappend=on"
    )
    args = [
        qemu,
        "-daemonize",
        "-pidfile",
        str(output / "qemu.pid"),
        "-m",
        "1G",
        "-smp",
        "2",
        *cpu_args,
        "-display",
        "none",
        "-monitor",
        "none",
        "-chardev",
        serial,
        "-serial",
        "chardev:asteroid-serial",
        "-kernel",
        str(output / "ifs.bin"),
        "-drive",
        f"file={output / 'disk-asteroid.qcow2'},if=ide,id=drv0",
        "-netdev",
        (
            "user,id=net0,hostfwd=tcp:127.0.0.1:"
            f"{metadata['ssh_port']}-:22"
        ),
        "-device",
        "virtio-net-pci,netdev=net0",
        "-object",
        "rng-random,filename=/dev/urandom,id=rng0",
        "-device",
        "virtio-rng-pci,rng=rng0",
    ]
    _run(args, cwd=output, capture_output=True)
    try:
        _provision_packaged_guest(robot_id, image_workspace, config)
    except (CommandError, OSError):
        _stop_packaged_guest(robot_id)
        raise


def _stop_packaged_guest(robot_id: str) -> None:
    _, _, image_workspace = _read_robot_config(robot_id)
    pid = _packaged_qemu_pid(image_workspace)
    if pid is None:
        (image_workspace / "output/qemu.pid").unlink(missing_ok=True)
        return
    try:
        os.kill(pid, 15)
    except ProcessLookupError:
        return
    deadline = time.monotonic() + 10.0
    while time.monotonic() < deadline:
        if _packaged_qemu_pid(image_workspace) is None:
            (image_workspace / "output/qemu.pid").unlink(missing_ok=True)
            _packaged_serial_socket(robot_id).unlink(missing_ok=True)
            return
        time.sleep(0.1)
    if _packaged_qemu_pid(image_workspace) == pid:
        os.kill(pid, 9)
    (image_workspace / "output/qemu.pid").unlink(missing_ok=True)
    _packaged_serial_socket(robot_id).unlink(missing_ok=True)


def _boot_guest(robot_id: str) -> None:
    if PACKAGE_MODE:
        _boot_packaged_guest(robot_id)
        return
    _, _, image_workspace = _read_robot_config(robot_id)
    pid_path = image_workspace / "output/qemu.pid"
    try:
        previous_pid = int(pid_path.read_text(encoding="ascii").strip())
    except (OSError, ValueError):
        previous_pid = None
    _qnx_command(robot_id, "--run=-h", stdin=subprocess.DEVNULL)
    _wait_for_guest_boot(image_workspace, previous_pid=previous_pid)


def _qemu_pid_if_running(image_workspace: Path) -> int | None:
    pid_path = image_workspace / "output/qemu.pid"
    try:
        pid = int(pid_path.read_text(encoding="ascii").strip())
    except (OSError, ValueError):
        return None
    if pid <= 0:
        return None
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return None
    except PermissionError:
        return pid
    except OSError as error:
        raise CommandError(f"Could not check QEMU process {pid}: {error}") from error
    return pid


def _stop_guest(robot_id: str) -> None:
    if PACKAGE_MODE:
        _stop_packaged_guest(robot_id)
    else:
        _qnx_command(robot_id, "--stop")


def _robot_ip(robot_id: str) -> str:
    _, _, image_workspace = _read_robot_config(robot_id)
    if PACKAGE_MODE:
        _packaged_runtime_info(image_workspace)
        return "127.0.0.1"
    options_path = image_workspace / "local/options"
    try:
        options = options_path.read_text(encoding="utf-8")
    except OSError as error:
        raise CommandError(f"QNX image options are unavailable: {options_path}") from error
    mac_matches = re.findall(
        r"^OPT_MACADDR=['\"]?([0-9a-fA-F]{2}(?::[0-9a-fA-F]{2}){5})['\"]?$",
        options,
        flags=re.MULTILINE,
    )
    if len(mac_matches) != 1:
        raise CommandError(f"QEMU image has no unique configured MAC address: {options_path}")

    neighbors = _run(["ip", "neigh", "show"], capture_output=True).stdout
    mac = mac_matches[0].lower()
    addresses = _neighbor_ipv4_addresses(neighbors, mac)
    if len(addresses) != 1:
        raise CommandError(
            f"Could not determine one IPv4 neighbor for QEMU MAC {mac}. "
            "Check that the guest booted and QEMU networking is active."
        )
    return addresses[0]


def _guest_ssh_port(robot_id: str) -> int:
    if not PACKAGE_MODE:
        return 22
    _, _, image_workspace = _read_robot_config(robot_id)
    port = _packaged_runtime_info(image_workspace).get("ssh_port")
    if not isinstance(port, int) or not 1 <= port <= 65535:
        raise CommandError(f"Invalid packaged QNX SSH port for robot {robot_id}.")
    return port


def _neighbor_ipv4_addresses(neighbors: str, mac: str) -> list[str]:
    addresses: set[str] = set()
    for line in neighbors.splitlines():
        fields = line.split()
        if (
            len(fields) < 6
            or fields[1] != "dev"
            or fields[3] != "lladdr"
            or fields[4].lower() != mac.lower()
            or fields[-1] in {"FAILED", "INCOMPLETE"}
            or not _is_usable_ipv4(fields[0])
        ):
            continue
        addresses.add(fields[0])
    return sorted(addresses)


def _is_usable_ipv4(candidate: str) -> bool:
    try:
        address = ipaddress.IPv4Address(candidate)
    except ipaddress.AddressValueError:
        return False
    return not (
        address.is_unspecified
        or address.is_loopback
        or address.is_multicast
        or int(address) == 0xFFFFFFFF
    )


def _trust_guest_host_key(robot_id: str, address: str) -> Path:
    _, workspace, image_workspace = _read_robot_config(robot_id)
    public_key_path = (
        image_workspace / "output/ssh_host_ed25519_key.pub"
        if PACKAGE_MODE
        else image_workspace / "local/misc_files/ssh_host_ed25519_key.pub"
    )
    try:
        expected = public_key_path.read_text(encoding="utf-8").split()
    except OSError as error:
        raise CommandError(
            f"QNX image SSH host public key is unavailable: {public_key_path}"
        ) from error
    if len(expected) < 2 or expected[0] != "ssh-ed25519":
        raise CommandError(f"QNX image has an invalid SSH host public key: {public_key_path}")

    port = _guest_ssh_port(robot_id)
    scan = _run(
        ["ssh-keyscan", "-p", str(port), "-T", "5", "-t", "ed25519", address],
        capture_output=True,
        stdin=subprocess.DEVNULL,
    ).stdout
    matches = [
        fields
        for line in scan.splitlines()
        if not line.startswith("#")
        and (fields := line.split())
        and len(fields) >= 3
        and fields[1] == expected[0]
        and fields[2] == expected[1]
    ]
    if not matches:
        raise CommandError(
            f"QNX guest SSH host key at {address} does not match the key embedded "
            "in this isolated image."
        )
    known_hosts = workspace / "known_hosts"
    known_hosts.write_text(" ".join(matches[0][:3]) + "\n", encoding="utf-8")
    known_hosts.chmod(0o600)
    return known_hosts


def _wait_for_guest_ssh(
    robot_id: str, address: str, timeout: float = 30.0
) -> Path:
    deadline = time.monotonic() + timeout
    last_error = "QNX guest SSH is not ready"
    while time.monotonic() < deadline:
        try:
            return _trust_guest_host_key(robot_id, address)
        except CommandError as error:
            if not str(error).startswith("Command failed with exit code"):
                raise
            last_error = str(error)
            time.sleep(0.5)
    raise CommandError(
        f"QNX guest SSH did not become ready at {address} within {timeout:.0f} seconds. "
        f"Last error: {last_error}"
    )


def _ssh(robot_id: str, remote_command: list[str]) -> subprocess.CompletedProcess[str]:
    config, _, _ = _read_robot_config(robot_id)
    address = _robot_ip(robot_id)
    known_hosts = _trust_guest_host_key(robot_id, address)
    private_key = config.ssh_public_key.with_suffix("")
    return _run(
        [
            "ssh",
            "-i",
            str(private_key),
            "-p",
            str(_guest_ssh_port(robot_id)),
            "-o",
            "BatchMode=yes",
            "-o",
            "ConnectTimeout=5",
            "-o",
            f"UserKnownHostsFile={known_hosts}",
            "-o",
            "StrictHostKeyChecking=yes",
            f"root@{address}",
            shlex.join(remote_command),
        ],
        capture_output=True,
        stdin=subprocess.DEVNULL,
    )


def _ssh_base(config: RobotConfig, address: str) -> list[str]:
    known_hosts = _trust_guest_host_key(config.robot_id, address)
    return [
        "ssh",
        "-T",
        "-i",
        str(config.ssh_public_key.with_suffix("")),
        "-p",
        str(_guest_ssh_port(config.robot_id)),
        "-o",
        "BatchMode=yes",
        "-o",
        "ConnectTimeout=5",
        "-o",
        f"UserKnownHostsFile={known_hosts}",
        "-o",
        "StrictHostKeyChecking=yes",
        "--",
        f"root@{address}",
    ]


def _scp_to_guest(config: RobotConfig, address: str, source: Path, destination: str) -> None:
    known_hosts = _trust_guest_host_key(config.robot_id, address)
    command = [
        "scp",
        "-i",
        str(config.ssh_public_key.with_suffix("")),
        "-P",
        str(_guest_ssh_port(config.robot_id)),
        "-o",
        "BatchMode=yes",
        "-o",
        "ConnectTimeout=5",
        "-o",
        f"UserKnownHostsFile={known_hosts}",
        "-o",
        "StrictHostKeyChecking=yes",
        "--",
        str(source),
        f"root@{address}:{destination}",
    ]
    _run(command, stdin=subprocess.DEVNULL)


def _host_address_for_guest(address: str) -> str:
    route = _run(["ip", "route", "get", address], capture_output=True).stdout.split()
    try:
        source = route[route.index("src") + 1]
    except (ValueError, IndexError) as error:
        raise CommandError(f"Could not determine the host address reachable by QNX guest {address}") from error
    if not _is_usable_ipv4(source):
        raise CommandError(f"Host route to QNX guest returned an unusable source address: {source}")
    return source


def _wait_for_tcp(host: str, port: int, process: subprocess.Popen[str],
                  label: str, timeout: float = 45.0) -> None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise CommandError(f"{label} exited before becoming ready (exit {process.returncode})")
        try:
            with socket.create_connection((host, port), timeout=0.5):
                return
        except OSError:
            time.sleep(0.25)
    raise CommandError(f"{label} did not become ready at {host}:{port} within {timeout:.0f} seconds")


def _wait_for_external_tcp(host: str, port: int, label: str, timeout: float = 15.0) -> None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        try:
            with socket.create_connection((host, port), timeout=0.5):
                return
        except OSError:
            time.sleep(0.25)
    raise CommandError(
        f"{label} is unavailable at {host}:{port}. Start `asteroid test mujoco` "
        "in another terminal and retry."
    )


def _stop_process(process: subprocess.Popen[str]) -> None:
    if process.poll() is None:
        process.terminate()
    try:
        process.wait(timeout=5)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait()


def _start_mujoco(config: RobotConfig, listen_host: str) -> subprocess.Popen[str]:
    command = [
        "uv",
        "run",
        "--project",
        str(ROOT / "testing/mujoco/asteroidbot"),
        "python",
        "-m",
        "simulation.main",
        "--profile",
        str(config.profile),
        "--listen-host",
        listen_host,
        "--port",
        "7777",
    ]
    environment = os.environ.copy()
    environment.pop("VIRTUAL_ENV", None)
    try:
        process = subprocess.Popen(
            command,
            cwd=ROOT / "testing/mujoco/asteroidbot",
            env=environment,
            stdin=subprocess.DEVNULL,
            text=True,
        )
    except OSError as error:
        raise CommandError(f"Could not start MuJoCo: {error}") from error
    try:
        _wait_for_tcp(listen_host, 7777, process, "MuJoCo simulator")
    except CommandError:
        _stop_process(process)
        raise
    return process


def _mujoco_observation_client_is_staged(image_workspace: Path) -> bool:
    manifest = image_workspace / "local/snippets/data_files.custom"
    try:
        return "asteroid_observationctl=" in manifest.read_text(encoding="utf-8")
    except OSError:
        return False


def _start_observation_service(
    config: RobotConfig, qnx_address: str, *, host_camera: bool = False
) -> subprocess.Popen[str]:
    command = [
        sys.executable,
        "-m",
        "asteroid_cli.observation",
        "--profile",
        str(config.profile),
        "--observer-command",
        str(ROOT / "tools/asteroid-qnx-ssh"),
        "--listen-host",
        "127.0.0.1",
        "--port",
        "7780",
    ]
    if host_camera:
        command.append("--host-camera")
    environment = os.environ.copy()
    environment["ASTEROID_QNX_HOST"] = f"root@{qnx_address}"
    environment["ASTEROID_QNX_SSH_IDENTITY"] = str(
        config.ssh_public_key.with_suffix("")
    )
    environment["ASTEROID_QNX_KNOWN_HOSTS"] = str(
        ROBOT_ROOT / config.robot_id / "known_hosts"
    )
    environment["ASTEROID_QNX_SSH_PORT"] = str(_guest_ssh_port(config.robot_id))
    try:
        process = subprocess.Popen(
            command,
            cwd=ROOT,
            env=environment,
            stdin=subprocess.DEVNULL,
            text=True,
        )
    except OSError as error:
        raise CommandError(f"Could not start the observation service: {error}") from error
    try:
        deadline = time.monotonic() + 30.0
        while time.monotonic() < deadline:
            if process.poll() is not None:
                raise CommandError(
                    "Observation service exited before becoming ready "
                    f"(exit {process.returncode})"
                )
            try:
                with urllib.request.urlopen("http://127.0.0.1:7780/health", timeout=1.0) as response:
                    status = json.loads(response.read())
                if status.get("status") == "healthy":
                    return process
            except (OSError, urllib.error.URLError, ValueError):
                time.sleep(0.25)
        raise CommandError("Observation service did not become ready at 127.0.0.1:7780")
    except CommandError:
        _stop_process(process)
        raise


def _platform_services_config(host: str, safety_policy: str) -> str:
    return (
        "schema_version 1\n"
        "service hardware asteroid.hardware asteroid-hardware "
        "/data/asteroid/bin/asteroid_hardware_service - never "
        f"--profile /etc/asteroid/robot_profile.json --host {host} --port 7777 "
        "--identity-policy /etc/asteroid/identities.conf\n"
        "service safety asteroid.safety asteroid-safety "
        "/data/asteroid/bin/asteroid_safety_service hardware never "
        f"--policy {safety_policy} --profile /etc/asteroid/robot_profile.json "
        "--identity-policy /etc/asteroid/identities.conf\n"
        "service action-wave asteroid.action.wave asteroid-action-wave "
        "/data/asteroid/bin/asteroid_humanoid_wave_action hardware,safety never "
        "asteroid-action-wave 0 /etc/asteroid/robot_profile.json\n"
        "service action-gripper asteroid.action.gripper asteroid-action-gripper "
        "/data/asteroid/bin/asteroid_gripper_action hardware,safety never "
        "asteroid-action-gripper 0 /etc/asteroid/robot_profile.json\n"
        "service action-profile-motion asteroid.action.profile-motion "
        "asteroid-action-profile-motion "
        "/data/asteroid/bin/asteroid_profile_motion_action hardware,safety never "
        "asteroid-action-profile-motion 0 /etc/asteroid/robot_profile.json\n"
    )


def _virtual_platform_services_config(safety_policy: str) -> str:
    return (
        "schema_version 1\n"
        "service hardware asteroid.hardware asteroid-hardware "
        "/data/asteroid/bin/asteroid_virtual_hardware_service - never "
        "--profile /etc/asteroid/robot_profile.json "
        "--identity-policy /etc/asteroid/identities.conf\n"
        "service safety asteroid.safety asteroid-safety "
        "/data/asteroid/bin/asteroid_safety_service hardware never "
        f"--policy {safety_policy} --profile /etc/asteroid/robot_profile.json "
        "--identity-policy /etc/asteroid/identities.conf\n"
        "service action-wave asteroid.action.wave asteroid-action-wave "
        "/data/asteroid/bin/asteroid_humanoid_wave_action hardware,safety never "
        "asteroid-action-wave 0 /etc/asteroid/robot_profile.json\n"
        "service action-gripper asteroid.action.gripper asteroid-action-gripper "
        "/data/asteroid/bin/asteroid_gripper_action hardware,safety never "
        "asteroid-action-gripper 0 /etc/asteroid/robot_profile.json\n"
        "service action-profile-motion asteroid.action.profile-motion "
        "asteroid-action-profile-motion "
        "/data/asteroid/bin/asteroid_profile_motion_action hardware,safety never "
        "asteroid-action-profile-motion 0 /etc/asteroid/robot_profile.json\n"
    )


def _simulation_motion_policy(config: RobotConfig, workspace: Path) -> Path:
    profile_adapter = _profile_adapter_id(config.profile)
    supported_reference = (
        config.profile_id == "unitree.h1.reference" and profile_adapter == "mujoco.tcp"
    ) or (
        config.profile_id == "asteroid.humanoid.reference"
        and profile_adapter == "asteroid.virtual.reference"
    )
    if not supported_reference:
        raise CommandError("Simulation motion is restricted to Asteroid reference profiles")
    try:
        source = config.safety_policy.read_text(encoding="utf-8")
    except OSError as error:
        raise CommandError(f"Cannot read Safety policy {config.safety_policy}: {error}") from error
    enabled, enabled_count = re.subn(
        r"(?m)^robot_enabled=false$", "robot_enabled=true", source
    )
    policy, stop_count = re.subn(
        r"(?m)^emergency_stop_active=true$", "emergency_stop_active=false", enabled
    )
    if enabled_count != 1 or stop_count != 1:
        raise CommandError(
            "Simulation motion requires a policy with robot_enabled=false and "
            "emergency_stop_active=true; no policy was changed."
        )
    path = workspace / "safety-policy.simulation-only.conf"
    path.write_text(
        "# Temporary QEMU reference-only policy. Never use on physical hardware.\n" + policy,
        encoding="utf-8",
    )
    path.chmod(0o644)
    return path


def _start_qnx_services(
    config: RobotConfig,
    address: str,
    host_address: str,
    policy_path: Path | None,
    hardware_adapter: str,
) -> subprocess.Popen[str]:
    workspace = ROBOT_ROOT / config.robot_id
    guest_policy = (
        "/tmp/asteroid-safety-policy-simulation-only.conf"
        if policy_path is not None
        else "/etc/asteroid/safety_policy.conf"
    )
    service_config = workspace / "services.control.conf"
    if hardware_adapter == "asteroid.virtual.reference":
        service_text = _virtual_platform_services_config(guest_policy)
    elif hardware_adapter == "mujoco.tcp":
        service_text = _platform_services_config(host_address, guest_policy)
    else:
        raise CommandError(f"Unsupported hardware adapter: {hardware_adapter}")
    service_config.write_text(service_text, encoding="utf-8")
    service_config.chmod(0o644)
    _scp_to_guest(config, address, service_config, "/tmp/asteroid-services.control.conf")
    if policy_path is not None:
        _scp_to_guest(
            config,
            address,
            policy_path,
            "/tmp/asteroid-safety-policy-simulation-only.conf",
        )
    remote = shlex.join(
        [
            "/data/asteroid/bin/asteroid_guardian",
            "/data/asteroid/bin/asteroid_supervisor",
            "--platform-config",
            "/tmp/asteroid-services.control.conf",
            "--identity-policy",
            "/etc/asteroid/identities.conf",
        ]
    )
    service_log = workspace / "services.control.log"
    try:
        with service_log.open("w", encoding="utf-8") as log_file:
            service_log.chmod(0o600)
            return subprocess.Popen(
                [*_ssh_base(config, address), remote],
                stdin=subprocess.PIPE,
                stdout=log_file,
                stderr=subprocess.STDOUT,
                text=True,
            )
    except OSError as error:
        raise CommandError(f"Could not start the QNX service session: {error}") from error


def _show_qnx_service_startup_log(
    robot_id: str, process: subprocess.Popen[str]
) -> None:
    log_path = ROBOT_ROOT / robot_id / "services.control.log"
    if not log_path.is_file():
        return
    deadline = time.monotonic() + 5.0
    while time.monotonic() < deadline:
        try:
            output = log_path.read_text(encoding="utf-8", errors="replace")
        except OSError as error:
            raise CommandError(
                f"Could not read QNX service startup log {log_path}: {error}"
            ) from error
        if " services. Commands: status, stop" in output:
            typer.echo(output.rstrip())
            return
        if process.poll() is not None:
            raise CommandError(
                "QNX service session exited before startup completed. "
                f"See {log_path} for details."
            )
        time.sleep(0.05)
    raise CommandError(
        "QNX services became available but the Supervisor did not report startup "
        f"completion. See {log_path} for details."
    )


def _wait_for_actions(robot_id: str, process: subprocess.Popen[str]) -> dict[str, Any]:
    deadline = time.monotonic() + 30.0
    last_error = "Action API did not become ready"
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise CommandError(f"QNX Supervisor session exited (exit {process.returncode})")
        try:
            catalog = _robot_action_catalog(robot_id)
            if catalog["actions"]:
                return catalog
            last_error = "Action API is reachable but has no active profile-compatible actions"
        except CommandError as error:
            last_error = str(error)
            time.sleep(0.5)
    raise CommandError(last_error)


def _cleanup_control_files(robot_id: str) -> None:
    _ssh(
        robot_id,
        [
            "rm",
            "-f",
            "/tmp/asteroid-services.control.conf",
            "/tmp/asteroid-safety-policy-simulation-only.conf",
        ],
    )


def _dispatch_cli_action(
    robot_id: str,
    action_id: str,
    arguments: dict[str, Any],
    timeout: float = 120.0,
) -> None:
    goal_id = "cli-" + uuid.uuid4().hex[:20]
    arguments_json = json.dumps(arguments, separators=(",", ":"))
    typer.echo(f"CLI -> Asteroid Action API: {action_id} {arguments_json}")
    accepted = _ssh(
        robot_id,
        [
            "/data/asteroid/bin/asteroid_actionctl",
            "execute",
            action_id,
            goal_id,
            arguments_json,
        ],
    ).stdout.strip()
    typer.echo(f"QNX -> CLI: {accepted}")
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        response = _ssh(
            robot_id,
            [
                "/data/asteroid/bin/asteroid_actionctl",
                "status",
                action_id,
                goal_id,
            ],
        ).stdout.strip()
        fields = response.split()
        if len(fields) != 2 or fields[0] != goal_id:
            raise CommandError(f"Unexpected action status: {response}")
        state = fields[1]
        typer.echo(f"Action {goal_id}: {state}")
        if state == "completed":
            typer.echo("Asteroid reports the built-in action completed.")
            return
        if state == "failed":
            raise CommandError(f"Action {goal_id} failed: {response}")
        if state not in {"running", "idle"}:
            raise CommandError(f"Unexpected action status: {response}")
        time.sleep(0.5)
    raise CommandError(f"Action {goal_id} did not finish within {timeout:.0f} seconds")


def _dispatch_catalog_action(
    robot_id: str,
    catalog: dict[str, Any],
    action_id: str,
    arguments_json: str,
) -> None:
    action = next(
        (entry for entry in catalog["actions"] if entry["id"] == action_id), None
    )
    if action is None:
        raise CommandError(
            f"Action {action_id!r} is not active for this robot. Run `actions` "
            "to see the profile-supported catalog."
        )

    def reject_duplicate_keys(pairs: list[tuple[str, Any]]) -> dict[str, Any]:
        value: dict[str, Any] = {}
        for key, item in pairs:
            if key in value:
                raise ValueError(f"duplicate JSON key: {key}")
            value[key] = item
        return value

    def reject_non_finite(value: str) -> None:
        raise ValueError(f"non-standard JSON number: {value}")

    try:
        arguments = (
            json.loads(
                arguments_json,
                object_pairs_hook=reject_duplicate_keys,
                parse_constant=reject_non_finite,
            )
            if arguments_json
            else {}
        )
    except (json.JSONDecodeError, ValueError) as error:
        raise CommandError(f"Invalid action arguments JSON: {error}") from error
    if not isinstance(arguments, dict):
        raise CommandError("Action arguments must be a JSON object.")

    schema = action.get("arguments_schema")
    if not isinstance(schema, dict) or schema.get("type") != "object":
        raise CommandError(f"Action {action_id!r} has an invalid argument schema.")
    properties = schema.get("properties", {})
    required = schema.get("required", [])
    if not isinstance(properties, dict) or not isinstance(required, list):
        raise CommandError(f"Action {action_id!r} has an invalid argument schema.")
    missing = sorted(set(required) - arguments.keys())
    extra = sorted(arguments.keys() - properties.keys())
    if missing or (extra and schema.get("additionalProperties") is False):
        details = []
        if missing:
            details.append(f"missing fields: {', '.join(missing)}")
        if extra:
            details.append(f"unsupported fields: {', '.join(extra)}")
        raise CommandError(
            f"Invalid arguments for {action_id}: {'; '.join(details)}. "
            f"See `actions` for its argument schema."
        )
    for key, value in arguments.items():
        property_schema = properties.get(key)
        if not isinstance(property_schema, dict):
            continue
        expected = property_schema.get("type")
        valid_type = (
            (expected == "integer" and isinstance(value, int) and not isinstance(value, bool))
            or (expected == "number" and isinstance(value, (int, float)) and not isinstance(value, bool))
            or (expected == "string" and isinstance(value, str))
            or (expected == "boolean" and isinstance(value, bool))
            or (expected == "object" and isinstance(value, dict))
            or (expected == "array" and isinstance(value, list))
            or (expected == "null" and value is None)
        )
        if not valid_type:
            raise CommandError(
                f"Invalid value for {action_id}.{key}: expected {expected}."
            )
        if expected in {"integer", "number"} and (
            not math.isfinite(value)
            or value < property_schema.get("minimum", -math.inf)
            or value > property_schema.get("maximum", math.inf)
        ):
            raise CommandError(
                f"Invalid value for {action_id}.{key}: outside the "
                "catalog-defined bounds."
            )
    _dispatch_cli_action(robot_id, action_id, arguments)


def _print_interactive_help(
    catalog: dict[str, Any], *, vision_available: bool = False
) -> None:
    action_ids = {action["id"] for action in catalog["actions"]}
    commands = [
        "Asteroid prompt commands:",
        "  actions                         List actions available on this robot",
        '  action <id> <JSON object>      Call an action by its catalog ID',
        '  <action-id> <JSON object>      Same, using the ID as the command',
    ]
    if "humanoid.wave" in action_ids:
        commands.append("  wave [1-3]                      Run humanoid.wave")
    if "humanoid.gripper.set_opening" in action_ids:
        commands.extend(
            [
                "  open | close                    Set the gripper fully open or closed",
                "  gripper <meters> [duration_ms]  Set a bounded gripper opening",
            ]
        )
    if vision_available:
        commands.append("  see                             Describe the latest camera view; no motion")
    commands.extend(
        [
            "  ask <instruction>               Ask Gemini to choose a bounded action",
            "  listen                          Capture a host-microphone request for Gemini",
            "  status                          Check the running Action API",
            "  help                            Show this help",
            "  quit                            Stop this session",
        ]
    )
    typer.echo("\n".join(commands))
    typer.echo("Currently available actions:")
    for action in catalog["actions"]:
        schema = action.get("arguments_schema", {})
        required = schema.get("required", []) if isinstance(schema, dict) else []
        arguments = f" (required JSON fields: {', '.join(required)})" if required else ""
        typer.echo(f"  {action['id']}: {action['description']}{arguments}")
    typer.echo(
        "AI commands (`ask`, `listen`) need a saved Gemini key and internet access; "
        "`listen` also needs a host microphone. Action IDs call the local Asteroid "
        "Action API and do not require Gemini. When the active profile provides "
        "camera.frame@1, `ask` and `listen` include the latest camera image; `see` "
        "asks Gemini to describe it without moving. "
        "Successful AI results are spoken locally by eSpeak NG."
    )


def _handle_catalog_action_command(
    robot_id: str,
    catalog: dict[str, Any],
    line: str,
    pieces: list[str],
) -> bool:
    command = pieces[0].lower()
    if command == "action":
        if len(pieces) < 2:
            raise CommandError("Usage: action <action-id> <JSON object>")
        action_id = pieces[1]
        arguments_json = line.split(maxsplit=2)[2] if len(pieces) > 2 else ""
    elif any(action["id"] == command for action in catalog["actions"]):
        action_id = command
        arguments_json = line[len(pieces[0]):].strip()
    else:
        return False
    _dispatch_catalog_action(robot_id, catalog, action_id, arguments_json)
    return True


def _run_with_terminal_spinner(
    command: list[str],
    *,
    cwd: Path,
    env: dict[str, str],
) -> subprocess.CompletedProcess[str]:
    frames = "|/-\\"
    show_spinner = sys.stderr.isatty()
    with concurrent.futures.ThreadPoolExecutor(max_workers=1) as executor:
        result = executor.submit(
            subprocess.run,
            command,
            cwd=cwd,
            env=env,
            capture_output=True,
            text=True,
            stdin=subprocess.DEVNULL,
        )
        frame = 0
        while not result.done():
            if show_spinner:
                sys.stderr.write(
                    f"\rAsteroid is waiting for Gemini {frames[frame % len(frames)]}"
                )
                sys.stderr.flush()
                frame += 1
            time.sleep(0.1)
        if show_spinner:
            sys.stderr.write("\r" + (" " * 48) + "\r")
            sys.stderr.flush()
        return result.result()


def _run_gemini_request(
    config: RobotConfig,
    address: str,
    instruction: str,
    *,
    observation_service: bool = True,
    observe_only: bool = False,
    audio_bytes: bytes | None = None,
    speak_result: bool = False,
) -> None:
    request_path: Path | None = None
    try:
        with tempfile.NamedTemporaryFile(
            mode="w", encoding="utf-8", suffix=".json", delete=False
        ) as request_file:
            request: dict[str, Any] = {
                "schema_version": 1,
                "instruction": instruction,
                "observation": {
                    "images": [],
                    "state": {
                        "timestamp_monotonic_ns": time.monotonic_ns(),
                        "source": (
                            "mujoco_observation_service"
                            if observation_service
                            else "virtual_reference_no_physics"
                        ),
                    },
                },
            }
            if observe_only:
                request["observe_only"] = True
            if audio_bytes is not None:
                request["audio"] = {
                    "mime_type": "audio/pcm;rate=16000",
                    "data_base64": base64.b64encode(audio_bytes).decode("ascii"),
                }
            json.dump(request, request_file)
            request_path = Path(request_file.name)
        environment = os.environ.copy()
        environment["ASTEROID_QNX_HOST"] = f"root@{address}"
        environment["ASTEROID_QNX_SSH_IDENTITY"] = str(
            config.ssh_public_key.with_suffix("")
        )
        environment["ASTEROID_QNX_KNOWN_HOSTS"] = str(
            ROBOT_ROOT / config.robot_id / "known_hosts"
        )
        environment["ASTEROID_QNX_SSH_PORT"] = str(_guest_ssh_port(config.robot_id))
        command = [
            sys.executable,
            str(ROOT / "tools/asteroid_task_broker.py"),
            str(request_path),
            "--profile",
            config.profile_id,
            "--profile-config",
            str(config.profile),
            "--actionctl",
            str(ROOT / "tools/asteroid-qnx-ssh"),
            "--vla",
            str(ROOT / "tools/asteroid_vla.py"),
        ]
        if observation_service:
            command.extend(
                [
                    "--observation-url",
                    "http://127.0.0.1:7780/v1/observation",
                ]
            )
        command.append("--observe-only" if observe_only else "--dispatch")
        typer.echo(f"CLI -> Gemini: {instruction}")
        result = _run_with_terminal_spinner(
            command,
            cwd=ROOT,
            env=environment,
        )
        if result.stdout:
            typer.echo(result.stdout.rstrip())
        if result.returncode:
            raise CommandError(
                result.stderr.strip()
                or f"Gemini task broker failed with exit code {result.returncode}"
            )
        if speak_result:
            _speak_task_result(result.stdout)
    except OSError as error:
        raise CommandError(f"Could not run Gemini task broker: {error}") from error
    finally:
        if request_path is not None:
            request_path.unlink(missing_ok=True)


def _capture_microphone_audio() -> bytes:
    try:
        audio = host_audio.capture_instruction()
    except HostAudioError as error:
        raise CommandError(str(error)) from error
    typer.echo(f"Captured {len(audio) / 32_000:.1f} seconds of Asteroid host microphone audio.")
    return audio


def _speak_task_result(output: str) -> None:
    try:
        result = json.loads(output)
    except (TypeError, ValueError) as error:
        raise CommandError("Gemini returned an invalid result for speech output.") from error
    if not isinstance(result, dict):
        raise CommandError("Gemini result for speech output must be a JSON object.")
    proposal = result.get("proposal", result.get("decision"))
    if not isinstance(proposal, dict):
        raise CommandError("Gemini result has no validated task decision to speak.")
    explanation = proposal.get("explanation", "")
    if not isinstance(explanation, str):
        raise CommandError("Gemini result explanation is malformed.")
    segments = [explanation[:512]] if explanation else []
    action_id = result.get("action_id")
    state = result.get("state")
    if isinstance(action_id, str) and isinstance(state, str):
        segments.append(f"Asteroid reports {action_id} {state}.")
    if not segments:
        segments.append("Asteroid received the spoken request.")
    speech = " ".join(segments)
    try:
        host_audio.speak(speech)
    except HostAudioError as error:
        raise CommandError(str(error)) from error


def _runtime_import_available(module: str) -> bool:
    try:
        __import__(module)
    except (ImportError, OSError):
        return False
    return True


def _robot_action_catalog(robot_id: str) -> dict[str, Any]:
    result = _ssh(
        robot_id,
        [
            "/data/asteroid/bin/asteroid_actionctl",
            "catalog",
            "/etc/asteroid/robot_profile.json",
        ],
    )
    try:
        catalog = json.loads(result.stdout)
    except (TypeError, ValueError) as error:
        raise CommandError("QNX Action API returned invalid catalog JSON") from error
    actions = catalog.get("actions") if isinstance(catalog, dict) else None
    if (
        not isinstance(catalog, dict)
        or catalog.get("schema_version") != 1
        or not isinstance(catalog.get("robot_profile_id"), str)
        or not isinstance(actions, list)
        or any(
            not isinstance(action, dict)
            or not isinstance(action.get("id"), str)
            or not isinstance(action.get("description"), str)
            for action in actions
        )
    ):
        raise CommandError("QNX Action API returned an unsupported catalog")
    return catalog


def _wait_for_guest_boot(
    image_workspace: Path,
    timeout: float = 60.0,
    previous_pid: int | None = None,
) -> None:
    output = image_workspace / "output"
    log_path = output / "qemu.out"
    pid_path = output / "qemu.pid"
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        try:
            log = log_path.read_text(encoding="utf-8", errors="replace")
        except OSError:
            log = ""
        if "Startup complete" in log:
            return
        try:
            pid = int(pid_path.read_text(encoding="ascii").strip())
        except FileNotFoundError:
            time.sleep(0.5)
            continue
        except ValueError:
            raise CommandError(
                "QEMU exited before the QNX guest finished booting.\n"
                + "\n".join(log.splitlines()[-30:])
            ) from None
        try:
            os.kill(pid, 0)
        except ProcessLookupError:
            if pid == previous_pid:
                time.sleep(0.5)
                continue
            raise CommandError(
                "QEMU exited before the QNX guest finished booting.\n"
                + "\n".join(log.splitlines()[-30:])
            ) from None
        except OSError as error:
            raise CommandError(
                f"Could not check QEMU process {pid}: {error}"
            ) from error
        time.sleep(0.5)
    raise CommandError(
        f"QNX guest did not report startup within {timeout:.0f} seconds.\n"
        + "\n".join(log.splitlines()[-30:])
    )


def _ensure_mujoco_robot(robot_id: str) -> tuple[RobotConfig, Path, Path]:
    _validate_robot_id(robot_id)
    if PACKAGE_MODE:
        raise CommandError(
            "The MuJoCo H1 fixture is available from the Asteroid source checkout."
        )
    profile = ROOT / "testing/mujoco/asteroidbot/robot_profile.json"
    safety_policy = ROOT / "testing/mujoco/asteroidbot/safety_policy.conf"
    workspace = ROBOT_ROOT / robot_id
    config_path = workspace / "robot.json"
    if config_path.is_file():
        config, robot_workspace, image_workspace = _read_robot_config(robot_id)
        if (
            config.profile_id != "unitree.h1.reference"
            or _profile_adapter_id(config.profile) != "mujoco.tcp"
        ):
            raise CommandError(
                f"Robot '{robot_id}' is not configured for the MuJoCo H1 fixture. "
                "Choose a different robot ID; existing configuration was not changed."
            )
        return config, robot_workspace, image_workspace

    workspace.mkdir(parents=True, exist_ok=True)
    allowed_generated_files = {"id_ed25519", "id_ed25519.pub"}
    existing_names = {path.name for path in workspace.iterdir()}
    if not existing_names.issubset(allowed_generated_files):
        raise CommandError(
            f"Refusing to initialize a non-empty robot workspace: {workspace}"
        )
    private_key = workspace / "id_ed25519"
    public_key = private_key.with_suffix(".pub")
    if private_key.exists() != public_key.exists():
        raise CommandError(
            f"Incomplete generated SSH key pair in {workspace}; remove only "
            "the incomplete id_ed25519 files and retry."
        )
    if not private_key.exists():
        _run(
            [
                "ssh-keygen",
                "-q",
                "-t",
                "ed25519",
                "-N",
                "",
                "-f",
                str(private_key),
            ],
            stdin=subprocess.DEVNULL,
        )
    _create_robot_configuration(
        robot_id,
        profile,
        safety_policy,
        public_key,
        allow_generated_key_workspace=True,
    )
    return _read_robot_config(robot_id)


@app.command()
def setup() -> None:
    """Check host tools and the available QNX reference runtime."""
    required = ("qemu-system-x86_64", "qemu-img", "ssh")
    if not PACKAGE_MODE:
        required = (*required, "cmake", "ninja", "uv")
    missing = [name for name in required if shutil.which(name) is None]
    for name in required:
        typer.echo(f"{name}: {'available' if name not in missing else 'missing'}")
    if PACKAGE_MODE:
        image_available = all(
            (PACKAGED_RUNTIME / "output" / name).is_file()
            for name in ("ifs.bin", "disk-qemu.vmdk", "disk-qemu")
        )
        typer.echo(
            "Bundled QNX reference image: "
            + ("available" if image_available else "missing")
        )
        kvm_available = os.access("/dev/kvm", os.R_OK | os.W_OK)
        typer.echo(
            "KVM acceleration: "
            + ("available" if kvm_available else "unavailable (required)")
        )
        provider_registry_available = (
            ROOT / "ai/vla/providers.json"
        ).is_file()
        typer.echo(
            "Gemini provider registry: "
            + ("available" if provider_registry_available else "missing")
        )
        gemini_sdk_available = _runtime_import_available("google.genai")
        typer.echo(
            "Gemini SDK: "
            + ("available" if gemini_sdk_available else "missing")
        )
        credential_support_available = _runtime_import_available("keyring")
        typer.echo(
            "Secure credential support: "
            + ("available" if credential_support_available else "missing")
        )
        desktop_setup_available = _runtime_import_available("tkinter")
        typer.echo(
            "Desktop setup support: "
            + ("available" if desktop_setup_available else "missing")
        )
        try:
            import sounddevice
        except (ImportError, OSError):
            voice_input_available = False
        else:
            voice_input_available = callable(sounddevice.RawInputStream)
        typer.echo(
            "Host microphone support: "
            + ("available" if voice_input_available else "missing")
        )
        try:
            import cv2
        except (ImportError, OSError):
            webcam_support_available = False
        else:
            webcam_support_available = callable(cv2.VideoCapture)
        typer.echo(
            "Host webcam support: "
            + ("available" if webcam_support_available else "missing")
        )
        speech_output_available = shutil.which("espeak-ng") is not None
        typer.echo(
            "Host speech output: "
            + ("available" if speech_output_available else "missing")
        )
        if (
            missing
            or not image_available
            or not kvm_available
            or not provider_registry_available
            or not gemini_sdk_available
            or not credential_support_available
            or not desktop_setup_available
            or not voice_input_available
            or not webcam_support_available
            or not speech_output_available
        ):
            raise typer.Exit(1)
        return
    for name in ("QNX_HOST", "QNX_TARGET"):
        typer.echo(f"{name}: {os.environ.get(name, 'not set')}")
    try:
        _, mkqnximage = _require_qnx_environment()
    except CommandError as error:
        typer.echo(str(error), err=True)
        raise typer.Exit(1) from error
    typer.echo(f"mkqnximage: {mkqnximage}")
    if missing:
        raise typer.Exit(1)


@app.command()
def start(
    robot_id: Annotated[
        str, typer.Argument(help="Local virtual robot workspace to start.")
    ] = "asteroid-dev",
    configure_ai: Annotated[
        bool, typer.Option("--configure-ai/--no-configure-ai",
                           help="Offer Gemini credential setup before starting.")
    ] = True,
) -> None:
    """Build if needed, boot the virtual QNX reference, and open its CLI."""
    try:
        if configure_ai:
            _ensure_gemini_configured_for_start()
        _validate_robot_id(robot_id)
        workspace = ROBOT_ROOT / robot_id
        workspace.mkdir(parents=True, exist_ok=True)
        if not (workspace / "robot.json").is_file():
            allowed_generated_files = {"id_ed25519", "id_ed25519.pub"}
            existing_names = {path.name for path in workspace.iterdir()}
            if not existing_names.issubset(allowed_generated_files):
                raise CommandError(
                    f"Refusing to initialize a non-empty robot workspace: {workspace}"
                )
            private_key = workspace / "id_ed25519"
            public_key = private_key.with_suffix(".pub")
            if private_key.exists() != public_key.exists():
                raise CommandError(
                    f"Incomplete generated SSH key pair in {workspace}; remove only "
                    "the incomplete id_ed25519 files and retry."
                )
            if not private_key.exists():
                _run(
                    [
                        "ssh-keygen",
                        "-q",
                        "-t",
                        "ed25519",
                        "-N",
                        "",
                        "-f",
                        str(private_key),
                    ],
                    stdin=subprocess.DEVNULL,
                )
            _create_robot_configuration(
                robot_id,
                DEFAULT_PROFILE,
                DEFAULT_SAFETY_POLICY,
                public_key,
                allow_generated_key_workspace=True,
            )
        config, _, image_workspace = _read_robot_config(robot_id)
        if (
            config.profile_id != "asteroid.humanoid.reference"
            or _profile_adapter_id(config.profile) != "asteroid.virtual.reference"
        ):
            raise CommandError(
                "`asteroid start` requires the MuJoCo-free virtual humanoid profile. "
                "Use `asteroid robot control` for a separately configured test profile."
            )
        if PACKAGE_MODE:
            _install_packaged_runtime(robot_id)
        elif not (image_workspace / "output/disk-qemu.vmdk").is_file():
            typer.echo("Building the first QNX/QEMU reference image...")
            _image_build(robot_id)
        typer.echo(
            "Starting Asteroid's virtual reference session. It does not control "
            "physical hardware or simulate humanoid physics."
        )
        robot_control(robot_id, simulation_motion=True)
    except (CommandError, OSError) as error:
        typer.echo(str(error), err=True)
        raise typer.Exit(1) from error


@test_app.command("mujoco")
def test_mujoco(
    robot_id: Annotated[str, typer.Argument(help="H1 test workspace to use.")] = "h1-dev",
) -> None:
    """Build and run the QNX H1 test robot with its MuJoCo fixture."""
    simulator: subprocess.Popen[str] | None = None
    observation: subprocess.Popen[str] | None = None
    booted_here = False
    try:
        if PACKAGE_MODE:
            raise CommandError(
                "The MuJoCo H1 fixture is available from the Asteroid source checkout, "
                "not the packaged virtual-reference installer."
            )
        _require_qnx_environment()
        config, _, image_workspace = _ensure_mujoco_robot(robot_id)
        previous_pid = _qemu_pid_if_running(image_workspace)
        image_exists = (image_workspace / "output/disk-qemu.vmdk").is_file()
        observation_client_staged = _mujoco_observation_client_is_staged(image_workspace)
        if not image_exists or not observation_client_staged:
            if previous_pid is not None:
                raise CommandError(
                    "The running H1 guest image does not include Asteroid's camera "
                    "service. Stop it with `asteroid robot stop "
                    f"{robot_id}`, then rerun `make mujoco`."
                )
            typer.echo("Building or updating the H1 QNX/QEMU test image...")
            _image_build(robot_id)
            previous_pid = None

        if previous_pid is None:
            typer.echo("Starting the H1 QNX guest...")
            booted_here = True
            _boot_guest(robot_id)
        else:
            typer.echo(f"Reusing running QEMU process {previous_pid}.")

        deadline = time.monotonic() + 30.0
        address = ""
        while time.monotonic() < deadline:
            try:
                address = _robot_ip(robot_id)
                break
            except CommandError:
                time.sleep(0.5)
        if not address:
            raise CommandError("Could not discover the QNX guest IP; check QEMU networking.")
        _wait_for_guest_ssh(robot_id, address)
        host_address = _host_address_for_guest(address)
        typer.echo(
            f"Starting test-only MuJoCo fixture for {robot_id} at "
            f"{host_address}:7777."
        )
        simulator = _start_mujoco(config, host_address)
        observation = _start_observation_service(config, address)
        typer.echo(
            "MuJoCo and observation services are running in the background. "
            "Use the Asteroid prompt; quit or press Ctrl-C to stop this session."
        )
        robot_control(robot_id, simulation_motion=True)
        if simulator.poll() is not None and simulator.returncode:
            raise CommandError(
                f"MuJoCo simulator exited with code {simulator.returncode}."
            )
        if observation.poll() is not None:
            raise CommandError(
                "MuJoCo observation service exited while the control session was active."
            )
    except (CommandError, OSError) as error:
        typer.echo(str(error), err=True)
        raise typer.Exit(1) from error
    except KeyboardInterrupt:
        typer.echo("\nStopping MuJoCo test processes.")
    finally:
        if observation is not None:
            _stop_process(observation)
        if simulator is not None:
            _stop_process(simulator)
        if booted_here:
            try:
                _stop_guest(robot_id)
            except CommandError as error:
                typer.echo(f"Could not stop QNX guest cleanly: {error}", err=True)


@app.command()
def build(
    target: Annotated[str, typer.Option(help="Build target: host or qnx.")],
) -> None:
    """Build Asteroid using the repository's Ninja presets."""
    presets = {
        "host": "host-debug-ninja",
        "qnx": "qnx-x86_64-debug-ninja",
    }
    if target not in presets:
        typer.echo("target must be 'host' or 'qnx'", err=True)
        raise typer.Exit(2)
    try:
        if target == "qnx":
            _require_qnx_environment()
        _build_preset(presets[target])
    except CommandError as error:
        typer.echo(str(error), err=True)
        raise typer.Exit(1) from error


def _create_robot_configuration(
    robot_id: str,
    profile: Path,
    safety_policy: Path,
    ssh_public_key: Path | None,
    *,
    allow_generated_key_workspace: bool = False,
) -> None:
    _validate_robot_id(robot_id)
    profile = profile.expanduser().resolve(strict=True)
    safety_policy = safety_policy.expanduser().resolve(strict=True)
    key = (
        ssh_public_key.expanduser().resolve(strict=True)
        if ssh_public_key
        else _ssh_public_key_default()
    )
    if not key.is_file():
        raise CommandError(f"SSH public key is not a file: {key}")
    if not key.with_suffix("").is_file():
        raise CommandError(f"Matching SSH private key does not exist: {key.with_suffix('')}")
    _validate_profile_pair(profile, safety_policy)
    profile_id = _strict_json_object(profile).get("robot_id")
    if not isinstance(profile_id, str) or not profile_id:
        raise CommandError(f"Robot profile has no valid robot_id: {profile}")
    workspace = ROBOT_ROOT / robot_id
    if workspace.exists():
        allowed_generated_files = {"id_ed25519", "id_ed25519.pub"}
        existing_names = {path.name for path in workspace.iterdir()}
        if (
            not allow_generated_key_workspace
            or not existing_names
            or not existing_names.issubset(allowed_generated_files)
        ):
            raise CommandError(f"Virtual robot already exists: {workspace}")
    else:
        workspace.mkdir(parents=True, mode=0o700)
    workspace.chmod(0o700)
    config = {
        "schema_version": 1,
        "robot_id": robot_id,
        "robot_profile_id": profile_id,
        "profile": str(profile),
        "safety_policy": str(safety_policy),
        "ssh_public_key": str(key),
    }
    (workspace / "robot.json").write_text(
        json.dumps(config, indent=2) + "\n",
        encoding="utf-8",
    )


@robot_app.command("create")
def robot_create(
    robot_id: Annotated[str, typer.Argument(help="Unique local virtual robot ID.")],
    profile: Annotated[Path, typer.Option(help="Humanoid robot profile JSON.")] = DEFAULT_PROFILE,
    safety_policy: Annotated[
        Path, typer.Option(help="Matching fail-safe policy file.")
    ] = DEFAULT_SAFETY_POLICY,
    ssh_public_key: Annotated[
        Path | None, typer.Option(help="SSH public key authorized in the guest.")
    ] = None,
) -> None:
    """Create isolated configuration for a virtual humanoid."""
    try:
        _create_robot_configuration(
            robot_id, profile, safety_policy, ssh_public_key
        )
        typer.echo(f"Created virtual robot configuration: {ROBOT_ROOT / robot_id}")
        typer.echo(f"Next: asteroid image build --robot {robot_id}")
    except (CommandError, OSError) as error:
        typer.echo(str(error), err=True)
        raise typer.Exit(1) from error


@robot_app.command("boot")
def robot_boot(
    robot_id: Annotated[str, typer.Argument(help="Virtual robot ID.")],
) -> None:
    """Boot a previously built QNX virtual robot headlessly."""
    try:
        _, _, image_workspace = _read_robot_config(robot_id)
        if PACKAGE_MODE:
            _install_packaged_runtime(robot_id)
        elif not (image_workspace / "output/disk-qemu.vmdk").is_file():
            raise CommandError(
                f"QNX image is missing; run `asteroid image build --robot {robot_id}`."
            )
        _boot_guest(robot_id)
        typer.echo(f"Started QNX virtual robot {robot_id}.")
    except CommandError as error:
        typer.echo(str(error), err=True)
        raise typer.Exit(1) from error


@robot_app.command("stop")
def robot_stop(
    robot_id: Annotated[str, typer.Argument(help="Virtual robot ID.")],
) -> None:
    """Stop a QNX virtual robot without deleting its disk."""
    try:
        _stop_guest(robot_id)
        typer.echo(f"Stopped QNX virtual robot {robot_id}.")
    except CommandError as error:
        typer.echo(str(error), err=True)
        raise typer.Exit(1) from error


@robot_app.command("status")
def robot_status(
    robot_id: Annotated[str, typer.Argument(help="Virtual robot ID.")],
) -> None:
    """Discover the guest IP and check SSH and built-in action availability."""
    try:
        address = _robot_ip(robot_id)
        typer.echo(f"QNX guest IP: {address}")
        identity = _ssh(robot_id, ["uname", "-a"]).stdout.strip()
        typer.echo(f"SSH: connected ({identity})")
        try:
            catalog = _robot_action_catalog(robot_id)
        except CommandError as error:
            typer.echo(
                "Built-in Action API: unavailable. Verify that the action services "
                "are included in the image and started by the Supervisor.",
                err=True,
            )
            typer.echo(str(error), err=True)
            raise typer.Exit(1) from error
        action_ids = [action["id"] for action in catalog["actions"]]
        if not action_ids:
            typer.echo(
                "Built-in Action API: reachable, but no profile-compatible action "
                "services are active.",
                err=True,
            )
            raise typer.Exit(1)
        typer.echo("Built-in actions: " + ", ".join(action_ids))
    except CommandError as error:
        typer.echo(str(error), err=True)
        raise typer.Exit(1) from error


@robot_app.command("control")
def robot_control(
    robot_id: Annotated[str, typer.Argument(help="Configured QNX virtual robot ID.")],
    simulation_motion: Annotated[
        bool,
        typer.Option(
            "--simulation-motion",
            help="Use a temporary permissive policy in this QEMU guest only.",
        ),
    ] = False,
) -> None:
    """Open an interactive terminal connected to the running Asteroid services."""
    try:
        config, workspace, image_workspace = _read_robot_config(robot_id)
    except CommandError as error:
        typer.echo(str(error), err=True)
        raise typer.Exit(1) from error
    if PACKAGE_MODE:
        try:
            _install_packaged_runtime(robot_id)
        except (CommandError, OSError) as error:
            typer.echo(str(error), err=True)
            raise typer.Exit(1) from error
    elif not (image_workspace / "output/disk-qemu.vmdk").is_file():
        typer.echo(
            f"QNX image is missing; build it with `asteroid image build --robot {robot_id}`.",
            err=True,
        )
        raise typer.Exit(1)
    try:
        hardware_adapter = _profile_adapter_id(config.profile)
        camera_available = _profile_has_capability(config.profile, "camera.frame")
    except CommandError as error:
        typer.echo(str(error), err=True)
        raise typer.Exit(1) from error
    supported_reference = (
        config.profile_id == "unitree.h1.reference" and hardware_adapter == "mujoco.tcp"
    ) or (
        config.profile_id == "asteroid.humanoid.reference"
        and hardware_adapter == "asteroid.virtual.reference"
    )
    if simulation_motion and not supported_reference:
        typer.echo("Simulation motion is restricted to Asteroid reference profiles.", err=True)
        raise typer.Exit(1)

    supervisor: subprocess.Popen[str] | None = None
    observation: subprocess.Popen[str] | None = None
    booted_here = False
    simulation_policy: Path | None = None
    address = ""
    try:
        if not PACKAGE_MODE:
            _require_qnx_environment()
        if PACKAGE_MODE:
            previous_pid = _packaged_qemu_pid(image_workspace)
        else:
            previous_pid = _qemu_pid_if_running(image_workspace)

        if previous_pid is None:
            typer.echo("Starting the QNX virtual robot in QEMU...")
            _boot_guest(robot_id)
            booted_here = True
        else:
            typer.echo(f"Reusing running QEMU process {previous_pid}.")

        deadline = time.monotonic() + 30.0
        while time.monotonic() < deadline:
            try:
                address = _robot_ip(robot_id)
                break
            except CommandError:
                time.sleep(0.5)
        if not address:
            raise CommandError("Could not discover the QNX guest IP; check QEMU networking.")
        _wait_for_guest_ssh(robot_id, address)
        host_address = ""
        if hardware_adapter == "mujoco.tcp":
            host_address = _host_address_for_guest(address)
            _wait_for_external_tcp(host_address, 7777, "MuJoCo test bridge")
        elif hardware_adapter != "asteroid.virtual.reference":
            raise CommandError(f"Unsupported hardware adapter: {hardware_adapter}")
        if simulation_motion:
            simulation_policy = _simulation_motion_policy(config, workspace)
            typer.echo(
                "SIMULATION ONLY: motion is enabled in this QEMU guest for this session. "
                "This temporary policy must never be used on physical hardware."
            )

        typer.echo("Starting Asteroid Hardware, Safety, and built-in action services...")
        supervisor = _start_qnx_services(
            config,
            address,
            host_address,
            simulation_policy,
            hardware_adapter,
        )
        catalog = _wait_for_actions(robot_id, supervisor)
        if supervisor is not None:
            _show_qnx_service_startup_log(robot_id, supervisor)
        host_camera = (
            camera_available and hardware_adapter == "asteroid.virtual.reference"
        )
        if host_camera:
            observation = _start_observation_service(
                config, address, host_camera=True
            )
            typer.echo(
                "Asteroid vision is ready. `see`, `ask`, and `listen` capture a "
                "host webcam frame and route it through the QNX Hardware Service."
            )
        actions = ", ".join(action["id"] for action in catalog["actions"])
        typer.echo(f"Asteroid ready: {catalog['robot_profile_id']} on QNX/QEMU.")
        if hardware_adapter == "asteroid.virtual.reference":
            typer.echo(
                "VIRTUAL REFERENCE ONLY: joint and gripper state changes are immediate; "
                "there is no physics, balance controller, or physical hardware. Vision "
                "uses the host webcam through the QNX Hardware Service."
            )
        typer.echo(f"Available built-in actions: {actions}")
        if not simulation_motion:
            typer.echo(
                "Safety policy is fail-closed; motion requests will be rejected. "
                "Use --simulation-motion only for this QEMU demo."
            )
        typer.echo("Type `help` for commands, action IDs, and argument details.")

        while True:
            try:
                line = input("asteroid> ").strip()
            except EOFError:
                break
            if not line:
                continue
            pieces = line.split()
            command, arguments = pieces[0].lower(), pieces[1:]
            try:
                if command in {"quit", "exit"}:
                    break
                if command == "help":
                    _print_interactive_help(
                        catalog, vision_available=camera_available
                    )
                elif command == "actions":
                    for action in catalog["actions"]:
                        typer.echo(
                            f"{action['id']}: {action['description']}\n"
                            f"  arguments: {json.dumps(action.get('arguments_schema', {}))}"
                        )
                elif command == "status":
                    latest = _robot_action_catalog(robot_id)
                    typer.echo(
                        "QNX Action API healthy; active actions: "
                        + ", ".join(action["id"] for action in latest["actions"])
                    )
                elif command == "wave":
                    if len(arguments) > 1:
                        raise CommandError("Usage: wave [repetitions 1-3]")
                    repetitions = int(arguments[0]) if arguments else 1
                    if not 1 <= repetitions <= 3:
                        raise CommandError("Wave repetitions must be between 1 and 3.")
                    _dispatch_cli_action(
                        robot_id, "humanoid.wave", {"repetitions": repetitions}
                    )
                elif command in {"open", "close", "gripper"}:
                    if command == "open":
                        if arguments:
                            raise CommandError("Usage: open")
                        opening = 0.09
                        duration_ms = 2500
                    elif command == "close":
                        if arguments:
                            raise CommandError("Usage: close")
                        opening = 0.044
                        duration_ms = 2500
                    else:
                        if not 1 <= len(arguments) <= 2:
                            raise CommandError("Usage: gripper <opening_meters> [duration_ms]")
                        opening = float(arguments[0])
                        duration_ms = int(arguments[1]) if len(arguments) == 2 else 2500
                    if (not math.isfinite(opening) or not 0.044 <= opening <= 0.09 or
                            not 100 <= duration_ms <= 60_000):
                        raise CommandError(
                            "Gripper bounds: opening 0.044-0.09 meters; duration 100-60000 ms."
                        )
                    _dispatch_cli_action(
                        robot_id,
                        "humanoid.gripper.set_opening",
                        {"opening_meters": opening, "duration_ms": duration_ms},
                    )
                elif command == "ask":
                    instruction = line[len(pieces[0]):].strip()
                    if not instruction:
                        raise CommandError("Usage: ask <natural-language task>")
                    if not get_api_key(DEFAULT_GEMINI_PROVIDER):
                        raise CommandError(
                            "Gemini is not configured. Run `asteroid ai configure` first."
                        )
                    if camera_available:
                        try:
                            with urllib.request.urlopen(
                                "http://127.0.0.1:7780/health", timeout=1.0
                            ) as response:
                                health = json.loads(response.read())
                        except (OSError, urllib.error.URLError, ValueError) as error:
                            raise CommandError(
                                "Asteroid Observation Service is unavailable. "
                                "Restart this control session and check the camera "
                                "backend."
                            ) from error
                        if not isinstance(health, dict) or health.get("status") != "healthy":
                            raise CommandError(
                                "Asteroid Observation Service did not report healthy "
                                "status. Restart this control session."
                            )
                    _run_gemini_request(
                        config,
                        address,
                        instruction,
                        observation_service=camera_available,
                        speak_result=True,
                    )
                elif command == "see":
                    if arguments:
                        raise CommandError("Usage: see")
                    if not camera_available:
                        raise CommandError(
                            "The active Asteroid profile does not provide camera.frame@1."
                        )
                    if not get_api_key(DEFAULT_GEMINI_PROVIDER):
                        raise CommandError(
                            "Gemini is not configured. Run `asteroid ai configure` first."
                        )
                    _run_gemini_request(
                        config,
                        address,
                        "Describe the latest camera image. Report only clearly visible "
                        "objects and scene details, and state uncertainty.",
                        observation_service=True,
                        observe_only=True,
                        speak_result=True,
                    )
                elif command == "listen":
                    if arguments:
                        raise CommandError("Usage: listen")
                    if not get_api_key(DEFAULT_GEMINI_PROVIDER):
                        raise CommandError(
                            "Gemini is not configured. Run `asteroid ai configure` first."
                        )
                    audio_bytes = _capture_microphone_audio()
                    _run_gemini_request(
                        config,
                        address,
                        "Interpret the spoken instruction and select at most one "
                        "available bounded Asteroid action.",
                        observation_service=camera_available,
                        audio_bytes=audio_bytes,
                        speak_result=True,
                    )
                else:
                    if not _handle_catalog_action_command(
                        robot_id, catalog, line, pieces
                    ):
                        raise CommandError(
                            f"Unknown command {command!r}. Type 'help' for commands."
                        )
            except (CommandError, ValueError, CredentialStoreError) as error:
                typer.echo(f"asteroid: {error}", err=True)
    except (CommandError, OSError, CredentialStoreError) as error:
        typer.echo(f"asteroid: {error}", err=True)
        raise typer.Exit(1) from error
    except KeyboardInterrupt:
        typer.echo("\nStopping Asteroid control session.")
    finally:
        if observation is not None:
            _stop_process(observation)
        if supervisor is not None:
            if supervisor.poll() is None and supervisor.stdin is not None:
                try:
                    supervisor.stdin.write("stop\n")
                    supervisor.stdin.flush()
                    supervisor.stdin.close()
                    supervisor.wait(timeout=12)
                except (BrokenPipeError, OSError, subprocess.TimeoutExpired):
                    supervisor.terminate()
                    try:
                        supervisor.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        supervisor.kill()
                        supervisor.wait()
        if address:
            try:
                _cleanup_control_files(robot_id)
            except CommandError as error:
                typer.echo(f"Could not remove temporary QNX session files: {error}", err=True)
        if booted_here:
            try:
                _stop_guest(robot_id)
            except CommandError as error:
                typer.echo(f"Could not stop QEMU guest cleanly: {error}", err=True)
        if simulation_policy is not None:
            simulation_policy.unlink(missing_ok=True)


@robot_app.command("actions")
def robot_actions(
    robot_id: Annotated[str, typer.Argument(help="Virtual robot ID.")],
) -> None:
    """List built-in actions supported by the configured profile and running services."""
    try:
        typer.echo(json.dumps(_robot_action_catalog(robot_id), indent=2))
    except CommandError as error:
        typer.echo(str(error), err=True)
        raise typer.Exit(1) from error


@robot_app.command("logs")
def robot_logs(
    robot_id: Annotated[str, typer.Argument(help="Virtual robot ID.")],
    lines: Annotated[int, typer.Option(help="Maximum number of recent serial-log lines.")] = 100,
) -> None:
    """Show the QEMU serial-console log for a virtual robot."""
    try:
        _validate_robot_id(robot_id)
        if not 1 <= lines <= 10_000:
            raise CommandError("--lines must be between 1 and 10000")
        log_path = ROBOT_ROOT / robot_id / "image/output/qemu.out"
        content = log_path.read_text(encoding="utf-8", errors="replace")
        typer.echo("\n".join(content.splitlines()[-lines:]))
    except (CommandError, OSError) as error:
        typer.echo(str(error), err=True)
        raise typer.Exit(1) from error


@robot_app.command("reset")
def robot_reset(
    robot_id: Annotated[str, typer.Argument(help="Virtual robot ID.")],
    yes: Annotated[
        bool, typer.Option("--yes", help="Confirm destruction of this robot's generated image state.")
    ] = False,
) -> None:
    """Rebuild this virtual robot's image, discarding its guest disk state."""
    if not yes:
        typer.echo("Reset deletes guest disk state. Re-run with --yes to confirm.", err=True)
        raise typer.Exit(2)
    try:
        config, workspace, _ = _read_robot_config(robot_id)
        if Path(config.ssh_public_key).is_file() is False:
            raise CommandError(f"SSH public key does not exist: {config.ssh_public_key}")
        if PACKAGE_MODE:
            _stop_guest(robot_id)
            output = workspace / "image/output"
            for name in (
                "disk-qemu",
                "disk-qemu.vmdk",
                "disk-asteroid.qcow2",
                "ifs.bin",
                "runtime.json",
                "ssh_host_ed25519_key.pub",
                "qemu.pid",
                "qemu.out",
                "serial.sock",
            ):
                (output / name).unlink(missing_ok=True)
            _install_packaged_runtime(robot_id)
        else:
            if (workspace / "image").is_dir():
                _qnx_command(robot_id, "--stop")
            _image_build(robot_id)
        typer.echo(f"Rebuilt clean image for virtual robot {robot_id} at {workspace / 'image'}")
    except CommandError as error:
        typer.echo(str(error), err=True)
        raise typer.Exit(1) from error


@image_app.command("build")
def image_build(
    robot_id: Annotated[str, typer.Option("--robot", help="Existing virtual robot ID.")],
    release_template: Annotated[
        bool,
        typer.Option(
            "--release-template",
            help="Build a key-neutral QNX image for the Debian package builder.",
        ),
    ] = False,
) -> None:
    """Build the QNX deployment and an isolated QEMU image for a virtual robot."""
    try:
        if PACKAGE_MODE and not (ROOT / "CMakeLists.txt").is_file():
            raise CommandError(
                "Building or customizing QNX images requires an Asteroid source "
                "checkout and an initialized, licensed QNX SDP environment."
            )
        image_workspace = _image_build(robot_id, release_template=release_template)
        typer.echo(f"Built QNX image for {robot_id}: {image_workspace / 'output/disk-qemu.vmdk'}")
        typer.echo("Boot it with `asteroid robot boot " + robot_id + "`.")
    except (CommandError, OSError) as error:
        typer.echo(str(error), err=True)
        raise typer.Exit(1) from error


if __name__ == "__main__":
    app()
