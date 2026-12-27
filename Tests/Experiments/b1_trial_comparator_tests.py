"""Unit tests for Tools/Trial/run_b1_trial.py B1 comparison and verdict rules."""

from __future__ import annotations

import json
from pathlib import Path
import subprocess
import sys
import tempfile
from typing import Any, Dict, Optional

SCRIPT_DIR = Path(__file__).resolve().parent
SINGLE_WINDOW_ROOT = SCRIPT_DIR.parent.parent
sys.path.insert(0, str(SINGLE_WINDOW_ROOT / "Tools" / "Trial"))

import run_b1_trial as b1  # noqa: E402


def _make_external(
    *,
    requested: int = 300,
    actual: float = 300.0,
    exited_early: bool = False,
    dropped_ticks: int = 0,
    cpu_mean: float = 120.0,
    cpu_p95: float = 150.0,
    cpu_count: int = 300,
    private_mean: float = 900.0,
) -> Dict[str, Any]:
    return {
        "duration_seconds_requested": requested,
        "duration_seconds_actual": actual,
        "logical_cores": 12,
        "process_exited_early": exited_early,
        "dropped_ticks": dropped_ticks,
        "cpu_ms_per_s": {
            "count": cpu_count,
            "mean": cpu_mean,
            "p50": cpu_mean,
            "p95": cpu_p95,
            "p99": cpu_p95 + 5.0,
            "max": cpu_p95 + 10.0,
        },
        "private_mib": {
            "count": cpu_count,
            "mean": private_mean,
            "p50": private_mean,
            "p95": private_mean + 20.0,
            "p99": private_mean + 30.0,
            "max": private_mean + 40.0,
        },
        "working_set_mib": {
            "count": cpu_count,
            "mean": private_mean + 100.0,
            "p50": private_mean + 100.0,
            "p95": private_mean + 120.0,
            "p99": private_mean + 130.0,
            "max": private_mean + 140.0,
        },
    }


def _make_summary(**overrides: Any) -> Dict[str, Any]:
    base: Dict[str, Any] = {
        "runtime_playability_verified": False,
        "session_control_supported": False,
        "main_thread_identity_status": "verified",
        "logical_frames": 18001,
        "compositor_passes": 18001,
        "sequence_gaps": 0,
        "dropped_records": 13905,
        "dropped_wall_durations": 0,
        "dropped_cpu_durations": 0,
        "cpu_clock_anomalies": 0,
        "sessions_opened": 0,
        "sessions_closed": 0,
        "observed_compositors_seen": 1,
        "last_process_count": 1,
        "last_window_count": 1,
        "last_hidden_window_count": 0,
        "last_unity_instance_count": None,
        "last_visible_view_count": None,
        "last_scheduled_render_count": None,
        "wall_valid_samples": 18000,
        "wall_p50_ms": 16.66,
        "wall_p95_ms": 16.90,
        "wall_p99_ms": 17.50,
        "wall_max_ms": 21.00,
        "cpu_valid_samples": 18000,
        "cpu_p50_ms": 2.10,
        "cpu_p95_ms": 3.40,
        "cpu_p99_ms": 4.20,
        "cpu_max_ms": 6.50,
    }
    base.update(overrides)
    return base


def _make_env(
    *,
    run_id: str,
    mode: str,
    warmup_seconds: int = 120,
    duration_seconds: int = 300,
    situation: str = "B1, 1 compte, repos meme carte, 1920x1080, 60 FPS",
) -> Dict[str, Any]:
    return {
        "run_id": run_id,
        "mode": mode,
        "situation": situation,
        "os": "Windows-11-x64",
        "machine": "AMD64",
        "logical_cores": 12,
        "warmup_seconds": warmup_seconds,
        "duration_seconds": duration_seconds,
        "timestamp_utc": "2026-12-17T15:00:00+00:00",
    }


def _write_pair(
    root: Path,
    name: str,
    off_ext: Dict[str, Any],
    light_ext: Dict[str, Any],
    summary: Optional[Dict[str, Any]],
    *,
    off_env: Optional[Dict[str, Any]] = None,
    light_env: Optional[Dict[str, Any]] = None,
    write_env: bool = True,
) -> tuple[Path, Path]:
    off_dir = root / f"{name}_off"
    light_dir = root / f"{name}_light"
    off_dir.mkdir(parents=True, exist_ok=True)
    light_dir.mkdir(parents=True, exist_ok=True)
    (off_dir / "external_counters.json").write_text(json.dumps(off_ext), encoding="utf-8")
    (light_dir / "external_counters.json").write_text(json.dumps(light_ext), encoding="utf-8")
    if write_env:
        off_e = off_env if off_env is not None else _make_env(
            run_id=f"{name}_off_id",
            mode="off",
            duration_seconds=int(off_ext.get("duration_seconds_requested", 300)),
        )
        light_e = light_env if light_env is not None else _make_env(
            run_id=f"{name}_light_id",
            mode="lightweight",
            duration_seconds=int(light_ext.get("duration_seconds_requested", 300)),
        )
        (off_dir / "environment.json").write_text(json.dumps(off_e), encoding="utf-8")
        (light_dir / "environment.json").write_text(json.dumps(light_e), encoding="utf-8")
    if summary is not None:
        (light_dir / "summary.json").write_text(json.dumps(summary), encoding="utf-8")
    return off_dir, light_dir


def main() -> int:
    failures = 0

    def expect(cond: bool, msg: str) -> None:
        nonlocal failures
        if not cond:
            print(f"[FAIL] {msg}", file=sys.stderr)
            failures += 1

    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        # A document with conflicting measurements cannot serve as evidence.
        pair = _write_pair(root, "bad_report", _make_external(), _make_external(), _make_summary())
        summary_path = pair[1] / "summary.json"
        valid = summary_path.read_bytes()
        for label, raw in (
            ("duplicate", b'{"sessions_opened":9,' + valid[1:]),
            ("overflow", b'{"extra":1e9999,' + valid[1:]),
            ("depth", b'{"extra":' + b'[' * 40 + b']' * 40 + b',' + valid[1:]),
            ("oversize", valid.ljust(4 * 1024 * 1024 + 1, b' ')),
            ("encoding", b'{"invalid":"\xff"}'),
            ("not_object", b'[]'),
            ("truncated", valid[:-1]),
        ):
            summary_path.write_bytes(raw)
            result = b1.evaluate_comparison([pair])
            expect(result["verdict"] == "INVALID" and not result["measurement_valid"],
                   f"Invalid {label} report must be rejected")
        summary_path.write_bytes(valid)
        for name in ("environment.json", "external_counters.json"):
            path = pair[0] / name
            previous = path.read_bytes()
            path.write_bytes(b'{"private-field":1,"private-field":2,' + previous[1:])
            result = b1.evaluate_comparison([pair])
            expect(result["verdict"] == "INVALID" and "private-field" not in str(result["reasons"]),
                   f"Invalid {name} must not expose its contents")
            path.write_bytes(previous)
        expect(b1.evaluate_comparison([pair])["measurement_valid"], "Valid reports still compare")
        for field, value in (("cpu_ms_per_s", [1]), ("duration_seconds_actual", "bad"),
                             ("dropped_ticks", False), ("process_exited_early", 0)):
            path = pair[0] / "external_counters.json"
            previous = path.read_bytes()
            doc = json.loads(previous)
            doc[field] = value
            path.write_text(json.dumps(doc), encoding="utf-8")
            expect(b1.evaluate_comparison([pair])["verdict"] == "INVALID", f"Reject malformed {field}")
            path.write_bytes(previous)

        if len(sys.argv) == 2:
            # CTest supplies the native fixture so the real serializer crosses the JSON boundary.
            native = json.loads(subprocess.check_output([sys.argv[1], "--emit-test-summary"]))
            short = _make_external(requested=20, actual=20, cpu_count=20)
            pair = _write_pair(root, "native", short, short, native)
            result = b1.evaluate_comparison([pair])
            expect(result["measurement_valid"] and result["verdict"] == "INCONCLUSIVE"
                   and native["main_thread_proof_source"] == "host_engine_reference"
                   and native["evicted_detailed_records"] == 0
                   and native["cpu_delta_p50_ms"] == 0 and native["cpu_delta_p95_ms"] == 15.625
                   and native["cpu_delta_max_ms"] > native["wall_max_ms"],
                   f"Native short observation must pass integrity only: {result}")

        # Single valid nominal pair: measurement is valid, but 1 pair alone is INCONCLUSIVE
        # for definitive perturbation qualification (< 5 decisive pairs).
        p1 = _write_pair(
            root,
            "single_nominal",
            _make_external(cpu_p95=150.0),
            _make_external(cpu_p95=151.0),
            _make_summary(),
        )
        res_single = b1.evaluate_comparison([p1])
        expect(
            res_single["verdict"] == "INCONCLUSIVE"
            and res_single["exit_code"] == 2
            and res_single["measurement_valid"] is True
            and res_single["decisive_perturbation_qualified"] is False,
            f"Single nominal pair must be INCONCLUSIVE (got {res_single})",
        )

        # Five valid nominal pairs within <2% p95 overhead -> VALID (decisive).
        five_pairs = [
            _write_pair(
                root,
                f"decisive_{i}",
                _make_external(cpu_p95=150.0),
                _make_external(cpu_p95=151.2),  # +0.8% < 2%
                _make_summary(),
            )
            for i in range(5)
        ]
        res_five = b1.evaluate_comparison(five_pairs)
        expect(
            res_five["verdict"] == "VALID"
            and res_five["exit_code"] == 0
            and res_five["measurement_valid"] is True
            and res_five["decisive_perturbation_qualified"] is True,
            f"Five valid pairs within <2% p95 must be VALID (got {res_five})",
        )

        # Five valid pairs with >2% p95 overhead -> INVALID (perturbation budget exceeded).
        five_over = [
            _write_pair(
                root,
                f"overbudget_{i}",
                _make_external(cpu_p95=150.0),
                _make_external(cpu_p95=160.0),  # +6.67% > 2%
                _make_summary(),
            )
            for i in range(5)
        ]
        res_over = b1.evaluate_comparison(five_over)
        expect(
            res_over["verdict"] == "INVALID"
            and res_over["exit_code"] == 1
            and res_over["decisive_perturbation_qualified"] is False,
            f"Five pairs exceeding 2% p95 must be INVALID (got {res_over})",
        )

        # Main-thread conflict -> INVALID.
        p_conflict = _write_pair(
            root,
            "mt_conflict",
            _make_external(),
            _make_external(),
            _make_summary(main_thread_identity_status="conflict_detected"),
        )
        res_conflict = b1.evaluate_comparison([p_conflict])
        expect(
            res_conflict["verdict"] == "INVALID"
            and res_conflict["exit_code"] == 1
            and res_conflict["measurement_valid"] is False,
            f"Main-thread conflict must be INVALID (got {res_conflict})",
        )

        # Main-thread unverified -> INVALID.
        p_unverified = _write_pair(
            root,
            "mt_unverified",
            _make_external(),
            _make_external(),
            _make_summary(main_thread_identity_status="unverified"),
        )
        res_unverified = b1.evaluate_comparison([p_unverified])
        expect(
            res_unverified["verdict"] == "INVALID" and res_unverified["exit_code"] == 1,
            f"Main-thread unverified must be INVALID (got {res_unverified})",
        )

        # Zero valid wall or CPU samples -> INVALID.
        p_zero_wall = _write_pair(
            root,
            "zero_wall",
            _make_external(),
            _make_external(),
            _make_summary(wall_valid_samples=0, wall_p95_ms=None),
        )
        res_zero_wall = b1.evaluate_comparison([p_zero_wall])
        expect(
            res_zero_wall["verdict"] == "INVALID" and res_zero_wall["exit_code"] == 1,
            f"Zero wall_valid_samples must be INVALID (got {res_zero_wall})",
        )

        p_zero_cpu = _write_pair(
            root,
            "zero_cpu",
            _make_external(),
            _make_external(),
            _make_summary(cpu_valid_samples=0, cpu_p95_ms=None),
        )
        res_zero_cpu = b1.evaluate_comparison([p_zero_cpu])
        expect(
            res_zero_cpu["verdict"] == "INVALID" and res_zero_cpu["exit_code"] == 1,
            f"Zero cpu_valid_samples must be INVALID (got {res_zero_cpu})",
        )

        # A quantized delta can exceed its wall interval. Only the complete
        # thread total and external process series are usable for this source.
        quantized = _make_summary(
            cpu_source="GetThreadTimes", cpu_frame_percentiles_usable=False,
            cpu_p50_ms=None, cpu_p95_ms=None, cpu_p99_ms=None, cpu_max_ms=None,
            cpu_delta_p50_ms=0.0, cpu_delta_p95_ms=31.25, cpu_delta_p99_ms=31.25,
            cpu_delta_max_ms=31.25, cpu_total_ms=32000.0, wall_total_ms=300000.0,
        )
        ext = _make_external()
        expect(not b1._validate_summary(quantized, ext), "Unclipped coarse deltas are diagnostic only")
        for field, value in (
            ("sequence_gaps", 1), ("wall_valid_samples", 17999), ("cpu_valid_samples", 17999),
            ("compositor_passes", 18000), ("dropped_cpu_durations", 1), ("dropped_wall_durations", 1),
            ("cpu_clock_anomalies", 1), ("last_hidden_window_count", 1), ("sessions_opened", 1),
            ("session_control_supported", True), ("runtime_playability_verified", True),
            ("wall_p95_ms", float("nan")), ("observed_compositors_seen", 2),
            ("main_thread_proof_source", "none"), ("evicted_detailed_records", 0),
        ):
            expect(bool(b1._validate_summary(_make_summary(**{field: value}), ext)),
                   f"Inconsistent observation must be rejected: {field}")
        for field, value in (
            ("cpu_total_ms", None), ("cpu_total_ms", 400000), ("wall_total_ms", 5000),
            ("cpu_total_ms", 1.0), ("wall_total_ms", 600000),
            ("cpu_frame_percentiles_usable", True), ("cpu_p95_ms", 3.0),
            ("cpu_delta_p95_ms", None), ("cpu_delta_max_ms", 15.625),
        ):
            expect(bool(b1._validate_summary({**quantized, field: value}, ext)),
                   f"Inconsistent clock summary must be rejected: {field}")
        expect(bool(b1._validate_external_run(_make_external(cpu_count=1), "off")),
               "One sample cannot cover a 300 s external capture")
        for field in ("duration_seconds", "warmup_seconds"):
            env = _make_env(run_id=field, mode="off")
            env[field] += 60
            pair = _write_pair(root, field, ext, ext, quantized, off_env=env)
            expect(b1.evaluate_comparison([pair])["verdict"] == "INVALID",
                   f"Unmatched {field} invalidates the pair")

        for name, actual, p95, verdict in (
            ("coarse", 300.0, 151.0, "VALID"),
            ("under_duration", 299.0, 151.0, "INCONCLUSIVE"),
            ("limit", 300.0, 153.0, "INVALID"),
        ):
            campaign = [
                _write_pair(root, f"{name}_{i}", ext, _make_external(actual=actual, cpu_p95=p95), quantized)
                for i in range(5)
            ]
            expect(b1.evaluate_comparison(campaign)["verdict"] == verdict,
                   f"External process p95 campaign {name} must be {verdict}")

        # Process exited after 5 seconds -> INVALID.
        p_short = _write_pair(
            root,
            "short_5s",
            _make_external(requested=300, actual=5.0, exited_early=True, cpu_count=5),
            _make_external(),
            _make_summary(),
        )
        res_short = b1.evaluate_comparison([p_short])
        expect(
            res_short["verdict"] == "INVALID" and res_short["exit_code"] == 1,
            f"Early 5 s exit must be INVALID (got {res_short})",
        )

        # No observed compositor/session -> INVALID.
        p_no_obs = _write_pair(
            root,
            "no_obs",
            _make_external(),
            _make_external(),
            _make_summary(observed_compositors_seen=0),
        )
        res_no_obs = b1.evaluate_comparison([p_no_obs])
        expect(
            res_no_obs["verdict"] == "INVALID" and res_no_obs["exit_code"] == 1,
            f"Zero observed_compositors_seen must be INVALID (got {res_no_obs})",
        )

        # Wrong process/window topology -> INVALID.
        p_bad_topo = _write_pair(
            root,
            "bad_topo",
            _make_external(),
            _make_external(),
            _make_summary(last_process_count=2),
        )
        res_bad_topo = b1.evaluate_comparison([p_bad_topo])
        expect(
            res_bad_topo["verdict"] == "INVALID" and res_bad_topo["exit_code"] == 1,
            f"last_process_count=2 must be INVALID (got {res_bad_topo})",
        )

        # CPU p95 exceeding wall p95 on a single thread -> INVALID.
        p_cpu_gt_wall = _write_pair(
            root,
            "cpu_gt_wall",
            _make_external(),
            _make_external(),
            _make_summary(wall_p95_ms=10.0, cpu_p95_ms=12.0),
        )
        res_cpu_gt_wall = b1.evaluate_comparison([p_cpu_gt_wall])
        expect(
            res_cpu_gt_wall["verdict"] == "INVALID" and res_cpu_gt_wall["exit_code"] == 1,
            f"cpu_p95_ms > wall_p95_ms must be INVALID (got {res_cpu_gt_wall})",
        )

        # CLI return codes mirror structured verdicts.
        expect(b1.run_compare([p_conflict]) == 1, "CLI returns 1 for INVALID")
        expect(b1.run_compare([p1]) == 2, "CLI returns 2 for INCONCLUSIVE single pair")
        expect(b1.run_compare(five_pairs) == 0, "CLI returns 0 for VALID 5-pair campaign")

        # Same pair repeated 5 times -> INVALID (not independent runs).
        res_dup_pair = b1.evaluate_comparison([p1, p1, p1, p1, p1])
        expect(
            res_dup_pair["verdict"] == "INVALID" and res_dup_pair["exit_code"] == 1,
            f"Same pair repeated 5 times must be INVALID (got {res_dup_pair})",
        )

        # Same directory (even containing both external_counters.json and summary.json) used as both Off and Lightweight -> INVALID.
        _, same_dir_light = p1
        res_same_dir = b1.evaluate_comparison([(same_dir_light, same_dir_light)])
        expect(
            res_same_dir["verdict"] == "INVALID" and res_same_dir["exit_code"] == 1,
            f"Same directory used as Off and Lightweight must be INVALID (got {res_same_dir})",
        )

        # Five short 5-second runs -> INCONCLUSIVE (below 300 s decisive protocol minimum).
        five_short = [
            _write_pair(
                root,
                f"short5s_{i}",
                _make_external(requested=5, actual=5.0, cpu_count=5, cpu_p95=150.0),
                _make_external(requested=5, actual=5.0, cpu_count=5, cpu_p95=151.0),
                _make_summary(logical_frames=301, compositor_passes=301, wall_valid_samples=300, cpu_valid_samples=300),
            )
            for i in range(5)
        ]
        res_five_short = b1.evaluate_comparison(five_short)
        expect(
            res_five_short["verdict"] == "INCONCLUSIVE"
            and res_five_short["exit_code"] == 2
            and res_five_short["measurement_valid"] is True
            and res_five_short["decisive_perturbation_qualified"] is False,
            f"Five 5-second runs must be INCONCLUSIVE (got {res_five_short})",
        )

        # Only 2 logical frames / 1 valid sample over 300 seconds -> INVALID (non-representative).
        p_sparse = _write_pair(
            root,
            "sparse_300s",
            _make_external(requested=300, actual=300.0, cpu_count=300),
            _make_external(requested=300, actual=300.0, cpu_count=300),
            _make_summary(logical_frames=2, compositor_passes=2, wall_valid_samples=1, cpu_valid_samples=1),
        )
        res_sparse = b1.evaluate_comparison([p_sparse])
        expect(
            res_sparse["verdict"] == "INVALID" and res_sparse["exit_code"] == 1,
            f"Only 2 frames / 1 sample over 300 s must be INVALID (got {res_sparse})",
        )

        # Five runs with -50% apparent CPU drop -> INCONCLUSIVE (non-equivalent workload/conditions).
        five_neg50 = [
            _write_pair(
                root,
                f"neg50_{i}",
                _make_external(cpu_p95=200.0),
                _make_external(cpu_p95=100.0),  # -50%
                _make_summary(),
            )
            for i in range(5)
        ]
        res_neg50 = b1.evaluate_comparison(five_neg50)
        expect(
            res_neg50["verdict"] == "INCONCLUSIVE"
            and res_neg50["exit_code"] == 2
            and res_neg50["decisive_perturbation_qualified"] is False,
            f"Excessive -50% CPU variation must be INCONCLUSIVE (got {res_neg50})",
        )

        # Mismatched situation between Off and Lightweight -> INVALID.
        p_mismatch_sit = _write_pair(
            root,
            "mismatch_sit",
            _make_external(),
            _make_external(),
            _make_summary(),
            off_env=_make_env(run_id="ms_off", mode="off", situation="B1 Astrub"),
            light_env=_make_env(run_id="ms_light", mode="lightweight", situation="B1 Bonta"),
        )
        res_mismatch_sit = b1.evaluate_comparison([p_mismatch_sit])
        expect(
            res_mismatch_sit["verdict"] == "INVALID" and res_mismatch_sit["exit_code"] == 1,
            f"Mismatched situation between Off and Lightweight must be INVALID (got {res_mismatch_sit})",
        )

    if failures > 0:
        print(f"FAIL: {failures} B1 comparator test(s) failed.", file=sys.stderr)
        return 1
    print("PASS: All B1 comparator verdict tests passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
