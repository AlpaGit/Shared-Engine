"""Publie un fichier de build après la réussite de sa production et de ses contrôles."""

from collections.abc import Iterator
from contextlib import contextmanager
import os
from pathlib import Path
import tempfile
import time


def _replace_artifact(staged: Path, destination: Path) -> None:
    # Allow short-lived Windows file locks to clear while keeping publication atomic.
    for delay in (0.025, 0.050, 0.100, 0.200, 0.0):
        try:
            os.replace(staged, destination)
            return
        except PermissionError as error:
            if not delay or getattr(error, "winerror", None) not in (5, 32):
                raise
            time.sleep(delay)


@contextmanager
def stage_artifact(destination: Path) -> Iterator[Path]:
    # Keep the final name for the linker and stage on the destination volume.
    directory = Path(tempfile.mkdtemp(prefix=".publish-", dir=destination.parent)).absolute()
    staged = directory / destination.name
    try:
        yield staged
        _replace_artifact(staged, destination)
    finally:
        staged.unlink(missing_ok=True)
        directory.rmdir()
