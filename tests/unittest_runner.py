"""Exécute un module unittest et refuse les suites vides ou partielles dans CTest."""

from pathlib import Path
import sys
import unittest


def main(fixture: str) -> int:
    suite = unittest.defaultTestLoader.discover(str(Path(__file__).resolve().parent), pattern=fixture)
    expected = suite.countTestCases()
    # Keep successful reports within CTest's output limit while retaining failure tracebacks.
    result = unittest.TextTestRunner().run(suite)
    if not expected or result.testsRun != expected or result.skipped or result.expectedFailures:
        print(f"Suite incomplète — {fixture}, {result.testsRun}/{expected} tests exécutés", file=sys.stderr)
        return 1
    return 0 if result.wasSuccessful() else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
