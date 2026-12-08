"""Tests for deploy.py's overwrite rules. Run: python3 -m unittest web/deploy_test.py -v (no paramiko, no server).

The rules (docs/RELEASE.md): a stand-in texture never replaces an existing remote file, the app target
leaves resource/ to the assets target, a runtime asset never replaces a larger remote file, nothing is
uploaded when any file is refused, and the remote root is copied before the first upload.
"""

from __future__ import annotations

import json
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


class MainTests(unittest.TestCase):
    """main() with a fake connection: order of operations and exit codes."""

    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        root = Path(self.tmp.name)
        self.dist = root / "dist"
        write(self.dist, "index.html", b"<html>")
        write(self.dist, "assets/app.js", b"x" * 100)
        write(self.dist, "resource/textures/Main_SkyBox/NegativeX.dds", PLACEHOLDER)
        self.assets = root / "resource"
        write(self.assets, "textures/Earth_Diffuse.dds", REAL)
        write(self.assets, "models/sphere.obj", b"o sphere\n" * 100)
        for required in ("textures_low", "textures_mid"):  # deploy.py insists on every non-optional directory
            (self.assets / required).mkdir()
        self.manifest = root / "asset-manifest.json"
        self.manifest.write_text(json.dumps({"files": [{"path": "textures/Earth_Diffuse.dds"}]}))

    def run_main(self, sftp: FakeSftp, *extra: str):
        events: list[str] = []
        client = mock.MagicMock()
        client.exec_command.side_effect = lambda command: events.append(f"exec: {command}") or (
            mock.Mock(),
            mock.Mock(channel=mock.Mock(recv_exit_status=lambda: 0)),
            mock.Mock(read=lambda: b""),
        )
        original_put = sftp.put
        sftp.put = lambda local, remote: (events.append(f"put: {remote}"), original_put(local, remote))[1]  # type: ignore[method-assign]
        argv = [
            "deploy.py",
            "all",
            "--host",
            "h",
            "--user",
            "u",
            "--key-file",
            "k",
            "--app-source",
            str(self.dist),
            "--asset-source",
            str(self.assets),
            "--manifest",
            str(self.manifest),
            "--app-remote",
            "/srv/staging",
            "--asset-remote",
            "/srv/staging/resource",
            *extra,
        ]
        client.open_sftp.return_value = sftp
        with mock.patch.object(sys, "argv", argv), mock.patch.object(deploy, "connect", return_value=client):
            code = deploy.main()
        return code, events

    def test_a_refusal_uploads_nothing_and_exits_nonzero(self) -> None:
        sftp = FakeSftp({"/srv/staging/resource/textures/Earth_Diffuse.dds": 40_000_000})
        code, events = self.run_main(sftp)
        self.assertEqual(code, 1)
        self.assertEqual(sftp.put_calls, [])
        self.assertEqual([e for e in events if e.startswith("exec")], [])  # not even a backup: nothing will change

    def test_the_remote_is_copied_before_the_first_upload(self) -> None:
        sftp = FakeSftp({"/srv/staging/index.html": 10})
        code, events = self.run_main(sftp)
        self.assertEqual(code, 0)
        first_put = next(i for i, e in enumerate(events) if e.startswith("put"))
        backups = [i for i, e in enumerate(events) if e.startswith("exec: cp -a /srv/staging /srv/staging.bak-")]
        self.assertEqual(len(backups), 1, events)  # /srv/staging/resource is inside /srv/staging: one copy covers both
        self.assertLess(backups[0], first_put)
        uploaded = {e.removeprefix("put: ") for e in events if e.startswith("put")}
        self.assertNotIn("/srv/staging/resource/textures/Main_SkyBox/NegativeX.dds", uploaded)
        self.assertIn("/srv/staging/resource/textures/Earth_Diffuse.dds", uploaded)
        self.assertIn("/srv/staging/resource/models/sphere.obj", uploaded)  # the core models ride with the assets
        self.assertIn("/srv/staging/index.html", uploaded)

    def test_a_failed_backup_aborts_before_any_upload(self) -> None:
        sftp = FakeSftp({"/srv/staging/index.html": 10})
        client = mock.MagicMock()
        client.exec_command.return_value = (
            mock.Mock(),
            mock.Mock(channel=mock.Mock(recv_exit_status=lambda: 1)),
            mock.Mock(read=lambda: b"No space left on device"),
        )
        with self.assertRaisesRegex(RuntimeError, "nothing was uploaded"):
            deploy.backup_roots(client, sftp, ["/srv/staging"])
        self.assertEqual(sftp.put_calls, [])

    def test_a_root_that_does_not_exist_yet_is_not_copied(self) -> None:
        client = mock.MagicMock()
        deploy.backup_roots(client, FakeSftp(), ["/srv/new-staging"])
        client.exec_command.assert_not_called()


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
