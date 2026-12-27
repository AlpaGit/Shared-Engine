"""Check project boundaries against the working tree and isolated fixtures."""

from __future__ import annotations

import argparse
from pathlib import Path
import sys
import tempfile
from typing import Dict

SCRIPT_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPT_DIR))

from dependency_rules import Violation, analyze_repository  # noqa: E402

VALID_MINIMAL_CMAKE = """cmake_minimum_required(VERSION 3.20)
project(Fixture LANGUAGES CXX)
add_library(single_window_core STATIC Runtime/Core/Sessions/A.cpp)
set_target_properties(single_window_core PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)
"""


def run_fixture(files: Dict[str, str], expected_code: str | None, label: str) -> None:
    with tempfile.TemporaryDirectory(prefix="sw_arch_t01_") as tmp:
        root = Path(tmp)
        if "CMakeLists.txt" not in files:
            (root / "CMakeLists.txt").write_text(VALID_MINIMAL_CMAKE, encoding="utf-8")
        for rel, content in files.items():
            target = root / rel
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(content, encoding="utf-8")

        violations = analyze_repository(root)
        codes = {v.code for v in violations}
        if expected_code is None:
            if violations:
                raise AssertionError(f"Valid fixture '{label}' rejected:\n{format_violations(violations)}")
        elif expected_code not in codes:
            details = "\n".join(f"  - [{v.code}] {v.path}: {v.detail}" for v in violations)
            raise AssertionError(
                f"Negative fixture '{label}' did NOT fail with expected code '{expected_code}'.\n"
                f"Observed violations:\n{details or '  (none)'}"
            )


def run_boundary_fixtures() -> None:
    run_fixture(
        {"Runtime/Core/Sessions/Consumer.cpp": '#include "../Events/Event.h"\n#include <vector>\n',
         "Runtime/Core/Events/Event.h": "#pragma once\n"},
        None,
        "relative_header_inside_project",
    )
    for include in ('"../../../../Sibling/Private.h"', '<..\\..\\..\\..\\Sibling\\Private.h>',
                    '"Z:/External/Host.h"', '"/external/Host.h"'):
        run_fixture(
            {"Runtime/Core/Sessions/Consumer.cpp": f"#include {include}\n"},
            "INCLUDE_OUTSIDE_PROJECT",
            include,
        )
    for setting in ("streamingMipmapsActive", "streamingMipmapsMaxLevelReduction",
                    "streamingMipmapsMemoryBudget", "globalTextureMipmapLimit", "masterTextureLimit"):
        run_fixture(
            {"Runtime/Adapters/Lifecycle/Example/Tuning.cpp": f'auto method = lookup("set_{setting}", 1);\n'},
            "CLIENT_TEXTURE_QUALITY_OVERRIDE",
            setting,
        )
    for path in ("Runtime/Other/Unclassified.h", "Runtime/Unclassified.cpp"):
        run_fixture({path: "#include <windows.h>\n"}, "UNKNOWN_RUNTIME_MODULE", path)
    for path in ("Runtime/Core/Sessions/Leak.inl", "Runtime/SharedAssets/Loading/Leak.ipp",
                 "Runtime/Bootstrap/Frame/Leak.h"):
        run_fixture({path: 'auto lookup = "il2cpp_domain_get";\n'},
                    "FORBIDDEN_POC_COMPATIBILITY_CONCEPT", path)
    run_fixture(
        {"Runtime/Core/Sessions/Leak.cpp": '#include "Runtime/Adapters/Events/Example/Generated.h"\n'},
        "FORBIDDEN_MODULE_DEPENDENCY",
        "missing_or_generated_adapter_header",
    )
    run_fixture(
        {"Runtime/Adapters/Sessions/Example/Consumer.cpp": '#include "Runtime/Adapters/UI/Example/Widget.inl"\n',
         "Runtime/Adapters/UI/Example/Widget.inl": "#pragma once\n"},
        "ADAPTER_TO_ADAPTER_DEPENDENCY",
        "adapter_inline_implementation",
    )
    run_fixture(
        {"Experiments/AnotherHost/Loader.cpp": 'void f() { ParseStrictJson(read("symbols.json")); }\n'},
        "EXPERIMENTS_CLIENT_COMPAT_LEAK",
        "experimental_host_catalog_parser",
    )
    for folder in ("Presentation/Viewport", "Bootstrap/Presentation", "Bootstrap/Frame", "Bootstrap/Host"):
        run_fixture(
            {f"Runtime/{folder}/PlatformLeak.h": "#include <windows.h>\n"},
            "FORBIDDEN_CORE_HEADER",
            f"platform_leak_{folder}",
        )
    run_fixture(
        {
            "Runtime/Bootstrap/Presentation/Window.cpp": '#include "Runtime/Bootstrap/Host/Bridge.h"\n',
            "Runtime/Bootstrap/Host/Bridge.h": '#include "Runtime/Adapters/Display/Test/Service.h"\n',
            "Runtime/Adapters/Display/Test/Service.h": "#pragma once\n",
        },
        "FORBIDDEN_PORTABLE_ADAPTER",
        "portable_bootstrap_transitive_adapter",
    )
    run_fixture(
        {"Runtime/Bootstrap/Host/Window.h": 'const char* path = "profile.json";\n'},
        "FORBIDDEN_POC_COMPATIBILITY_CONCEPT",
        "portable_bootstrap_catalog",
    )
    run_fixture(
        {"Runtime/Presentation/Viewport/Window.cpp": 'auto player = L"UnityPlayer.dll";\n'},
        "FORBIDDEN_POC_COMPATIBILITY_CONCEPT",
        "portable_player_dependency",
    )
    run_fixture(
        {"Runtime/Core/Sessions/Retry.h": "struct ReloginWaitGuard {};\n"},
        "FORBIDDEN_POC_COMPATIBILITY_CONCEPT",
        "client_relogin_machine_in_core",
    )
    for folder in ("Experiments", "Tools", "Tests"):
        run_fixture(
            {
                "Runtime/Bootstrap/Host/Leak.cpp": f'#include "{folder}/Trial.h"\n',
                f"{folder}/Trial.h": "#pragma once\n",
            },
            "FORBIDDEN_MODULE_DEPENDENCY",
            f"runtime_imports_{folder}",
        )
    run_fixture(
        {"Runtime/Core/Example.h": "constexpr int kSw03Example = 0;\n"},
        "MILESTONE_IDENTIFIER",
        "milestone_in_runtime",
    )
    run_fixture(
        {
            "Runtime/Core/Sessions/BadWin.h": "#pragma once\n#include <windows.h>\n",
        },
        "FORBIDDEN_CORE_HEADER",
        "core_direct_windows_header",
    )

    run_fixture(
        {
            "Runtime/Core/Sessions/BadPosix.h": "#pragma once\n#include <unistd.h>\n",
        },
        "FORBIDDEN_CORE_HEADER",
        "core_direct_posix_header",
    )

    run_fixture(
        {
            "Runtime/Core/Sessions/Inner.h": "#pragma once\n#include <winuser.h>\n",
            "Runtime/Core/Events/Outer.h": '#pragma once\n#include "Runtime/Core/Sessions/Inner.h"\n',
        },
        "FORBIDDEN_CORE_HEADER",
        "core_transitive_windows_header",
    )

    run_fixture(
        {
            "Runtime/Core/Events/BadDx.h": "#pragma once\n#include <d3d12.h>\n",
        },
        "FORBIDDEN_CORE_HEADER",
        "core_directx_header",
    )

    run_fixture(
        {
            "Runtime/Core/Sessions/BadIl2cpp.h": '#pragma once\n#include "il2cpp-api.h"\n',
        },
        "FORBIDDEN_CORE_HEADER",
        "core_il2cpp_header",
    )
    run_fixture(
        {
            "Runtime/Core/Sessions/BadUnity.h": '#pragma once\n#include "Unity/IUnityInterface.h"\n',
        },
        "FORBIDDEN_CORE_HEADER",
        "core_unity_header",
    )

    run_fixture(
        {
            "Runtime/SharedAssets/Loading/AssetKey.h": "#pragma once\nstruct AssetKey {};\n",
            "Runtime/Core/Sessions/BadDep.h": '#pragma once\n#include "Runtime/SharedAssets/Loading/AssetKey.h"\n',
        },
        "FORBIDDEN_MODULE_DEPENDENCY",
        "core_depends_on_shared_assets",
    )

    run_fixture(
        {
            "Tests/Core/Fake.h": "#pragma once\nstruct Fake {};\n",
            "Runtime/Core/Sessions/BadTestDep.h": '#pragma once\n#include "Tests/Core/Fake.h"\n',
        },
        "FORBIDDEN_MODULE_DEPENDENCY",
        "runtime_depends_on_tests",
    )

    run_fixture(
        {
            "Runtime/Presentation/Tabs/TabStrip.h": "#pragma once\nstruct TabStrip {};\n",
            "Runtime/SharedAssets/Loading/BadShared.h": (
                '#pragma once\n#include "Runtime/Presentation/Tabs/TabStrip.h"\n'
            ),
        },
        "FORBIDDEN_MODULE_DEPENDENCY",
        "shared_assets_depends_on_presentation",
    )

    run_fixture(
        {
            "Runtime/Adapters/Rendering/Unity/CameraBinding.h": "#pragma once\nstruct CameraBinding {};\n",
            "Runtime/Presentation/Viewport/BadView.h": (
                '#pragma once\n#include "Runtime/Adapters/Rendering/Unity/CameraBinding.h"\n'
            ),
        },
        "FORBIDDEN_MODULE_DEPENDENCY",
        "presentation_depends_on_adapter",
    )

    run_fixture(
        {
            "Runtime/Presentation/Tabs/TabStrip.h": "#pragma once\nstruct TabStrip {};\n",
            "Runtime/Adapters/Input/Unity/BadInput.h": (
                '#pragma once\n#include "Runtime/Presentation/Tabs/TabStrip.h"\n'
            ),
        },
        "FORBIDDEN_MODULE_DEPENDENCY",
        "adapter_depends_on_presentation",
    )

    run_fixture(
        {
            "Runtime/Adapters/LooseAdapter.h": "#pragma once\nstruct Loose {};\n",
        },
        "ADAPTER_PATH_INVALID",
        "adapter_missing_domain_and_provider",
    )
    run_fixture(
        {
            "Runtime/Adapters/Audio/MissingProvider.h": "#pragma once\nstruct MissingProvider {};\n",
        },
        "ADAPTER_PATH_INVALID",
        "adapter_missing_provider",
    )

    run_fixture(
        {
            "Runtime/Adapters/Input/Unity/InputBinding.h": "#pragma once\nstruct InputBinding {};\n",
            "Runtime/Adapters/Rendering/Unity/CameraBinding.h": (
                '#pragma once\n#include "Runtime/Adapters/Input/Unity/InputBinding.h"\n'
            ),
        },
        "ADAPTER_TO_ADAPTER_DEPENDENCY",
        "adapter_depends_on_other_adapter",
    )

    run_fixture(
        {
            "Runtime/Core/Sessions/CycleA.h": '#pragma once\n#include "Runtime/Core/Sessions/CycleB.h"\n',
            "Runtime/Core/Sessions/CycleB.h": '#pragma once\n#include "Runtime/Core/Sessions/CycleA.h"\n',
        },
        "INCLUDE_CYCLE",
        "include_cycle",
    )

    run_fixture(
        {
            "Runtime/Core/Utils/StringHelper.h": "#pragma once\n",
        },
        "FORBIDDEN_CATCHALL_DIR",
        "forbidden_catchall_directory",
    )

    run_fixture(
        {
            "Runtime/Core/Sessions/BadStatic.cpp": "static int g_current_session_id = 0;\n",
        },
        "CORE_MUTABLE_STATIC_STATE",
        "core_mutable_static_state",
    )
    run_fixture(
        {
            "Runtime/Core/Sessions/BadTls.cpp": "thread_local int tls_active_session = 0;\n",
        },
        "CORE_MUTABLE_STATIC_STATE",
        "core_thread_local_state",
    )

    run_fixture(
        {
            "CMakeLists.txt": VALID_MINIMAL_CMAKE + "target_link_libraries(single_window_core PRIVATE d3d12)\n",
            "Runtime/Core/Sessions/Ok.h": "#pragma once\n",
        },
        "CMAKE_BOUNDARY_VIOLATION",
        "cmake_core_links_d3d12",
    )

    run_fixture(
        {
            "CMakeLists.txt": (
                "cmake_minimum_required(VERSION 3.20)\n"
                "project(Fixture LANGUAGES CXX)\n"
                "add_library(single_window_core STATIC Runtime/Core/Sessions/A.cpp)\n"
                "set_target_properties(single_window_core PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)\n"
            ),
            "Runtime/Core/Sessions/Ok.h": "#pragma once\n",
        },
        "CMAKE_BOUNDARY_VIOLATION",
        "cmake_missing_cxx_extensions_off",
    )

    run_fixture(
        {
            "Runtime/Adapters/Lifecycle/Dofus/BadVersion.h": (
                '#pragma once\n#include <string>\n'
                'struct Cfg { std::string rev = "dofus-lifecycle-3.0.0.1"; };\n'
            ),
        },
        "HARDCODED_CLIENT_DEPENDENCY",
        "hardcoded_client_version_in_adapter",
    )

    run_fixture(
        {
            "Runtime/Adapters/Compatibility/Dofus/BadEngine.cpp": (
                'const char* kEngine = "6000.3.16f1";\n'
            ),
        },
        "HARDCODED_CLIENT_DEPENDENCY",
        "hardcoded_engine_version",
    )

    run_fixture(
        {
            "Runtime/Adapters/Compatibility/Dofus/BadHash.cpp": (
                'const char* kHash = '
                '"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";\n'
            ),
        },
        "HARDCODED_CLIENT_DEPENDENCY",
        "hardcoded_sha256_fingerprint",
    )

    run_fixture(
        {
            "Runtime/Adapters/Lifecycle/Dofus/BadRva.cpp": (
                "constexpr unsigned kUpdateRva = 0x019919F4u;\n"
            ),
        },
        "HARDCODED_CLIENT_DEPENDENCY",
        "hardcoded_client_rva",
    )

    for expression in (
        "static_cast<const std::uint8_t*>(obj) + 0x10",
        "reinterpret_cast<char*>(obj) + 16u",
        "field_get_offset_(field) == 0x18u",
    ):
        run_fixture(
            {"Runtime/Adapters/Sessions/Dofus/Layout.cpp": f"auto address = {expression};\n"},
            "HARDCODED_CLIENT_DEPENDENCY",
            f"literal_field_offset_{expression}",
        )

    run_fixture(
        {
            "Runtime/Adapters/Sessions/Dofus/BadSymbol.cpp": (
                'const char* kBusClass_name = "epf";\n'
            ),
        },
        "HARDCODED_CLIENT_DEPENDENCY",
        "hardcoded_obfuscated_symbol",
    )

    run_fixture(
        {
            "Runtime/Adapters/Lifecycle/Dofus/BadClientSym.cpp": (
                'const char* kTarget = "GameCompositor";\n'
            ),
        },
        "HARDCODED_CLIENT_DEPENDENCY",
        "hardcoded_client_symbol_literal",
    )
    run_fixture(
        {
            "Runtime/Bootstrap/Host/BadProfilePath.cpp": (
                'const char* kPath = "Profiles/Local/3.0.0.1/profile.json";\n'
            ),
        },
        "HARDCODED_CLIENT_DEPENDENCY",
        "hardcoded_local_profile_path",
    )

    run_fixture(
        {
            "Runtime/Core/Diagnostics/BadFingerprint.h": (
                "#pragma once\n#include <string>\n"
                "struct ClientFingerprint { std::string assembly_sha256; };\n"
            ),
        },
        "FORBIDDEN_POC_COMPATIBILITY_CONCEPT",
        "core_poc_client_fingerprint_leak",
    )
    run_fixture(
        {
            "Runtime/Core/Diagnostics/BadCatalog.h": (
                "#pragma once\n#include <string>\n"
                "struct CatalogCandidate { std::string symbols_digest; };\n"
            ),
        },
        "FORBIDDEN_POC_COMPATIBILITY_CONCEPT",
        "core_poc_catalog_candidate_leak",
    )
    run_fixture(
        {
            "Runtime/SharedAssets/Loading/BadCompat.h": (
                "#pragma once\n#include <string>\n"
                "struct AssetCheck { std::string metadata_sha256; };\n"
            ),
        },
        "FORBIDDEN_POC_COMPATIBILITY_CONCEPT",
        "shared_assets_poc_metadata_hash_leak",
    )
    run_fixture(
        {
            "Runtime/Presentation/Tabs/BadCompat.cpp": (
                'const char* kSource = "profile.json";\n'
            ),
        },
        "FORBIDDEN_POC_COMPATIBILITY_CONCEPT",
        "presentation_poc_profile_json_leak",
    )

    run_fixture(
        {
            "Experiments/SingleWindowHost/BadUnityPlayerPatch.cpp": (
                'void f() { auto h = GetModuleHandleW(L"UnityPlayer.dll"); (void)h; }\n'
            ),
        },
        "FORBIDDEN_UNITY_PLAYER_MUTATION",
        "experiments_unity_player_handle_mutation",
    )

    run_fixture(
        {
            "Experiments/SingleWindowHost/BadSetup.cpp": (
                "void f() { auto k = SemanticSymbolKey::LifecycleCompositorType; (void)k; }\n"
            ),
        },
        "EXPERIMENTS_CLIENT_COMPAT_LEAK",
        "experiments_semantic_symbol_key_leak",
    )

    run_fixture(
        {
            "Experiments/SingleWindowHost/BadIl2Cpp.cpp": (
                'void f() { const char* s = "il2cpp_gc_get_heap_size"; (void)s; }\n'
            ),
        },
        "EXPERIMENTS_DIRECT_IL2CPP_CALL",
        "experiments_direct_il2cpp_export_lookup",
    )

    run_fixture(
        {
            "StrayLab/Lab.cpp": "int stray_lab() { return 0; }\n",
        },
        "SOURCE_OUTSIDE_ALLOWED_ROOTS",
        "stray_source_outside_allowed_roots",
    )

    run_fixture(
        {
            "Experiments/OtherTrial/BadIl2Cpp.cpp": (
                'void f() { const char* s = "il2cpp_domain_get"; (void)s; }\n'
            ),
        },
        "EXPERIMENTS_DIRECT_IL2CPP_CALL",
        "experiments_other_trial_direct_il2cpp_lookup",
    )


def format_violations(violations: list[Violation]) -> str:
    return "\n".join(f"  - [{v.code}] {v.path}: {v.detail}" for v in violations)


def main() -> int:
    parser = argparse.ArgumentParser(description="T01 architecture boundary checks.")
    parser.add_argument(
        "--repo-root",
        type=Path,
        default=SCRIPT_DIR.parent.parent,
        help="Path to shared-engine/single-window root",
    )
    args = parser.parse_args()

    live_violations = analyze_repository(args.repo_root)
    if live_violations:
        print("FAIL: Live repository architecture violations detected:", file=sys.stderr)
        print(format_violations(live_violations), file=sys.stderr)
        return 1

    run_boundary_fixtures()
    print("PASS: Architecture rules verified against the project and boundary fixtures.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
