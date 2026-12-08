#!/usr/bin/env python3
"""Deploy the web bundle and/or the independently hosted runtime asset tree.

A deploy never writes into the live directory: it checksums it, copies it to <root>.next-<UTC time>, uploads into
the copy and swaps the two with a pair of renames. The tree that was live is kept as <root>.bak-<UTC time>, and
`switch` puts it (or any other such tree) back. docs/RELEASE.md "Production release and rollback".
"""

from __future__ import annotations

import argparse
import dataclasses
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

DEPLOY_TARGETS = ("app", "assets", "all")
TREE_COMMANDS = ("backup", "verify", "switch")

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
    parser.add_argument(
        "target",
        choices=DEPLOY_TARGETS + TREE_COMMANDS,
        help="app/assets/all: deploy that tree. backup: copy the remote root(s) and checksum them. "
        "verify: check --tree against its checksums. switch: swap --to into --live (rollback and roll-forward).",
    )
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
        help="Upload straight into the live tree: no copy, no switch and nothing to roll back to.",
    )
    parser.add_argument("--tree", help="verify: the remote tree to check against <tree>.sha256")
    parser.add_argument("--live", help="switch: the served directory (default: --app-remote)")
    parser.add_argument("--to", help="switch: the tree to serve there, e.g. <root>.bak-<UTC time>")
    parser.add_argument(
        "--no-verify",
        action="store_true",
        help="switch: do not check --to against its checksums first (faster).",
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
    if args.target in TREE_COMMANDS and args.dry_run:
        parser.error(f"--dry-run applies to a deploy, not to `{args.target}`")
    if args.target == "backup" and not (args.app_remote or args.asset_remote):
        parser.error("backup needs --app-remote and/or --asset-remote")
    if args.target == "verify" and not args.tree:
        parser.error("verify needs --tree")
    if args.target == "switch":
        args.live = args.live or args.app_remote
        if not (args.live and args.to):
            parser.error("switch needs --to and --live (or --app-remote)")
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


# --- the trees on the server -------------------------------------------------------------------
# Everything here is a POSIX shell command, so it needs a login shell on the server, and SFTP paths and shell
# paths that mean the same directory.


def run_remote(client: paramiko.SSHClient, command: str, failure: str) -> None:
    _, stdout, stderr = client.exec_command(command)
    output = stdout.read()  # drained first: a command with a lot to say would otherwise never exit
    if stdout.channel.recv_exit_status() != 0:
        detail = "\n".join(part.decode(errors="replace").strip() for part in (output, stderr.read()) if part.strip())
        raise RuntimeError(f"{failure}: {detail}" if detail else failure)


def remote_exists(sftp: paramiko.SFTPClient, path: str) -> bool:
    return remote_file_size(sftp, path) is not None


def utc_stamp() -> str:
    return datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%dT%H%M%S%fZ")


def outer_roots(roots: Iterable[str]) -> list[str]:
    """The roots that are not inside another one in the list (the outer one covers them), as given order."""
    unique = list(dict.fromkeys(root.rstrip("/") for root in roots))
    for root in unique:
        if root in ("", ".", "..", "~"):
            raise ValueError(f"Refusing to treat {root!r} as a deploy root")
    return [root for root in unique if not any(root != other and root.startswith(other + "/") for other in unique)]


def refuse_symlinks(client: paramiko.SSHClient, root: str) -> None:
    """A copy of a link still points at the original, so uploading "into the copy" would change the live files."""
    run_remote(
        client,
        f'links=$(find {shlex.quote(root)} -type l) && {{ test -z "$links" || {{ echo "$links"; false; }}; }}',
        f"{root} is or contains a symbolic link, so a copy of it would not be independent; nothing was changed",
    )


def write_checksums(client: paramiko.SSHClient, tree: str, manifest: str) -> None:
    run_remote(
        client,
        f"(cd {shlex.quote(tree)} && find . -type f -exec sha256sum {{}} +) > {shlex.quote(manifest)}",
        f"Checksumming {tree} failed",
    )


def verify_tree(client: paramiko.SSHClient, tree: str, manifest: str) -> None:
    """Every file listed in `manifest` is in `tree` with that content, and `tree` has no others."""
    quoted_tree, quoted_manifest = shlex.quote(tree), shlex.quote(manifest)
    run_remote(
        client,
        # `sha256sum -c` rejects an empty list, which is what an empty tree has.
        f"test -d {quoted_tree} && test -f {quoted_manifest} && "
        f"{{ test ! -s {quoted_manifest} || (cd {quoted_tree} && sha256sum --quiet -c -) < {quoted_manifest}; }} && "
        f'test "$(find {quoted_tree} -type f | wc -l)" -eq "$(wc -l < {quoted_manifest})"',
        f"{tree} does not match {manifest}",
    )


def copy_tree(client: paramiko.SSHClient, root: str, copy: str, manifest: str) -> None:
    """`cp -a root copy`, proven by checksums taken from `root` before the copy."""
    refuse_symlinks(client, root)
    write_checksums(client, root, manifest)
    run_remote(
        client,
        f"cp -a {shlex.quote(root)} {shlex.quote(copy)}",
        f"Copying {root} to {copy} failed (remove the partial copy), nothing was uploaded",
    )
    verify_tree(client, copy, manifest)


@dataclass(frozen=True)
class Stage:
    root: str  # the served directory
    next: str  # where this deploy uploads
    backup: str | None  # what `root` is renamed to at the switch; None when there is no `root` yet


def prepare_stage(client: paramiko.SSHClient, sftp: paramiko.SFTPClient, root: str, stamp: str) -> Stage:
    stage = f"{root}.next-{stamp}"
    if not remote_exists(sftp, root):
        ensure_remote_directory(sftp, stage)
        print(f"Stage: {root} does not exist yet, uploading into {stage}")
        return Stage(root, stage, None)
    backup = f"{root}.bak-{stamp}"
    copy_tree(client, root, stage, f"{backup}.sha256")
    print(f"Stage: {root} copied to {stage} (checksums in {backup}.sha256)")
    return Stage(root, stage, backup)


def retarget(items: list[PlanItem], stages: list[Stage]) -> list[PlanItem]:
    def staged(remote: str) -> str:
        for stage in stages:
            if remote.startswith(stage.root + "/"):
                return stage.next + remote[len(stage.root) :]
        raise ValueError(f"{remote} is outside every staged root")

    return [dataclasses.replace(item, remote=staged(item.remote)) for item in items]


def swap(client: paramiko.SSHClient, root: str, incoming: str, outgoing: str | None) -> None:
    """Put `incoming` at `root`. Two renames in one command; if the second fails the first is undone."""
    live, new = shlex.quote(root), shlex.quote(incoming)
    if outgoing is None:
        command = f"test ! -e {live} && mv {new} {live}"
    else:
        old = shlex.quote(outgoing)
        command = f"test ! -e {old} && mv {live} {old} && {{ mv {new} {live} || {{ mv {old} {live}; false; }}; }}"
    run_remote(client, command, f"Switching {root} to {incoming} failed")
    kept = f"; the previous tree is {outgoing}" if outgoing else ""
    print(f"Switched: {root} now serves {incoming}{kept}")


def run_tree_command(client: paramiko.SSHClient, sftp: paramiko.SFTPClient, args: argparse.Namespace) -> None:
    if args.target == "backup":
        stamp = utc_stamp()
        for root in outer_roots(r for r in (args.app_remote, args.asset_remote) if r):
            if not remote_exists(sftp, root):
                raise FileNotFoundError(f"Nothing to back up: {root} does not exist on the server")
            backup = f"{root}.bak-{stamp}"
            copy_tree(client, root, backup, f"{backup}.sha256")
            print(f"Backup: {root} -> {backup} (verified, checksums in {backup}.sha256)")
    elif args.target == "verify":
        tree = args.tree.rstrip("/")
        verify_tree(client, tree, f"{tree}.sha256")
        print(f"Verified: {tree} matches {tree}.sha256")
    else:
        live, incoming = args.live.rstrip("/"), args.to.rstrip("/")
        if outer_roots([live]) != [live] or live == incoming:
            raise ValueError("switch needs two different directories")
        for path in (live, incoming):
            if not remote_exists(sftp, path):
                raise FileNotFoundError(f"{path} does not exist on the server")
        if args.no_verify:
            print(f"Not verifying {incoming} (--no-verify)")
        elif remote_exists(sftp, f"{incoming}.sha256"):
            verify_tree(client, incoming, f"{incoming}.sha256")
            print(f"Verified: {incoming} matches its checksums")
        else:
            print(f"Not verified: there is no {incoming}.sha256")
        swap(client, live, incoming, f"{live}.bak-{utc_stamp()}")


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

        if args.target in TREE_COMMANDS:
            assert client is not None and sftp is not None
            run_tree_command(client, sftp, args)
            return 0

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
            print("Warning: --no-backup, uploading into the live tree; there is nothing to roll back to.", file=sys.stderr)
            upload_plan(sftp, plan)
        else:
            # Assets switch before the app: the new page must never be served ahead of what it loads.
            ordered = sorted(outer_roots(roots), key=lambda root: root == (args.app_remote or "").rstrip("/"))
            stamp = utc_stamp()
            stages = [prepare_stage(client, sftp, root, stamp) for root in ordered]
            upload_plan(sftp, retarget(plan, stages))
            for stage in stages:
                swap(client, stage.root, stage.next, stage.backup)
        print("Deployment complete.")
        return 0
    finally:
        if sftp is not None:
            sftp.close()
        if client is not None:
            client.close()


if __name__ == "__main__":
    sys.exit(main())
