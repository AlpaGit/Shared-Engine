"""Offline deployment regressions using temporary clients, never an installed game."""

from __future__ import annotations

import contextlib
import io
import json
import os
from pathlib import Path
import re
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "Tools/Trial"))
import stage_single_window_host as deploy
from profile_validator import ALLOWED_MANDATORY_CAPABILITIES, SEMANTIC_SYMBOL_SPECS, ObservedClient


class DeploymentTests(unittest.TestCase):
    def setUp(self):
        if os.name != "nt":
            resolver = patch.object(deploy, "windows_system_tool", side_effect=lambda name: ROOT / name)
            resolver.start()
            self.addCleanup(resolver.stop)
        self.temp = tempfile.TemporaryDirectory(prefix="sw_deployment_")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.client = self.root / "client"
        self.client.mkdir()
        self.profiles = self.root / "profiles"
        version = self.profiles / "1.2.3.4"
        version.mkdir(parents=True)
        symbols = {
            "schema_version": 1, "client_version": "1.2.3.4", "provenance": "test",
            "catalog_revision": "test-13", "metadata_sha256": "b" * 64,
            "symbols": {key: {"target": "test", "kind": kind}
                        for key, (kind, _, _) in SEMANTIC_SYMBOL_SPECS.items()},
            "static_isolation": [{"namespace": "", "name": "SessionState", "mode": "mutable"}],
            "shared_options": {
                "container_namespace": "Ns.Opt",
                "container_type": "GameOpts",
                "container_base_namespace": "Ns.Base",
                "container_base_type": "OptsCont`1",
                "slider_value_namespace": "Ns.Ui",
                "slider_value_type": "SliderVal",
                "slider_mute_field": "isMute",
                "slider_value_field": "value",
                "option_base_namespace": "Ns.Base",
                "option_base_type": "Opt`1",
                "option_value_field": "m_value",
                "option_scope_field": "m_scope",
                "option_is_loaded_method": "IsLoaded",
                "option_set_method": "set_val",
                "service_load_all_method": "LoadAll",
                "service_account_loaded_method": "OnAcc",
                "service_character_entry_method": "OnChar",
                "service_game_stopped_method": "OnStop",
                "service_subscribe_after_load_method": "SubAfter",
                "entries": [{"field": "fps", "kind": "integer"}],
            },
        }
        for key, entry in symbols["symbols"].items():
            if key.startswith("ui.") and entry["kind"] in ("method", "field"):
                entry["owner_type"] = symbols["symbols"][key.rsplit(".", 1)[0] + ".type"]["target"]
        (version / "symbols.json").write_text(json.dumps(symbols), encoding="utf-8")
        profile = {
            "schema_version": 1, "client_version": "1.2.3.4", "engine_version": "6000.3.16f1",
            "assembly_sha256": "a" * 64, "metadata_sha256": "b" * 64,
            "provenance": "test", "catalog_revision": "test-13", "symbols_file": "symbols.json",
            "symbols_sha256": deploy.sha256_file(version / "symbols.json"),
            "capabilities": {"mandatory": list(ALLOWED_MANDATORY_CAPABILITIES), "optional_counters": []},
            "verification": {"static_only": True, "runtime_playability_verified": False},
        }
        (version / "profile.json").write_text(json.dumps(profile), encoding="utf-8")
        self.observed = ObservedClient(client_version="1.2.3.4", engine_version="6000.3.16f1",
                                       assembly_sha256="a" * 64, metadata_sha256="b" * 64)
        self.source = deploy.validate_bundle(self.profiles, self.observed)
        self.dll = self.root / "build/Release/version.dll"
        self.dll.parent.mkdir(parents=True)
        self.dll.write_bytes(b"new test DLL")
        env = patch.dict(os.environ, {}, clear=True)
        env.start()
        self.addCleanup(env.stop)

    def install(self):
        deploy.install(self.client, self.source, self.observed, self.dll)

    def verify(self):
        return deploy.verify_deployment(self.client, self.source, self.observed, self.dll)

    def uninstall(self):
        with (patch.object(deploy, "resolve_installed_client_root", return_value=self.client),
              patch.object(deploy, "ensure_client_stopped"), contextlib.redirect_stdout(io.StringIO())):
            return deploy.main(["uninstall"])

    def test_receipt_requires_strict_json_and_exact_schema_type(self):
        self.install()
        marker = self.client / deploy.MARKER_FILE
        original = marker.read_text()
        for bad in ('{"schema_version":0,' + original[1:],
                    json.dumps({**json.loads(original), "schema_version": True})):
            with self.subTest(receipt=bad[:25]):
                marker.write_text(bad)
                with self.assertRaises(ValueError):
                    self.verify()
                with self.assertRaises(ValueError):
                    self.uninstall()
                self.assertEqual((self.client / "version.dll").read_bytes(), self.dll.read_bytes())

    def test_uninstall_preserves_unmanaged_dll_and_orphan_backup(self):
        dll = self.client / "version.dll"
        backup = self.client / ("version.dll" + deploy.BACKUP_SUFFIX)
        dll.write_bytes(b"unmanaged")
        backup.write_bytes(b"old")
        with self.assertRaises(ValueError):
            self.uninstall()
        self.assertEqual(dll.read_bytes(), b"unmanaged")
        self.assertEqual(backup.read_bytes(), b"old")

    def test_legacy_json_receipt_does_not_authorize_an_unrecorded_backup(self):
        self.install()
        marker = self.client / deploy.MARKER_FILE
        record = json.loads(marker.read_text())
        record["schema_version"] = 1
        record.pop("backup_sha256")
        marker.write_text(json.dumps(record))
        self.verify()
        backup = self.client / ("version.dll" + deploy.BACKUP_SUFFIX)
        backup.write_bytes(b"unknown")
        for action in (self.verify, self.install, self.uninstall):
            with self.assertRaises(ValueError):
                action()
        self.assertEqual(backup.read_bytes(), b"unknown")
        self.assertEqual((self.client / "version.dll").read_bytes(), self.dll.read_bytes())
        backup.unlink()
        self.assertEqual(self.uninstall(), 0)
        self.assertFalse((self.client / "version.dll").exists())

    def test_uninstall_recovers_after_receipt_removal_failure(self):
        dll = self.client / "version.dll"
        dll.write_bytes(b"original")
        self.install()
        marker = self.client / deploy.MARKER_FILE
        unlink = Path.unlink

        def fail_receipt(path, **kwargs):
            if path == marker:
                raise PermissionError("locked")
            return unlink(path, **kwargs)

        with patch.object(Path, "unlink", fail_receipt):
            with self.assertRaises(PermissionError):
                self.uninstall()
        self.verify()
        backup = self.client / ("version.dll" + deploy.BACKUP_SUFFIX)

        def fail_backup(path, **kwargs):
            if path == backup:
                raise PermissionError("locked")
            return unlink(path, **kwargs)

        with patch.object(Path, "unlink", fail_backup):
            with self.assertRaises(PermissionError):
                self.uninstall()
        self.verify()
        self.assertEqual(self.uninstall(), 0)
        self.assertEqual(dll.read_bytes(), b"original")

    def test_shared_file_at_destination_is_not_replaced(self):
        self.install()
        dll = self.client / "version.dll"
        (self.client / "alias").hardlink_to(dll)
        self.update_source()
        for action in (self.verify, self.install, self.uninstall):
            with self.assertRaisesRegex(ValueError, "UNSAFE_PATH"):
                action()
        self.assertEqual(dll.read_bytes(), b"new test DLL")

    def test_uninstall_requires_matching_dll_and_backup(self):
        dll = self.client / "version.dll"
        backup = self.client / ("version.dll" + deploy.BACKUP_SUFFIX)
        dll.write_bytes(b"original")
        self.install()
        self.update_source()
        self.install()
        for path in (dll, backup):
            with self.subTest(file=path.name):
                saved = path.read_bytes()
                path.write_bytes(b"changed")
                with self.assertRaises(ValueError):
                    self.uninstall()
                self.assertEqual(path.read_bytes(), b"changed")
                self.assertTrue((self.client / deploy.MARKER_FILE).exists())
                path.write_bytes(saved)
        self.assertEqual(self.uninstall(), 0)
        self.assertEqual(dll.read_bytes(), b"original")
        self.assertFalse(backup.exists())
        self.assertFalse((self.client / deploy.MARKER_FILE).exists())
        self.assertEqual(self.uninstall(), 0)
        self.assertEqual(dll.read_bytes(), b"original")

    def test_first_install_failure_does_not_leave_an_orphan_backup(self):
        dll = self.client / "version.dll"
        dll.write_bytes(b"original")
        with patch.object(deploy, "replace_bytes", side_effect=PermissionError("locked")):
            with self.assertRaises(PermissionError):
                self.install()
        self.assertEqual(dll.read_bytes(), b"original")
        self.assertFalse((self.client / ("version.dll" + deploy.BACKUP_SUFFIX)).exists())
        self.install()
        self.assertEqual(self.uninstall(), 0)
        self.assertEqual(dll.read_bytes(), b"original")

    def test_changed_source_is_rejected_before_first_write(self):
        original = self.source
        self.update_source()
        self.source = original
        with patch.object(deploy, "replace_bytes", wraps=deploy.replace_bytes) as writes:
            with self.assertRaisesRegex(ValueError, "source"):
                self.install()
            writes.assert_not_called()
        self.assertFalse((self.client / "version.dll").exists())

    def test_redirected_deployment_directory_is_refused_before_writing(self):
        redirected = self.client / deploy.PROFILES_DIRECTORY / self.observed.client_version
        redirected.mkdir(parents=True)
        real_lstat = Path.lstat

        def lstat(path):
            if path == redirected:
                # Exercise the NTFS junction branch without creating links on a user's machine.
                from types import SimpleNamespace
                import stat
                return SimpleNamespace(st_mode=stat.S_IFDIR, st_file_attributes=stat.FILE_ATTRIBUTE_REPARSE_POINT)
            return real_lstat(path)

        with patch.object(Path, "lstat", lstat):
            with self.assertRaises(ValueError):
                self.install()
        self.assertEqual(list(redirected.iterdir()), [])
        self.assertFalse((self.client / "version.dll").exists())

    def update_source(self):
        symbols = json.loads(self.source.symbols_path.read_text())
        symbols["catalog_revision"] = "test-14"
        self.source.symbols_path.write_text(json.dumps(symbols))
        profile = json.loads(self.source.profile_path.read_text())
        profile["catalog_revision"] = "test-14"
        profile["symbols_sha256"] = deploy.sha256_file(self.source.symbols_path)
        self.source.profile_path.write_text(json.dumps(profile))
        self.source = deploy.validate_bundle(self.profiles, self.observed)
        self.dll.write_bytes(b"newer test DLL")

    def test_correct_secondary_folder_does_not_hide_stale_active_folder(self):
        alternative = self.client / "SingleWindowProfiles/1.2.3.4"
        alternative.mkdir(parents=True)
        for path in (self.source.profile_path, self.source.symbols_path):
            (alternative / path.name).write_bytes(path.read_bytes())
        canonical = self.client / deploy.PROFILES_DIRECTORY / "1.2.3.4"
        canonical.mkdir(parents=True)
        (canonical / "profile.json").write_text("{}")
        with self.assertRaises((ValueError, deploy.ProfileValidationError)):
            self.verify()
        self.install()
        self.assertEqual(self.verify().profile["catalog_revision"], "test-13")
        self.assertEqual((alternative / "profile.json").read_bytes(), self.source.profile_path.read_bytes())

    def test_detects_partial_copy_tampering_and_wrong_build(self):
        self.install()
        target = self.client / "version.dll"
        target.write_bytes(b"wrong build")
        with self.assertRaises(ValueError):
            self.verify()
        self.install()
        self.dll.write_bytes(b"other selected build")
        with self.assertRaisesRegex(ValueError, "selected build"):
            self.verify()
        target = self.client / deploy.PROFILES_DIRECTORY / "1.2.3.4/symbols.json"
        target.write_text("{}")
        with self.assertRaises(deploy.ProfileValidationError):
            self.verify()

    def test_repair_never_promotes_a_changed_managed_dll_to_restorable_backup(self):
        self.install()
        dll = self.client / "version.dll"
        dll.write_bytes(b"unexpected replacement")
        self.install()
        self.verify()
        self.assertEqual(self.uninstall(), 0)
        self.assertFalse(dll.exists())
        retained = self.client / "version.dll.single-window-unverified"
        self.assertEqual(retained.read_bytes(), b"unexpected replacement")
        self.install()
        dll.write_bytes(b"another replacement")
        with self.assertRaises(FileExistsError):
            self.install()
        self.assertEqual(retained.read_bytes(), b"unexpected replacement")
        self.assertEqual(dll.read_bytes(), b"another replacement")

    def test_status_rejects_source_changes_since_validation(self):
        self.install()
        self.source.symbols_path.write_bytes(b"{}")
        with self.assertRaisesRegex(ValueError, "source"):
            self.verify()

    def test_validation_identifies_the_failing_bundle_and_preserves_the_reason(self):
        self.install()
        installed = self.client / deploy.PROFILES_DIRECTORY / "1.2.3.4/symbols.json"
        for origin, target, check in (
            ("Installed", installed, self.verify),
            ("Source", self.source.symbols_path, lambda: deploy.validate_bundle(self.profiles, self.observed)),
        ):
            with self.subTest(origin=origin):
                target.write_text("{}")
                with self.assertRaises(deploy.ProfileValidationError) as error:
                    check()
                self.assertEqual(error.exception.code, "CATALOG_HASH_MISMATCH")
                self.assertIn(origin + " profile", error.exception.message)

    def test_failed_upgrade_restores_previous_set(self):
        self.install()
        files = [self.client / "version.dll", self.client / deploy.MARKER_FILE,
                 self.client / deploy.PROFILES_DIRECTORY / "1.2.3.4/profile.json",
                 self.client / deploy.PROFILES_DIRECTORY / "1.2.3.4/symbols.json"]
        previous = {p: p.read_bytes() for p in files}
        self.update_source()
        replace = deploy.replace_bytes

        def fail_locked_dll(path, data):
            if path.name == "version.dll":
                raise PermissionError("DLL is locked")
            replace(path, data)

        with patch.object(deploy, "replace_bytes", side_effect=fail_locked_dll):
            with self.assertRaises(PermissionError):
                self.install()
        self.assertEqual(previous, {p: p.read_bytes() for p in files})

    def test_outdated_but_valid_profile_requires_redeployment(self):
        self.install()
        self.update_source()
        with self.assertRaisesRegex(ValueError, "profiles differ"):
            self.verify()
        self.install()
        self.assertEqual(self.verify().profile["catalog_revision"], "test-14")

    def test_legacy_receipt_cannot_report_success(self):
        self.install()
        (self.client / deploy.MARKER_FILE).write_text("version=1.2.3.4\nsha256=old\n")
        with self.assertRaisesRegex(ValueError, "outdated"):
            self.verify()
        self.install()
        self.verify()

    def test_missing_build_leaves_installed_files_unchanged(self):
        self.install()
        receipt = (self.client / deploy.MARKER_FILE).read_bytes()
        self.dll.unlink()
        with self.assertRaises(FileNotFoundError):
            self.install()
        self.assertEqual(receipt, (self.client / deploy.MARKER_FILE).read_bytes())

    def test_override_and_running_game_are_rejected(self):
        with patch.dict(os.environ, {"SINGLE_WINDOW_PROFILES_ROOT": str(self.root / "other")}):
            with self.assertRaises(ValueError):
                self.install()
        with patch.object(deploy.subprocess, "run") as run, patch.object(deploy, "process_image_path") as image:
            run.return_value.stdout = '"Dofus.exe","123","Console","1","1 K"\n'
            image.return_value = self.client / "Dofus.exe"
            with self.assertRaises(ValueError):
                deploy.ensure_client_stopped(self.client)

    @unittest.skipUnless(os.name == "nt", "Windows system directory")
    def test_system_tools_share_the_same_absolute_directory(self):
        tasklist = deploy.windows_system_tool("tasklist.exe")
        recorder = deploy.windows_system_tool("wpr.exe")
        self.assertTrue(tasklist.is_absolute())
        self.assertEqual(tasklist.parent, recorder.parent)
        with self.assertRaises(ValueError):
            deploy.windows_system_tool("../tasklist.exe")

    def test_running_separate_client_does_not_block_installation(self):
        with patch.object(deploy.subprocess, "run") as run, patch.object(deploy, "process_image_path") as image:
            run.return_value.stdout = '"Dofus.exe","123","Console","1","1 K"\n'
            image.return_value = self.root / "shared-client/Dofus.exe"
            deploy.ensure_client_stopped(self.client)
            executable = Path(run.call_args.args[0][0])
            self.assertTrue(executable.is_absolute())
            self.assertEqual(executable.name.casefold(), "tasklist.exe")
            image.return_value = self.client / "Dofus.exe"
            with self.assertRaisesRegex(ValueError, "123"):
                deploy.ensure_client_stopped(self.client)

    def test_unreadable_process_path_is_reported(self):
        with patch.object(deploy.subprocess, "run") as run, patch.object(deploy, "process_image_path") as image:
            run.return_value.stdout = '"Dofus.exe","123","Console","1","1 K"\n'
            image.side_effect = PermissionError("Process path unavailable")
            with self.assertRaises(PermissionError):
                deploy.ensure_client_stopped(self.client)

    def test_installer_and_host_agree_on_default_directory(self):
        source = (ROOT / "Experiments/SingleWindowHost/VersionProxy.cpp").read_text(encoding="utf-8")
        directory = re.search(r'return client_root / L"([^"]+)";', source)
        self.assertIsNotNone(directory)
        self.assertEqual(directory.group(1), deploy.PROFILES_DIRECTORY)

    def test_cli_requires_explicit_build(self):
        with contextlib.redirect_stderr(io.StringIO()):
            with self.assertRaises(SystemExit) as result:
                deploy.main(["install"])
        self.assertEqual(result.exception.code, 2)


if __name__ == "__main__":
    unittest.main()
