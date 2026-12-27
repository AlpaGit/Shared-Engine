"""Opt-in SW-03 C2 live single-session control probe runner (Windows x64).

Pure Python standard library. Never launches Dofus automatically.
Attaches single_window_sw03_trial.dll via sw03_external_loader.exe in C2LiveProbe
mode on an explicitly targeted Dofus.exe PID to verify live:
  - Resolution of all 43 sw-03-rev-7 symbols (object + control + discovery bindings)
  - Live 9-object discovery from GameCompositor
  - Strong IL2CPP GC-handle rooting via DofusSessionController::StageDelegatedSession
  - Live HostLifetime::OpenSession / IsTransportConnected / SaveAllOptionsManager(false)
  - Optional full DisconnectAsync + async drainage without closing Unity (full_close_and_drain)
"""

from __future__ import annotations

import argparse
import ctypes
from ctypes import wintypes
from datetime import datetime, timezone
import json
from pathlib import Path
import shutil
import subprocess
import sys
import time
import uuid

SCRIPT_DIR = Path(__file__).resolve().parent
SINGLE_WINDOW_ROOT = SCRIPT_DIR.parent.parent
DEFAULT_BUILD_DIR = SINGLE_WINDOW_ROOT / "build" / "live-trial"
DEFAULT_OUTPUT_ROOT = SINGLE_WINDOW_ROOT / "build" / "c2-live-trial"

sys.path.insert(0, str(SINGLE_WINDOW_ROOT / "Tools" / "Profiles"))
from profile_validator import (  # noqa: E402
    ObservedClient,
    discover_and_validate_profile,
    read_installed_client_metadata,
    read_local_json_object,
    resolve_installed_client_root,
    validate_schemas_directory,
    verify_symbols_in_metadata_binary,
)


def main() -> int:
    parser = argparse.ArgumentParser(description="Run an authorized C2 live single-session probe on Dofus 3.")
    parser.add_argument("--pid", type=int, required=True, help="Explicit running Dofus.exe PID.")
    parser.add_argument(
        "--action",
        choices=("verify_save_only", "full_close_and_drain", "verify_projection_only"),
        default="verify_save_only",
        help="verify_save_only roots, publishes, saves options, probes Unity projection, and unroots without disconnecting; "
             "full_close_and_drain also invokes DisconnectAsync and polls to physical closure; "
             "verify_projection_only probes Unity Camera/UIDocument/Scene isolation without disconnecting.",
    )
    parser.add_argument("--duration-seconds", type=int, default=8, help="Observation window before detach.")
    parser.add_argument("--build-dir", type=Path, default=DEFAULT_BUILD_DIR)
    parser.add_argument("--build-config", choices=("Release", "Debug"), default="Release")
    parser.add_argument("--profiles-root", type=Path, default=SINGLE_WINDOW_ROOT / "Profiles" / "Local")
    parser.add_argument("--schemas-dir", type=Path, default=SINGLE_WINDOW_ROOT / "Profiles" / "Schemas")
    parser.add_argument("--output-root", type=Path, default=DEFAULT_OUTPUT_ROOT)
    args = parser.parse_args()

    if sys.platform != "win32":
        print("FAIL: C2 live probe requires Windows x64.", file=sys.stderr)
        return 2

    validate_schemas_directory(args.schemas_dir)
    client_root = resolve_installed_client_root()
    meta = read_installed_client_metadata(client_root)
    observed = ObservedClient(
        client_version=meta["client_version"],
        engine_version=meta["engine_version"],
        assembly_sha256=meta["assembly_sha256"],
        metadata_sha256=meta["metadata_sha256"],
        unity_player_sha256=meta["unity_player_sha256"],
    )
    bundle = discover_and_validate_profile(args.profiles_root, observed)
    metadata_path = client_root / "Dofus_Data/il2cpp_data/Metadata/global-metadata.dat"
    _, missing_syms = verify_symbols_in_metadata_binary(metadata_path, bundle.symbols)
    if missing_syms:
        print(f"FAIL: Missing metadata symbols: {missing_syms}", file=sys.stderr)
        return 3

    dll_candidates = (
        args.build_dir / args.build_config / "single_window_sw03_trial.dll",
        args.build_dir / "Experiments" / "NativeTrial" / args.build_config / "single_window_sw03_trial.dll",
    )
    dll_path = next((p for p in dll_candidates if p.is_file()), dll_candidates[0])
    loader_path = args.build_dir / args.build_config / "sw03_external_loader.exe"
    if not dll_path.is_file() or not loader_path.is_file():
        print(f"FAIL: Missing build outputs ({dll_path} / {loader_path}).", file=sys.stderr)
        return 4

    run_id = f"{datetime.now(timezone.utc).strftime('%Y%m%dT%H%M%SZ')}_c2_{args.action}_{uuid.uuid4().hex[:6]}"
    run_dir = args.output_root / run_id
    run_dir.mkdir(parents=True, exist_ok=True)

    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel32.CreateEventW.argtypes = [wintypes.LPVOID, wintypes.BOOL, wintypes.BOOL, wintypes.LPCWSTR]
    kernel32.CreateEventW.restype = wintypes.HANDLE
    kernel32.SetEvent.argtypes = [wintypes.HANDLE]
    kernel32.SetEvent.restype = wintypes.BOOL
    kernel32.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
    kernel32.WaitForSingleObject.restype = wintypes.DWORD
    kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
    kernel32.CloseHandle.restype = wintypes.BOOL

    token = uuid.uuid4().hex
    stop_name = f"Local\\SingleWindowC2Stop_{token}"
    done_name = f"Local\\SingleWindowC2Done_{token}"
    stop_event = kernel32.CreateEventW(None, True, False, stop_name)
    done_event = kernel32.CreateEventW(None, True, False, done_name)
    try:
        summary_path = run_dir / "summary.json"
        params_path = run_dir / "attach_params.json"
        params = {
            "profiles_root": str(args.profiles_root.resolve()),
            "summary_output_path": str(summary_path.resolve()),
            "game_assembly_module_name": "GameAssembly.dll",
            "client_version": meta["client_version"],
            "engine_version": meta["engine_version"],
            "assembly_sha256": meta["assembly_sha256"],
            "metadata_sha256": meta["metadata_sha256"],
            "unity_player_sha256": meta["unity_player_sha256"],
            "profile_provenance": bundle.profile["provenance"],
            "enable_process_counters": True,
            "defer_host_init_to_engine_thread": True,
            "warmup_seconds": 0,
            "stop_event_name": stop_name,
            "done_event_name": done_name,
            "c2_trial_action": args.action,
        }
        params_path.write_text(json.dumps(params, indent=2) + "\n", encoding="utf-8")

        # Stage a unique per-run DLL copy so the build output is never locked by Dofus.exe
        # and Windows LoadLibraryW never reuses an earlier cached module with the same basename.
        staged_dll_path = run_dir / f"sw03_trial_{run_id}.dll"
        shutil.copy2(dll_path, staged_dll_path)

        print(f"[c2-live] Attaching {args.action} probe to PID {args.pid}...")
        proc = subprocess.run(
            [
                str(loader_path),
                "--pid",
                str(args.pid),
                "--dll",
                str(staged_dll_path.resolve()),
                "--params",
                str(params_path.resolve()),
            ],
            capture_output=True,
            text=True,
        )
        if proc.stdout:
            print(proc.stdout.strip())
        if proc.stderr:
            print(proc.stderr.strip(), file=sys.stderr)
        if proc.returncode != 0:
            print(f"FAIL: External loader exited with code {proc.returncode}.", file=sys.stderr)
            return proc.returncode

        print(f"[c2-live] Running live probe for {args.duration_seconds} s...")
        time.sleep(max(1, args.duration_seconds))
        print("[c2-live] Signaling clean detach on Unity main thread...")
        kernel32.SetEvent(stop_event)
        wait_res = kernel32.WaitForSingleObject(done_event, 15000)
        if wait_res != 0:
            print(f"WARN: Detach completion wait returned {wait_res}.", file=sys.stderr)

        if not summary_path.is_file():
            print(f"FAIL: Missing summary output: {summary_path}", file=sys.stderr)
            return 5

        try:
            summary = read_local_json_object(summary_path)
        except (OSError, ValueError):
            print("FAIL: Invalid or unreadable trial summary.", file=sys.stderr)
            return 5
        print(f"\nSummary written to: {summary_path}")
        if "c2_live_probe" in summary:
            print("c2_live_probe:")
            print(json.dumps(summary.get("c2_live_probe"), indent=2))
        if "unity_projection_probe" in summary:
            print("unity_projection_probe:")
            print(json.dumps(summary.get("unity_projection_probe"), indent=2))
        print(
            f"sessions_opened={summary.get('sessions_opened')} "
            f"sessions_closed={summary.get('sessions_closed')} "
            f"session_control_supported={summary.get('session_control_supported')} "
            f"frames={summary.get('logical_frames')} "
            f"mt={summary.get('main_thread_identity_status')}/{summary.get('main_thread_proof_source')}"
        )
        return 0
    finally:
        if stop_event:
            kernel32.CloseHandle(stop_event)
        if done_event:
            kernel32.CloseHandle(done_event)


if __name__ == "__main__":
    raise SystemExit(main())
