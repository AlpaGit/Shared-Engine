"""Stage or remove the experimental single-window version.dll host in the installed Dofus folder.

Pure Python standard library. Never launches Dofus or terminates running processes.
Backs up any pre-existing version.dll before staging and verifies it before restoration.
"""

from __future__ import annotations

import argparse
import csv
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

SCRIPT_DIR = Path(__file__).resolve().parent
SINGLE_WINDOW_ROOT = SCRIPT_DIR.parent.parent
BACKUP_SUFFIX = ".single-window-backup"
UNVERIFIED_SUFFIX = ".single-window-unverified"
MARKER_FILE = ".single-window-host-installed"
PROFILES_DIRECTORY = "single-window-profiles"
MAX_RECEIPT_BYTES = 64 * 1024

sys.path.insert(0, str(SINGLE_WINDOW_ROOT / "Tools"))
sys.path.insert(0, str(SINGLE_WINDOW_ROOT / "Tools" / "Profiles"))
from executable_paths import windows_system_tool  # noqa: E402
from profile_validator import (  # noqa: E402
    ObservedClient,
    MANDATORY_CAPABILITIES,
    SHA256_RE,
    VERSION_RE,
    ProfileValidationError,
    ValidatedProfileBundle,
    check_local_entry,
    compute_bytes_sha256,
    compute_file_sha256 as sha256_file,
    discover_and_validate_profile,
    parse_json_strict,
    read_bounded_json_bytes,
    read_installed_client_metadata,
    resolve_installed_client_root,
    validate_schemas_directory,
    verify_symbols_in_metadata_binary,
)


def deployment_files(client_root: Path) -> tuple[Path, Path, Path]:
    dll = client_root / "version.dll"
    marker = client_root / MARKER_FILE
    backup = client_root / f"version.dll{BACKUP_SUFFIX}"
    for path in (dll, marker, backup):
        check_local_entry(path)
    return dll, marker, backup


def profiles_destination(client_root: Path) -> Path:
    canonical = client_root / PROFILES_DIRECTORY
    check_local_entry(canonical, directory=True)
    override = os.environ.get("SINGLE_WINDOW_PROFILES_ROOT")
    if override and Path(override).resolve() != canonical.resolve():
        raise ValueError("SINGLE_WINDOW_PROFILES_ROOT overrides the deployed folder. Remove this override before deployment.")
    return canonical


def process_image_path(process_id: int) -> Path | None:
    import ctypes
    from ctypes import wintypes

    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    kernel.OpenProcess.restype = wintypes.HANDLE
    kernel.QueryFullProcessImageNameW.argtypes = [
        wintypes.HANDLE, wintypes.DWORD, wintypes.LPWSTR, ctypes.POINTER(wintypes.DWORD),
    ]
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    handle = kernel.OpenProcess(0x1000, False, process_id)
    if not handle:
        error = ctypes.get_last_error()
        if error == 87:  # The process exited after enumeration.
            return None
        raise ctypes.WinError(error)
    try:
        buffer = ctypes.create_unicode_buffer(32768)
        length = wintypes.DWORD(len(buffer))
        if not kernel.QueryFullProcessImageNameW(handle, 0, buffer, ctypes.byref(length)):
            raise ctypes.WinError(ctypes.get_last_error())
        return Path(buffer.value)
    finally:
        kernel.CloseHandle(handle)


def ensure_client_stopped(client_root: Path) -> None:
    result = subprocess.run(
        [str(windows_system_tool("tasklist.exe")), "/FO", "CSV", "/NH", "/FI", "IMAGENAME eq Dofus.exe"],
        capture_output=True, text=True, check=True, timeout=15,
    )
    for row in csv.reader(result.stdout.splitlines()):
        if not row or row[0].lower() != "dofus.exe":
            continue
        process_id = int(row[1])
        image = process_image_path(process_id)
        if image is not None and image.parent.resolve() == client_root.resolve():
            raise ValueError(f"Close Dofus PID {process_id} using {client_root} before changing the deployment. "
                             "No process has been stopped.")


def replace_bytes(path: Path, data: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = None
    try:
        with tempfile.NamedTemporaryFile(dir=path.parent, prefix=path.name + ".", suffix=".tmp", delete=False) as stream:
            temporary = Path(stream.name)
            stream.write(data)
        os.replace(temporary, path)
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)


def validate_bundle(root: Path, observed: ObservedClient, *, installed: bool = False) -> ValidatedProfileBundle:
    try:
        return discover_and_validate_profile(
            root, observed,
            required_mandatory=MANDATORY_CAPABILITIES + ("SessionObservation", "SecondaryCompositorIsolation"),
        )
    except ProfileValidationError as exc:
        # A stale installation can fail validation before the two catalogs are compared.
        origin = "Installed" if installed else "Source"
        raise ProfileValidationError(exc.code, f"{origin} profile: {exc.message}") from exc


def deployment_receipt(dll: Path, bundle: ValidatedProfileBundle, backup_sha256: str | None) -> dict:
    return {
        "schema_version": 2,
        "client_version": bundle.profile["client_version"],
        "catalog_revision": bundle.profile["catalog_revision"],
        "profiles_directory": PROFILES_DIRECTORY,
        "dll_sha256": sha256_file(dll),
        "profile_sha256": bundle.profile_sha256,
        "symbols_sha256": bundle.profile["symbols_sha256"],
        "backup_sha256": backup_sha256,
    }


def parse_receipt(raw: bytes) -> dict:
    try:
        receipt = parse_json_strict(raw, MARKER_FILE)
    except ProfileValidationError as exc:
        raise ValueError("Deployment receipt is absent or outdated.") from exc
    if not isinstance(receipt, dict) or type(receipt.get("schema_version")) is not int:
        raise ValueError("Invalid deployment receipt schema.")
    # Older receipts contain no evidence for a backup. Never infer its ownership from the name.
    if receipt["schema_version"] == 1 and "backup_sha256" not in receipt:
        receipt.update(schema_version=2, backup_sha256=None)
    keys = {"schema_version", "client_version", "catalog_revision", "profiles_directory",
            "dll_sha256", "profile_sha256", "symbols_sha256", "backup_sha256"}
    if (set(receipt) != keys or receipt["schema_version"] != 2
            or receipt["profiles_directory"] != PROFILES_DIRECTORY
            or not isinstance(receipt["client_version"], str) or not VERSION_RE.fullmatch(receipt["client_version"])
            or not isinstance(receipt["catalog_revision"], str) or not receipt["catalog_revision"]):
        raise ValueError("Invalid deployment receipt fields.")
    for key in ("dll_sha256", "profile_sha256", "symbols_sha256", "backup_sha256"):
        if key == "backup_sha256" and receipt[key] is None:
            continue
        if not isinstance(receipt[key], str) or not SHA256_RE.fullmatch(receipt[key]):
            raise ValueError("Invalid deployment receipt digest.")
    return receipt


def verify_backup(backup: Path, receipt: dict | None) -> str | None:
    expected = receipt["backup_sha256"] if receipt else None
    actual = sha256_file(backup) if check_local_entry(backup) else None
    if actual != expected:
        raise ValueError("Backup is missing, unrecorded or changed. Existing files were retained.")
    return actual


def read_validated_source(source: ValidatedProfileBundle) -> tuple[bytes, bytes]:
    # Metadata checks may run between bundle validation and the first write.
    check_local_entry(source.profile_path.parent, directory=True)
    check_local_entry(source.profile_path)
    check_local_entry(source.symbols_path)
    profile = read_bounded_json_bytes(source.profile_path)
    symbols = read_bounded_json_bytes(source.symbols_path)
    if (compute_bytes_sha256(profile) != source.profile_sha256 or
            compute_bytes_sha256(symbols) != source.profile["symbols_sha256"]):
        raise ValueError("Selected source changed since validation. Run validation again.")
    return profile, symbols


def verify_deployment(client_root: Path, source: ValidatedProfileBundle, observed: ObservedClient,
                      built_dll: Path | None = None) -> ValidatedProfileBundle:
    dll, marker, backup = deployment_files(client_root)
    installed = validate_bundle(profiles_destination(client_root), observed, installed=True)
    read_validated_source(source)
    if (installed.profile_sha256 != source.profile_sha256 or
            installed.profile["symbols_sha256"] != source.profile["symbols_sha256"]):
        raise ValueError("Installed profiles differ from the selected source. Run install with the intended build directory.")
    if not marker.is_file():
        raise ValueError("Deployment receipt is absent or outdated.")
    receipt = parse_receipt(read_bounded_json_bytes(marker, MAX_RECEIPT_BYTES))
    if receipt != deployment_receipt(dll, installed, verify_backup(backup, receipt)):
        raise ValueError("Deployment receipt does not match the installed DLL and profiles. Reinstall the complete set.")
    if built_dll is not None and sha256_file(built_dll) != receipt["dll_sha256"]:
        raise ValueError("Installed version.dll differs from the selected build.")
    return installed


def install(client_root: Path, source: ValidatedProfileBundle, observed: ObservedClient, built_dll: Path) -> None:
    destination = profiles_destination(client_root) / source.profile["client_version"]
    check_local_entry(destination, directory=True)
    dll, marker, backup = deployment_files(client_root)
    profile, symbols = read_validated_source(source)
    # Read and validate everything before changing the installed set. The receipt
    # is committed last so interruption cannot be reported as a valid deployment.
    files = {
        destination / source.symbols_path.name: symbols,
        destination / "profile.json": profile,
        dll: built_dll.read_bytes(),
    }
    previous: dict[Path, bytes | None] = {path: None for path in (*files, marker)}
    for path in files:
        if check_local_entry(path):
            previous[path] = path.read_bytes() if path == dll else read_bounded_json_bytes(path)
    receipt = None
    if marker.exists():
        previous[marker] = read_bounded_json_bytes(marker, MAX_RECEIPT_BYTES)
        try:
            receipt = parse_receipt(previous[marker])
        except ValueError:
            # Repair a legacy marker only if the selected build is already in place.
            if previous[dll] != files[dll]:
                raise
    backup_sha256 = verify_backup(backup, receipt)
    existing = previous[dll]
    preserve_as = None
    if existing is not None:
        if previous[marker] is None:
            preserve_as = backup
        elif receipt is not None and compute_bytes_sha256(existing) != receipt["dll_sha256"]:
            # A changed managed DLL is never a candidate for automatic restoration.
            preserve_as = client_root / f"version.dll{UNVERIFIED_SUFFIX}"
    changed = []
    try:
        if preserve_as is not None and existing is not None:
            with preserve_as.open("xb") as stream:
                previous[preserve_as] = None
                changed.append(preserve_as)
                stream.write(existing)
            digest = compute_bytes_sha256(existing)
            if sha256_file(preserve_as) != digest:
                raise ValueError("Failed to verify the retained DLL.")
            if preserve_as == backup:
                backup_sha256 = digest
        for path, data in files.items():
            replace_bytes(path, data)
            changed.append(path)
        installed = validate_bundle(profiles_destination(client_root), observed, installed=True)
        record = deployment_receipt(dll, installed, backup_sha256)
        replace_bytes(marker, (json.dumps(record, indent=2) + "\n").encode())
        changed.append(marker)
        verify_deployment(client_root, source, observed, built_dll)
    except Exception:
        for path in reversed(changed):
            if previous[path] is None:
                path.unlink(missing_ok=True)
            else:
                replace_bytes(path, previous[path])
        raise
    if preserve_as is not None and preserve_as != backup:
        print(f"WARN: Changed DLL retained as {preserve_as.name}. It will not be restored.", file=sys.stderr)


def uninstall(client_root: Path) -> None:
    dll, marker, backup = deployment_files(client_root)
    if not marker.exists():
        verify_backup(backup, None)
        return
    marker_bytes = read_bounded_json_bytes(marker, MAX_RECEIPT_BYTES)
    receipt = parse_receipt(marker_bytes)
    backup_sha256 = verify_backup(backup, receipt)
    current = dll.read_bytes() if dll.is_file() else None
    if current is None or compute_bytes_sha256(current) != receipt["dll_sha256"]:
        raise ValueError("Installed DLL is missing or changed. Refusing to remove it.")
    if backup_sha256 is None:
        dll.unlink()
    else:
        original = backup.read_bytes()
        if compute_bytes_sha256(original) != backup_sha256:
            raise ValueError("Backup changed during restoration.")
        replace_bytes(dll, original)
    try:
        marker.unlink()
        if backup_sha256 is not None:
            backup.unlink()
    except OSError:
        replace_bytes(dll, current)
        if not marker.exists():
            replace_bytes(marker, marker_bytes)
        raise


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Stage or remove the single-window version.dll host.")
    parser.add_argument("action", choices=("status", "install", "uninstall"))
    parser.add_argument("--build-dir", type=Path, help="Explicit CMake build directory containing Release/ or Debug/.")
    parser.add_argument("--build-config", choices=("Release", "Debug"), default="Release")
    parser.add_argument("--profiles-root", type=Path, default=SINGLE_WINDOW_ROOT / "Profiles" / "Local")
    parser.add_argument("--schemas-dir", type=Path, default=SINGLE_WINDOW_ROOT / "Profiles" / "Schemas")
    args = parser.parse_args(argv)
    if args.action == "install" and args.build_dir is None:
        parser.error("install requires --build-dir to prevent deploying an older default build")

    client_root = resolve_installed_client_root()
    dst_dll = client_root / "version.dll"
    dst_profiles = profiles_destination(client_root)

    if args.action == "uninstall":
        ensure_client_stopped(client_root)
        uninstall(client_root)
        print("PASS: Single-window host uninstalled. Profiles and logs were retained.")
        return 0

    validate_schemas_directory(args.schemas_dir)
    meta = read_installed_client_metadata(client_root)
    observed = ObservedClient(
        client_version=meta["client_version"],
        engine_version=meta["engine_version"],
        assembly_sha256=meta["assembly_sha256"],
        metadata_sha256=meta["metadata_sha256"],
        unity_player_sha256=meta["unity_player_sha256"],
    )
    source = validate_bundle(args.profiles_root, observed)
    built_dll = args.build_dir / args.build_config / "version.dll" if args.build_dir else None
    if args.action == "install":
        ensure_client_stopped(client_root)
        metadata = client_root / "Dofus_Data/il2cpp_data/Metadata/global-metadata.dat"
        _, missing = verify_symbols_in_metadata_binary(metadata, source.symbols)
        if missing:
            raise ValueError(f"Required metadata entries are missing: {missing}")
        install(client_root, source, observed, built_dll)
    installed = verify_deployment(client_root, source, observed, built_dll)
    print(f"PASS: Deployment verified, revision={installed.profile['catalog_revision']}.")
    print(f"Profiles used by default: {dst_profiles}")
    print(f"DLL SHA-256: {sha256_file(dst_dll)}")
    print("Static deployment check only. In-game behavior has not been validated.")
    if (client_root / "SingleWindowProfiles").exists():
        print("SingleWindowProfiles is not used by default and was left untouched.")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, ValueError, ProfileValidationError, subprocess.SubprocessError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        raise SystemExit(1) from exc
