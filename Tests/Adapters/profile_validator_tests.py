"""Unit tests for Tools/Profiles/profile_validator.py and Profiles/Schemas/."""

from __future__ import annotations

import argparse
import contextlib
import io
import json
import re
import struct
from pathlib import Path
import sys
import tempfile
from unittest.mock import patch

SCRIPT_DIR = Path(__file__).resolve().parent
SINGLE_WINDOW_ROOT = SCRIPT_DIR.parent.parent
sys.path.insert(0, str(SINGLE_WINDOW_ROOT / "Tools/Profiles"))

import check_installed_client as check
from profile_validator import (  # noqa: E402
    MANDATORY_CAPABILITIES,
    OPTIONAL_PUBLIC_SYMBOL_CHECKS,
    ObservedClient,
    ProfileValidationError,
    SEMANTIC_SYMBOL_SPECS,
    _read_windows_product_version,
    compute_bytes_sha256,
    discover_and_validate_profile,
    parse_json_strict,
    validate_schemas_directory,
    verify_optional_public_symbols_in_metadata_binary,
    verify_symbols_in_metadata_binary,
)

ASSEMBLY_SHA = "1" * 64
METADATA_SHA = "2" * 64
PLAYER_SHA = "3" * 64


def require(condition: object, message: str = "Profile check failed") -> None:
    # These checks must still run when Python inherits PYTHONOPTIMIZE from CI.
    if not condition:
        raise AssertionError(message)


def write_fixture_bundle(
    bundle_dir: Path,
    *,
    version: str = "9.1.2.3",
    engine: str = "6001.2.3f4",
    provenance: str = "fixture-py",
    revision: str = "rev-py-1",
    bus_target: str = "sym_bus_py",
    include_optional_profiler: bool = True,
    omit_mandatory_cap: str | None = None,
    omit_symbol: str | None = None,
    write_symbols: bool = True,
    playability_claim: bool = False,
    require_isolation: bool = False,
    static_isolation: list | None = None,
    shared_options: dict | None = None,
    asm_sha: str = ASSEMBLY_SHA,
    meta_sha: str = METADATA_SHA,
    player_sha: str = PLAYER_SHA,
) -> None:
    bundle_dir.mkdir(parents=True, exist_ok=True)
    symbols = {}
    for sem_key, (kind, _, is_opt) in SEMANTIC_SYMBOL_SPECS.items():
        if sem_key == omit_symbol:
            continue
        if is_opt and not include_optional_profiler:
            continue
        target = bus_target if sem_key == "session.event_bus.type" else f"sym_{sem_key.replace('.', '_')}"
        symbols[sem_key] = {"target": target, "kind": kind}
    for key, entry in symbols.items():
        if key.startswith("ui.") and entry["kind"] in ("method", "field"):
            entry["owner_type"] = symbols[key.rsplit(".", 1)[0] + ".type"]["target"]

    symbols_doc = {
        "schema_version": 1,
        "client_version": version,
        "provenance": provenance,
        "catalog_revision": revision,
        "metadata_sha256": meta_sha,
        "symbols": symbols,
    }
    if static_isolation is not None:
        symbols_doc["static_isolation"] = static_isolation
    if shared_options is not None:
        symbols_doc["shared_options"] = shared_options
    sym_bytes = (json.dumps(symbols_doc, indent=2) + "\n").encode("utf-8")
    if write_symbols:
        (bundle_dir / "symbols.json").write_bytes(sym_bytes)

    mandatory = [c for c in MANDATORY_CAPABILITIES if c != omit_mandatory_cap]
    if require_isolation:
        mandatory.append("SecondaryCompositorIsolation")
    profile_doc = {
        "schema_version": 1,
        "client_version": version,
        "engine_version": engine,
        "assembly_sha256": asm_sha,
        "metadata_sha256": meta_sha,
        "unity_player_sha256": player_sha,
        "provenance": provenance,
        "catalog_revision": revision,
        "symbols_file": "symbols.json",
        "symbols_sha256": compute_bytes_sha256(sym_bytes),
        "capabilities": {
            "mandatory": mandatory,
            "optional_counters": ["ProfilerRecorderCounters", "ProcessMemoryCounters"],
        },
        "verification": {
            "static_only": True,
            "runtime_playability_verified": playability_claim,
        },
    }
    (bundle_dir / "profile.json").write_text(json.dumps(profile_doc, indent=2) + "\n", encoding="utf-8")


def expect_error(fn, expected_code: str, label: str) -> None:
    try:
        fn()
    except ProfileValidationError as exc:
        if exc.code != expected_code:
            raise AssertionError(f"{label}: expected {expected_code}, got {exc.code} ({exc})") from exc
        return
    raise AssertionError(f"{label}: expected {expected_code}, but succeeded")


def test_compositor_field_owner() -> None:
    # The same names exist in both catalogs, but only the base declares this field.
    strings = b"\0Base\0Derived\0running\0"
    types = bytearray(2 * 82)
    struct.pack_into("<I", types, 0, strings.index(b"Base"))
    struct.pack_into("<H", types, 62, 1)
    struct.pack_into("<I", types, 82, strings.index(b"Derived"))
    fields = struct.pack("<III", strings.index(b"running"), 1, 0x04000001)
    data = bytearray(380)
    struct.pack_into("<II", data, 0, 0xFAB11BAF, 39)
    for section, body, count in [(2, strings, 4), (5, b"", 0), (11, fields, 1), (19, types, 2)]:
        struct.pack_into("<III", data, 8 + section * 12, len(data), len(body), count)
        data.extend(body)
    with tempfile.TemporaryDirectory(prefix="sw_py_meta_") as tmp:
        path = Path(tmp) / "global-metadata.dat"
        path.write_bytes(data)
        key = "session.compositor.running_field"
        field = {"kind": "field", "target": "running", "owner_type": "Derived"}
        catalog = {"symbols": {key: field}}
        require(verify_symbols_in_metadata_binary(path, catalog) == ([], [key]))
        field["owner_type"] = "Base"
        require(verify_symbols_in_metadata_binary(path, catalog) == ([key], []))
        path.write_bytes(data[:-1])
        expect_error(lambda: verify_symbols_in_metadata_binary(path, catalog), "INVALID_METADATA", "truncated")


def test_audio_overload_selection() -> None:
    strings = b"\0Manager\0Create\0System\0String\0"
    types = bytearray(2 * 82)
    struct.pack_into("<I", types, 0, strings.index(b"Manager"))
    struct.pack_into("<H", types, 58, 2)
    struct.pack_into("<III", types, 82, strings.index(b"String"), strings.index(b"System"), 7)
    methods = bytearray(64)
    for index in range(2):
        struct.pack_into("<I", methods, index * 32, strings.index(b"Create"))
        struct.pack_into("<i", methods, index * 32 + 14, index * 2)
        struct.pack_into("<H", methods, index * 32 + 30, 2)
    key = "audio.manager.try_create_event_instance_method"
    catalog = {"symbols": {key: {"kind": "method", "target": "Create", "owner_type": "Manager"}}}
    with tempfile.TemporaryDirectory(prefix="sw_py_meta_") as tmp:
        path = Path(tmp) / "global-metadata.dat"
        for first, second, unique in [(7, 1, True), (7, 7, False), (1, 1, False)]:
            parameters = bytearray(48)
            struct.pack_into("<I", parameters, 8, first)
            struct.pack_into("<I", parameters, 32, second)
            data = bytearray(380)
            struct.pack_into("<II", data, 0, 0xFAB11BAF, 39)
            for section, body, count in [(2, strings, 5), (5, methods, 2), (10, parameters, 4),
                                         (11, b"", 0), (19, types, 2)]:
                struct.pack_into("<III", data, 8 + section * 12, len(data), len(body), count)
                data.extend(body)
            path.write_bytes(data)
            require(verify_symbols_in_metadata_binary(path, catalog) == (([key], []) if unique else ([], [key])))


def test_private_bundle_checks(observed: ObservedClient) -> None:
    with patch.dict("os.environ", {"PATH": "."}):
        try:
            check.git_executable()
        except FileNotFoundError:
            pass
        else:
            raise AssertionError("A relative PATH cannot authorize a Git executable")
    with tempfile.TemporaryDirectory(prefix="sw_py_prof_") as tmp:
        root = Path(tmp)
        write_fixture_bundle(root)
        meta = vars(observed)
        checked = []

        def git_check(args, **kwargs):
            if not Path(args[0]).is_absolute():
                raise AssertionError("Git must be resolved outside the working directory")
            checked.append(Path(args[-1]).name)
            return check.subprocess.CompletedProcess(args, int(checked[-1] == "symbols.json"))

        stdout = io.StringIO()
        with (patch.object(sys, "argv", ["check", "--profiles-root", str(root)]),
              patch.object(check, "resolve_installed_client_root", return_value=root),
              patch.object(check, "read_installed_client_metadata", return_value=meta),
              patch.object(check, "verify_symbols_in_metadata_binary", return_value=([], [])),
              patch.object(check, "verify_optional_public_symbols_in_metadata_binary", return_value=([], [])),
              patch.object(check.subprocess, "run", side_effect=git_check),
              contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(io.StringIO())):
            require(check.main() == 1, "A tracked catalog must block the static precheck")
            require(set(checked) == {"profile.json", "symbols.json"})
            require("PASS" not in stdout.getvalue())

        with (patch.object(sys, "argv", ["check", "--client-version", "1.2.3"]),
              patch.object(check, "resolve_installed_client_root", return_value=root),
              patch.object(check, "read_installed_client_metadata", return_value=meta),
              patch.object(check, "discover_and_validate_profile", side_effect=AssertionError("conflicting override")),
              contextlib.redirect_stderr(io.StringIO())):
            require(check.main() != 0)

        fallback = root / "Ankama/Dofus-dofus3"
        fallback.mkdir(parents=True)
        with patch.dict("os.environ", {"LOCALAPPDATA": str(root), "DOFUS_CLIENT_ROOT": str(root / "absent")}, clear=True):
            try:
                check.resolve_installed_client_root()
            except FileNotFoundError:
                pass
            else:
                raise AssertionError("An invalid explicit root must not select a different installation")


def test_profile_input_limits(observed: ObservedClient) -> None:
    with tempfile.TemporaryDirectory(prefix="sw_py_prof_") as tmp:
        root = Path(tmp)
        def load():
            return discover_and_validate_profile(root, observed)

        for name in ("profile.json", "symbols.json"):
            write_fixture_bundle(root)
            path = root / name
            path.write_bytes(path.read_bytes().ljust(4 * 1024 * 1024 + 1, b" "))
            expect_error(load, "JSON_TOO_LARGE", name)
        for revision in ("rev\nnext", "rev\x1bmore"):
            write_fixture_bundle(root, revision=revision)
            expect_error(load, "INVALID_PROFILE_FIELD", "control in revision")
        (root / "profile.json").write_bytes(b'{"x":"\xff"}')
        expect_error(load, "INVALID_JSON", "invalid UTF-8")
        require(parse_json_strict(json.dumps({"key": '["' * 40}), "fixture") == {"key": '["' * 40})
        require(parse_json_strict("[" * 32 + "0" + "]" * 32, "fixture"))
        for value in ("NaN", "Infinity", "1e9999", "[" * 33 + "0" + "]" * 33, "[" * 2000 + "]" * 2000):
            expect_error(lambda value=value: parse_json_strict(value, "fixture"), "INVALID_JSON", "invalid JSON")
        try:
            parse_json_strict('{"private-label":1,"private-label":2}', "fixture")
        except ProfileValidationError as exc:
            require(exc.code == "DUPLICATE_JSON_KEY" and "private-label" not in str(exc))
        else:
            raise AssertionError("Duplicate key not rejected")
        for name in ("profile.json", "symbols.json"):
            write_fixture_bundle(root)
            alias = root / "alias"
            alias.hardlink_to(root / name)
            expect_error(load, "UNSAFE_PATH", name)
            alias.unlink()


def run_tests(repo_root: Path) -> None:
    validate_schemas_directory(repo_root / "Profiles/Schemas")
    test_compositor_field_owner()
    test_audio_overload_selection()
    require(SEMANTIC_SYMBOL_SPECS.get("ui.element.party_toggle") == (
        "element", "SecondaryCompositorIsolation", False))
    require(SEMANTIC_SYMBOL_SPECS.get("ui.dofus_tab.set_text_method") == (
        "method", "SecondaryCompositorIsolation", False))
    require(SEMANTIC_SYMBOL_SPECS.get("ui.header_widget.right_button_field") == (
        "field", "SecondaryCompositorIsolation", False))

    observed = ObservedClient(
        client_version="9.1.2.3",
        engine_version="6001.2.3f4",
        assembly_sha256=ASSEMBLY_SHA,
        metadata_sha256=METADATA_SHA,
        unity_player_sha256=PLAYER_SHA,
        provenance="fixture-py",
        catalog_revision="rev-py-1",
    )

    test_private_bundle_checks(observed)
    test_profile_input_limits(observed)
    # Valid profile
    with tempfile.TemporaryDirectory(prefix="sw_py_prof_") as tmp:
        root = Path(tmp)
        write_fixture_bundle(root / "9.1.2.3")
        bundle = discover_and_validate_profile(root, observed)
        require(not bundle.runtime_playability_verified)
        require(len(bundle.effective_mandatory) == len(MANDATORY_CAPABILITIES))
        require("ProfilerRecorderCounters" in bundle.effective_optional)

        for key, changes in (
            ("ui.dofus_tab.set_text_method", {"owner_type": "foreign"}),
            ("ui.header_widget.right_button_field", {"owner_type": "foreign"}),
            ("ui.element.party_toggle", {"target": "invalid\0name"}),
            ("ui.element.party_toggle", {"owner_type": "foreign"}),
        ):
            symbols = json.loads(bundle.symbols_path.read_bytes())
            symbols["symbols"][key].update(changes)
            bundle.symbols_path.write_text(json.dumps(symbols), encoding="utf-8")
            profile = json.loads(bundle.profile_path.read_bytes())
            profile["symbols_sha256"] = compute_bytes_sha256(bundle.symbols_path.read_bytes())
            bundle.profile_path.write_text(json.dumps(profile), encoding="utf-8")
            expect_error(lambda: discover_and_validate_profile(root, observed), "INVALID_SYMBOL_CATALOG", key)
            write_fixture_bundle(root / "9.1.2.3")

    # Missing optional counter symbols still succeeds with explicit Unavailable
    with tempfile.TemporaryDirectory(prefix="sw_py_prof_") as tmp:
        root = Path(tmp)
        write_fixture_bundle(root / "9.1.2.3", include_optional_profiler=False)
        bundle = discover_and_validate_profile(root, observed)
        require("ProfilerRecorderCounters" not in bundle.effective_optional)
        require("ProfilerRecorderCounters" in bundle.unavailable_optional)

    # Duplicate JSON key rejected
    with tempfile.TemporaryDirectory(prefix="sw_py_prof_") as tmp:
        root = Path(tmp)
        (root / "9.1.2.3").mkdir()
        (root / "9.1.2.3/profile.json").write_text('{"schema_version":1,"schema_version":1}', encoding="utf-8")
        expect_error(lambda: discover_and_validate_profile(root, observed), "DUPLICATE_JSON_KEY", "dup_key")

    # Tampered catalog hash rejected
    with tempfile.TemporaryDirectory(prefix="sw_py_prof_") as tmp:
        root = Path(tmp)
        write_fixture_bundle(root / "9.1.2.3")
        with (root / "9.1.2.3/symbols.json").open("ab") as f:
            f.write(b" ")
        expect_error(lambda: discover_and_validate_profile(root, observed), "CATALOG_HASH_MISMATCH", "tampered")

    # Ambiguous profiles without provenance rejected
    with tempfile.TemporaryDirectory(prefix="sw_py_prof_") as tmp:
        root = Path(tmp)
        write_fixture_bundle(root / "a", provenance="prov-a")
        write_fixture_bundle(root / "b", provenance="prov-b")
        obs_no_prov = ObservedClient(
            client_version="9.1.2.3",
            engine_version="6001.2.3f4",
            assembly_sha256=ASSEMBLY_SHA,
            metadata_sha256=METADATA_SHA,
        )
        expect_error(lambda: discover_and_validate_profile(root, obs_no_prov), "AMBIGUOUS_PROFILE", "ambiguous")
        write_fixture_bundle(root / "b", version="9.1.2.4", provenance="prov-b")
        expect_error(lambda: discover_and_validate_profile(root, obs_no_prov), "AMBIGUOUS_PROFILE", "duplicate digests")

    # Missing mandatory symbol blocks validation
    with tempfile.TemporaryDirectory(prefix="sw_py_prof_") as tmp:
        root = Path(tmp)
        write_fixture_bundle(root / "9.1.2.3", omit_symbol="session.connection.type")
        expect_error(
            lambda: discover_and_validate_profile(root, observed),
            "MISSING_MANDATORY_CAPABILITY",
            "missing_mandatory_symbol",
        )

    with tempfile.TemporaryDirectory(prefix="sw_py_prof_") as tmp:
        root = Path(tmp)
        write_fixture_bundle(root / "9.1.2.3", omit_symbol="session.compositor.running_field")
        expect_error(
            lambda: discover_and_validate_profile(root, observed),
            "MISSING_MANDATORY_CAPABILITY",
            "missing_compositor_running_field",
        )

    # Playability claim rejected
    with tempfile.TemporaryDirectory(prefix="sw_py_prof_") as tmp:
        root = Path(tmp)
        write_fixture_bundle(root / "9.1.2.3", playability_claim=True)
        expect_error(
            lambda: discover_and_validate_profile(root, observed),
            "RUNTIME_PLAYABILITY_CLAIM_REJECTED",
            "playability_claim",
        )

    # Unknown version & hash mismatch
    with tempfile.TemporaryDirectory(prefix="sw_py_prof_") as tmp:
        root = Path(tmp)
        write_fixture_bundle(root / "9.1.2.3")
        obs_unknown = ObservedClient("9.1.2.9", "6001.2.3f4", ASSEMBLY_SHA, METADATA_SHA)
        expect_error(lambda: discover_and_validate_profile(root, obs_unknown), "UNKNOWN_CLIENT_VERSION", "unknown_ver")
        obs_bad_asm = ObservedClient("9.1.2.3", "6001.2.3f4", "a" * 64, METADATA_SHA, provenance="fixture-py")
        expect_error(lambda: discover_and_validate_profile(root, obs_bad_asm), "ASSEMBLY_HASH_MISMATCH", "bad_asm")

    sample_shared_options = {
        "container_namespace": "Ns.Opt",
        "container_type": "GameOpts",
        "container_base_namespace": "Ns.Base",
        "container_base_type": "OptsCont`1",
        "slider_value_namespace": "Ns.Ui",
        "slider_value_type": "SliderVal",
        "slider_mute_field": "isMute",
        "slider_value_field": "value",
        "option_base_namespace": "Ns.Base",
        "option_base_type": "Opt`1",
        "option_value_field": "m_value",
        "option_scope_field": "m_scope",
        "option_is_loaded_method": "IsLoaded",
        "option_set_method": "set_val",
        "service_load_all_method": "LoadAll",
        "service_account_loaded_method": "OnAcc",
        "service_character_entry_method": "OnChar",
        "service_game_stopped_method": "OnStop",
        "service_subscribe_after_load_method": "SubAfter",
        "entries": [{"field": "fps", "kind": "integer"}],
    }

    for missing in ("session.fight_input.type", "audio.manager.type"):
        with tempfile.TemporaryDirectory(prefix="sw_py_prof_") as tmp:
            root = Path(tmp)
            write_fixture_bundle(
                root / "9.1.2.3",
                omit_symbol=missing,
                require_isolation=True,
                static_isolation=[{"namespace": "", "name": "Foo", "mode": "mutable"}],
                shared_options=sample_shared_options,
            )
            expect_error(lambda root=root: discover_and_validate_profile(root, observed),
                         "MISSING_MANDATORY_CAPABILITY", missing)

    for entries in (None, []):
        with tempfile.TemporaryDirectory(prefix="sw_py_prof_") as tmp:
            root = Path(tmp)
            write_fixture_bundle(
                root / "9.1.2.3",
                require_isolation=True,
                static_isolation=entries,
                shared_options=sample_shared_options,
            )
            expect_error(
                lambda root=root: discover_and_validate_profile(root, observed),
                "INVALID_SYMBOL_CATALOG",
                "missing_isolation_table",
            )

    # Strict shared_options validation consistency (missing with isolation, empty entries, duplicate)
    with tempfile.TemporaryDirectory(prefix="sw_py_prof_") as tmp:
        root = Path(tmp)
        write_fixture_bundle(
            root / "9.1.2.3",
            require_isolation=True,
            static_isolation=[{"namespace": "", "name": "Foo", "mode": "mutable"}],
            shared_options=None,
        )
        expect_error(
            lambda: discover_and_validate_profile(root, observed),
            "INVALID_SYMBOL_CATALOG",
            "missing_shared_options_for_isolation",
        )

    with tempfile.TemporaryDirectory(prefix="sw_py_prof_") as tmp:
        root = Path(tmp)
        empty_so = dict(sample_shared_options, entries=[])
        write_fixture_bundle(
            root / "9.1.2.3",
            require_isolation=True,
            static_isolation=[{"namespace": "", "name": "Foo", "mode": "mutable"}],
            shared_options=empty_so,
        )
        expect_error(
            lambda: discover_and_validate_profile(root, observed),
            "INVALID_SYMBOL_CATALOG",
            "empty_shared_options_entries",
        )

    with tempfile.TemporaryDirectory(prefix="sw_py_prof_") as tmp:
        root = Path(tmp)
        dup_so = dict(
            sample_shared_options,
            entries=[{"field": "fps", "kind": "integer"}, {"field": "fps", "kind": "integer"}],
        )
        write_fixture_bundle(
            root / "9.1.2.3",
            shared_options=dup_so,
        )
        expect_error(
            lambda: discover_and_validate_profile(root, observed),
            "INVALID_SYMBOL_CATALOG",
            "dup_shared_options_entries",
        )

    # Valid, exclude_fields, invalid-mode, and duplicate static_isolation entries
    with tempfile.TemporaryDirectory(prefix="sw_py_prof_") as tmp:
        root = Path(tmp)
        write_fixture_bundle(
            root / "9.1.2.3",
            static_isolation=[
                {"namespace": "", "name": "Foo", "mode": "mutable", "exclude_fields": ["s_cache"]},
                {"namespace": "Core.UI", "name": "Bar", "mode": "mutable_and_readonly_collections"},
            ],
        )
        bundle = discover_and_validate_profile(root, observed)
        require(len(bundle.symbols["static_isolation"]) == 2)
        require(bundle.symbols["static_isolation"][0]["exclude_fields"] == ["s_cache"])

    with tempfile.TemporaryDirectory(prefix="sw_py_prof_") as tmp:
        root = Path(tmp)
        write_fixture_bundle(
            root / "9.1.2.3",
            static_isolation=[
                {"namespace": "", "name": "Foo", "mode": "mutable", "exclude_fields": ["dup", "dup"]},
            ],
        )
        expect_error(
            lambda: discover_and_validate_profile(root, observed),
            "INVALID_SYMBOL_CATALOG",
            "dup_exclude_fields",
        )

    with tempfile.TemporaryDirectory(prefix="sw_py_prof_") as tmp:
        root = Path(tmp)
        write_fixture_bundle(
            root / "9.1.2.3",
            static_isolation=[{"namespace": "", "name": "Foo", "mode": "bogus"}],
        )
        expect_error(
            lambda: discover_and_validate_profile(root, observed),
            "INVALID_SYMBOL_CATALOG",
            "bad_static_iso_mode",
        )

    with tempfile.TemporaryDirectory(prefix="sw_py_prof_") as tmp:
        root = Path(tmp)
        write_fixture_bundle(
            root / "9.1.2.3",
            static_isolation=[
                {"namespace": "", "name": "Dup", "mode": "mutable"},
                {"namespace": "", "name": "Dup", "mode": "mutable"},
            ],
        )
        expect_error(
            lambda: discover_and_validate_profile(root, observed),
            "INVALID_SYMBOL_CATALOG",
            "dup_static_iso",
        )

    # Installed-client observation parity with C++ ProfileLoader:
    # conflicting release.json / globalgamemanagers versions MUST reject even when hashes match.
    from profile_validator import read_installed_client_metadata

    def write_installed_fixture(client_dir: Path, client_ver: str, engine_ver: str) -> dict[str, str]:
        client_dir.mkdir(parents=True, exist_ok=True)
        data_dir = client_dir / "Fixture_Data"
        meta_dir = data_dir / "il2cpp_data/Metadata"
        meta_dir.mkdir(parents=True, exist_ok=True)
        (client_dir / "GameAssembly.dll").write_bytes(b"py-fixture-asm")
        (client_dir / "UnityPlayer.dll").write_bytes(b"py-fixture-player")
        (meta_dir / "global-metadata.dat").write_bytes(b"py-fixture-meta")
        if client_ver:
            (client_dir / "release.json").write_text(json.dumps({"version": client_ver}), encoding="utf-8")
        if engine_ver:
            ggm = bytearray(48)
            ggm[11] = 22
            ggm.extend(engine_ver.encode("ascii") + b"\x00")
            ggm.extend(b"\x00" * max(0, 128 - len(ggm)))
            (data_dir / "globalgamemanagers").write_bytes(bytes(ggm))
        return read_installed_client_metadata(client_dir)

    with tempfile.TemporaryDirectory(prefix="sw_py_inst_") as tmp:
        base = Path(tmp)
        meta = write_installed_fixture(base / "client_ver_conflict", "9.1.2.4", "6001.2.3f1")
        require(meta["client_version"] == "9.1.2.4" and meta["engine_version"] == "6001.2.3f1")
        release = base / "client_ver_conflict/release.json"
        for raw in ('{"version":"1.0.0","version":"9.1.2.4"}', '[]',
                    '{"version":"9.1.2.4"}'.ljust(256 * 1024 + 1)):
            release.write_text(raw, encoding="utf-8")
            with patch.dict("os.environ", {}, clear=True):
                require(not read_installed_client_metadata(release.parent)["client_version"])
        obs_conflict = ObservedClient(
            client_version=meta["client_version"],
            engine_version=meta["engine_version"],
            assembly_sha256=meta["assembly_sha256"],
            metadata_sha256=meta["metadata_sha256"],
            unity_player_sha256=meta["unity_player_sha256"],
            provenance="fixture-py",
        )
        prof_dir = base / "profiles_ver"
        write_fixture_bundle(
            prof_dir / "9.1.2.3",
            version="9.1.2.3",
            engine="6001.2.3f1",
            asm_sha=meta["assembly_sha256"],
            meta_sha=meta["metadata_sha256"],
            player_sha=meta["unity_player_sha256"],
        )
        expect_error(
            lambda: discover_and_validate_profile(prof_dir, obs_conflict),
            "UNKNOWN_CLIENT_VERSION",
            "installed_client_ver_conflict",
        )

        meta_eng = write_installed_fixture(base / "engine_ver_conflict", "9.1.2.3", "6001.2.3f1")
        obs_eng = ObservedClient(
            client_version=meta_eng["client_version"],
            engine_version=meta_eng["engine_version"],
            assembly_sha256=meta_eng["assembly_sha256"],
            metadata_sha256=meta_eng["metadata_sha256"],
            unity_player_sha256=meta_eng["unity_player_sha256"],
            provenance="fixture-py",
        )
        prof_eng = base / "profiles_eng"
        write_fixture_bundle(
            prof_eng / "9.1.2.3",
            version="9.1.2.3",
            engine="6001.2.4f1",
            asm_sha=meta_eng["assembly_sha256"],
            meta_sha=meta_eng["metadata_sha256"],
            player_sha=meta_eng["unity_player_sha256"],
        )
        expect_error(
            lambda: discover_and_validate_profile(prof_eng, obs_eng),
            "ENGINE_VERSION_MISMATCH",
            "installed_engine_ver_conflict",
        )

    # C++ <-> Python semantic symbol catalog parity check.
    header_path = repo_root / "Runtime/Adapters/Compatibility/Dofus/SemanticSymbolKey.h"
    header_text = header_path.read_text(encoding="utf-8")
    specs_start = header_text.find("kSemanticSymbolSpecs")
    require(specs_start >= 0, "kSemanticSymbolSpecs not found in SemanticSymbolKey.h")
    specs_block = header_text[specs_start:]
    cpp_spec_re = re.compile(
        r'\{\s*SemanticSymbolKey::([A-Za-z0-9_]+)\s*,\s*'
        r'"([^"]+)"\s*,\s*'
        r'SymbolKind::(Type|Method|Field|Element)\s*,\s*'
        r'core::diagnostics::CapabilityId::([A-Za-z0-9_]+)\s*,\s*'
        r'(true|false)\s*\}'
    )
    cpp_specs = {}
    for match in cpp_spec_re.finditer(specs_block):
        _, canonical_name, kind_cpp, cap_cpp, opt_cpp = match.groups()
        require(canonical_name not in cpp_specs, f"Duplicate C++ semantic symbol spec: {canonical_name}")
        cpp_specs[canonical_name] = (kind_cpp.lower(), cap_cpp, opt_cpp == "true")

    count_match = re.search(r"Count\s*=\s*(\d+)", header_text)
    require(count_match is not None, "SemanticSymbolKey::Count not found in SemanticSymbolKey.h")
    expected_count = int(count_match.group(1))
    require(len(cpp_specs) == expected_count, (
        f"Parsed {len(cpp_specs)} C++ specs, expected Count={expected_count}"
    ))

    missing_in_py = sorted(set(cpp_specs) - set(SEMANTIC_SYMBOL_SPECS))
    extra_in_py = sorted(set(SEMANTIC_SYMBOL_SPECS) - set(cpp_specs))
    require(not missing_in_py and not extra_in_py, (
        f"C++/Python semantic catalog drift: missing_in_py={missing_in_py}, extra_in_py={extra_in_py}"
    ))
    for key, cpp_val in cpp_specs.items():
        py_val = SEMANTIC_SYMBOL_SPECS[key]
        require(py_val == cpp_val, f"Spec mismatch for {key}: C++={cpp_val} vs Python={py_val}")
    schema = json.loads((repo_root / "Profiles/Schemas/symbols.schema.json").read_bytes())
    names = schema["properties"]["symbols"]["propertyNames"]["enum"]
    require(len(names) == len(set(names)) and set(names) == set(cpp_specs))

    # Non-blocking optional public API probe handles missing symbols gracefully.
    require(len(OPTIONAL_PUBLIC_SYMBOL_CHECKS) >= 6)
    with tempfile.TemporaryDirectory(prefix="sw_py_pub_") as tmp:
        meta_path = Path(tmp) / "global-metadata.dat"
        strings = b"\0UnityEngine\0Application\0get_targetFrameRate\0set_targetFrameRate\0"
        types = bytearray(82)
        struct.pack_into("<I", types, 0, strings.index(b"Application"))
        struct.pack_into("<I", types, 4, strings.index(b"UnityEngine"))
        struct.pack_into("<i", types, 30, 0)
        struct.pack_into("<H", types, 58, 2)
        methods = bytearray(2 * 32)
        struct.pack_into("<I", methods, 0, strings.index(b"get_targetFrameRate"))
        struct.pack_into("<H", methods, 4, 0)
        struct.pack_into("<I", methods, 32, strings.index(b"set_targetFrameRate"))
        struct.pack_into("<H", methods, 36, 0)
        header = bytearray(380)
        struct.pack_into("<II", header, 0, 0xFAB11BAF, 39)
        cursor = len(header)
        for sec_num, blob, cnt in ((2, strings, 0), (5, methods, 2), (11, b"", 0), (19, types, 1)):
            struct.pack_into("<III", header, 8 + sec_num * 12, cursor, len(blob), cnt)
            cursor += len(blob)
        meta_path.write_bytes(bytes(header) + strings + bytes(methods) + bytes(types))
        document_only = {"symbols": {"ui.element.party_toggle": {"target": "node", "kind": "element"}}}
        require(verify_symbols_in_metadata_binary(meta_path, document_only) == ([], []))
        present_pub, missing_pub = verify_optional_public_symbols_in_metadata_binary(meta_path)
        require("public.application.get_target_frame_rate" in present_pub)
        require("public.application.set_target_frame_rate" in present_pub)
        require("public.slot.refresh_method" in missing_pub)

    # Security regression: profile_validator must not spawn pwsh/subprocess for version info.
    validator_src = (repo_root / "Tools/Profiles/profile_validator.py").read_text(encoding="utf-8")
    require("import subprocess" not in validator_src)
    require("pwsh" not in validator_src)
    tricky_path = Path("C:/nonexistent/O'Brien'; Start-Process calc; '/UnityPlayer.dll")
    require(_read_windows_product_version(tricky_path) == "")

    # Structural static-leak scanner regression: detects untracked mutable session-service statics
    # while ignoring readonly fields, already tracked classes, and dedicated-swap classes.
    import auto_resolve_profile as arp
    import dump_parser as dp

    def make_cls(ns: str, name: str, fields):
        c = dp.ClassDef(name=name, namespace=ns, kind="class", parents=[], typedef_index=0)
        c.fields = fields
        return c

    c_leak = make_cls("", "xyz", [
        dp.FieldDef(name="s_world", type_name="frx", is_static=True, is_const=False, is_readonly=False, offset=0, attrs=0x10, index=0),
    ])
    c_readonly = make_cls("", "roc", [
        dp.FieldDef(name="s_bus", type_name="fnb", is_static=True, is_const=False, is_readonly=True, offset=0, attrs=0x30, index=0),
    ])
    c_tracked = make_cls("", "trk", [
        dp.FieldDef(name="s_bus", type_name="fnb", is_static=True, is_const=False, is_readonly=False, offset=0, attrs=0x10, index=0),
    ])
    c_dedicated = make_cls("", "ded", [
        dp.FieldDef(name="s_world", type_name="frx", is_static=True, is_const=False, is_readonly=False, offset=0, attrs=0x10, index=0),
    ])
    c_third_party = make_cls("UnityEngine.UIElements", "Panel", [
        dp.FieldDef(name="s_bus", type_name="fnb", is_static=True, is_const=False, is_readonly=False, offset=0, attrs=0x10, index=0),
    ])
    syn_idx = dp.DumpIndex(classes=[c_leak, c_readonly, c_tracked, c_dedicated, c_third_party])
    anchors = {"fnb": "EVENT_BUS_IFACE", "frx": "WORLD_PROVIDER_IFACE"}
    dedicated = arp.collect_dedicated_handled_classes({
        "session.entity_factory.root": {"namespace": "", "owner_type": "ded", "target": "f", "kind": "field"},
    })
    findings = arp.scan_untracked_mutable_statics(
        syn_idx, anchors, tracked={("", "trk")}, dedicated=dedicated
    )
    require(len(findings) == 1, f"Expected 1 leak finding, got {findings}")
    require(findings[0]["name"] == "xyz")
    require(findings[0]["fields"][0]["role"] == "WORLD_PROVIDER_IFACE")


def main() -> int:
    parser = argparse.ArgumentParser(description="Validate Tools/Profiles validator and schemas.")
    parser.add_argument("--repo-root", type=Path, default=SINGLE_WINDOW_ROOT)
    args = parser.parse_args()
    run_tests(args.repo_root)
    print("PASS: Tools/Profiles metadata, validator and schema tests passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
