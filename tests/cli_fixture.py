"""Exécute les scripts de diagnostic avec leurs arguments et flux de sortie réels."""

from contextlib import redirect_stderr, redirect_stdout
from io import StringIO
from pathlib import Path
import runpy
import sys
from unittest.mock import patch


def run_cli(script: str, *paths: Path) -> tuple[int, str, str]:
    entry = Path(__file__).resolve().parents[1] / "scripts" / script
    stdout, stderr = StringIO(), StringIO()
    status = 0
    with patch.object(sys, "argv", [str(entry), *map(str, paths)]), redirect_stdout(stdout), redirect_stderr(stderr):
        try:
            runpy.run_path(str(entry), run_name="__main__")
        except SystemExit as error:
            status = error.code
    return status, stdout.getvalue(), stderr.getvalue()
