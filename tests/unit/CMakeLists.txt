## CMakeLists.txt — Tests unitaires CN105 (standalone, sans dépendance ESPHome)
## Role: Build system pour les tests de non-régression sur les fonctions pures du protocole CN105.
## Deps: CMake >= 3.14 (GoogleTest est téléchargé automatiquement via FetchContent)

cmake_minimum_required(VERSION 3.14)
project(cn105_unit_tests LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ── GoogleTest via FetchContent (portable: fonctionne en CI sans apt install) ──
include(FetchContent)
FetchContent_Declare(
    googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG        v1.15.2
)
# Prevent overriding the parent project's compiler/linker settings on Windows
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

# Source du composant (chemin relatif vers components/cn105)
set(CN105_SRC_DIR "${CMAKE_SOURCE_DIR}/../../components/cn105")

# Stubs ESPHome
include_directories(${CMAKE_SOURCE_DIR}/mocks)
# Headers du composant
include_directories(${CN105_SRC_DIR})

# Standalone RequestScheduler: compile the production .cpp next to minimal stubs
# so its quoted includes resolve to the mocks instead of the full ESPHome climate.
set(SCHEDULER_STANDALONE_DIR "${CMAKE_CURRENT_BINARY_DIR}/standalone/scheduler")
file(MAKE_DIRECTORY "${SCHEDULER_STANDALONE_DIR}")
configure_file(
    "${CN105_SRC_DIR}/request_scheduler.cpp"
    "${SCHEDULER_STANDALONE_DIR}/request_scheduler.cpp"
    COPYONLY
)
foreach(scheduler_stub cn105.h Globals.h esphome.h)
    configure_file(
        "${CMAKE_SOURCE_DIR}/mocks/scheduler/${scheduler_stub}"
        "${SCHEDULER_STANDALONE_DIR}/${scheduler_stub}"
        COPYONLY
    )
endforeach()

# --- Test executable ---
add_executable(cn105_tests
    "${CN105_SRC_DIR}/heatpump_functions_protocol.cpp"
    test_checksum.cpp
    test_lookup_tables.cpp
    test_temperature.cpp
    test_types.cpp
    test_calculate_temp.cpp
    test_real_frames.cpp
    test_lossnay.cpp
    test_profiles.cpp
    test_frame_parser.cpp
    test_frame_parser_timeout.cpp
    test_temperature_roundtrip.cpp
    test_scheduler_failure_kinds.cpp
    test_pending_write_queue.cpp
    test_persisted_preset_state.cpp
    test_raw_capture_format.cpp
    test_set_ack_tracker.cpp
    test_protocol.cpp
    test_localization.cpp
    test_dual_setpoint_recenter.cpp
    test_setpoint_persistence.cpp
    test_mode_preservation.cpp
    test_vane_setpoint_persistence.cpp
    test_climate_action.cpp
    test_auto_direction.cpp
    test_sub_mode.cpp
    test_idle_dual_band.cpp
    test_timers_and_diagnostics.cpp
)

target_link_libraries(cn105_tests
    GTest::gtest
    GTest::gtest_main
)

# Discovery des tests pour ctest
enable_testing()
include(GoogleTest)
gtest_discover_tests(cn105_tests)

add_executable(cn105_scheduler_tests
    "${SCHEDULER_STANDALONE_DIR}/request_scheduler.cpp"
    test_scheduler_late_response.cpp
)
target_include_directories(cn105_scheduler_tests PRIVATE
    "${SCHEDULER_STANDALONE_DIR}"
    "${CMAKE_SOURCE_DIR}/mocks/scheduler"
    "${CN105_SRC_DIR}"
)
target_link_libraries(cn105_scheduler_tests
    GTest::gtest
    GTest::gtest_main
)
gtest_discover_tests(cn105_scheduler_tests TEST_PREFIX "Scheduler.")

# Compile the same production mapping without the newer DEFROSTING enum.
add_executable(cn105_legacy_action_tests test_climate_action.cpp)
target_compile_definitions(cn105_legacy_action_tests PRIVATE "ESPHOME_VERSION_CODE=VERSION_CODE(2026,2,0)")
target_link_libraries(cn105_legacy_action_tests GTest::gtest_main)
gtest_discover_tests(cn105_legacy_action_tests TEST_PREFIX "LegacyESPHome.")
