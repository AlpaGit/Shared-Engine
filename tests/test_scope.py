"""Compare les cibles CMake configurées à l'inventaire des sources communes."""

import argparse
import sys
from collections import Counter
from pathlib import Path
from xml.etree import ElementTree

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
from core_build import CORE_DIR, CORE_SOURCES


def describe_scope(inventory: Path, *, require_all: bool = False) -> str:
    sources = set(CORE_SOURCES)
    linked, compiled = set(), set()
    for row in inventory.read_text(encoding="utf-8").splitlines():
        kind, path = row.split("\t", 1)
        if kind == "EXECUTABLE":
            linked.add(Path(path))
        elif kind == "OBJECT_LIBRARY":
            compiled.add(Path(path))
    objects_only = (sources & compiled) - linked
    missing = sources - linked - compiled
    if require_all and missing:
        names = ", ".join(path.relative_to(CORE_DIR).as_posix() for path in sorted(missing))
        raise ValueError(f"Sources absentes de la compilation complète — {names}")
    lines = [
        f"## Sources C++ du cœur ({len(sources)})",
        "",
        f"- Incluses dans un exécutable de test — {len(sources & linked)}",
        f"- Compilées uniquement en objets — {len(objects_only)}",
        f"- Hors des cibles de tests — {len(missing)}",
        "",
        "Ces chiffres décrivent la configuration. La couverture des lignes et des branches se mesure séparément.",
        "",
    ]
    for title, paths in (("Compilation seule", objects_only), ("Hors des cibles", missing)):
        if paths:
            lines.extend([f"### {title}", ""])
            lines.extend(f"- `{path.relative_to(CORE_DIR).as_posix()}`" for path in sorted(paths))
            lines.append("")
    return "\n".join(lines)


def verify_results(expected: set[str], suite: ElementTree.Element) -> str:
    """Vérifie le rapport CTest complet, y compris les tests ignorés."""
    if not expected or suite.tag != "testsuite":
        raise ValueError("Inventaire vide ou rapport CTest invalide")
    cases = suite.findall("testcase")
    counts = Counter(case.get("name", "") for case in cases)
    missing = expected - counts.keys()
    extra = counts.keys() - expected
    repeated = {name for name, count in counts.items() if count > 1}
    unsuccessful = {
        case.get("name", "") for case in cases
        if case.get("status") != "run" or any(case.find(tag) is not None for tag in ("error", "failure", "skipped"))
    }
    problems = []
    for label, names in (("absents", missing), ("inattendus", extra), ("doublons", repeated),
                         ("en échec ou ignorés", unsuccessful)):
        if names:
            problems.append(f"Tests {label} — {', '.join(sorted(names))}")
    if suite.get("tests") != str(len(cases)) or any(
        suite.get(key, "0") != "0" for key in ("errors", "failures", "disabled", "skipped")
    ):
        problems.append("Totaux du rapport incompatibles avec une réussite complète")
    if problems:
        raise ValueError("\n".join(problems))
    return f"{len(expected)} tests configurés, tous exécutés avec succès."


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("inventory", type=Path)
    parser.add_argument("--junit", type=Path)
    parser.add_argument("--require-all", action="store_true", help="Exige la compilation de toutes les sources du cœur.")
    args = parser.parse_args()
    if args.junit:
        try:
            names = set(args.inventory.read_text(encoding="utf-8").split())
            print(verify_results(names, ElementTree.parse(args.junit).getroot()))
        except (ValueError, OSError, ElementTree.ParseError) as error:
            sys.exit(str(error))
    else:
        try:
            print(describe_scope(args.inventory, require_all=args.require_all))
        except (ValueError, OSError) as error:
            sys.exit(str(error))
