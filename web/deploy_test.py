"""Tests for deploy.py's overwrite rules. Run: python3 -m unittest web/deploy_test.py -v (no paramiko, no server).

The rules (docs/RELEASE.md): a stand-in texture never replaces an existing remote file, the app target
leaves resource/ to the assets target, a runtime asset never replaces a larger remote file, nothing is
uploaded when any file is refused, and a deploy uploads into a checksummed copy of the live tree before swapping
it in, so the previous tree can be switched back. The server is a temporary directory and its shell is `sh` here.
"""

from __future__ import annotations

import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import deploy  # noqa: E402

PLACEHOLDER = b"P" * 136  # build-web.sh's skybox stand-ins are 136 bytes
REAL = b"R" * 4096


class FakeSftp:
    """Just enough of paramiko.SFTPClient: a dict of remote path -> size."""

    def __init__(self, remote: dict[str, int] | None = None) -> None:
        self.remote = dict(remote or {})
        self.put_calls: list[tuple[str, str]] = []
        self.mkdirs: list[str] = []

    def stat(self, path: str):
        if path in self.remote:
            return mock.Mock(st_size=self.remote[path])
        if any(key.startswith(path.rstrip("/") + "/") for key in self.remote) or path in self.mkdirs:
            return mock.Mock(st_size=0)
        raise FileNotFoundError(path)

    def mkdir(self, path: str) -> None:
        self.mkdirs.append(path)

    def put(self, local: str, remote: str) -> None:
        self.put_calls.append((local, remote))
        self.remote[remote] = Path(local).stat().st_size

    def close(self) -> None:
        pass


def write(root: Path, relative: str, data: bytes) -> Path:
    path = root / relative
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    return path


class DecideTests(unittest.TestCase):
    def decide(self, name: str, size: int, remote: int | None, **kwargs):
        defaults = dict(runtime_asset=True, allow_shrink=False, remote_known=True)
        defaults.update(kwargs)
        return deploy.decide(Path(name), size, remote, **defaults)

    def test_placeholder_never_replaces_an_existing_file(self) -> None:
        action, reason = self.decide("Main_SkyBox/NegativeX.dds", 136, 6_000_000)
        self.assertEqual(action, deploy.SKIP)
        self.assertIn("would not replace", reason)

    def test_placeholder_creates_a_missing_file(self) -> None:
        self.assertEqual(self.decide("a.dds", 136, None)[0], deploy.UPLOAD)

    def test_in_a_dry_run_a_placeholder_is_listed_as_create_only(self) -> None:
        self.assertEqual(self.decide("a.dds", 136, None, remote_known=False)[0], deploy.CREATE_ONLY)

    def test_a_texture_over_the_placeholder_limit_is_a_real_asset(self) -> None:
        self.assertEqual(self.decide("a.dds", deploy.PLACEHOLDER_MAX_BYTES + 1, None)[0], deploy.UPLOAD)
        self.assertEqual(self.decide("a.dds", deploy.PLACEHOLDER_MAX_BYTES, 5)[0], deploy.SKIP)

    def test_only_textures_count_as_placeholders(self) -> None:
        self.assertEqual(self.decide("flags.json", 20, 9_000)[0], deploy.REFUSE)

    def test_runtime_asset_may_not_shrink_a_remote_file(self) -> None:
        self.assertEqual(self.decide("a.dds", 5_000, 36_000_000)[0], deploy.REFUSE)
        self.assertEqual(self.decide("a.dds", 5_000, 36_000_000, allow_shrink=True)[0], deploy.UPLOAD)
        self.assertEqual(self.decide("a.dds", 5_000, 5_000)[0], deploy.UPLOAD)
        self.assertEqual(self.decide("a.dds", 9_000, 5_000)[0], deploy.UPLOAD)

    def test_app_files_may_shrink(self) -> None:
        # The new SolarSystem.wasm (3 MB) legitimately replaces the old one (12 MB).
        self.assertEqual(self.decide("SolarSystem.wasm", 3_000_000, 12_000_000, runtime_asset=False)[0], deploy.UPLOAD)


class PlanTreeTests(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.dist = Path(self.tmp.name) / "dist"
        write(self.dist, "index.html", b"<html>")
        write(self.dist, "version.json", b"{}")
        write(self.dist, "resource/textures/Main_SkyBox/PositiveX.dds", PLACEHOLDER)
        write(self.dist, "resource/textures_low/Mars_Diffuse_Low.dds", PLACEHOLDER)

    def plan(self, sftp, **kwargs):
        defaults = dict(runtime_asset_root=False, skip_prefixes=("resource/",))
        defaults.update(kwargs)
        return deploy.plan_tree(sftp, self.dist, "/srv/staging", **defaults)

    def actions(self, items) -> dict[str, str]:
        return {item.remote.removeprefix("/srv/staging/"): item.action for item in items}

    def test_the_app_target_leaves_resource_to_the_assets_target(self) -> None:
        actions = self.actions(self.plan(None))
        self.assertEqual(actions["index.html"], deploy.UPLOAD)
        self.assertEqual(actions["version.json"], deploy.UPLOAD)
        self.assertEqual(actions["resource/textures/Main_SkyBox/PositiveX.dds"], deploy.SKIP)
        self.assertEqual(actions["resource/textures_low/Mars_Diffuse_Low.dds"], deploy.SKIP)

    def test_the_entry_files_upload_after_everything_they_load(self) -> None:
        write(self.dist, "assets/index-abc12345.js", b"js")
        write(self.dist, "wasm/0123456789abcdef/SolarSystem.wasm", b"wasm")
        order = [item.remote.removeprefix("/srv/staging/") for item in self.plan(None) if item.action == deploy.UPLOAD]
        self.assertEqual(order[-2:], ["index.html", "version.json"])
        self.assertLess(order.index("wasm/0123456789abcdef/SolarSystem.wasm"), order.index("index.html"))

    def test_with_resource_included_a_placeholder_still_cannot_overwrite(self) -> None:
        live = {"/srv/staging/resource/textures/Main_SkyBox/PositiveX.dds": 36_000_000}
        actions = self.actions(self.plan(FakeSftp(live), skip_prefixes=()))
        self.assertEqual(actions["resource/textures/Main_SkyBox/PositiveX.dds"], deploy.SKIP)
        self.assertEqual(actions["resource/textures_low/Mars_Diffuse_Low.dds"], deploy.UPLOAD)  # nothing there yet

    def test_a_real_asset_replacing_a_larger_remote_one_is_refused(self) -> None:
        write(self.dist, "resource/textures/Earth_Diffuse.dds", REAL)
        live = {"/srv/staging/resource/textures/Earth_Diffuse.dds": 40_000_000}
        actions = self.actions(self.plan(FakeSftp(live), skip_prefixes=()))
        self.assertEqual(actions["resource/textures/Earth_Diffuse.dds"], deploy.REFUSE)

    def test_a_dry_run_lists_every_placeholder_as_create_only_never_as_an_upload(self) -> None:
        actions = self.actions(self.plan(None, skip_prefixes=()))
        self.assertEqual(actions["resource/textures/Main_SkyBox/PositiveX.dds"], deploy.CREATE_ONLY)
        self.assertNotIn(deploy.UPLOAD, [actions[k] for k in actions if k.endswith(".dds")])


class LocalSftp:
    """The SFTP calls deploy.py makes, on this machine's file system."""

    def __init__(self) -> None:
        self.put_calls: list[str] = []
        self.fail_on: str | None = None

    def stat(self, path: str):
        return os.stat(path)

    def mkdir(self, path: str) -> None:
        os.mkdir(path)

    def put(self, local: str, remote: str) -> None:
        if self.fail_on and remote.endswith(self.fail_on):
            raise OSError("connection lost")
        self.put_calls.append(remote)
        shutil.copyfile(local, remote)

    def close(self) -> None:
        pass


class LocalClient:
    """exec_command() in a real POSIX shell, so cp, mv, find and sha256sum are the ones being tested."""

    def __init__(self, sftp: LocalSftp) -> None:
        self.sftp = sftp

    def open_sftp(self) -> LocalSftp:
        return self.sftp

    def exec_command(self, command: str):
        done = subprocess.run(["sh", "-c", command], capture_output=True, check=False)
        channel = mock.Mock(recv_exit_status=lambda: done.returncode)
        return mock.Mock(), mock.Mock(channel=channel, read=lambda: done.stdout), mock.Mock(read=lambda: done.stderr)

    def close(self) -> None:
        pass


def snapshot(root: Path) -> dict[str, bytes]:
    return {p.relative_to(root).as_posix(): p.read_bytes() for p in root.rglob("*") if p.is_file()}


class ServerCase(unittest.TestCase):
    """A local build, a local asset source and a "server" with a live tree on it."""

    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        root = Path(self.tmp.name)
        self.dist = root / "dist"
        write(self.dist, "index.html", b"<html>new")
        write(self.dist, ".htaccess", b"DirectoryIndex index.html\n")
        write(self.dist, "assets/app-new.js", b"x" * 100)
        write(self.dist, "resource/textures/Main_SkyBox/NegativeX.dds", PLACEHOLDER)
        self.assets = root / "resource"
        write(self.assets, "textures/Earth_Diffuse.dds", REAL)
        write(self.assets, "models/sphere.obj", b"o sphere\n" * 100)
        for required in ("textures_low", "textures_mid"):  # deploy.py insists on every non-optional directory
            (self.assets / required).mkdir()
        self.manifest = root / "asset-manifest.json"
        self.manifest.write_text(json.dumps({"files": [{"path": "textures/Earth_Diffuse.dds"}]}))
        self.web = root / "web root"  # a space: every remote path must be quoted
        self.web.mkdir()
        self.live = self.web / "solar-system"
        write(self.live, "index.html", b"<html>old")
        write(self.live, "SolarSystem.wasm", b"old wasm")
        write(self.live, "resource/textures/Earth_Diffuse.dds", b"o" * 10)
        self.sftp = LocalSftp()

    def siblings(self, suffix: str) -> list[Path]:
        return sorted(p for p in self.web.iterdir() if p.name.startswith(f"solar-system{suffix}"))

    def trees(self, suffix: str) -> list[Path]:
        return [p for p in self.siblings(suffix) if p.is_dir()]

    def call(self, *argv: str) -> int:
        with mock.patch.object(sys, "argv", ["deploy.py", *argv, "--host", "h", "--user", "u", "--key-file", "k"]):
            with mock.patch.object(deploy, "connect", return_value=LocalClient(self.sftp)):
                return deploy.main()

    def deploy_all(self, *extra: str) -> int:
        return self.call(
            "all",
            "--app-source",
            str(self.dist),
            "--asset-source",
            str(self.assets),
            "--manifest",
            str(self.manifest),
            "--app-remote",
            str(self.live) + "/",
            "--asset-remote",
            str(self.live / "resource"),
            *extra,
        )


class DeployTests(ServerCase):
    def test_a_deploy_uploads_beside_the_live_tree_and_keeps_the_old_one_intact(self) -> None:
        before = snapshot(self.live)
        self.assertEqual(self.deploy_all(), 0)

        self.assertTrue(all(".next-" in path for path in self.sftp.put_calls), self.sftp.put_calls)
        after = snapshot(self.live)
        self.assertEqual(after["index.html"], b"<html>new")
        self.assertEqual(after[".htaccess"], b"DirectoryIndex index.html\n")
        self.assertEqual(after["SolarSystem.wasm"], b"old wasm")  # a page still open on the old build keeps working
        self.assertEqual(after["resource/textures/Earth_Diffuse.dds"], REAL)
        self.assertIn("resource/models/sphere.obj", after)
        self.assertNotIn("resource/textures/Main_SkyBox/NegativeX.dds", after)

        [backup] = self.trees(".bak-")  # resource/ is inside the app root: one copy covers both
        self.assertEqual(snapshot(backup), before)
        self.assertEqual(self.trees(".next-"), [])
        self.assertEqual(self.call("verify", "--tree", str(backup)), 0)

    def test_a_refusal_changes_nothing(self) -> None:
        write(self.live, "resource/textures/Earth_Diffuse.dds", b"R" * 40_000)
        before = snapshot(self.live)
        self.assertEqual(self.deploy_all(), 1)
        self.assertEqual(snapshot(self.live), before)
        self.assertEqual(self.siblings("."), [])  # not even a copy

    def test_an_upload_that_dies_leaves_the_live_tree_untouched(self) -> None:
        before = snapshot(self.live)
        self.sftp.fail_on = "index.html"
        with self.assertRaisesRegex(OSError, "connection lost"):
            self.deploy_all()
        self.assertEqual(snapshot(self.live), before)
        self.assertEqual(self.trees(".bak-"), [])

    def test_a_tree_with_a_symbolic_link_is_refused(self) -> None:
        os.symlink(self.assets, self.live / "shared")
        before = snapshot(self.assets)
        with self.assertRaisesRegex(RuntimeError, "symbolic link"):
            self.deploy_all()
        self.assertEqual(self.sftp.put_calls, [])
        self.assertEqual(snapshot(self.assets), before)

    def test_the_first_deploy_to_a_new_root_needs_no_backup(self) -> None:
        shutil.rmtree(self.live)
        self.assertEqual(self.deploy_all(), 0)
        self.assertEqual((self.live / "index.html").read_bytes(), b"<html>new")
        self.assertEqual(self.siblings("."), [])

    def test_an_empty_root_can_be_deployed_to(self) -> None:
        shutil.rmtree(self.live)
        self.live.mkdir()  # made by hand on the server, as staging has to be
        self.assertEqual(self.deploy_all(), 0)
        self.assertEqual((self.live / "index.html").read_bytes(), b"<html>new")
        [backup] = self.trees(".bak-")
        self.assertEqual(self.call("verify", "--tree", str(backup)), 0)
        write(backup, "stray.txt", b"?")
        with self.assertRaisesRegex(RuntimeError, "does not match"):
            self.call("verify", "--tree", str(backup))

    def test_separate_roots_switch_assets_before_the_app(self) -> None:
        assets_root = self.web / "assets-host"
        write(assets_root, "keep.txt", b"k")
        swapped: list[str] = []
        real_swap = deploy.swap
        with mock.patch.object(deploy, "swap", lambda c, root, *rest: swapped.append(root) or real_swap(c, root, *rest)):
            self.deploy_all("--asset-remote", str(assets_root))  # the later flag wins
        self.assertEqual(swapped, [str(assets_root), str(self.live)])
        self.assertEqual((assets_root / "keep.txt").read_bytes(), b"k")


class RollbackTests(ServerCase):
    def test_switch_rolls_back_and_rolls_forward(self) -> None:
        old = snapshot(self.live)
        self.assertEqual(self.deploy_all(), 0)
        new = snapshot(self.live)
        [backup] = self.trees(".bak-")

        self.assertEqual(self.call("switch", "--live", str(self.live), "--to", str(backup)), 0)
        self.assertEqual(snapshot(self.live), old)  # including that .htaccess did not exist
        [rolled_back] = self.trees(".bak-")

        self.assertEqual(self.call("switch", "--live", str(self.live), "--to", str(rolled_back)), 0)
        self.assertEqual(snapshot(self.live), new)

    def test_a_damaged_backup_is_not_switched_in(self) -> None:
        self.assertEqual(self.deploy_all(), 0)
        new = snapshot(self.live)
        [backup] = self.trees(".bak-")
        for damage in (
            lambda: (backup / "SolarSystem.wasm").write_bytes(b"bit rot!"),
            lambda: (backup / "SolarSystem.wasm").unlink(),
        ):
            damage()
            with self.assertRaisesRegex(RuntimeError, "does not match"):
                self.call("switch", "--live", str(self.live), "--to", str(backup))
            self.assertEqual(snapshot(self.live), new)

    def test_verify_catches_an_extra_file(self) -> None:
        self.assertEqual(self.call("backup", "--app-remote", str(self.live)), 0)
        [backup] = self.trees(".bak-")
        write(backup, "stray.txt", b"?")
        with self.assertRaisesRegex(RuntimeError, "does not match"):
            self.call("verify", "--tree", str(backup))

    def test_backup_copies_without_touching_the_live_tree(self) -> None:
        before = snapshot(self.live)
        self.assertEqual(self.call("backup", "--app-remote", str(self.live)), 0)
        [backup] = self.trees(".bak-")
        self.assertEqual(snapshot(backup), before)
        self.assertEqual(snapshot(self.live), before)
        self.assertTrue(Path(f"{backup}.sha256").is_file())

    def test_switch_to_a_missing_tree_changes_nothing(self) -> None:
        before = snapshot(self.live)
        with self.assertRaises(FileNotFoundError):
            self.call("switch", "--live", str(self.live), "--to", f"{self.live}.bak-nope")
        self.assertEqual(snapshot(self.live), before)

    def test_a_failed_second_rename_puts_the_live_tree_back(self) -> None:
        before = snapshot(self.live)
        with self.assertRaisesRegex(RuntimeError, "Switching"):
            deploy.swap(LocalClient(self.sftp), str(self.live), f"{self.live}.missing", f"{self.live}.bak-x")
        self.assertEqual(snapshot(self.live), before)

    def test_dangerous_roots_are_refused(self) -> None:
        for root in ("/", ".", "", "~"):
            with self.assertRaises(ValueError):
                deploy.outer_roots([root])


class DryRunCliTests(unittest.TestCase):
    def test_a_dry_run_needs_neither_paramiko_nor_a_server(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            dist = Path(tmp) / "dist"
            write(dist, "index.html", b"<html>")
            write(dist, "resource/textures/Main_SkyBox/NegativeX.dds", PLACEHOLDER)
            result = subprocess.run(
                [
                    sys.executable,
                    str(Path(deploy.__file__)),
                    "app",
                    "--dry-run",
                    "--app-source",
                    str(dist),
                    "--app-remote",
                    "/srv/staging",
                ],
                capture_output=True,
                text=True,
                check=False,
            )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("Plan: 1 to upload, 0 placeholder(s) create-only, 1 skipped, 0 refused", result.stdout)
        self.assertNotIn("NegativeX.dds ->", result.stdout)


if __name__ == "__main__":
    unittest.main()
