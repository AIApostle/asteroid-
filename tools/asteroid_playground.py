#!/usr/bin/env python3
"""Asteroid Playground client for skill catalog discovery and safe package downloads."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import sys
import tarfile
import tempfile
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path, PurePosixPath
from typing import Any

MAX_DOWNLOAD_BYTES = 512 * 1024 * 1024
SKILL_ID = re.compile(r"^[a-z][a-z0-9.-]{0,23}$")
VERSION = re.compile(r"^(0|[1-9][0-9]{0,4})\.(0|[1-9][0-9]{0,4})\.(0|[1-9][0-9]{0,4})$")


class PlaygroundError(Exception):
    pass


def _read_uri(uri: str) -> tuple[bytes, str]:
    parsed = urllib.parse.urlparse(uri)
    if parsed.scheme in ("http", "https"):
        if parsed.scheme != "https":
            raise PlaygroundError("catalog and package downloads must use HTTPS")
        request = urllib.request.Request(uri, headers={"User-Agent": "Asteroid-Playground/0.1"})
        try:
            with urllib.request.urlopen(request, timeout=20) as response:
                data = response.read(MAX_DOWNLOAD_BYTES + 1)
                final_url = response.geturl()
        except (OSError, urllib.error.URLError) as error:
            raise PlaygroundError(f"download failed: {error}") from error
        if len(data) > MAX_DOWNLOAD_BYTES:
            raise PlaygroundError("download exceeds the 512 MiB package limit")
        if urllib.parse.urlparse(final_url).scheme != "https":
            raise PlaygroundError("download redirected away from HTTPS")
        return data, final_url
    if parsed.scheme == "file":
        path = Path(urllib.request.url2pathname(parsed.path)).resolve()
    elif parsed.scheme:
        raise PlaygroundError(f"unsupported resource scheme: {parsed.scheme}")
    else:
        path = Path(uri).expanduser().resolve()
    try:
        return path.read_bytes(), path.as_uri()
    except OSError as error:
        raise PlaygroundError(f"cannot read {path}: {error}") from error


def load_catalog(uri: str) -> tuple[dict[str, Any], str]:
    raw, source = _read_uri(uri)
    try:
        catalog = json.loads(raw)
    except (UnicodeDecodeError, json.JSONDecodeError) as error:
        raise PlaygroundError(f"catalog is not valid UTF-8 JSON: {error}") from error
    if not isinstance(catalog, dict) or catalog.get("schema_version") != 1:
        raise PlaygroundError("unsupported Playground catalog schema")
    entries = catalog.get("skills")
    if not isinstance(entries, list):
        raise PlaygroundError("catalog must contain a skills array")
    seen: set[tuple[str, str]] = set()
    for entry in entries:
        if not isinstance(entry, dict):
            raise PlaygroundError("catalog skill entries must be objects")
        skill_id, version = entry.get("id"), entry.get("version")
        if not isinstance(skill_id, str) or not SKILL_ID.fullmatch(skill_id):
            raise PlaygroundError("catalog contains an invalid skill id")
        if not isinstance(version, str) or not VERSION.fullmatch(version):
            raise PlaygroundError(f"catalog contains an invalid version for {skill_id}")
        if (skill_id, version) in seen:
            raise PlaygroundError(f"catalog repeats {skill_id}@{version}")
        seen.add((skill_id, version))
        if not isinstance(entry.get("archive"), str) or not entry["archive"]:
            raise PlaygroundError(f"catalog entry {skill_id}@{version} has no archive")
        digest = entry.get("sha256")
        if not isinstance(digest, str) or not re.fullmatch(r"[0-9a-f]{64}", digest):
            raise PlaygroundError(f"catalog entry {skill_id}@{version} has an invalid SHA-256")
        if not isinstance(entry.get("description"), str):
            raise PlaygroundError(f"catalog entry {skill_id}@{version} has no description")
        capabilities = entry.get("required_capabilities", [])
        if not isinstance(capabilities, list):
            raise PlaygroundError(f"catalog entry {skill_id}@{version} has invalid capabilities")
        for capability in capabilities:
            if (not isinstance(capability, dict) or
                    not isinstance(capability.get("id"), str) or
                    not capability["id"] or
                    not isinstance(capability.get("interface_version"), int) or
                    capability["interface_version"] < 1):
                raise PlaygroundError(f"catalog entry {skill_id}@{version} has invalid capabilities")
        joints = entry.get("required_joints", [])
        if (not isinstance(joints, list) or
                any(not isinstance(joint, str) or
                    not re.fullmatch(r"[a-z][a-z0-9._-]{0,63}", joint) for joint in joints) or
                len(set(joints)) != len(joints)):
            raise PlaygroundError(f"catalog entry {skill_id}@{version} has invalid joint requirements")
    return catalog, source


def resolve_archive(archive: str, catalog_source: str) -> str:
    parsed = urllib.parse.urlparse(archive)
    source = urllib.parse.urlparse(catalog_source)
    if parsed.scheme:
        if parsed.scheme != "https":
            raise PlaygroundError("package archives must use HTTPS")
        return archive
    if source.scheme == "https":
        return urllib.parse.urljoin(catalog_source, archive)
    if source.scheme != "file":
        raise PlaygroundError("unsupported catalog source")
    rel = PurePosixPath(archive)
    if rel.is_absolute() or ".." in rel.parts:
        raise PlaygroundError("local archive path must remain under the catalog directory")
    base = Path(urllib.request.url2pathname(source.path)).resolve().parent
    target = (base / Path(*rel.parts)).resolve()
    if base not in target.parents:
        raise PlaygroundError("local archive path escapes the catalog directory")
    return target.as_uri()


def safe_extract(archive_path: Path, destination: Path, expected_id: str, expected_version: str) -> None:
    destination.mkdir(parents=True, exist_ok=False)
    try:
        with tarfile.open(archive_path, mode="r:*") as archive:
            members = archive.getmembers()
            if len(members) > 4096:
                raise PlaygroundError("package archive contains too many files")
            total = 0
            seen_paths: set[str] = set()
            for member in members:
                name = PurePosixPath(member.name)
                if name.is_absolute() or not name.parts or ".." in name.parts:
                    raise PlaygroundError("package archive contains an unsafe path")
                if not (member.isfile() or member.isdir()):
                    raise PlaygroundError("package archive contains a link or special file")
                normalized = name.as_posix().rstrip("/")
                if normalized in seen_paths:
                    raise PlaygroundError("package archive contains duplicate paths")
                seen_paths.add(normalized)
                total += member.size
                if total > MAX_DOWNLOAD_BYTES:
                    raise PlaygroundError("expanded package exceeds the 512 MiB limit")
                output = (destination / Path(*name.parts)).resolve()
                if destination.resolve() not in output.parents and output != destination.resolve():
                    raise PlaygroundError("package archive path escapes the install directory")
            archive.extractall(destination, members=members, filter="data")
        manifest = destination / "skill.manifest"
        fields: dict[str, str] = {}
        for line in manifest.read_text(encoding="utf-8").splitlines():
            line = line.strip()
            if line and not line.startswith("#") and "=" in line:
                key, value = line.split("=", 1)
                if key in ("id", "version"):
                    fields[key] = value.strip()
        if fields.get("id") != expected_id or fields.get("version") != expected_version:
            raise PlaygroundError("package manifest does not match the catalog id and version")
    except (OSError, tarfile.TarError, UnicodeDecodeError) as error:
        raise PlaygroundError(f"cannot unpack or inspect package: {error}") from error


def download_skill(entry: dict[str, Any], catalog_source: str, output: Path) -> Path:
    uri = resolve_archive(entry["archive"], catalog_source)
    data, _ = _read_uri(uri)
    digest = hashlib.sha256(data).hexdigest()
    if digest != entry["sha256"]:
        raise PlaygroundError("package SHA-256 does not match the trusted catalog entry")
    output.mkdir(parents=True, exist_ok=True)
    final = output / f"{entry['id']}-{entry['version']}"
    if final.exists():
        raise PlaygroundError(f"package destination already exists: {final}")
    with tempfile.TemporaryDirectory(prefix="asteroid-playground-") as temporary:
        archive_path = Path(temporary) / "skill.tar"
        archive_path.write_bytes(data)
        staging = Path(temporary) / "package"
        safe_extract(archive_path, staging, entry["id"], entry["version"])
        shutil.move(str(staging), str(final))
    return final


def display_entry(entry: dict[str, Any]) -> str:
    required = entry.get("required_capabilities", [])
    caps = ", ".join(f"{item['id']}@{item['interface_version']}" for item in required)
    joints = ", ".join(entry.get("required_joints", []))
    needs = [value for value in (caps, f"joints: {joints}" if joints else "") if value]
    text = f"{entry['id']}@{entry['version']} — {entry['description']}"
    return text + (f" (requires {'; '.join(needs)})" if needs else "")


def publish_local_package(package_dir: Path, catalog_path: Path) -> tuple[str, str]:
    package_dir = package_dir.resolve()
    fields: dict[str, str] = {}
    capabilities: list[dict[str, Any]] = []
    required_joints: list[str] = []
    manifest = package_dir / "skill.manifest"
    try:
        manifest_lines = manifest.read_text(encoding="utf-8").splitlines()
    except (OSError, UnicodeDecodeError) as error:
        raise PlaygroundError(f"package manifest is missing or unreadable: {error}") from error
    for raw_line in manifest_lines:
        line = raw_line.strip()
        if not line or line.startswith("#") or "=" not in line:
            continue
        key, value = line.split("=", 1)
        value = value.strip()
        if key == "required_capability":
            cap_id, separator, version = value.rpartition("@")
            if not separator or not version.isdigit() or int(version) < 1:
                raise PlaygroundError(f"invalid required capability: {value}")
            capabilities.append({"id": cap_id, "interface_version": int(version)})
        elif key == "required_joint":
            if not re.fullmatch(r"[a-z][a-z0-9._-]{0,63}", value) or value in required_joints:
                raise PlaygroundError(f"invalid or duplicate required joint: {value}")
            required_joints.append(value)
        elif key in ("id", "version", "description"):
            fields[key] = value
    skill_id, version = fields.get("id", ""), fields.get("version", "")
    if not SKILL_ID.fullmatch(skill_id) or not VERSION.fullmatch(version):
        raise PlaygroundError("package manifest has an invalid id or version")
    if not fields.get("description"):
        raise PlaygroundError("package manifest has no description")
    for item in package_dir.rglob("*"):
        if item.is_symlink() or not item.is_file() and not item.is_dir():
            raise PlaygroundError("package source contains a link or special file")
    catalog_path = catalog_path.expanduser().resolve()
    try:
        catalog = json.loads(catalog_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        raise PlaygroundError(f"cannot read local catalog for publishing: {error}") from error
    if not isinstance(catalog, dict) or catalog.get("schema_version") != 1 or \
            not isinstance(catalog.get("skills"), list):
        raise PlaygroundError("local catalog does not match schema version 1")
    package_root = catalog_path.parent / "packages"
    package_root.mkdir(parents=True, exist_ok=True)
    archive_name = f"{skill_id}-{version}.tar.gz"
    archive_path = package_root / archive_name
    if archive_path.exists():
        raise PlaygroundError(f"package archive already exists: {archive_path}")
    try:
        with tarfile.open(archive_path, "w:gz") as archive:
            for item in sorted(package_dir.iterdir()):
                archive.add(item, arcname=item.name, recursive=True)
        digest = hashlib.sha256(archive_path.read_bytes()).hexdigest()
        entry = {
            "id": skill_id,
            "version": version,
            "description": fields["description"],
            "archive": f"packages/{archive_name}",
            "sha256": digest,
            "required_capabilities": capabilities,
            "required_joints": required_joints,
        }
        existing = [item for item in catalog["skills"]
                    if not (item.get("id") == skill_id and item.get("version") == version)]
        catalog["skills"] = [*existing, entry]
        catalog_path.write_text(json.dumps(catalog, indent=2) + "\n", encoding="utf-8")
    except (OSError, tarfile.TarError) as error:
        archive_path.unlink(missing_ok=True)
        raise PlaygroundError(f"could not package skill: {error}") from error
    return archive_name, digest


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="asteroid-playground")
    parser.add_argument("--catalog", required=True, help="HTTPS catalog URL or local catalog.json")
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("list", help="list compatible or available skill entries")
    search = commands.add_parser("search", help="search skill ids and descriptions")
    search.add_argument("query")
    download = commands.add_parser("download", help="download and verify a skill package")
    download.add_argument("skill_id")
    download.add_argument("--version")
    download.add_argument("--output", type=Path, default=Path("packages"))
    publish = commands.add_parser("publish", help="package a skill in a local catalog")
    publish.add_argument("package_dir", type=Path)
    args = parser.parse_args(argv)
    try:
        catalog, source = load_catalog(args.catalog)
        entries = catalog["skills"]
        if args.command == "publish":
            if urllib.parse.urlparse(source).scheme != "file":
                raise PlaygroundError("publish writes a local catalog; upload it to HTTPS separately")
            archive_name, digest = publish_local_package(args.package_dir, Path(args.catalog))
            print(f"Published {archive_name} with SHA-256 {digest}")
        elif args.command == "list":
            for item in entries:
                print(display_entry(item))
            if not entries:
                print("No skills are published in this catalog yet.")
        elif args.command == "search":
            query = args.query.casefold()
            matches = [item for item in entries
                       if query in item["id"].casefold() or query in item["description"].casefold()]
            for item in matches:
                print(display_entry(item))
            if not matches:
                print("No matching skills.")
        else:
            candidates = [item for item in entries if item["id"] == args.skill_id and
                          (args.version is None or item["version"] == args.version)]
            if not candidates:
                raise PlaygroundError(f"skill not found in catalog: {args.skill_id}")
            entry = max(candidates, key=lambda item: tuple(map(int, item["version"].split("."))))
            package = download_skill(entry, source, args.output)
            print(f"Downloaded and verified {entry['id']}@{entry['version']} to {package}")
            print(f"Copy the package to the robot, then run: asteroid_skillctl install {package}")
        return 0
    except PlaygroundError as error:
        print(f"asteroid-playground: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
