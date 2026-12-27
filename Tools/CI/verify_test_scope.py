"""Verify that CTest executed the exact configured Single Window test scope."""

from __future__ import annotations

import argparse
from collections import Counter
from pathlib import Path
import sys
from xml.etree import ElementTree


class CTestTreeBuilder(ElementTree.TreeBuilder):
    def doctype(self, name: str, pubid: str | None, system: str | None) -> None:
        raise ValueError("CTest reports cannot declare a document type.")


def read_report(path: Path) -> ElementTree.Element:
    # CTest writes plain XML. Reject declarations before any entity is expanded.
    parser = ElementTree.XMLParser(target=CTestTreeBuilder())
    remaining = 16 * 1024 * 1024
    with path.open("rb") as stream:
        while chunk := stream.read(min(65536, remaining + 1)):
            remaining -= len(chunk)
            if remaining < 0:
                raise ValueError("CTest report exceeds 16 MiB.")
            parser.feed(chunk)
    return parser.close()


def verify_junit_scope(expected: set[str], suite: ElementTree.Element) -> str:
    if not expected or suite.tag != "testsuite":
        raise ValueError("Empty expected test list or invalid CTest JUnit XML.")
    cases = suite.findall("testcase")
    counts = Counter(case.get("name", "") for case in cases)
    missing = expected - counts.keys()
    extra = counts.keys() - expected
    repeated = {name for name, count in counts.items() if count > 1}
    unsuccessful = {
        case.get("name", "")
        for case in cases
        if case.get("status") != "run"
        or any(case.find(tag) is not None for tag in ("error", "failure", "skipped"))
    }
    problems = []
    for label, names in (
        ("missing", missing),
        ("unexpected", extra),
        ("duplicate", repeated),
        ("failed_or_skipped", unsuccessful),
    ):
        if names:
            problems.append(f"{label}: {sorted(names)!r}")
    if suite.get("tests") != str(len(cases)) or any(
        suite.get(key, "0") != "0" for key in ("errors", "failures", "disabled", "skipped")
    ):
        problems.append("JUnit testsuite totals do not match a clean full run.")
    if problems:
        raise ValueError("\n".join(problems))
    return f"Verified {len(expected)} configured Single Window tests executed with 0 failures/skips."


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("expected_tests", type=Path)
    parser.add_argument("--junit", type=Path, required=True)
    args = parser.parse_args()
    try:
        expected = [
            line.strip()
            for line in args.expected_tests.read_text(encoding="utf-8").splitlines()
            if line.strip()
        ]
        if len(set(expected)) != len(expected):
            raise ValueError("Duplicate test in the expected CTest scope.")
        summary = verify_junit_scope(set(expected), read_report(args.junit))
        print(summary)
        return 0
    except (OSError, ValueError, ElementTree.ParseError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
