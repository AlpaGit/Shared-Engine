cmake_minimum_required(VERSION 3.20)
project(SingleWindowEngine LANGUAGES CXX)

include(CTest)

function(single_window_configure_cxx target_name)
    set_target_properties(${target_name} PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
    )
    if(MSVC)
        target_compile_options(${target_name} PRIVATE /W4 /WX /utf-8 /sdl /GS)
        get_target_property(_sw_target_type ${target_name} TYPE)
        if(_sw_target_type STREQUAL "SHARED_LIBRARY" OR _sw_target_type STREQUAL "EXECUTABLE")
            target_link_options(${target_name} PRIVATE /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA)
        endif()
    else()
        target_compile_options(${target_name} PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
endfunction()

# The portable targets below must build without adapters or client profiles.
add_library(single_window_core STATIC
    Runtime/Core/Sessions/SessionRegistry.cpp
    Runtime/Core/Sessions/SessionSlotPolicy.cpp
    Runtime/Core/Sessions/SessionTeardown.cpp
    Runtime/Core/Sessions/SessionObligations.cpp
    Runtime/Core/Events/SessionMailbox.cpp
    Runtime/Core/Events/MailboxDelivery.cpp
    Runtime/Core/Events/MailboxOrdering.cpp
    Runtime/Core/Scheduling/SessionScheduler.cpp
    Runtime/Core/Worlds/WorldState.cpp
    Runtime/Core/Combat/SequenceProgress.cpp
    Runtime/Core/Focus/FocusTransfer.cpp
    Runtime/Core/Layout/PopoverPlacement.cpp
    Runtime/Core/Audio/AudioPolicy.cpp
    Runtime/Core/Rendering/GlobalRenderArbiter.cpp
    Runtime/Core/Diagnostics/CounterSample.cpp
    Runtime/Core/Diagnostics/FrameBoundary.cpp
)
target_include_directories(single_window_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
single_window_configure_cxx(single_window_core)

add_library(single_window_shared_assets STATIC
    Runtime/SharedAssets/Loading/SharedLoad.cpp
    Runtime/SharedAssets/Loading/ProviderRelease.cpp
    Runtime/SharedAssets/Loading/AssetHostLifetime.cpp
    Runtime/SharedAssets/Loading/AssetTargetValidation.cpp
    Runtime/SharedAssets/Loading/LoadCompletion.cpp
    Runtime/SharedAssets/Ownership/ConsumerLedger.cpp
    Runtime/SharedAssets/Retention/ReleaseQueue.cpp
)
target_link_libraries(single_window_shared_assets PUBLIC single_window_core)
single_window_configure_cxx(single_window_shared_assets)

add_library(single_window_presentation STATIC
    Runtime/Presentation/Accounts/AccountManagerModel.cpp
    Runtime/Presentation/Input/InputGate.cpp
    Runtime/Presentation/Input/ShortcutRegistry.cpp
    Runtime/Presentation/Tabs/TabStrip.cpp
    Runtime/Presentation/Viewport/StartupLoadingPresenter.cpp
    Runtime/Presentation/Viewport/ViewAttachment.cpp
    Runtime/Presentation/Widgets/AccountsWidgetModel.cpp
)
target_link_libraries(single_window_presentation PUBLIC single_window_core)
single_window_configure_cxx(single_window_presentation)

add_library(single_window_bootstrap_host STATIC
    Runtime/Bootstrap/Frame/FrameCoordinator.cpp
    Runtime/Bootstrap/Host/HostComposition.cpp
    Runtime/Bootstrap/Host/HostLifetime.cpp
    Runtime/Bootstrap/Presentation/AccountsUiCoordinator.cpp
    Runtime/Bootstrap/Presentation/PresentationComposition.cpp
    Runtime/Bootstrap/Presentation/SessionPresentationCoordinator.cpp
)
target_link_libraries(single_window_bootstrap_host PUBLIC
    single_window_core
    single_window_presentation
    single_window_shared_assets
)
single_window_configure_cxx(single_window_bootstrap_host)

option(
    SINGLE_WINDOW_BUILD_EXPERIMENTAL_TRIAL_TOOLS
    "Include experimental native trial targets"
    OFF
)

# Standalone contract tests can use adapter doubles without the native trial.
if(BUILD_TESTING OR SINGLE_WINDOW_BUILD_EXPERIMENTAL_TRIAL_TOOLS)
    # Separate targets let CMake reject links between adapter providers.
    add_library(single_window_adapter_compatibility_dofus STATIC
        Runtime/Adapters/Compatibility/Dofus/CompatibilityProfile.cpp
        Runtime/Adapters/Compatibility/Dofus/ProfileLoader.cpp
        Runtime/Adapters/Compatibility/Dofus/ProfileSchemaValidator.cpp
        Runtime/Adapters/Compatibility/Dofus/StrictJson.cpp
    )
    target_link_libraries(single_window_adapter_compatibility_dofus PUBLIC single_window_core)
    single_window_configure_cxx(single_window_adapter_compatibility_dofus)

    add_library(single_window_adapter_lifecycle_dofus STATIC
        Runtime/Adapters/Lifecycle/Dofus/ClientSafetyGuards.cpp
        Runtime/Adapters/Lifecycle/Dofus/HostBoundary.cpp
        Runtime/Adapters/Lifecycle/Dofus/Il2CppRuntimeBridge.cpp
        Runtime/Adapters/Lifecycle/Dofus/InlineDetour.cpp
        Runtime/Adapters/Lifecycle/Dofus/UnityRuntimeTuningAdapter.cpp
    )
    target_link_libraries(single_window_adapter_lifecycle_dofus PUBLIC single_window_core)
    single_window_configure_cxx(single_window_adapter_lifecycle_dofus)

    add_library(single_window_adapter_sessions_dofus STATIC
        Runtime/Adapters/Sessions/Dofus/OwnerBinding.cpp
        Runtime/Adapters/Sessions/Dofus/SessionBindings.cpp
        Runtime/Adapters/Sessions/Dofus/SessionController.cpp
        Runtime/Adapters/Sessions/Dofus/SessionEndpoint.cpp
        Runtime/Adapters/Sessions/Dofus/SessionMethodDetour.cpp
        Runtime/Adapters/Sessions/Dofus/SecondaryCompositorBootstrap.cpp
        Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/Bindings.cpp
        Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/BindingsDiscovery.cpp
        Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/SessionContext.cpp
        Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/StaticIsolation.cpp
        Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/ViewLayers.cpp
        Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/AsyncCallbacks.cpp
        Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/OptionOwnership.cpp
        Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/PerformanceHooks.cpp
        Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/InputCursorAndReloginHooks.cpp
        Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/RenderAndMapHooks.cpp
        Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/WorldAndUiHooks.cpp
        Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/AssetRetentionHooks.cpp
        Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/NativeCallbacks.cpp
        Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/NativeCallbackHandlers.cpp
        Runtime/Adapters/Sessions/Dofus/Animator2DPacingAdapter.cpp
        Runtime/Adapters/Sessions/Dofus/UiMemoryCleanupAdapter.cpp
        Runtime/Adapters/Sessions/Dofus/ZaapBootstrap.cpp
    )
    target_link_libraries(single_window_adapter_sessions_dofus PUBLIC
        single_window_core
        single_window_shared_assets
    )
    single_window_configure_cxx(single_window_adapter_sessions_dofus)

    add_library(single_window_adapter_events_dofus STATIC
        Runtime/Adapters/Events/Dofus/EventSource.cpp
        Runtime/Adapters/Events/Dofus/CompletionSource.cpp
    )
    target_link_libraries(single_window_adapter_events_dofus PUBLIC single_window_core)
    single_window_configure_cxx(single_window_adapter_events_dofus)

    add_library(single_window_adapter_worlds_dofus STATIC
        Runtime/Adapters/Worlds/Dofus/WorldReader.cpp
        Runtime/Adapters/Worlds/Dofus/SequenceReader.cpp
    )
    target_link_libraries(single_window_adapter_worlds_dofus PUBLIC single_window_core)
    single_window_configure_cxx(single_window_adapter_worlds_dofus)

    add_library(single_window_adapter_presentation_unity STATIC
        Runtime/Adapters/Presentation/Unity/UnityViewBindings.cpp
        Runtime/Adapters/Presentation/Unity/UnityViewProjection.cpp
        Runtime/Adapters/Presentation/Unity/SceneVisibility.cpp
        Runtime/Adapters/Presentation/Unity/RenderObserver.cpp
    )
    target_link_libraries(single_window_adapter_presentation_unity PUBLIC single_window_core)
    single_window_configure_cxx(single_window_adapter_presentation_unity)

    add_library(single_window_adapter_presentation_dofus STATIC
        Runtime/Adapters/Presentation/Dofus/PortraitAssetProvider.cpp
        Runtime/Adapters/Presentation/Dofus/DofusUiBindings.cpp
        Runtime/Adapters/Presentation/Dofus/DofusUiToolkitHelpers.cpp
        Runtime/Adapters/Presentation/Dofus/DofusUiEntityHelpers.cpp
        Runtime/Adapters/Presentation/Dofus/DofusAccountsUiWidgets.cpp
        Runtime/Adapters/Presentation/Dofus/DofusAccountsUiMenu.cpp
        Runtime/Adapters/Presentation/Dofus/DofusAccountsUiShowcase.cpp
        Runtime/Adapters/Presentation/Dofus/DofusAccountsUiAdapter.cpp
        Runtime/Adapters/Presentation/Dofus/DofusAccountsUiInput.cpp
    )
    target_link_libraries(single_window_adapter_presentation_dofus PUBLIC
        single_window_core
        single_window_shared_assets
    )
    if(WIN32)
        target_link_libraries(single_window_adapter_presentation_dofus PRIVATE user32)
    endif()
    single_window_configure_cxx(single_window_adapter_presentation_dofus)

    add_library(single_window_adapter_audio_fmod STATIC
        Runtime/Adapters/Audio/Fmod/AudioMethodDetour.cpp
        Runtime/Adapters/Audio/Fmod/AudioManagerFmodBackend.cpp
        Runtime/Adapters/Audio/Fmod/AudioManagerFmodSessionControl.cpp
        Runtime/Adapters/Audio/Fmod/AudioManagerFmodHooks.cpp
    )
    target_link_libraries(single_window_adapter_audio_fmod PUBLIC single_window_core)
    single_window_configure_cxx(single_window_adapter_audio_fmod)

    add_library(single_window_adapter_composition STATIC
        Runtime/Bootstrap/Host/CompatibilityHostBuilder.cpp
    )
    target_link_libraries(single_window_adapter_composition PUBLIC
        single_window_bootstrap_host
        single_window_adapter_compatibility_dofus
        single_window_adapter_lifecycle_dofus
        single_window_adapter_presentation_dofus
        single_window_adapter_sessions_dofus
        single_window_adapter_audio_fmod
    )
    single_window_configure_cxx(single_window_adapter_composition)
endif()

if(BUILD_TESTING)
    find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)

    function(single_window_add_cxx_test test_name source_file)
        add_executable(${test_name} "${source_file}")
        target_link_libraries(${test_name} PRIVATE single_window_core ${ARGN})
        single_window_configure_cxx(${test_name})
        add_test(NAME ${test_name} COMMAND ${test_name})
        set_tests_properties(${test_name} PROPERTIES TIMEOUT 30)
    endfunction()

    add_test(
        NAME architecture_dependency_rules
        COMMAND "${Python3_EXECUTABLE}" -B -X utf8
            "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Architecture/dependency_rules_tests.py"
            "--repo-root" "${CMAKE_CURRENT_SOURCE_DIR}"
    )
    set_tests_properties(architecture_dependency_rules PROPERTIES TIMEOUT 30)

    add_test(
        NAME architecture_ci_evidence
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Architecture/ci_evidence_tests.py"
    )

    add_test(
        NAME architecture_build_boundaries
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Architecture/build_boundaries.py"
            "${CMAKE_COMMAND}" "${CMAKE_GENERATOR}"
    )

    # Static includes cannot reveal cycles through synchronous callbacks.
    single_window_add_cxx_test(
        architecture_callback_cycles
        Tests/Architecture/callback_cycle_tests.cpp
    )

    single_window_add_cxx_test(
        core_sessions_t02
        Tests/Core/session_registry_tests.cpp
    )

    single_window_add_cxx_test(
        core_scheduling_t03
        Tests/Core/session_scheduler_t03_tests.cpp
    )

    single_window_add_cxx_test(
        core_scheduling_sw04_1_regressions
        Tests/Core/scheduling_sw04_1_regression_tests.cpp
    )
    # Other CTest processes can skew the wall-clock ratio between the two short bursts.
    set_tests_properties(core_scheduling_sw04_1_regressions PROPERTIES RUN_SERIAL TRUE)

    single_window_add_cxx_test(
        adapters_events_sw04
        Tests/Adapters/events_adapter_sw04_tests.cpp
        single_window_adapter_events_dofus
    )

    single_window_add_cxx_test(
        core_events_async_t04
        Tests/Core/session_mailbox_tests.cpp
    )

    single_window_add_cxx_test(
        shared_assets_t05_t11
        Tests/SharedAssets/shared_assets_t05_t11_tests.cpp
        single_window_shared_assets
    )

    single_window_add_cxx_test(
        core_worlds_combat_t07
        Tests/Core/worlds_combat_t07_tests.cpp
        single_window_adapter_worlds_dofus
    )

    single_window_add_cxx_test(
        presentation_focus_input_t06
        Tests/Presentation/focus_input_viewport_t06_tests.cpp
        single_window_presentation
    )

    single_window_add_cxx_test(
        presentation_accounts_ui
        Tests/Presentation/accounts_ui_presentation_tests.cpp
        single_window_presentation
    )

    single_window_add_cxx_test(
        core_audio_t08
        Tests/Core/audio_arbitration_t08_tests.cpp
    )

    single_window_add_cxx_test(
        core_rendering_arbiter
        Tests/Core/global_render_arbiter_tests.cpp
    )

    single_window_add_cxx_test(
        adapters_relogin_policy
        Tests/Adapters/relogin_policy_tests.cpp
        single_window_adapter_sessions_dofus
    )

    # Client safety guards: FileCheck version.dll hiding, managed Sentry neutralization,
    # and out-of-process crash helper blocking via CreateProcessW.
    single_window_add_cxx_test(
        adapters_client_safety_guards
        Tests/Adapters/client_safety_guards_tests.cpp
        single_window_adapter_lifecycle_dofus
    )

    single_window_add_cxx_test(
        integration_focus_input_viewport_audio
        Tests/Integration/focus_input_viewport_audio_integration_tests.cpp
        single_window_presentation
    )

    single_window_add_cxx_test(
        integration_bootstrap_presentation_coordinator
        Tests/Integration/bootstrap_presentation_coordinator_tests.cpp
        single_window_bootstrap_host
    )

    single_window_add_cxx_test(
        integration_accounts_ui_endurance
        Tests/Integration/accounts_ui_endurance_tests.cpp
        single_window_bootstrap_host
    )

    single_window_add_cxx_test(
        adapters_presentation_unity
        Tests/Adapters/unity_presentation_adapter_tests.cpp
        single_window_adapter_presentation_unity
    )

    single_window_add_cxx_test(
        adapters_accounts_ui
        Tests/Adapters/accounts_ui_adapter_tests.cpp
        single_window_adapter_presentation_dofus
    )

    single_window_add_cxx_test(
        adapters_audio_fmod
        Tests/Adapters/audio_fmod_adapter_tests.cpp
        single_window_adapter_audio_fmod
    )

    single_window_add_cxx_test(
        core_consolidation_regressions
        Tests/Core/core_consolidation_regression_tests.cpp
    )

    single_window_add_cxx_test(
        adapters_capabilities_t09
        Tests/Adapters/capability_and_lifecycle_t09_tests.cpp
        single_window_adapter_composition
    )

    single_window_add_cxx_test(
        adapters_compatibility_profiles
        Tests/Adapters/compatibility_profile_tests.cpp
        single_window_adapter_composition
    )

    add_test(
        NAME tools_profile_validator
        COMMAND "${Python3_EXECUTABLE}" -B -X utf8
            "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Adapters/profile_validator_tests.py"
            "--repo-root" "${CMAKE_CURRENT_SOURCE_DIR}"
    )
    set_tests_properties(tools_profile_validator PROPERTIES TIMEOUT 30)

    add_test(
        NAME tools_host_deployment
        COMMAND "${Python3_EXECUTABLE}" -B -X utf8
            "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Experiments/host_deployment_tests.py"
    )
    set_tests_properties(tools_host_deployment PROPERTIES TIMEOUT 30)

    # Keep this test independent of the client and its compatibility profiles.
    single_window_add_cxx_test(
        adapters_provider_replaceability
        Tests/Adapters/replaceability_provider_tests.cpp
        single_window_bootstrap_host
    )

    single_window_add_cxx_test(
        adapters_c2_session_controller
        Tests/Adapters/c2_session_controller_tests.cpp
        single_window_adapter_sessions_dofus
    )

    single_window_add_cxx_test(
        adapters_zaap_bootstrap
        Tests/Adapters/zaap_bootstrap_tests.cpp
        single_window_adapter_sessions_dofus
    )

    single_window_add_cxx_test(
        adapters_secondary_compositor_generation
        Tests/Adapters/SecondaryCompositor/generation_and_lifecycle_tests.cpp
        single_window_adapter_sessions_dofus
    )
    single_window_add_cxx_test(
        adapters_secondary_compositor_callbacks
        Tests/Adapters/SecondaryCompositor/callbacks_and_async_tests.cpp
        single_window_adapter_sessions_dofus
    )
    add_test(NAME adapters_missing_fixture COMMAND adapters_secondary_compositor_callbacks --check-missing-fixture)
    set_tests_properties(adapters_missing_fixture PROPERTIES WILL_FAIL TRUE TIMEOUT 5)
    single_window_add_cxx_test(
        adapters_secondary_compositor_world_assets
        Tests/Adapters/SecondaryCompositor/world_render_and_assets_tests.cpp
        single_window_adapter_sessions_dofus
    )
    single_window_add_cxx_test(
        adapters_secondary_compositor_ui_options
        Tests/Adapters/SecondaryCompositor/ui_input_options_audio_tests.cpp
        single_window_adapter_sessions_dofus
    )

    single_window_add_cxx_test(
        performance_diagnostics_t10_t12
        Tests/Performance/diagnostics_metrics_t10_t12_tests.cpp
        single_window_adapter_composition
    )
endif()

if(SINGLE_WINDOW_BUILD_EXPERIMENTAL_TRIAL_TOOLS)
    # Dedicated experimental native provider libraries (avoid duplicating sources across trial hosts).
    add_library(single_window_adapter_lifecycle_dofus_native STATIC
        Runtime/Adapters/Lifecycle/Dofus/Il2CppLifecycleBackend.cpp
    )
    target_link_libraries(single_window_adapter_lifecycle_dofus_native PUBLIC
        single_window_core
        single_window_adapter_lifecycle_dofus
    )
    single_window_configure_cxx(single_window_adapter_lifecycle_dofus_native)

    add_library(single_window_adapter_sessions_dofus_native STATIC
        Runtime/Adapters/Sessions/Dofus/Il2CppSessionBackend.cpp
    )
    target_link_libraries(single_window_adapter_sessions_dofus_native PUBLIC
        single_window_core
        single_window_shared_assets
        single_window_adapter_sessions_dofus
    )
    single_window_configure_cxx(single_window_adapter_sessions_dofus_native)

    add_subdirectory(Experiments/NativeTrial)
    add_subdirectory(Experiments/SingleWindowHost)
endif()

if(BUILD_TESTING)
    set_tests_properties(
        core_events_async_t04
        shared_assets_t05_t11
        core_worlds_combat_t07
        integration_accounts_ui_endurance
        adapters_accounts_ui
        adapters_c2_session_controller
        adapters_secondary_compositor_generation
        adapters_secondary_compositor_callbacks
        adapters_secondary_compositor_world_assets
        PROPERTIES LABELS "endurance"
    )

    get_directory_property(_sw_root_tests TESTS)
    set(_sw_all_tests ${_sw_root_tests})
    if(SINGLE_WINDOW_BUILD_EXPERIMENTAL_TRIAL_TOOLS)
        get_directory_property(_sw_nt_tests DIRECTORY Experiments/NativeTrial TESTS)
        get_directory_property(_sw_sh_tests DIRECTORY Experiments/SingleWindowHost TESTS)
        list(APPEND _sw_all_tests ${_sw_nt_tests} ${_sw_sh_tests})
    endif()
    string(REPLACE ";" "\n" _sw_expected_tests_text "${_sw_all_tests}")
    file(WRITE "${CMAKE_BINARY_DIR}/expected-tests.txt" "${_sw_expected_tests_text}\n")
endif()

# Check targets after all subdirectories have been registered.
include(cmake/RuntimeBoundaries.cmake)
check_runtime_target(single_window_core Core)
check_runtime_target(single_window_shared_assets SharedAssets single_window_core)
check_runtime_target(single_window_presentation Presentation single_window_core)
check_runtime_target(single_window_bootstrap_host Bootstrap single_window_core single_window_presentation single_window_shared_assets)

if(BUILD_TESTING OR SINGLE_WINDOW_BUILD_EXPERIMENTAL_TRIAL_TOOLS)
    check_adapter_target(single_window_adapter_compatibility_dofus Compatibility Dofus single_window_core)
    check_adapter_target(single_window_adapter_lifecycle_dofus Lifecycle Dofus single_window_core)
    check_adapter_target(single_window_adapter_sessions_dofus Sessions Dofus single_window_core single_window_shared_assets)
    check_adapter_target(single_window_adapter_events_dofus Events Dofus single_window_core)
    check_adapter_target(single_window_adapter_worlds_dofus Worlds Dofus single_window_core)
    check_adapter_target(single_window_adapter_presentation_unity Presentation Unity single_window_core)
    check_adapter_target(single_window_adapter_presentation_dofus Presentation Dofus single_window_core single_window_shared_assets user32)
    check_adapter_target(single_window_adapter_audio_fmod Audio Fmod single_window_core)
    check_runtime_target(single_window_adapter_composition ClientAssembly
        single_window_bootstrap_host
        single_window_adapter_compatibility_dofus
        single_window_adapter_lifecycle_dofus
        single_window_adapter_presentation_dofus
        single_window_adapter_sessions_dofus
        single_window_adapter_audio_fmod
    )
endif()
if(SINGLE_WINDOW_BUILD_EXPERIMENTAL_TRIAL_TOOLS)
    check_adapter_target(single_window_adapter_lifecycle_dofus_native Lifecycle Dofus single_window_core single_window_adapter_lifecycle_dofus)
    check_adapter_target(single_window_adapter_sessions_dofus_native Sessions Dofus single_window_core single_window_shared_assets single_window_adapter_sessions_dofus)
    check_adapter_target(single_window_adapter_metrics_windows Metrics Windows single_window_core psapi)
endif()
check_runtime_coverage("${PROJECT_SOURCE_DIR}")
