"""Read-only CLI verifying Profiles/Local/<version>/ against the installed Dofus client."""

from __future__ import annotations

import argparse
from pathlib import Path
import subprocess
import sys

SCRIPT_DIR = Path(__file__).resolve().parent
SINGLE_WINDOW_ROOT = SCRIPT_DIR.parent.parent
sys.path.insert(0, str(SINGLE_WINDOW_ROOT / "Tools"))
sys.path.insert(0, str(SCRIPT_DIR))

from executable_paths import git_executable  # noqa: E402
from profile_validator import (  # noqa: E402
    ObservedClient,
    ProfileValidationError,
    UI_ELEMENTS,
    discover_and_validate_profile,
    read_installed_client_metadata,
    resolve_installed_client_root,
    validate_schemas_directory,
    verify_optional_public_symbols_in_metadata_binary,
    verify_symbols_in_metadata_binary,
)


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Validate local versioned compatibility profiles against the installed Dofus client (read-only)."
    )
    parser.add_argument(
        "--profiles-root",
        type=Path,
        default=SINGLE_WINDOW_ROOT / "Profiles/Local",
        help="Path to local compatibility profiles directory.",
    )
    parser.add_argument(
        "--schemas-dir",
        type=Path,
        default=SINGLE_WINDOW_ROOT / "Profiles/Schemas",
        help="Path to versioned JSON schemas directory.",
    )
    parser.add_argument("--client-version", default="", help="Override observed client version if release.json is absent.")
    parser.add_argument("--provenance", default="", help="Optional explicit provenance selector.")
    args = parser.parse_args()

    try:
        validate_schemas_directory(args.schemas_dir)
        client_root = resolve_installed_client_root()
        meta = read_installed_client_metadata(client_root)

        if args.client_version and meta["client_version"] and args.client_version != meta["client_version"]:
            print("FAIL: --client-version conflicts with the installed client.", file=sys.stderr)
            return 1
        client_version = meta["client_version"] or args.client_version
        if not client_version:
            print("FAIL: Could not determine installed client version (use --client-version).", file=sys.stderr)
            return 2

        observed = ObservedClient(
            client_version=client_version,
            engine_version=meta["engine_version"],
            assembly_sha256=meta["assembly_sha256"],
            metadata_sha256=meta["metadata_sha256"],
            unity_player_sha256=meta["unity_player_sha256"],
            provenance=args.provenance,
        )

        bundle = discover_and_validate_profile(args.profiles_root, observed)
        metadata_path = client_root / "Dofus_Data/il2cpp_data/Metadata/global-metadata.dat"
        present_syms, missing_syms = verify_symbols_in_metadata_binary(metadata_path, bundle.symbols)
        present_pub, missing_pub = verify_optional_public_symbols_in_metadata_binary(metadata_path)

        # A multi-path check succeeds when only one file is ignored.
        git = git_executable()
        for path in (bundle.profile_path, bundle.symbols_path):
            result = subprocess.run(
                [str(git), "check-ignore", "-q", "--", str(path.resolve(strict=True))],
                cwd=SINGLE_WINDOW_ROOT, check=False,
            )
            if result.returncode:
                reason = "file is not ignored" if result.returncode == 1 else "Git check unavailable"
                print(f"FAIL: {path.name}: {reason}.", file=sys.stderr)
                return 1

        print(f"  client_version       : {bundle.profile['client_version']}")
        print(f"  engine_version       : {bundle.profile['engine_version']}")
        print(f"  provenance           : {bundle.profile['provenance']}")
        print(f"  catalog_revision     : {bundle.profile['catalog_revision']}")
        print(f"  mandatory_caps       : {len(bundle.effective_mandatory)}/{len(bundle.profile['capabilities']['mandatory'])}")
        print(f"  optional_counters    : {list(bundle.effective_optional)} (unavailable: {list(bundle.unavailable_optional)})")
        print(f"  metadata_symbols     : {len(present_syms)}/{len(present_syms) + len(missing_syms)} present in global-metadata.dat")
        selectors = sum(key in bundle.symbols["symbols"] for key in UI_ELEMENTS)
        print(f"  document_selectors   : {selectors} configured, not verified in a live document")
        print(f"  optional_public_syms : {len(present_pub)}/{len(present_pub) + len(missing_pub)} present in global-metadata.dat")
        print("  git_ignored          : True (profile and catalog)")

        if missing_pub:
            print(f"WARN: Optional public API symbols missing from global-metadata.dat: {missing_pub}", file=sys.stderr)

        if missing_syms:
            print(f"FAIL: Symbol targets missing from installed global-metadata.dat: {missing_syms}", file=sys.stderr)
            return 1
        print(f"PASS: Profile validated (static precheck only; runtime_playability_verified={bundle.runtime_playability_verified})")
        return 0
    except (ProfileValidationError, FileNotFoundError, OSError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
