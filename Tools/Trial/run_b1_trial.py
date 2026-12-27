"""SW-03 B1 single-account local trial orchestrator and comparator (Windows x64).

Pure Python standard library. Never launches Dofus automatically: the user starts
the real Dofus 3 client manually and connects a single account before invoking
either --mode off (baseline without DLL) or --mode lightweight (with the separate
external PoC loader attaching single_window_sw03_trial.dll in observation-only mode).

All outputs are anonymous JSON files written under build/validation/single-window/b1-trial/
(outside Git).
"""

from __future__ import annotations

import argparse
import ctypes
from ctypes import wintypes
from datetime import datetime, timezone
import json
import math
import os
from pathlib import Path
import platform
import subprocess
import sys
import time
from typing import Any, Dict, List, Optional, Sequence
import uuid

SCRIPT_DIR = Path(__file__).resolve().parent
SINGLE_WINDOW_ROOT = SCRIPT_DIR.parent.parent
DEFAULT_BUILD_DIR = SINGLE_WINDOW_ROOT / "build" / "single-window"
DEFAULT_OUTPUT_ROOT = DEFAULT_BUILD_DIR / "b1-trial"

sys.path.insert(0, str(SINGLE_WINDOW_ROOT / "Tools"))
sys.path.insert(0, str(SINGLE_WINDOW_ROOT / "Tools" / "Profiles"))
from executable_paths import windows_system_tool  # noqa: E402
from profile_validator import (  # noqa: E402
    ObservedClient,
    ProfileValidationError,
    discover_and_validate_profile,
    read_installed_client_metadata,
    read_local_json_object,
    resolve_installed_client_root,
    validate_schemas_directory,
    verify_symbols_in_metadata_binary,
)


def ceil_quantile(values: Sequence[float], p: float) -> Optional[float]:
    if not values:
        return None
    ordered = sorted(values)
    idx = max(1, min(len(ordered), int(math.ceil(p * len(ordered)))))
    return ordered[idx - 1]


def summarize_series(values: Sequence[float]) -> Dict[str, Any]:
    if not values:
        return {
            "count": 0,
            "mean": None,
            "p50": None,
            "p95": None,
            "p99": None,
            "max": None,
        }
    return {
        "count": len(values),
        "mean": round(sum(values) / len(values), 4),
        "p50": round(ceil_quantile(values, 0.50) or 0.0, 4),
        "p95": round(ceil_quantile(values, 0.95) or 0.0, 4),
        "p99": round(ceil_quantile(values, 0.99) or 0.0, 4),
        "max": round(max(values), 4),
    }


if sys.platform == "win32":
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    psapi = ctypes.WinDLL("psapi", use_last_error=True)

    TH32CS_SNAPPROCESS = 0x00000002
    PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
    PROCESS_VM_READ = 0x0010
    WAIT_OBJECT_0 = 0x00000000

    class PROCESSENTRY32W(ctypes.Structure):
        _fields_ = [
            ("dwSize", wintypes.DWORD),
            ("cntUsage", wintypes.DWORD),
            ("th32ProcessID", wintypes.DWORD),
            ("th32DefaultHeapID", ctypes.POINTER(ctypes.c_ulong)),
            ("th32ModuleID", wintypes.DWORD),
            ("cntThreads", wintypes.DWORD),
            ("th32ParentProcessID", wintypes.DWORD),
            ("pcPriClassBase", wintypes.LONG),
            ("dwFlags", wintypes.DWORD),
            ("szExeFile", wintypes.WCHAR * 260),
        ]

    class FILETIME(ctypes.Structure):
        _fields_ = [("dwLowDateTime", wintypes.DWORD), ("dwHighDateTime", wintypes.DWORD)]

    class PROCESS_MEMORY_COUNTERS_EX(ctypes.Structure):
        _fields_ = [
            ("cb", wintypes.DWORD),
            ("PageFaultCount", wintypes.DWORD),
            ("PeakWorkingSetSize", ctypes.c_size_t),
            ("WorkingSetSize", ctypes.c_size_t),
            ("QuotaPeakPagedPoolUsage", ctypes.c_size_t),
            ("QuotaPagedPoolUsage", ctypes.c_size_t),
            ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t),
            ("QuotaNonPagedPoolUsage", ctypes.c_size_t),
            ("PagefileUsage", ctypes.c_size_t),
            ("PeakPagefileUsage", ctypes.c_size_t),
            ("PrivateUsage", ctypes.c_size_t),
        ]

    kernel32.CreateToolhelp32Snapshot.argtypes = [wintypes.DWORD, wintypes.DWORD]
    kernel32.CreateToolhelp32Snapshot.restype = wintypes.HANDLE
    kernel32.Process32FirstW.argtypes = [wintypes.HANDLE, ctypes.POINTER(PROCESSENTRY32W)]
    kernel32.Process32FirstW.restype = wintypes.BOOL
    kernel32.Process32NextW.argtypes = [wintypes.HANDLE, ctypes.POINTER(PROCESSENTRY32W)]
    kernel32.Process32NextW.restype = wintypes.BOOL
    kernel32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    kernel32.OpenProcess.restype = wintypes.HANDLE
    kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
    kernel32.CloseHandle.restype = wintypes.BOOL
    kernel32.GetProcessTimes.argtypes = [
        wintypes.HANDLE,
        ctypes.POINTER(FILETIME),
        ctypes.POINTER(FILETIME),
        ctypes.POINTER(FILETIME),
        ctypes.POINTER(FILETIME),
    ]
    kernel32.GetProcessTimes.restype = wintypes.BOOL
    psapi.GetProcessMemoryInfo.argtypes = [
        wintypes.HANDLE,
        ctypes.POINTER(PROCESS_MEMORY_COUNTERS_EX),
        wintypes.DWORD,
    ]
    psapi.GetProcessMemoryInfo.restype = wintypes.BOOL
    kernel32.CreateEventW.argtypes = [wintypes.LPVOID, wintypes.BOOL, wintypes.BOOL, wintypes.LPCWSTR]
    kernel32.CreateEventW.restype = wintypes.HANDLE
    kernel32.SetEvent.argtypes = [wintypes.HANDLE]
    kernel32.SetEvent.restype = wintypes.BOOL
    kernel32.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
    kernel32.WaitForSingleObject.restype = wintypes.DWORD

    def find_pids_by_name(exe_name: str) -> List[int]:
        snap = kernel32.CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)
        if not snap or snap == wintypes.HANDLE(-1).value:
            raise OSError("CreateToolhelp32Snapshot failed.")
        try:
            entry = PROCESSENTRY32W()
            entry.dwSize = ctypes.sizeof(PROCESSENTRY32W)
            pids: List[int] = []
            if kernel32.Process32FirstW(snap, ctypes.byref(entry)):
                while True:
                    if entry.szExeFile.lower() == exe_name.lower():
                        pids.append(int(entry.th32ProcessID))
                    if not kernel32.Process32NextW(snap, ctypes.byref(entry)):
                        break
            return pids
        finally:
            kernel32.CloseHandle(snap)

    def _ft_to_seconds(ft: FILETIME) -> float:
        ticks = (int(ft.dwHighDateTime) << 32) | int(ft.dwLowDateTime)
        return ticks * 1e-7

    def sample_process_once(handle: int) -> Optional[Dict[str, float]]:
        ct, et, kt, ut = FILETIME(), FILETIME(), FILETIME(), FILETIME()
        if not kernel32.GetProcessTimes(
            handle, ctypes.byref(ct), ctypes.byref(et), ctypes.byref(kt), ctypes.byref(ut)
        ):
            return None
        pmc = PROCESS_MEMORY_COUNTERS_EX()
        pmc.cb = ctypes.sizeof(PROCESS_MEMORY_COUNTERS_EX)
        if not psapi.GetProcessMemoryInfo(handle, ctypes.byref(pmc), pmc.cb):
            return None
        return {
            "cpu_total_s": _ft_to_seconds(kt) + _ft_to_seconds(ut),
            "private_mib": pmc.PrivateUsage / (1024.0 * 1024.0),
            "working_set_mib": pmc.WorkingSetSize / (1024.0 * 1024.0),
            "page_faults": float(pmc.PageFaultCount),
        }

    def collect_external_counters(pid: int, duration_seconds: int) -> Dict[str, Any]:
        handle = kernel32.OpenProcess(
            PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, False, pid
        )
        if not handle:
            raise OSError(f"OpenProcess failed for PID {pid} (err={ctypes.get_last_error()}).")
        try:
            cpu_ms_per_s: List[float] = []
            private_mib: List[float] = []
            working_set_mib: List[float] = []
            dropped_ticks = 0
            process_exited_early = False

            prev = sample_process_once(handle)
            prev_t = time.perf_counter()
            if prev is None:
                raise OSError("Initial external counter sample failed; target process may have exited.")

            start_t = prev_t
            next_tick = start_t + 1.0
            end_t = start_t + float(duration_seconds)
            while True:
                now = time.perf_counter()
                if now >= end_t:
                    break
                sleep_for = min(next_tick - now, end_t - now)
                if sleep_for > 0:
                    time.sleep(sleep_for)
                curr_t = time.perf_counter()
                curr = sample_process_once(handle)
                if curr is None:
                    process_exited_early = True
                    dropped_ticks += 1
                    break
                dt = curr_t - prev_t
                if dt > 0.0:
                    dcpu_ms = max(0.0, (curr["cpu_total_s"] - prev["cpu_total_s"]) * 1000.0)
                    cpu_ms_per_s.append(dcpu_ms / dt)
                private_mib.append(curr["private_mib"])
                working_set_mib.append(curr["working_set_mib"])
                prev = curr
                prev_t = curr_t
                next_tick += 1.0

            logical_cores = os.cpu_count() or 1
            return {
                "duration_seconds_requested": duration_seconds,
                "duration_seconds_actual": round(time.perf_counter() - start_t, 3),
                "logical_cores": logical_cores,
                "process_exited_early": process_exited_early,
                "dropped_ticks": dropped_ticks,
                "cpu_ms_per_s": summarize_series(cpu_ms_per_s),
                "private_mib": summarize_series(private_mib),
                "working_set_mib": summarize_series(working_set_mib),
                "raw_cpu_ms_per_s": [round(v, 3) for v in cpu_ms_per_s],
            }
        finally:
            kernel32.CloseHandle(handle)


def resolve_target_pid(explicit_pid: Optional[int], exe_name: str) -> int:
    if sys.platform != "win32":
        raise RuntimeError("Live B1 trial collection requires Windows x64.")
    pids = find_pids_by_name(exe_name)
    if explicit_pid is not None:
        if explicit_pid not in pids:
            raise RuntimeError(f"Explicit PID {explicit_pid} is not a running {exe_name} process (found: {pids}).")
        return explicit_pid
    if len(pids) != 1:
        raise RuntimeError(
            f"Expected exactly 1 running {exe_name} process for single-account B1 trial, found {len(pids)}: {pids}. "
            "Start Dofus manually and log in with 1 account first."
        )
    return pids[0]


def write_json(path: Path, payload: Dict[str, Any]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")


def _valid_duration(value: Any) -> bool:
    return type(value) in (float, int) and 0 <= value <= sys.float_info.max


def _validate_external_run(ext: Dict[str, Any], label: str) -> List[str]:
    errors: List[str] = []
    if ext.get("process_exited_early") is not False:
        errors.append(f"{label}: target process exited before measurement window completed")
    requested = ext.get("duration_seconds_requested")
    actual = ext.get("duration_seconds_actual")
    if (type(requested) is not int or not _valid_duration(requested) or requested == 0
            or not _valid_duration(actual) or actual == 0 or actual > sys.float_info.max / 1000):
        errors.append(f"{label}: invalid measurement duration")
    elif actual < requested * 0.95:
        errors.append(f"{label}: truncated measurement ({actual:.1f}s < 95% of {requested:.1f}s)")
    if type(ext.get("dropped_ticks")) is not int or ext["dropped_ticks"] != 0:
        errors.append(f"{label}: invalid or dropped external samples")
    cpu_stats = ext.get("cpu_ms_per_s")
    if (not isinstance(cpu_stats, dict) or type(cpu_stats.get("count")) is not int
            or cpu_stats["count"] != requested or not _valid_duration(cpu_stats.get("p95"))
            or not _valid_duration(cpu_stats.get("mean"))):
        errors.append(f"{label}: expected one external CPU sample per requested second and a finite p95")
    memory = ext.get("private_mib")
    if not isinstance(memory, dict) or not _valid_duration(memory.get("mean")):
        errors.append(f"{label}: invalid private memory measurement")
    return errors


def _validate_summary(summary: Dict[str, Any], light_ext: Dict[str, Any]) -> List[str]:
    errors: List[str] = []
    mt_status = summary.get("main_thread_identity_status")
    if mt_status != "verified":
        errors.append(f"lightweight: main_thread_identity_status is '{mt_status}' (expected 'verified')")
    mt_proof = summary.get("main_thread_proof_source")
    if mt_proof is not None and mt_proof not in ("host_engine_reference", "owner_thread_consistency"):
        errors.append(f"lightweight: invalid main_thread_proof_source '{mt_proof}'")
    if "evicted_detailed_records" in summary:
        evicted = summary.get("evicted_detailed_records")
        if type(evicted) is not int or evicted < 0 or evicted != summary.get("dropped_records"):
            errors.append("lightweight: evicted_detailed_records must match non-negative dropped_records")
    logical_frames = summary.get("logical_frames")
    wall_samples = summary.get("wall_valid_samples")
    cpu_samples = summary.get("cpu_valid_samples")
    passes = summary.get("compositor_passes")
    if any(type(n) is not int or n <= 0 for n in (logical_frames, wall_samples, cpu_samples, passes)):
        return errors + ["lightweight: missing or invalid frame, pass or interval counts"]
    if passes < logical_frames or wall_samples != logical_frames - 1 or cpu_samples != wall_samples:
        errors.append("lightweight: expected at least one pass per frame and N-1 aligned wall/CPU intervals")

    # Eviction of detailed records is expected beyond the ring capacity.
    # The compact interval series, in contrast, must be exhaustive.
    expected = {
        "sequence_gaps": 0, "dropped_wall_durations": 0, "dropped_cpu_durations": 0,
        "cpu_clock_anomalies": 0, "observed_compositors_seen": 1,
        "last_process_count": 1, "last_window_count": 1, "last_hidden_window_count": 0,
        "sessions_opened": 0, "sessions_closed": 0,
        "session_control_supported": False, "runtime_playability_verified": False,
    }
    for key, value in expected.items():
        if type(summary.get(key)) is not type(value) or summary[key] != value:
            errors.append(f"lightweight: {key}={summary.get(key)} (expected {value})")

    quantized = summary.get("cpu_source") == "GetThreadTimes"
    for prefix in ("wall", "cpu_delta" if quantized else "cpu"):
        values = [summary.get(f"{prefix}_{name}_ms") for name in ("p50", "p95", "p99", "max")]
        if not all(_valid_duration(v) for v in values) or values != sorted(values):
            errors.append(f"lightweight: missing, invalid or unordered {prefix} distribution")

    # Verify representative frame coverage relative to the measured duration (>= 5 FPS floor).
    actual_s = float(light_ext.get("duration_seconds_actual") or 0.0)
    if math.isfinite(actual_s) and actual_s > 0.0:
        min_expected_samples = max(2, int(actual_s * 5.0))
        if wall_samples < min_expected_samples:
            errors.append(
                f"lightweight: wall_valid_samples={wall_samples} is non-representative for {actual_s:.1f}s "
                f"(minimum expected {min_expected_samples})"
            )
        if cpu_samples < min_expected_samples:
            errors.append(
                f"lightweight: cpu_valid_samples={cpu_samples} is non-representative for {actual_s:.1f}s "
                f"(minimum expected {min_expected_samples})"
            )

    if quantized:
        if summary.get("cpu_frame_percentiles_usable") is not False or any(
            summary.get(f"cpu_{name}_ms") is not None for name in ("p50", "p95", "p99", "max")
        ):
            errors.append("lightweight: GetThreadTimes cannot establish frame CPU percentiles")
        wall_ms, cpu_ms = summary.get("wall_total_ms"), summary.get("cpu_total_ms")
        if not _valid_duration(wall_ms) or not _valid_duration(cpu_ms) or cpu_ms > wall_ms:
            errors.append("lightweight: missing or inconsistent wall/thread CPU totals")
        elif not errors:
            if cpu_ms < summary["cpu_delta_max_ms"] or wall_ms < summary["wall_max_ms"]:
                errors.append("lightweight: total smaller than the largest recorded interval")
            # Stop is polled every 60 passes. Allow for that tail on short exploratory runs.
            external_ms = actual_s * 1000
            tail_ms = 60 * wall_ms / wall_samples
            if wall_ms <= 0 or not external_ms * 0.95 <= wall_ms <= external_ms * 1.05 + tail_ms:
                errors.append("lightweight: wall duration inconsistent with the external window")
    elif "cpu_source" in summary or "cpu_frame_percentiles_usable" in summary:
        errors.append("lightweight: unknown or incomplete CPU measurement source")
    elif not errors and summary["cpu_p95_ms"] > summary["wall_p95_ms"]:
        # Preserve the original integrity check for legacy summaries.
        errors.append("lightweight: cpu_p95_ms exceeds wall_p95_ms")
    return errors


def _validate_environment_pair(
    off_env: Dict[str, Any],
    light_env: Dict[str, Any],
    seen_run_ids: set[str],
    baseline_env_signature: Optional[tuple[Any, ...]],
) -> tuple[List[str], Optional[tuple[Any, ...]]]:
    errors: List[str] = []
    for env in (off_env, light_env):
        if (any(type(env.get(field)) is not int or not _valid_duration(env[field])
                for field in ("logical_cores", "duration_seconds", "warmup_seconds"))
                or not env["logical_cores"] or not env["duration_seconds"]
                or any(not isinstance(env.get(field), str) for field in ("run_id", "os", "machine", "situation"))):
            return ["Invalid environment or timing fields"], baseline_env_signature
    if off_env.get("mode") != "off":
        errors.append(f"off: environment.json mode is '{off_env.get('mode')}' (expected 'off')")
    if light_env.get("mode") != "lightweight":
        errors.append(f"lightweight: environment.json mode is '{light_env.get('mode')}' (expected 'lightweight')")

    off_id = str(off_env.get("run_id") or "")
    light_id = str(light_env.get("run_id") or "")
    if not off_id or not light_id:
        errors.append("environment.json missing non-empty run_id")
    elif off_id == light_id:
        errors.append(f"off and lightweight share identical run_id '{off_id}'")
    else:
        if off_id in seen_run_ids:
            errors.append(f"duplicate off run_id '{off_id}' reused across pairs")
        if light_id in seen_run_ids:
            errors.append(f"duplicate lightweight run_id '{light_id}' reused across pairs")
        seen_run_ids.add(off_id)
        seen_run_ids.add(light_id)

    fields = ("situation", "os", "machine", "logical_cores", "duration_seconds", "warmup_seconds")
    off_sig = tuple(off_env.get(key) for key in fields)
    light_sig = tuple(light_env.get(key) for key in fields)
    if None in off_sig or None in light_sig:
        errors.append("missing environment or timing information")
    if off_sig != light_sig:
        errors.append(f"mismatched environment/situation between off {off_sig} and lightweight {light_sig}")
    elif baseline_env_signature is not None and off_sig != baseline_env_signature:
        errors.append(f"inconsistent environment/situation across campaign pairs: {off_sig} != {baseline_env_signature}")
    elif baseline_env_signature is None:
        baseline_env_signature = off_sig

    return errors, baseline_env_signature


def evaluate_comparison(
    pairs: Sequence[tuple[Path, Path]],
    *,
    min_decisive_pairs: int = 5,
    min_decisive_duration_seconds: int = 300,
    min_decisive_warmup_seconds: int = 120,
    max_p95_overhead_pct: float = 2.0,
) -> Dict[str, Any]:
    if not pairs:
        return {
            "verdict": "INVALID",
            "exit_code": 1,
            "measurement_valid": False,
            "decisive_perturbation_qualified": False,
            "pair_count": 0,
            "median_delta_p95_pct": None,
            "reasons": ["No Off/Lightweight run pairs supplied."],
            "pair_reports": [],
        }

    reasons: List[str] = []
    inconclusive_reasons: List[str] = []
    pair_reports: List[Dict[str, Any]] = []
    delta_p95_list: List[float] = []
    seen_dirs: set[Path] = set()
    seen_run_ids: set[str] = set()
    baseline_env_sig: Optional[tuple[Any, ...]] = None

    for idx, (off_dir, light_dir) in enumerate(pairs, start=1):
        prefix = f"pair#{idx}"
        resolved_off = off_dir.resolve()
        resolved_light = light_dir.resolve()

        pair_errors: List[str] = []
        if resolved_off == resolved_light:
            pair_errors.append(f"{prefix}: same directory used for both off and lightweight ({resolved_off})")
        if resolved_off in seen_dirs:
            pair_errors.append(f"{prefix}: duplicate off directory reused across pairs ({resolved_off})")
        if resolved_light in seen_dirs:
            pair_errors.append(f"{prefix}: duplicate lightweight directory reused across pairs ({resolved_light})")
        seen_dirs.add(resolved_off)
        seen_dirs.add(resolved_light)

        off_ext_path = off_dir / "external_counters.json"
        light_ext_path = light_dir / "external_counters.json"
        off_env_path = off_dir / "environment.json"
        light_env_path = light_dir / "environment.json"
        summary_path = light_dir / "summary.json"

        for required_path in (off_ext_path, light_ext_path, off_env_path, light_env_path, summary_path):
            if not required_path.is_file():
                pair_errors.append(f"{prefix}: missing {required_path}")
        if pair_errors:
            reasons.extend(pair_errors)
            pair_reports.append({"pair": idx, "valid": False, "errors": pair_errors})
            continue

        try:
            off_ext = read_local_json_object(off_ext_path)
            light_ext = read_local_json_object(light_ext_path)
            off_env = read_local_json_object(off_env_path)
            light_env = read_local_json_object(light_env_path)
            summary = read_local_json_object(summary_path)
        except (OSError, ProfileValidationError):
            pair_errors.append(f"{prefix}: invalid or unreadable measurement document")
            reasons.extend(pair_errors)
            pair_reports.append({"pair": idx, "valid": False, "errors": pair_errors})
            continue

        env_errors, baseline_env_sig = _validate_environment_pair(
            off_env, light_env, seen_run_ids, baseline_env_sig
        )
        pair_errors.extend(f"{prefix} {e}" for e in env_errors)
        pair_errors.extend(f"{prefix} {e}" for e in _validate_external_run(off_ext, "off"))
        pair_errors.extend(f"{prefix} {e}" for e in _validate_external_run(light_ext, "lightweight"))
        if pair_errors:
            reasons.extend(pair_errors)
            pair_reports.append({"pair": idx, "valid": False, "errors": pair_errors})
            continue
        pair_errors.extend(f"{prefix} {e}" for e in _validate_summary(summary, light_ext))

        # Decisive B1 protocol requires >= 300 s capture and >= 120 s warmup per run.
        for label, ext_doc, env_doc in (("off", off_ext, off_env), ("lightweight", light_ext, light_env)):
            req_s = float(ext_doc.get("duration_seconds_requested") or 0.0)
            act_s = float(ext_doc.get("duration_seconds_actual") or 0.0)
            warmup_s = int(env_doc.get("warmup_seconds") or 0)
            if env_doc.get("duration_seconds") != req_s or env_doc.get("logical_cores") != ext_doc.get("logical_cores"):
                pair_errors.append(f"{prefix} {label}: environment and external counters disagree")
            if req_s < min_decisive_duration_seconds or act_s < min_decisive_duration_seconds:
                inconclusive_reasons.append(
                    f"{prefix} {label}: duration {act_s:.1f}s (requested {req_s:.0f}s) is below "
                    f"decisive B1 minimum of {min_decisive_duration_seconds}s"
                )
            if warmup_s < min_decisive_warmup_seconds:
                inconclusive_reasons.append(
                    f"{prefix} {label}: warmup {warmup_s}s is below decisive B1 minimum of {min_decisive_warmup_seconds}s"
                )

        off_p95 = off_ext.get("cpu_ms_per_s", {}).get("p95")
        light_p95 = light_ext.get("cpu_ms_per_s", {}).get("p95")
        off_mean = off_ext.get("cpu_ms_per_s", {}).get("mean")
        light_mean = light_ext.get("cpu_ms_per_s", {}).get("mean")
        delta_p95_pct = (
            ((float(light_p95) - float(off_p95)) / float(off_p95)) * 100.0
            if off_p95 and light_p95 is not None and float(off_p95) > 0.0
            else None
        )
        delta_mean_pct = (
            ((float(light_mean) - float(off_mean)) / float(off_mean)) * 100.0
            if off_mean and light_mean is not None and float(off_mean) > 0.0
            else None
        )
        if delta_p95_pct is None or not math.isfinite(delta_p95_pct):
            pair_errors.append(f"{prefix}: cannot compute external CPU p95 delta (off_p95={off_p95})")
        elif not pair_errors:
            delta_p95_list.append(delta_p95_pct)

        reasons.extend(pair_errors)
        pair_reports.append(
            {
                "pair": idx,
                "valid": len(pair_errors) == 0,
                "errors": pair_errors,
                "off_cpu_mean": off_mean,
                "off_cpu_p95": off_p95,
                "light_cpu_mean": light_mean,
                "light_cpu_p95": light_p95,
                "delta_mean_pct": round(delta_mean_pct, 3) if delta_mean_pct is not None else None,
                "delta_p95_pct": round(delta_p95_pct, 3) if delta_p95_pct is not None else None,
                "off_private_mean": off_ext.get("private_mib", {}).get("mean"),
                "light_private_mean": light_ext.get("private_mib", {}).get("mean"),
                "summary": summary,
            }
        )

    measurement_valid = len(reasons) == 0 and len(delta_p95_list) == len(pairs)
    if not measurement_valid:
        return {
            "verdict": "INVALID",
            "exit_code": 1,
            "measurement_valid": False,
            "decisive_perturbation_qualified": False,
            "pair_count": len(pairs),
            "median_delta_p95_pct": None,
            "reasons": reasons,
            "pair_reports": pair_reports,
        }

    ordered_deltas = sorted(delta_p95_list)
    mid = len(ordered_deltas) // 2
    median_delta = (
        ordered_deltas[mid]
        if len(ordered_deltas) % 2 == 1
        else 0.5 * (ordered_deltas[mid - 1] + ordered_deltas[mid])
    )
    spread = max(ordered_deltas) - min(ordered_deltas)

    # Fewer than min_decisive_pairs or sub-protocol duration/warmup remain exploratory.
    if len(pairs) < min_decisive_pairs:
        inconclusive_reasons.append(
            f"Measurement data are valid, but {len(pairs)} pair(s) < {min_decisive_pairs} required "
            "for decisive perturbation qualification."
        )
    if inconclusive_reasons:
        return {
            "verdict": "INCONCLUSIVE",
            "exit_code": 2,
            "measurement_valid": True,
            "decisive_perturbation_qualified": False,
            "pair_count": len(pairs),
            "median_delta_p95_pct": round(median_delta, 3),
            "reasons": inconclusive_reasons,
            "pair_reports": pair_reports,
        }

    if median_delta >= max_p95_overhead_pct:
        return {
            "verdict": "INVALID",
            "exit_code": 1,
            "measurement_valid": True,
            "decisive_perturbation_qualified": False,
            "pair_count": len(pairs),
            "median_delta_p95_pct": round(median_delta, 3),
            "reasons": [
                f"Median external CPU p95 overhead ({median_delta:+.2f}%) must be below {max_p95_overhead_pct:.2f}%."
            ],
            "pair_reports": pair_reports,
        }

    # An apparent negative CPU shift larger than the budget implies non-equivalent
    # workload or environmental conditions rather than negligible instrumentation cost.
    if median_delta <= -max_p95_overhead_pct:
        return {
            "verdict": "INCONCLUSIVE",
            "exit_code": 2,
            "measurement_valid": True,
            "decisive_perturbation_qualified": False,
            "pair_count": len(pairs),
            "median_delta_p95_pct": round(median_delta, 3),
            "reasons": [
                f"Excessive negative CPU p95 delta ({median_delta:+.2f}% <= -{max_p95_overhead_pct:.2f}%) "
                "suggests non-equivalent conditions between Off and Lightweight runs; verify workload parity."
            ],
            "pair_reports": pair_reports,
        }

    if spread > max_p95_overhead_pct * 2.0:
        return {
            "verdict": "INCONCLUSIVE",
            "exit_code": 2,
            "measurement_valid": True,
            "decisive_perturbation_qualified": False,
            "pair_count": len(pairs),
            "median_delta_p95_pct": round(median_delta, 3),
            "reasons": [
                f"Inter-pair p95 dispersion ({spread:.2f}%) is too wide relative to the {max_p95_overhead_pct:.2f}% target."
            ],
            "pair_reports": pair_reports,
        }

    return {
        "verdict": "VALID",
        "exit_code": 0,
        "measurement_valid": True,
        "decisive_perturbation_qualified": True,
        "pair_count": len(pairs),
        "median_delta_p95_pct": round(median_delta, 3),
        "reasons": [
            f"All {len(pairs)} independent pairs passed integrity checks and median CPU p95 delta "
            f"({median_delta:+.2f}%) is within +/-{max_p95_overhead_pct:.2f}%."
        ],
        "pair_reports": pair_reports,
    }


def run_compare(pairs: Sequence[tuple[Path, Path]]) -> int:
    result = evaluate_comparison(pairs)
    print(f"=== B1 Single-Account Comparison ({result['pair_count']} pair(s)) ===")
    print(f"VERDICT                           : {result['verdict']} (exit={result['exit_code']})")
    print(f"Measurement integrity valid       : {result['measurement_valid']}")
    print(f"Decisive perturbation qualified   : {result['decisive_perturbation_qualified']}")
    if result["median_delta_p95_pct"] is not None:
        print(f"Median external CPU p95 delta (%) : {result['median_delta_p95_pct']:+.2f}%")

    for rep in result["pair_reports"]:
        print(f"\n--- Pair #{rep['pair']} ({'VALID' if rep['valid'] else 'INVALID'}) ---")
        if "off_cpu_mean" in rep:
            print(
                f"  External CPU mean / p95 (ms/s)  : "
                f"Off={rep['off_cpu_mean']}/{rep['off_cpu_p95']} vs Light={rep['light_cpu_mean']}/{rep['light_cpu_p95']} "
                f"(delta p95={rep['delta_p95_pct']}%)"
            )
            print(
                f"  Private MiB mean                : "
                f"Off={rep['off_private_mean']} vs Light={rep['light_private_mean']}"
            )
            summary = rep["summary"]
            print(
                f"  SW-03 frames / wall p95 / thread CPU total: "
                f"{summary.get('logical_frames')} frames, wall={summary.get('wall_p95_ms')} ms, "
                f"cpu={summary.get('cpu_total_ms')} ms, mt={summary.get('main_thread_identity_status')}, "
                f"obs={summary.get('observed_compositors_seen')}"
            )
        for err in rep["errors"]:
            print(f"  [INVALID] {err}")

    if result["reasons"]:
        print("\nSummary reasons:")
        for reason in result["reasons"]:
            print(f"  - {reason}")
    return int(result["exit_code"])


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Run or compare an authorized SW-03 B1 single-account observation trial (never launches Dofus)."
    )
    parser.add_argument("--mode", choices=("off", "lightweight"), help="Trial mode to execute on a running Dofus.exe.")
    parser.add_argument(
        "--compare",
        action="append",
        nargs=2,
        metavar=("OFF_DIR", "LIGHTWEIGHT_DIR"),
        help="Compare one or more Off/Lightweight pairs (repeatable; 5 pairs required for decisive VALID verdict).",
    )
    parser.add_argument("--pid", type=int, default=None, help="Optional explicit Dofus.exe PID.")
    parser.add_argument("--exe-name", default="Dofus.exe", help="Target executable image name (default: Dofus.exe).")
    parser.add_argument("--warmup-seconds", type=int, default=120, help="Warmup duration before B1 capture (default: 120).")
    parser.add_argument("--duration-seconds", type=int, default=300, help="B1 measurement duration in seconds (default: 300).")
    parser.add_argument("--build-config", default="Release", choices=("Release", "Debug"), help="Build config for DLL/loader.")
    parser.add_argument("--build-dir", type=Path, default=DEFAULT_BUILD_DIR, help="Out-of-source CMake build directory.")
    parser.add_argument("--output-root", type=Path, default=DEFAULT_OUTPUT_ROOT, help="Directory for anonymous trial outputs.")
    parser.add_argument("--profiles-root", type=Path, default=SINGLE_WINDOW_ROOT / "Profiles" / "Local")
    parser.add_argument("--schemas-dir", type=Path, default=SINGLE_WINDOW_ROOT / "Profiles" / "Schemas")
    parser.add_argument("--situation", default="B1, 1 compte, repos meme carte, 1920x1080, 60 FPS")
    parser.add_argument("--wpr", action="store_true", help="Record an optional 15 s CPU WPR trace at mid-run (requires admin).")
    args = parser.parse_args()

    if args.compare:
        return run_compare([(Path(o), Path(l)) for o, l in args.compare])

    if not args.mode:
        parser.error("Specify either --mode {off,lightweight} or --compare OFF_DIR LIGHTWEIGHT_DIR.")

    try:
        pid = resolve_target_pid(args.pid, args.exe_name)
    except RuntimeError as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 2

    run_id = f"{datetime.now(timezone.utc).strftime('%Y%m%dT%H%M%SZ')}_{args.mode}_{uuid.uuid4().hex[:6]}"
    run_dir = args.output_root / run_id
    run_dir.mkdir(parents=True, exist_ok=True)

    env_meta = {
        "run_id": run_id,
        "mode": args.mode,
        "situation": args.situation,
        "os": platform.platform(),
        "machine": platform.machine(),
        "logical_cores": os.cpu_count(),
        "warmup_seconds": args.warmup_seconds,
        "duration_seconds": args.duration_seconds,
        "timestamp_utc": datetime.now(timezone.utc).isoformat(),
    }
    write_json(run_dir / "environment.json", env_meta)

    stop_event = None
    done_event = None
    try:
        if args.mode == "lightweight":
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
                args.build_dir / "Experiments" / "NativeTrial" / args.build_config / "single_window_sw03_trial.dll",
                args.build_dir / args.build_config / "single_window_sw03_trial.dll",
            )
            dll_path = next((p for p in dll_candidates if p.is_file()), dll_candidates[0])
            loader_path = args.build_dir / args.build_config / "sw03_external_loader.exe"
            if not dll_path.is_file() or not loader_path.is_file():
                print(
                    f"FAIL: Build outputs missing ({dll_path} / {loader_path}). Build Release/Debug first.",
                    file=sys.stderr,
                )
                return 4

            token = uuid.uuid4().hex
            stop_name = f"Local\\SingleWindowSw03Stop_{token}"
            done_name = f"Local\\SingleWindowSw03Done_{token}"
            stop_event = kernel32.CreateEventW(None, True, False, stop_name)
            done_event = kernel32.CreateEventW(None, True, False, done_name)
            if not stop_event or not done_event:
                print("FAIL: Could not create Win32 synchronization events.", file=sys.stderr)
                return 5

            summary_path = run_dir / "summary.json"
            params_path = run_dir / "params.json"
            write_json(
                params_path,
                {
                    "profiles_root": str(args.profiles_root.resolve()),
                    "summary_output_path": str(summary_path.resolve()),
                    "game_assembly_module_name": "GameAssembly.dll",
                    "client_version": bundle.profile["client_version"],
                    "engine_version": bundle.profile["engine_version"],
                    "assembly_sha256": bundle.profile["assembly_sha256"],
                    "metadata_sha256": bundle.profile["metadata_sha256"],
                    "unity_player_sha256": bundle.profile.get("unity_player_sha256", ""),
                    "profile_provenance": bundle.profile["provenance"],
                    "enable_process_counters": True,
                    "defer_host_init_to_engine_thread": True,
                    "warmup_seconds": args.warmup_seconds,
                    "stop_event_name": stop_name,
                    "done_event_name": done_name,
                },
            )

            print(f"[{args.mode}] Attaching trial DLL to PID {pid} via separate external loader...")
            proc = subprocess.run(
                [
                    str(loader_path),
                    "--pid",
                    str(pid),
                    "--dll",
                    str(dll_path.resolve()),
                    "--params",
                    str(params_path.resolve()),
                ],
                check=False,
            )
            if proc.returncode != 0:
                print(f"FAIL: External loader exited with code {proc.returncode}.", file=sys.stderr)
                return proc.returncode

        if args.warmup_seconds > 0:
            print(f"[{args.mode}] Warmup: waiting {args.warmup_seconds} s...")
            time.sleep(args.warmup_seconds)

        wpr_started = False
        if args.wpr:
            wpr = str(windows_system_tool("wpr.exe"))
            wpr_rc = subprocess.run([wpr, "-start", "CPU"], check=False).returncode
            wpr_started = wpr_rc == 0
            if not wpr_started:
                print("WARN: wpr.exe -start CPU failed (admin privileges required); continuing without WPR.")

        print(f"[{args.mode}] Measuring PID {pid} for {args.duration_seconds} s...")
        ext = collect_external_counters(pid, args.duration_seconds)
        write_json(run_dir / "external_counters.json", ext)

        if wpr_started:
            etl_path = run_dir / "cpu_trace.etl"
            subprocess.run([wpr, "-stop", str(etl_path)], check=False)

        detach_ok = True
        if args.mode == "lightweight" and stop_event and done_event:
            print("[lightweight] Signaling engine-thread detach and waiting for summary.json...")
            kernel32.SetEvent(stop_event)
            wait_res = kernel32.WaitForSingleObject(done_event, 15000)
            if wait_res != WAIT_OBJECT_0:
                detach_ok = False
                print(
                    "FAIL: Timed out waiting for engine-thread detach (done_event); summary.json was not confirmed.",
                    file=sys.stderr,
                )

        print(f"\nTrial outputs written to:\n  {run_dir}")
        print(f"  External CPU mean / p95 (ms/s): {ext['cpu_ms_per_s']['mean']} / {ext['cpu_ms_per_s']['p95']}")
        print(f"  Private MiB mean / p95        : {ext['private_mib']['mean']} / {ext['private_mib']['p95']}")
        errors = _validate_external_run(ext, args.mode)
        summary_ready = (run_dir / "summary.json").is_file()
        if summary_ready:
            summary = read_local_json_object(run_dir / "summary.json")
            errors.extend(_validate_summary(summary, ext))
            print(f"  Logical frames / passes       : {summary['logical_frames']} / {summary['compositor_passes']}")
            print(
                f"  Detailed ring evictions / lost: "
                f"evicted={summary.get('evicted_detailed_records', summary.get('dropped_records'))} / "
                f"dropped_wall={summary.get('dropped_wall_durations')} / dropped_cpu={summary.get('dropped_cpu_durations')}"
            )
            print(f"  Wall p50 / p95 / p99 / max ms : {summary['wall_p50_ms']} / {summary['wall_p95_ms']} / {summary['wall_p99_ms']} / {summary['wall_max_ms']}")
            print(f"  Wall / thread CPU totals (ms) : {summary.get('wall_total_ms')} / {summary.get('cpu_total_ms')}")
            print("  CPU per frame                 : unavailable (GetThreadTimes accounting granularity)")
            print(
                f"  Main thread status / proof    : {summary['main_thread_identity_status']} / "
                f"{summary.get('main_thread_proof_source', 'unspecified')}"
            )

        if ext.get("process_exited_early", False):
            print("FAIL: Target process exited before the measurement window finished.", file=sys.stderr)
            return 7
        if args.mode == "lightweight" and (not detach_ok or not summary_ready):
            print("FAIL: Lightweight run did not complete detach/summary flush cleanly.", file=sys.stderr)
            return 6
        if errors:
            for error in errors:
                print(f"[INVALID] {error}", file=sys.stderr)
            return 1
        print("Run integrity checks passed. Perturbation requires independent Off/Lightweight pairs.")
        return 0
    except (ProfileValidationError, OSError, RuntimeError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    finally:
        if stop_event:
            kernel32.CloseHandle(stop_event)
        if done_event:
            kernel32.CloseHandle(done_event)


if __name__ == "__main__":
    raise SystemExit(main())
