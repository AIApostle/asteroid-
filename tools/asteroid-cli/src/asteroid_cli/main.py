from __future__ import annotations

import ipaddress
import json
import os
import re
import shutil
import stat
import subprocess
import tempfile
import time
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

ROOT = Path(__file__).resolve().parents[4]
BUILD_ROOT = ROOT / "build"
ROBOT_ROOT = BUILD_ROOT / "asteroid" / "robots"
DEFAULT_PROFILE = ROOT / "simulation/asteroidbot/robot_profile.json"
DEFAULT_SAFETY_POLICY = ROOT / "simulation/asteroidbot/safety_policy.conf"
ROBOT_ID_PATTERN = re.compile(r"^[a-zA-Z0-9][a-zA-Z0-9_-]{0,47}$")

app = typer.Typer(
    name="asteroid",
    help="Build Asteroid and manage isolated QNX virtual humanoids.",
    no_args_is_help=True,
)
robot_app = typer.Typer(no_args_is_help=True)
image_app = typer.Typer(no_args_is_help=True)
ai_app = typer.Typer(no_args_is_help=True)
app.add_typer(robot_app, name="robot")
app.add_typer(image_app, name="image")
app.add_typer(ai_app, name="ai")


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


def _run(
    args: list[str],
    *,
    cwd: Path = ROOT,
    env: dict[str, str] | None = None,
    capture_output: bool = False,
) -> subprocess.CompletedProcess[str]:
    try:
        result = subprocess.run(
            args,
            cwd=cwd,
            env=env,
            check=False,
            text=True,
            capture_output=capture_output,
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
        config = RobotConfig(
            robot_id=robot_id,
            profile=Path(raw["profile"]),
            safety_policy=Path(raw["safety_policy"]),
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


def _build_preset(preset: str) -> None:
    _run(["cmake", "--preset", preset])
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


def _image_build(robot_id: str) -> Path:
    config, workspace, image_workspace = _read_robot_config(robot_id)
    env, mkqnximage = _require_qnx_environment()
    if not config.ssh_public_key.is_file():
        raise CommandError(f"SSH public key does not exist: {config.ssh_public_key}")

    image_workspace.mkdir(parents=True, exist_ok=True)
    _build_preset("qnx-x86_64-debug-ninja")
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
            f"--ssh-ident={config.ssh_public_key}",
        ]
        _run(args, cwd=image_workspace, env=env)
    return image_workspace


def _qnx_command(robot_id: str, *args: str, capture_output: bool = False) -> subprocess.CompletedProcess[str]:
    _, _, image_workspace = _read_robot_config(robot_id)
    env, mkqnximage = _require_qnx_environment()
    return _run([str(mkqnximage), *args], cwd=image_workspace, env=env, capture_output=capture_output)


def _robot_ip(robot_id: str) -> str:
    _, _, image_workspace = _read_robot_config(robot_id)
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
    public_key_path = image_workspace / "local/misc_files/ssh_host_ed25519_key.pub"
    try:
        expected = public_key_path.read_text(encoding="utf-8").split()
    except OSError as error:
        raise CommandError(
            f"QNX image SSH host public key is unavailable: {public_key_path}"
        ) from error
    if len(expected) < 2 or expected[0] != "ssh-ed25519":
        raise CommandError(f"QNX image has an invalid SSH host public key: {public_key_path}")

    scan = _run(
        ["ssh-keyscan", "-T", "5", "-t", "ed25519", address],
        capture_output=True,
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
    known_hosts.write_text(
        f"{address} {matches[0][1]} {matches[0][2]}\n",
        encoding="utf-8",
    )
    known_hosts.chmod(0o600)
    return known_hosts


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
            "-o",
            "BatchMode=yes",
            "-o",
            "ConnectTimeout=5",
            "-o",
            f"UserKnownHostsFile={known_hosts}",
            "-o",
            "StrictHostKeyChecking=yes",
            f"root@{address}",
            *remote_command,
        ],
        capture_output=True,
    )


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


@app.command()
def setup() -> None:
    """Check host tools and the initialized QNX 8.0 development environment."""
    required = ("cmake", "ninja", "qemu-system-x86_64", "qemu-img", "uv", "ssh")
    missing = [name for name in required if shutil.which(name) is None]
    for name in required:
        typer.echo(f"{name}: {'available' if name not in missing else 'missing'}")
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
        _validate_robot_id(robot_id)
        profile = profile.expanduser().resolve(strict=True)
        safety_policy = safety_policy.expanduser().resolve(strict=True)
        key = ssh_public_key.expanduser().resolve(strict=True) if ssh_public_key else _ssh_public_key_default()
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
            raise CommandError(f"Virtual robot already exists: {workspace}")
        workspace.mkdir(parents=True)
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
        typer.echo(f"Created virtual robot configuration: {workspace}")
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
        if not (image_workspace / "output/disk-qemu.vmdk").is_file():
            raise CommandError(f"QNX image is missing; run `asteroid image build --robot {robot_id}`.")
        pid_path = image_workspace / "output/qemu.pid"
        try:
            previous_pid = int(pid_path.read_text(encoding="ascii").strip())
        except (OSError, ValueError):
            previous_pid = None
        _qnx_command(robot_id, "--run=-h")
        _wait_for_guest_boot(image_workspace, previous_pid=previous_pid)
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
        _qnx_command(robot_id, "--stop")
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
) -> None:
    """Build the QNX deployment and an isolated QEMU image for a virtual robot."""
    try:
        image_workspace = _image_build(robot_id)
        typer.echo(f"Built QNX image for {robot_id}: {image_workspace / 'output/disk-qemu.vmdk'}")
        typer.echo("Boot it with `asteroid robot boot " + robot_id + "`.")
    except (CommandError, OSError) as error:
        typer.echo(str(error), err=True)
        raise typer.Exit(1) from error


if __name__ == "__main__":
    app()
