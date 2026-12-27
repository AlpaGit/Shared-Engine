"""Regression tests for the CI evidence consumed after CTest."""

import contextlib
import io
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "Tools" / "CI"))
import verify_test_scope as scope  # noqa: E402


class CTestEvidenceTests(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.names = Path(folder.name) / "expected-tests.txt"
        self.report = Path(folder.name) / "results.xml"
        self.names.write_text("one\ntwo\n", encoding="utf-8")
        self.clean = (
            b'<testsuite tests="2" failures="0" errors="0" skipped="0" disabled="0">'
            b'<testcase name="one" status="run"/><testcase name="two" status="run"/>'
            b'</testsuite>'
        )

    def verify(self, document: bytes) -> int:
        self.report.write_bytes(document)
        with patch.object(sys, "argv", ["verify", str(self.names), "--junit", str(self.report)]), \
                contextlib.redirect_stderr(io.StringIO()), contextlib.redirect_stdout(io.StringIO()):
            return scope.main()

    def test_exact_scope_required(self) -> None:
        self.assertEqual(self.verify(self.clean), 0)
        for document in (
            self.clean.replace(b'two', b'one'),
            self.clean.replace(b'two', b'other'),
            self.clean.replace(b'status="run"', b'status="notrun"'),
            self.clean.replace(b'failures="0"', b'failures="1"'),
            self.clean.replace(b'/>', b'><skipped/></testcase>'),
        ):
            with self.subTest(document=document):
                self.assertEqual(self.verify(document), 1)
        self.names.write_text("one\ntwo\ntwo\n", encoding="utf-8")
        self.assertEqual(self.verify(self.clean), 1)

    def test_only_plain_bounded_reports(self) -> None:
        for document in (b'<!DOCTYPE testsuite>' + self.clean,
                         self.clean.ljust(16 * 1024 * 1024 + 1), self.clean[:-1]):
            with self.subTest(size=len(document)):
                self.assertEqual(self.verify(document), 1)


if __name__ == "__main__":
    unittest.main()
