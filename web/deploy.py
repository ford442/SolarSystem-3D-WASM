#!/usr/bin/env python3
"""Deploy the web bundle and/or the independently hosted runtime asset tree."""

from __future__ import annotations

import argparse
import datetime
import getpass
import hashlib
import json
import os
import posixpath
import shlex
import sys
from dataclasses import dataclass
from pathlib import Path, PurePosixPath
from typing import TYPE_CHECKING, Iterable

if TYPE_CHECKING:  # paramiko is only needed to connect: `--dry-run` and the tests run without it
    import paramiko


WEB_DIR = Path(__file__).resolve().parent
PROJECT_ROOT = WEB_DIR.parent
DEFAULT_APP_SOURCE = WEB_DIR / "dist"
DEFAULT_ASSET_SOURCE = PROJECT_ROOT / "resource"
DEFAULT_MANIFEST = DEFAULT_ASSET_SOURCE / "asset-manifest.json"
ASSET_DIRECTORIES = ("models", "textures", "textures_low", "textures_mid", "sounds", "terrain", "smallbodies", "stars")
# Uploaded when present: models/ holds the five meshes the page cannot start without (sphere, phobos,
# deimos, saturn_ring, uranus_ring; src/ResourceManifest.cpp), of which git carries only sphere.obj, so the
# other four come from wherever the real assets are kept; sounds are Git LFS, and terrain/ is what scripts/bake-terrain-tiles.py
# wrote (a body without its tiles stays the sphere); smallbodies/ and stars/ are what
# scripts/bake-small-bodies.py and bake-gaia-tiles.py wrote (docs/ARCHITECTURE.md §15).
OPTIONAL_DIRECTORIES = ("models", "sounds", "terrain", "smallbodies", "stars")

# build-web.sh copies stand-in textures into web/public/resource/ so `vite preview` and CI never get
# index.html for a missing DDS; they are 4x4 DDS files of 136-192 bytes. A real texture is never this
# small. Such a file may *create* a missing remote file but never replaces an existing one.
PLACEHOLDER_SUFFIXES = (".dds", ".ktx2")
PLACEHOLDER_MAX_BYTES = 1024


def env(name: str, default: str | None = None) -> str | None:
    return os.environ.get(f"SOLAR_{name}", default)


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Upload the Vite bundle and runtime assets as independent deploy targets."
    )
    parser.add_argument("target", choices=("app", "assets", "all"), help="tree to upload")
    parser.add_argument("--host", default=env("DEPLOY_HOST"))
    parser.add_argument("--port", type=int, default=int(env("DEPLOY_PORT", "22")))
    parser.add_argument("--user", default=env("DEPLOY_USER"))
    parser.add_argument("--password", default=env("DEPLOY_PASSWORD"))
    parser.add_argument("--key-file", default=env("DEPLOY_KEY_FILE"))
    parser.add_argument("--app-source", type=Path, default=DEFAULT_APP_SOURCE)
    parser.add_argument("--asset-source", type=Path, default=DEFAULT_ASSET_SOURCE)
    parser.add_argument("--manifest", type=Path, default=DEFAULT_MANIFEST)
    parser.add_argument("--app-remote", default=env("DEPLOY_APP_REMOTE"))
    parser.add_argument("--asset-remote", default=env("DEPLOY_ASSET_REMOTE"))
    parser.add_argument("--dry-run", action="store_true", help="validate and print without connecting")
    parser.add_argument(
        "--app-includes-resource",
        action="store_true",
        help="Also upload dist/resource/ with the app. By default the app target leaves resource/ to the "
        "assets target, because dist/resource/ holds only stand-in textures (see PLACEHOLDER_MAX_BYTES).",
    )
    parser.add_argument(
        "--allow-shrink",
        action="store_true",
        help="Let a runtime asset replace a larger remote file (refused by default: that is a real asset "
        "being overwritten by a smaller one).",
    )
    parser.add_argument(
        "--no-backup",
        action="store_true",
        help="Skip the server-side copy of each remote root (<root>.bak-<UTC time>) made before uploading.",
    )
    parser.add_argument(
        "--update-manifest",
        action="store_true",
        help="Fill sha256 digests for existing local asset-manifest files before upload",
    )
    args = parser.parse_args()

    if not args.host and not args.dry_run:
        parser.error("--host or SOLAR_DEPLOY_HOST is required")
    if not args.user and not args.dry_run:
        parser.error("--user or SOLAR_DEPLOY_USER is required")
    if args.target in ("app", "all") and not args.app_remote:
        parser.error("--app-remote or SOLAR_DEPLOY_APP_REMOTE is required")
    if args.target in ("assets", "all") and not args.asset_remote:
        parser.error("--asset-remote or SOLAR_DEPLOY_ASSET_REMOTE is required")
    return args


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def fill_manifest_checksums(manifest: dict, asset_root: Path) -> int:
    """Set sha256 for every manifest entry whose file exists on disk. Returns update count."""
    updated = 0
    for asset in manifest.get("files", []):
        relative = PurePosixPath(asset["path"])
        if relative.is_absolute() or ".." in relative.parts:
            raise ValueError(f"Unsafe manifest path: {relative}")
        local_path = asset_root.joinpath(*relative.parts)
        if not local_path.is_file():
            continue
        digest = sha256(local_path)
        if asset.get("sha256") != digest:
            asset["sha256"] = digest
            updated += 1
    return updated


def load_and_validate_manifest(
    manifest_path: Path, asset_root: Path, *, update_checksums: bool = False
) -> dict:
    with manifest_path.open(encoding="utf-8") as source:
        manifest = json.load(source)

    if update_checksums:
        updated = fill_manifest_checksums(manifest, asset_root)
        with manifest_path.open("w", encoding="utf-8") as sink:
            json.dump(manifest, sink, indent=2)
            sink.write("\n")
        print(f"Updated {updated} sha256 entries in {manifest_path}")

    missing: list[str] = []
    for asset in manifest.get("files", []):
        relative = PurePosixPath(asset["path"])
        if relative.is_absolute() or ".." in relative.parts:
            raise ValueError(f"Unsafe manifest path: {relative}")

        local_path = asset_root.joinpath(*relative.parts)
        if not local_path.is_file():
            if asset.get("optional", False):
                print(f"Skipping optional missing asset: {relative}")
                continue
            missing.append(str(relative))
            continue

        expected = asset.get("sha256")
        if expected and sha256(local_path) != expected.lower():
            raise ValueError(f"SHA256 mismatch for {relative}")

    if missing:
        formatted = "\n  ".join(missing)
        raise FileNotFoundError(f"Required manifest assets are missing:\n  {formatted}")
    return manifest


# The page's entry points go up last: until then the old index.html keeps loading the old binaries,
# which stay on the server, so a visitor never gets a page whose wasm/<release>/ is half uploaded.
ENTRY_FILES = frozenset({"index.html", "version.json"})


def iter_files(root: Path) -> Iterable[Path]:
    files = (path for path in root.rglob("*") if path.is_file())
    return sorted(files, key=lambda path: (path.relative_to(root).as_posix() in ENTRY_FILES, path))


def ensure_remote_directory(sftp: paramiko.SFTPClient, remote_path: str) -> None:
    current = "/" if remote_path.startswith("/") else ""
    for part in PurePosixPath(remote_path).parts:
        if part == "/":
            continue
        current = posixpath.join(current, part)
        try:
            sftp.stat(current)
        except IOError:
            sftp.mkdir(current)


# --- what gets uploaded ------------------------------------------------------------------------

UPLOAD = "upload"
CREATE_ONLY = "create-only"
SKIP = "skip"
REFUSE = "refuse"


@dataclass(frozen=True)
class PlanItem:
    local: Path
    remote: str
    action: str  # UPLOAD | CREATE_ONLY | SKIP | REFUSE
    reason: str = ""


def is_placeholder(path: Path, size: int) -> bool:
    return path.suffix.lower() in PLACEHOLDER_SUFFIXES and size <= PLACEHOLDER_MAX_BYTES


def decide(
    local: Path,
    local_size: int,
    remote_size: int | None,
    *,
    runtime_asset: bool,
    allow_shrink: bool,
    remote_known: bool,
) -> tuple[str, str]:
    """(action, reason) for one file. remote_size is None when the remote file does not exist.

    remote_known is False in a dry run, where nothing can be asked of the server: a placeholder is then
    listed as create-only (it will be skipped if the file exists), and no shrink can be judged.
    """
    if is_placeholder(local, local_size):
        if not remote_known:
            return CREATE_ONLY, "placeholder: uploaded only if the remote file does not exist"
        if remote_size is None:
            return UPLOAD, "placeholder, nothing there yet"
        return SKIP, f"placeholder ({local_size} B) would not replace the existing {remote_size} B file"
    if runtime_asset and remote_size is not None and remote_size > local_size and not allow_shrink:
        return REFUSE, f"would replace {remote_size} B with {local_size} B (use --allow-shrink if intended)"
    return UPLOAD, ""


def plan_tree(
    sftp: paramiko.SFTPClient | None,
    local_root: Path,
    remote_root: str,
    *,
    runtime_asset_root: bool,
    skip_prefixes: tuple[str, ...] = (),
    allow_shrink: bool = False,
) -> list[PlanItem]:
    """Decide every file of a tree. `runtime_asset_root`: the whole tree is runtime assets (the assets
    target); otherwise only files under resource/ are. `skip_prefixes` are relative paths left alone."""
    if not local_root.is_dir():
        raise FileNotFoundError(f"Local directory does not exist: {local_root}")
    items: list[PlanItem] = []
    for local_path in iter_files(local_root):
        relative = local_path.relative_to(local_root).as_posix()
        remote = posixpath.join(remote_root, relative)
        if any(relative.startswith(prefix) for prefix in skip_prefixes):
            items.append(PlanItem(local_path, remote, SKIP, "left to the assets target"))
            continue
        size = local_path.stat().st_size
        remote_size = remote_file_size(sftp, remote) if sftp is not None else None
        action, reason = decide(
            local_path,
            size,
            remote_size,
            runtime_asset=runtime_asset_root or relative.startswith("resource/"),
            allow_shrink=allow_shrink,
            remote_known=sftp is not None,
        )
        items.append(PlanItem(local_path, remote, action, reason))
    return items


def remote_file_size(sftp: paramiko.SFTPClient, remote_path: str) -> int | None:
    try:
        return sftp.stat(remote_path).st_size
    except FileNotFoundError:  # anything else (permissions, a server error) must stop the plan, not read as "absent"
        return None


def plan_assets(
    sftp: paramiko.SFTPClient | None,
    asset_root: Path,
    manifest_path: Path,
    remote_root: str,
    *,
    update_manifest: bool,
    allow_shrink: bool,
) -> list[PlanItem]:
    load_and_validate_manifest(manifest_path, asset_root, update_checksums=update_manifest)
    items: list[PlanItem] = []
    for directory in ASSET_DIRECTORIES:
        local_directory = asset_root / directory
        if not local_directory.is_dir():
            if directory in OPTIONAL_DIRECTORIES:
                print(f"Skipping optional asset directory: {local_directory}")
                continue
            raise FileNotFoundError(f"Required asset directory does not exist: {local_directory}")
        items += plan_tree(
            sftp,
            local_directory,
            posixpath.join(remote_root, directory),
            runtime_asset_root=True,
            allow_shrink=allow_shrink,
        )
    remote_manifest = posixpath.join(remote_root, manifest_path.name)
    items.append(PlanItem(manifest_path, remote_manifest, UPLOAD))
    return items


def print_plan(items: list[PlanItem], dry_run: bool) -> None:
    prefix = "[dry-run] " if dry_run else ""
    for item in items:
        note = f"  ({item.reason})" if item.reason else ""
        if item.action == UPLOAD:
            print(f"{prefix}{item.local} -> {item.remote}{note}")
        else:
            print(f"{prefix}{item.action.upper()} {item.remote}{note}")
    counts = {action: sum(1 for item in items if item.action == action) for action in (UPLOAD, CREATE_ONLY, SKIP, REFUSE)}
    print(
        f"{prefix}Plan: {counts[UPLOAD]} to upload, {counts[CREATE_ONLY]} placeholder(s) create-only, "
        f"{counts[SKIP]} skipped, {counts[REFUSE]} refused"
    )


def upload_plan(sftp: paramiko.SFTPClient, items: list[PlanItem]) -> None:
    for item in items:
        if item.action not in (UPLOAD, CREATE_ONLY):
            continue
        if item.action == CREATE_ONLY and remote_file_size(sftp, item.remote) is not None:
            continue  # it appeared between planning and uploading; never replace it with a placeholder
        ensure_remote_directory(sftp, posixpath.dirname(item.remote))
        sftp.put(str(item.local), item.remote)


def backup_roots(client: paramiko.SSHClient, sftp: paramiko.SFTPClient, roots: list[str]) -> None:
    """Server-side `cp -a <root> <root>.bak-<UTC time>` for each root that exists, before any upload.

    A root inside another one in the list is covered by it. A failed copy aborts the deploy: an upload
    that cannot be undone is not worth the time it saves.
    """
    stamp = datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%dT%H%M%SZ")
    unique = sorted({root.rstrip("/") for root in roots})
    covered = [root for root in unique if not any(root != other and root.startswith(other + "/") for other in unique)]
    for root in covered:
        try:
            sftp.stat(root)
        except IOError:
            print(f"Backup: {root} does not exist yet, nothing to copy")
            continue
        backup = f"{root}.bak-{stamp}"
        _, stdout, stderr = client.exec_command(f"cp -a {shlex.quote(root)} {shlex.quote(backup)}")
        if stdout.channel.recv_exit_status() != 0:
            raise RuntimeError(f"Backup of {root} failed, nothing was uploaded: {stderr.read().decode().strip()}")
        print(f"Backup: {root} -> {backup}")


def connect(args: argparse.Namespace) -> paramiko.SSHClient:
    import paramiko  # deferred: a dry run must work on a machine without it (pip install -r requirements-deploy.txt)

    client = paramiko.SSHClient()
    client.load_system_host_keys()
    client.set_missing_host_key_policy(paramiko.RejectPolicy())

    password = args.password
    if not args.key_file and not password:
        password = getpass.getpass(f"Password for {args.user}@{args.host}: ")

    client.connect(
        hostname=args.host,
        port=args.port,
        username=args.user,
        password=password,
        key_filename=args.key_file,
    )
    return client


def main() -> int:
    args = parse_args()
    client: paramiko.SSHClient | None = None
    sftp: paramiko.SFTPClient | None = None
    try:
        if not args.dry_run:
            client = connect(args)
            sftp = client.open_sftp()

        # Plan everything first (this is where the server is asked what is already there), so a refusal
        # stops the deploy before a single file has been replaced.
        plan: list[PlanItem] = []
        roots: list[str] = []
        if args.target in ("app", "all"):
            plan += plan_tree(
                sftp,
                args.app_source.resolve(),
                args.app_remote,
                runtime_asset_root=False,
                skip_prefixes=() if args.app_includes_resource else ("resource/",),
                allow_shrink=args.allow_shrink,
            )
            roots.append(args.app_remote)
        if args.target in ("assets", "all"):
            plan += plan_assets(
                sftp,
                args.asset_source.resolve(),
                args.manifest.resolve(),
                args.asset_remote,
                update_manifest=args.update_manifest,
                allow_shrink=args.allow_shrink,
            )
            roots.append(args.asset_remote)

        print_plan(plan, args.dry_run)
        if any(item.action == REFUSE for item in plan):
            print("Refusing to deploy: see REFUSE lines above. Nothing was uploaded.", file=sys.stderr)
            return 1
        if args.dry_run:
            print("Dry run complete. Nothing was uploaded.")
            return 0

        assert client is not None and sftp is not None
        if args.no_backup:
            print("Warning: --no-backup, the current remote tree is not copied first.", file=sys.stderr)
        else:
            backup_roots(client, sftp, roots)
        upload_plan(sftp, plan)
        print("Deployment complete.")
        return 0
    finally:
        if sftp is not None:
            sftp.close()
        if client is not None:
            client.close()


if __name__ == "__main__":
    sys.exit(main())
