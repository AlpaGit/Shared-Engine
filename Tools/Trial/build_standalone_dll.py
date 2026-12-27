#!/usr/bin/env python3
"""Build a standalone single-file drop-in version.dll with the validated local profile embedded.

Keeps private profile/symbol JSONs out of Git:
  1. Validates Profiles/Local/<version>/{profile.json, symbols.json} against the installed client.
  2. Builds single_window_version_proxy (Release x64) with SINGLE_WINDOW_EMBED_LOCAL_PROFILE=ON.
  3. Verifies embedded RCDATA resources 401/402 inside version.dll match the source JSON SHA-256s.
  4. Copies the self-contained version.dll to --out (default: dist/version.dll).
"""

from __future__ import annotations

import argparse
import ctypes
from ctypes import wintypes
import hashlib
from pathlib import Path
import shutil
import subprocess
import sys

SCRIPT_DIR = Path(__file__).resolve().parent
SINGLE_WINDOW_ROOT = SCRIPT_DIR.parent.parent
sys.path.insert(0, str(SINGLE_WINDOW_ROOT / "Tools" / "Profiles"))

from generate_embedded_profile_rc import (  # noqa: E402
    EMBEDDED_PROFILE_RC_ID,
    EMBEDDED_SYMBOLS_RC_ID,
    resolve_profile_dir,
)

LOAD_LIBRARY_AS_DATAFILE = 0x00000002
RT_RCDATA = 10


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def verify_embedded_rcdata(dll_path: Path, expected_profile_bytes: bytes, expected_symbols_bytes: bytes) -> None:
    if sys.platform != "win32":
        return
    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    k32.LoadLibraryExW.argtypes = [wintypes.LPCWSTR, wintypes.HANDLE, wintypes.DWORD]
    k32.LoadLibraryExW.restype = wintypes.HMODULE
    k32.FreeLibrary.argtypes = [wintypes.HMODULE]
    k32.FreeLibrary.restype = wintypes.BOOL
    k32.FindResourceW.argtypes = [wintypes.HMODULE, wintypes.LPCWSTR, wintypes.LPCWSTR]
    k32.FindResourceW.restype = wintypes.HRSRC
    k32.SizeofResource.argtypes = [wintypes.HMODULE, wintypes.HRSRC]
    k32.SizeofResource.restype = wintypes.DWORD
    k32.LoadResource.argtypes = [wintypes.HMODULE, wintypes.HRSRC]
    k32.LoadResource.restype = wintypes.HGLOBAL
    k32.LockResource.argtypes = [wintypes.HGLOBAL]
    k32.LockResource.restype = ctypes.c_void_p

    mod = k32.LoadLibraryExW(str(dll_path), None, LOAD_LIBRARY_AS_DATAFILE)
    if not mod:
        raise RuntimeError(f"LoadLibraryExW failed on {dll_path}: winerr={ctypes.get_last_error()}")
    try:
        for res_id, expected, label in (
            (EMBEDDED_PROFILE_RC_ID, expected_profile_bytes, "profile.json"),
            (EMBEDDED_SYMBOLS_RC_ID, expected_symbols_bytes, "symbols.json"),
        ):
            hrsrc = k32.FindResourceW(mod, ctypes.cast(res_id, wintypes.LPCWSTR), ctypes.cast(RT_RCDATA, wintypes.LPCWSTR))
            if not hrsrc:
                raise RuntimeError(f"Embedded RCDATA resource {res_id} ({label}) missing from {dll_path}")
            size = k32.SizeofResource(mod, hrsrc)
            hglob = k32.LoadResource(mod, hrsrc)
            ptr = k32.LockResource(hglob)
            if not ptr or size != len(expected):
                raise RuntimeError(f"Embedded {label} size mismatch: got {size}, expected {len(expected)}")
            actual = ctypes.string_at(ptr, size)
            if actual != expected:
                raise RuntimeError(f"Embedded {label} bytes differ from source file")
    finally:
        k32.FreeLibrary(mod)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Build standalone self-contained single-window version.dll.")
    parser.add_argument("--build-dir", required=True, help="Reusable CMake build directory")
    parser.add_argument("--profiles-root", default=str(SINGLE_WINDOW_ROOT / "Profiles" / "Local"))
    parser.add_argument("--profile-dir", default="", help="Optional explicit version directory under Profiles/Local")
    parser.add_argument("--out", default=str(SINGLE_WINDOW_ROOT / "dist" / "version.dll"))
    parser.add_argument("--skip-client-check", action="store_true",
                        help="Skip live installed-client verification (profile/symbols integrity still checked)")
    parser.add_argument("--auto-resolve", action="store_true",
                        help="Run Tools/Profiles/auto_resolve_profile.py before building.")
    parser.add_argument("--generator", default="",
                        help="Optional CMake generator (e.g. Ninja when invoked from vcvars64).")
    args = parser.parse_args(argv)

    profiles_root = Path(args.profiles_root).resolve()
    if args.auto_resolve:
        subprocess.run(
            [
                sys.executable,
                "-B",
                str(SINGLE_WINDOW_ROOT / "Tools" / "Profiles" / "auto_resolve_profile.py"),
                "--profiles-root",
                str(profiles_root),
            ],
            check=True,
        )
    profile_dir = resolve_profile_dir(profiles_root, args.profile_dir)
    if not args.skip_client_check:
        subprocess.run(
            [
                sys.executable,
                "-B",
                str(SINGLE_WINDOW_ROOT / "Tools" / "Profiles" / "check_installed_client.py"),
                "--profiles-root",
                str(profiles_root),
            ],
            check=True,
        )

    build_dir = Path(args.build_dir).resolve()
    cmake_cfg = [
        "cmake",
        "-S",
        str(SINGLE_WINDOW_ROOT),
        "-B",
        str(build_dir),
    ]
    if args.generator:
        cmake_cfg += ["-G", args.generator, "-DCMAKE_BUILD_TYPE=Release"]
        if sys.platform == "win32":
            cmake_cfg += ["-DCMAKE_CXX_COMPILER=cl"]
    else:
        cmake_cfg += ["-A", "x64"]
    cmake_cfg += [
        "-DBUILD_TESTING=OFF",
        "-DSINGLE_WINDOW_BUILD_EXPERIMENTAL_TRIAL_TOOLS=ON",
        "-DSINGLE_WINDOW_EMBED_LOCAL_PROFILE=ON",
        f"-DSINGLE_WINDOW_EMBED_PROFILE_DIR={profile_dir.as_posix()}",
    ]
    subprocess.run(cmake_cfg, check=True)
    cmake_build = [
        "cmake",
        "--build",
        str(build_dir),
        "--target",
        "single_window_version_proxy",
        "--parallel",
    ]
    if not args.generator:
        cmake_build += ["--config", "Release"]
    subprocess.run(cmake_build, check=True)

    built_dll = build_dir / "Release" / "version.dll"
    if not built_dll.is_file():
        built_dll = build_dir / "version.dll"
    if not built_dll.is_file():
        raise RuntimeError(f"Expected built DLL not found: {built_dll}")

    profile_bytes = (profile_dir / "profile.json").read_bytes()
    symbols_bytes = (profile_dir / "symbols.json").read_bytes()
    verify_embedded_rcdata(built_dll, profile_bytes, symbols_bytes)

    out_path = Path(args.out).resolve()
    out_path.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(built_dll, out_path)
    print(f"[OK] Standalone drop-in DLL ready: {out_path}")
    print(f"     profile={profile_dir.name} embedded_rcdata=401,402 verified=1")
    print(f"     sha256={sha256_file(out_path)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
