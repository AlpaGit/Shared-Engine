# Trial-only targets. Keep generated binaries outside the source tree.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")

add_library(single_window_adapter_metrics_windows STATIC
    "${PROJECT_SOURCE_DIR}/Runtime/Adapters/Metrics/Windows/ProcessCounters.cpp"
)
target_link_libraries(single_window_adapter_metrics_windows PUBLIC single_window_core)
if(WIN32)
    target_link_libraries(single_window_adapter_metrics_windows PRIVATE psapi)
endif()
single_window_configure_cxx(single_window_adapter_metrics_windows)

add_library(single_window_trial_host STATIC
    Host/Sw03NativeHost.cpp
    Diagnostics/TrialSummary.cpp
)
target_link_libraries(single_window_trial_host PUBLIC
    single_window_adapter_composition
    single_window_adapter_lifecycle_dofus_native
    single_window_adapter_sessions_dofus_native
    single_window_adapter_metrics_windows
    single_window_adapter_presentation_unity
)
single_window_configure_cxx(single_window_trial_host)

# SW-03 native trial DLL (zero on-disk modification of GameAssembly.dll).
add_library(single_window_sw03_trial SHARED
    Host/Sw03TrialDll.cpp
)
target_link_libraries(single_window_sw03_trial PRIVATE single_window_trial_host)
single_window_configure_cxx(single_window_sw03_trial)

# SW-03 separate temporary PoC external loader (zero links to Runtime/Core/Adapters/Bootstrap).
add_executable(sw03_external_loader
    "${PROJECT_SOURCE_DIR}/Tools/Trial/sw03_external_loader.cpp"
)
single_window_configure_cxx(sw03_external_loader)
if(WIN32)
    target_link_libraries(sw03_external_loader PRIVATE psapi)
endif()

if(BUILD_TESTING)
    # SW-03 — Offline native binding tests: live x64 InlineDetour install/uninstall,
    # Windows ProcessCounters, IL2CPP backend fail-closed checks, and optional trial DLL exports.
    add_executable(adapters_native_binding "${PROJECT_SOURCE_DIR}/Tests/Experiments/native_binding_tests.cpp")
    target_link_libraries(adapters_native_binding PRIVATE single_window_trial_host)
    single_window_configure_cxx(adapters_native_binding)
    add_dependencies(adapters_native_binding single_window_sw03_trial)
    add_test(
        NAME adapters_native_binding
        COMMAND adapters_native_binding "$<TARGET_FILE:single_window_sw03_trial>"
    )
    set_tests_properties(adapters_native_binding PROPERTIES TIMEOUT 30)

    # SW-03 — B1 trial comparator 3-state verdict tests (VALID / INCONCLUSIVE / INVALID).
    add_test(
        NAME tools_b1_trial_comparator
        COMMAND "${Python3_EXECUTABLE}" -B -X utf8
            "${PROJECT_SOURCE_DIR}/Tests/Experiments/b1_trial_comparator_tests.py"
            "$<TARGET_FILE:adapters_native_binding>"
    )
    set_tests_properties(tools_b1_trial_comparator PROPERTIES TIMEOUT 30)
endif()
