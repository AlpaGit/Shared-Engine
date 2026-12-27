"""Resolve the external tools used by local checks before spawning a process."""

import ctypes
import os
from pathlib import Path


def git_executable() -> Path:
    # An empty or relative PATH entry implicitly trusts the caller's directory.
    name = "git.exe" if os.name == "nt" else "git"
    project = Path(__file__).resolve().parents[1]
    cwd = Path.cwd().resolve()
    for entry in os.get_exec_path():
        directory = Path(entry)
        if not directory.is_absolute():
            continue
        candidate = directory / name
        if not candidate.is_file() or not os.access(candidate, os.X_OK):
            continue
        resolved = candidate.resolve(strict=True)
        if resolved.parent != cwd and not resolved.is_relative_to(project):
            return resolved
    raise FileNotFoundError("Git unavailable outside the project and working directory.")


def windows_system_tool(name: str) -> Path:
    if name not in {"tasklist.exe", "wpr.exe"}:
        raise ValueError("Unexpected system executable.")
    if os.name != "nt":
        raise OSError("Windows system tools require Windows.")
    buffer = ctypes.create_unicode_buffer(32768)
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    length = kernel.GetSystemDirectoryW(buffer, len(buffer))
    if not 0 < length < len(buffer):
        raise OSError("Windows system directory unavailable.")
    return Path(buffer.value) / name
