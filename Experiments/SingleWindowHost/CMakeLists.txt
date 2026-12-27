# Experimental drop-in single-window version.dll host for J1 live trials.
# Completely isolated from Runtime/Core, Runtime/SharedAssets, Runtime/Presentation, and Runtime/Bootstrap.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")

add_library(single_window_host_pipe STATIC
    SingleWindowPipe.cpp
)
target_link_libraries(single_window_host_pipe PUBLIC
    single_window_adapter_sessions_dofus
)
if(WIN32)
    target_link_libraries(single_window_host_pipe PRIVATE advapi32)
endif()
single_window_configure_cxx(single_window_host_pipe)

add_library(single_window_live_host STATIC
    SingleWindowLiveHost.cpp
    HostSetup.cpp
    HostPresentation.cpp
    HostAccountsUi.cpp
    HostCrashDiagnostics.cpp
    SecondarySessions.cpp
    Win32DiagnosticHotkeys.cpp
    NeutralZaapStub.cpp
    NeutralHostBootstrap.cpp
)
target_link_libraries(single_window_live_host PUBLIC
    single_window_host_pipe
    single_window_presentation
    single_window_adapter_composition
    single_window_adapter_events_dofus
    single_window_adapter_worlds_dofus
    single_window_adapter_lifecycle_dofus_native
    single_window_adapter_sessions_dofus_native
    single_window_adapter_presentation_unity
    single_window_adapter_audio_fmod
)
if(WIN32)
    target_link_libraries(single_window_live_host PRIVATE bcrypt cabinet setupapi user32 ws2_32 shell32)
endif()
single_window_configure_cxx(single_window_live_host)

option(SINGLE_WINDOW_EMBED_LOCAL_PROFILE
    "Embed a validated local compatibility profile (profile.json + symbols.json) as RCDATA inside version.dll"
    OFF
)
set(SINGLE_WINDOW_EMBED_PROFILE_DIR "" CACHE PATH
    "Optional explicit directory containing profile.json and symbols.json to embed when SINGLE_WINDOW_EMBED_LOCAL_PROFILE=ON"
)

set(SINGLE_WINDOW_VERSION_PROXY_SOURCES
    VersionProxy.cpp
    version.def
)
if(WIN32 AND SINGLE_WINDOW_EMBED_LOCAL_PROFILE)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(SINGLE_WINDOW_EMBED_RC "${CMAKE_CURRENT_BINARY_DIR}/generated/embedded_profile.rc")
    set(_embed_args
        -B
        "${PROJECT_SOURCE_DIR}/Tools/Profiles/generate_embedded_profile_rc.py"
        --profiles-root "${PROJECT_SOURCE_DIR}/Profiles/Local"
        --out "${SINGLE_WINDOW_EMBED_RC}"
    )
    if(NOT "${SINGLE_WINDOW_EMBED_PROFILE_DIR}" STREQUAL "")
        list(APPEND _embed_args --profile-dir "${SINGLE_WINDOW_EMBED_PROFILE_DIR}")
    endif()
    execute_process(
        COMMAND "${Python3_EXECUTABLE}" ${_embed_args}
        RESULT_VARIABLE _embed_rc_status
        OUTPUT_VARIABLE _embed_rc_stdout
        ERROR_VARIABLE _embed_rc_stderr
    )
    if(NOT _embed_rc_status EQUAL 0)
        message(FATAL_ERROR "Failed to generate embedded profile resource: ${_embed_rc_stderr}")
    endif()
    string(REGEX MATCH "EMBED_PROFILE=([^\r\n]+)" _m_prof "${_embed_rc_stdout}")
    if(CMAKE_MATCH_1)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_MATCH_1}")
    endif()
    string(REGEX MATCH "EMBED_SYMBOLS=([^\r\n]+)" _m_sym "${_embed_rc_stdout}")
    if(CMAKE_MATCH_1)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_MATCH_1}")
    endif()
    list(APPEND SINGLE_WINDOW_VERSION_PROXY_SOURCES "${SINGLE_WINDOW_EMBED_RC}")
endif()

add_library(single_window_version_proxy SHARED
    ${SINGLE_WINDOW_VERSION_PROXY_SOURCES}
)
set_target_properties(single_window_version_proxy PROPERTIES
    OUTPUT_NAME "version"
)
target_link_libraries(single_window_version_proxy PRIVATE
    single_window_live_host
)
single_window_configure_cxx(single_window_version_proxy)

if(BUILD_TESTING)
    add_executable(experiments_single_window_pipe
        "${PROJECT_SOURCE_DIR}/Tests/Experiments/single_window_pipe_tests.cpp"
    )
    target_link_libraries(experiments_single_window_pipe PRIVATE single_window_host_pipe)
    single_window_configure_cxx(experiments_single_window_pipe)
    add_test(NAME experiments_single_window_pipe COMMAND experiments_single_window_pipe)
    set_tests_properties(experiments_single_window_pipe PROPERTIES TIMEOUT 30)

    add_executable(experiments_host_lifetime
        "${PROJECT_SOURCE_DIR}/Tests/Experiments/host_lifetime_tests.cpp")
    target_link_libraries(experiments_host_lifetime PRIVATE single_window_live_host)
    single_window_configure_cxx(experiments_host_lifetime)
    add_test(NAME experiments_host_lifetime COMMAND experiments_host_lifetime)

    add_executable(experiments_host_crash_diagnostics
        "${PROJECT_SOURCE_DIR}/Tests/Experiments/host_crash_diagnostics_tests.cpp")
    target_link_libraries(experiments_host_crash_diagnostics PRIVATE single_window_live_host)
    if(WIN32)
        target_link_libraries(experiments_host_crash_diagnostics PRIVATE dbghelp setupapi)
    endif()
    single_window_configure_cxx(experiments_host_crash_diagnostics)
    add_test(NAME experiments_host_crash_diagnostics COMMAND experiments_host_crash_diagnostics)
    set_tests_properties(experiments_host_crash_diagnostics PROPERTIES TIMEOUT 45)
endif()
