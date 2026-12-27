"""Exercise the actual CMake guard with an isolated target graph."""

from pathlib import Path
import subprocess
import sys
import tempfile


def main(cmake: str, generator: str) -> None:
    guard = Path(__file__).resolve().parents[2] / "cmake/RuntimeBoundaries.cmake"
    cases = (
        ("", ""),
        ("target_sources(host PRIVATE Experiments/trial.cpp)", "unexpected source"),
        ("target_sources(host INTERFACE Experiments/trial.cpp)", "unexpected source"),
        ("target_sources(host PRIVATE Runtime/Bootstrap/Host/CompatibilityHostBuilder.cpp)", "unexpected source"),
        ("target_link_libraries(host PRIVATE trial)", "unexpected LINK_LIBRARIES"),
        ("target_link_libraries(host INTERFACE trial)", "unexpected INTERFACE_LINK_LIBRARIES"),
        ("add_dependencies(host trial)", "unexpected MANUALLY_ADDED_DEPENDENCIES"),
        ("target_sources(trial INTERFACE Runtime/Bootstrap/Host.cpp)", "unchecked runtime source"),
        ("add_subdirectory(Experiments)", "unchecked runtime source"),
        ("target_sources(wiring PRIVATE Runtime/Bootstrap/Host.cpp)", "unexpected source"),
        ("target_link_libraries(wiring PRIVATE trial)", "unexpected LINK_LIBRARIES"),
    )
    with tempfile.TemporaryDirectory(prefix="runtime_graph_") as folder:
        root = Path(folder)
        for source in ("Runtime/Bootstrap/Host.cpp", "Experiments/trial.cpp",
                       "Runtime/Bootstrap/Host/CompatibilityHostBuilder.cpp"):
            (root / source).parent.mkdir(parents=True)
            (root / source).touch()
        (root / "Experiments/CMakeLists.txt").write_text("""
add_library(extra STATIC ../Runtime/Bootstrap/Host.cpp)
set_target_properties(extra PROPERTIES LINKER_LANGUAGE CXX EXCLUDE_FROM_ALL TRUE)
""", encoding="utf-8")
        for mutation, expected in cases:
            (root / "CMakeLists.txt").write_text(f"""
cmake_minimum_required(VERSION 3.20)
project(Boundaries NONE)
if(CMAKE_GENERATOR STREQUAL "Ninja")
    set(CMAKE_CXX_ARCHIVE_CREATE ":")
    set(CMAKE_CXX_ARCHIVE_FINISH ":")
endif()
include("{guard.as_posix()}")
add_library(core INTERFACE)
add_library(trial INTERFACE)
add_library(host STATIC Runtime/Bootstrap/Host.cpp)
set_target_properties(host PROPERTIES LINKER_LANGUAGE CXX EXCLUDE_FROM_ALL TRUE)
target_link_libraries(host PUBLIC core)
add_library(wiring STATIC Runtime/Bootstrap/Host/CompatibilityHostBuilder.cpp)
set_target_properties(wiring PROPERTIES LINKER_LANGUAGE CXX EXCLUDE_FROM_ALL TRUE)
target_link_libraries(wiring PUBLIC host)
{mutation}
check_runtime_target(host Bootstrap core)
check_runtime_target(wiring ClientAssembly host)
check_runtime_coverage("${{PROJECT_SOURCE_DIR}}")
""", encoding="utf-8")
            result = subprocess.run(
                [cmake, "-G", generator, "-S", folder, "-B", str(root / "build")],
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace",
            )
            if bool(result.returncode) != bool(expected) or expected not in result.stdout:
                raise AssertionError(f"{mutation or 'clean graph'}\n{result.stdout}")

    # Check source ownership as well as direct and transitive links between adapters.
    adapter_cases = (
        ("", ""),
        ("target_sources(adapter_a PRIVATE Runtime/Adapters/Audio/Fmod/Other.cpp)", "unexpected adapter source"),
        ("target_link_libraries(adapter_a PRIVATE adapter_b)", "forbidden adapter LINK_LIBRARIES"),
        ("target_link_libraries(adapter_a INTERFACE adapter_b)", "forbidden adapter INTERFACE_LINK_LIBRARIES"),
        ("add_dependencies(adapter_a adapter_b)", "forbidden adapter MANUALLY_ADDED_DEPENDENCIES"),
    )
    with tempfile.TemporaryDirectory(prefix="adapter_graph_") as folder:
        root = Path(folder)
        for source in ("Runtime/Adapters/Events/Dofus/A.cpp", "Runtime/Adapters/Audio/Fmod/Other.cpp"):
            (root / source).parent.mkdir(parents=True)
            (root / source).touch()
        for mutation, expected in adapter_cases:
            (root / "CMakeLists.txt").write_text(f"""
cmake_minimum_required(VERSION 3.20)
project(AdapterBoundaries NONE)
if(CMAKE_GENERATOR STREQUAL "Ninja")
    set(CMAKE_CXX_ARCHIVE_CREATE ":")
    set(CMAKE_CXX_ARCHIVE_FINISH ":")
endif()
include("{guard.as_posix()}")
add_library(single_window_core INTERFACE)
add_library(adapter_b INTERFACE)
add_library(adapter_a STATIC Runtime/Adapters/Events/Dofus/A.cpp)
set_target_properties(adapter_a PROPERTIES LINKER_LANGUAGE CXX EXCLUDE_FROM_ALL TRUE)
target_link_libraries(adapter_a PUBLIC single_window_core)
{mutation}
check_adapter_target(adapter_a Events Dofus single_window_core)
check_runtime_coverage("${{PROJECT_SOURCE_DIR}}")
""", encoding="utf-8")
            result = subprocess.run(
                [cmake, "-G", generator, "-S", folder, "-B", str(root / "build")],
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace",
            )
            if bool(result.returncode) != bool(expected) or expected not in result.stdout:
                raise AssertionError(f"adapter {mutation or 'clean graph'}\n{result.stdout}")


if __name__ == "__main__":
    main(*sys.argv[1:])
