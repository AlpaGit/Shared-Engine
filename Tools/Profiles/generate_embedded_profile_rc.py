"""Generate a Win32 .rc file embedding a validated local compatibility profile as RCDATA.

Runs strictly at build time into the build directory (never committed to Git).
Validates profile.json + symbols.json schemas and SHA-256 digest before emitting RCDATA 401/402.
"""

from __future__ import annotations

import argparse
from pathlib import Path
import sys

SCRIPT_DIR = Path(__file__).resolve().parent
SINGLE_WINDOW_ROOT = SCRIPT_DIR.parent.parent
sys.path.insert(0, str(SCRIPT_DIR))

from profile_validator import (  # noqa: E402
    ProfileValidationError,
    check_local_entry,
    compute_bytes_sha256,
    parse_json_strict,
    read_bounded_json_bytes,
    validate_schemas_directory,
)

EMBEDDED_PROFILE_RC_ID = 401
EMBEDDED_SYMBOLS_RC_ID = 402


def resolve_profile_dir(profiles_root: Path, explicit_dir: str) -> Path:
    if explicit_dir:
        candidate = Path(explicit_dir).resolve()
        if not (candidate / "profile.json").is_file():
            raise ProfileValidationError(f"profile.json not found in {candidate}")
        return candidate
    if not profiles_root.is_dir():
        raise ProfileValidationError(
            f"Private profiles directory not found: {profiles_root}. "
            "Place Profiles/Local/<version>/{profile.json, symbols.json} locally before building."
        )
    candidates = sorted(
        p.parent
        for p in profiles_root.rglob("profile.json")
        if p.is_file()
    )
    if len(candidates) == 0:
        raise ProfileValidationError(f"No profile.json found under {profiles_root}")
    if len(candidates) > 1:
        raise ProfileValidationError(
            f"Multiple local profiles found under {profiles_root}: "
            + ", ".join(str(c) for c in candidates)
            + ". Pass --profile-dir explicitly."
        )
    return candidates[0].resolve()


def escape_rc_path(path: Path) -> str:
    return path.resolve().as_posix().replace('"', '\\"')


def generate_rc(profile_dir: Path, out_rc: Path) -> tuple[Path, Path]:
    validate_schemas_directory(SINGLE_WINDOW_ROOT / "Profiles" / "Schemas")
    profile_path = profile_dir / "profile.json"
    check_local_entry(profile_dir, directory=True)
    check_local_entry(profile_path)
    profile_raw = read_bounded_json_bytes(profile_path)
    profile_obj = parse_json_strict(profile_raw, profile_path.name)
    if not isinstance(profile_obj, dict):
        raise ProfileValidationError("profile.json root must be a JSON object.")

    symbols_rel = profile_obj.get("symbols_file")
    expected_sha = profile_obj.get("symbols_sha256")
    if not isinstance(symbols_rel, str) or not symbols_rel or "/" in symbols_rel or "\\" in symbols_rel:
        raise ProfileValidationError("profile.json must declare a single-segment symbols_file.")
    if not isinstance(expected_sha, str) or len(expected_sha) != 64:
        raise ProfileValidationError("profile.json must declare a 64-hex symbols_sha256.")

    symbols_path = profile_dir / symbols_rel
    check_local_entry(symbols_path)
    symbols_raw = read_bounded_json_bytes(symbols_path)
    actual_sha = compute_bytes_sha256(symbols_raw)
    if actual_sha != expected_sha:
        raise ProfileValidationError(
            f"symbols.json SHA-256 mismatch: expected {expected_sha}, got {actual_sha}"
        )
    symbols_obj = parse_json_strict(symbols_raw, symbols_path.name)
    if not isinstance(symbols_obj, dict):
        raise ProfileValidationError("symbols.json root must be a JSON object.")

    out_rc.parent.mkdir(parents=True, exist_ok=True)
    content = (
        "// Auto-generated at build time from private local compatibility profile.\n"
        "// Never commit this generated file or private profile JSONs to Git.\n"
        "#pragma code_page(65001)\n"
        f'{EMBEDDED_PROFILE_RC_ID} RCDATA "{escape_rc_path(profile_path)}"\n'
        f'{EMBEDDED_SYMBOLS_RC_ID} RCDATA "{escape_rc_path(symbols_path)}"\n'
    )
    if not out_rc.is_file() or out_rc.read_text(encoding="utf-8") != content:
        out_rc.write_text(content, encoding="utf-8")
    return profile_path, symbols_path


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Generate RCDATA .rc for embedded compatibility profile.")
    parser.add_argument("--profiles-root", default=str(SINGLE_WINDOW_ROOT / "Profiles" / "Local"))
    parser.add_argument("--profile-dir", default="")
    parser.add_argument("--out", required=True)
    args = parser.parse_args(argv)
    try:
        profile_dir = resolve_profile_dir(Path(args.profiles_root), args.profile_dir)
        profile_path, symbols_path = generate_rc(profile_dir, Path(args.out))
        print(f"EMBED_PROFILE={profile_path.as_posix()}")
        print(f"EMBED_SYMBOLS={symbols_path.as_posix()}")
        return 0
    except ProfileValidationError as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
