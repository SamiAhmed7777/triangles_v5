cmake_minimum_required(VERSION 3.16)
project(tri_update_tests LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt5 5.9 REQUIRED COMPONENTS Core)

add_executable(tri_update_tests
    test_update.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../src/update/updatepolicy.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../src/update/updateclient.cpp
)
target_include_directories(tri_update_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../src/update)
target_link_libraries(tri_update_tests PRIVATE Qt5::Core)
# Only the test target opts into file:// fixtures and the helper env override.
# Production builds leave TRIANGLES_UPDATE_INSECURE_TESTING undefined. Pair the
# suite with a verifier built using --features insecure-testing.
target_compile_definitions(tri_update_tests PRIVATE TRIANGLES_UPDATE_INSECURE_TESTING)
set(TRI_UPDATE_VERIFIER "" CACHE FILEPATH "path to the tri-update-verifier helper")
if(TRI_UPDATE_VERIFIER)
    target_compile_definitions(tri_update_tests PRIVATE
        TRI_DEFAULT_VERIFIER="${TRI_UPDATE_VERIFIER}")
else()
    target_compile_definitions(tri_update_tests PRIVATE
        TRI_DEFAULT_VERIFIER="tri-update-verifier")
endif()
target_compile_definitions(tri_update_tests PRIVATE
    TRI_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/triangles_v5"
)

# Negative control for the production transport policy. This target shares
# sources but deliberately lacks TRIANGLES_UPDATE_INSECURE_TESTING.
add_executable(tri_update_release_gating_tests
    test_release_gating.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../src/update/updatepolicy.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../src/update/updateclient.cpp
)
target_include_directories(tri_update_release_gating_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../src/update)
target_link_libraries(tri_update_release_gating_tests PRIVATE Qt5::Core)
# Deliberately simulate a toolchain that defines QT_DEBUG without defining the
# explicit insecure-testing opt-in; the policy must remain production-strict.
target_compile_definitions(tri_update_release_gating_tests PRIVATE QT_DEBUG)

# Restart-install gate target: shares the updater sources but defines the
# independently-reviewed restart-install gate, so allowRestartInstall() is true
# here. The main suite and production builds leave it undefined, proving the
# feature stays disabled until the gate is explicitly opted into.
add_executable(tri_update_restart_install_tests
    test_restart_install.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../src/update/updatepolicy.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../src/update/updateclient.cpp
)
target_include_directories(tri_update_restart_install_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../src/update)
target_link_libraries(tri_update_restart_install_tests PRIVATE Qt5::Core)
target_compile_definitions(tri_update_restart_install_tests PRIVATE
    TRIANGLES_UPDATE_INSECURE_TESTING
    TRIANGLES_UPDATE_RESTART_INSTALL_REVIEWED)
if(TRI_UPDATE_VERIFIER)
    target_compile_definitions(tri_update_restart_install_tests PRIVATE
        TRI_DEFAULT_VERIFIER="${TRI_UPDATE_VERIFIER}")
else()
    target_compile_definitions(tri_update_restart_install_tests PRIVATE
        TRI_DEFAULT_VERIFIER="tri-update-verifier")
endif()
target_compile_definitions(tri_update_restart_install_tests PRIVATE
    TRI_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/triangles_v5"
)

enable_testing()
add_test(NAME tri_update_tests COMMAND tri_update_tests)
add_test(NAME tri_update_release_gating_tests COMMAND tri_update_release_gating_tests)
add_test(NAME tri_update_restart_install_tests COMMAND tri_update_restart_install_tests)

# Native Windows handoff proof with real disposable process handles, no installer.
if(WIN32)
    add_executable(tri_update_windows_shutdown_handoff_tests
        test_windows_shutdown_handoff.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/update/windows_shutdown_handoff.cpp)
    target_include_directories(tri_update_windows_shutdown_handoff_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/update)
    target_link_libraries(tri_update_windows_shutdown_handoff_tests PRIVATE Qt5::Core bcrypt)
    add_test(NAME tri_update_windows_shutdown_handoff_tests
        COMMAND tri_update_windows_shutdown_handoff_tests)
    set_tests_properties(tri_update_windows_shutdown_handoff_tests PROPERTIES TIMEOUT 90)
endif()

# Native disposable Windows application-directory transaction and recovery.
if(WIN32)
    add_executable(tri_update_windows_managed_transaction_tests
        test_windows_managed_transaction.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/update/windows_managed_transaction.cpp)
    target_include_directories(tri_update_windows_managed_transaction_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/update)
    target_link_libraries(tri_update_windows_managed_transaction_tests PRIVATE Qt5::Core)
    add_test(NAME tri_update_windows_managed_transaction_tests
        COMMAND tri_update_windows_managed_transaction_tests)
    set_tests_properties(tri_update_windows_managed_transaction_tests PROPERTIES TIMEOUT 60)
endif()

# Combined Windows handoff, managed activation and exact process relaunch.
if(WIN32)
    add_executable(tri_update_windows_coordinator_tests
        test_windows_update_coordinator.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/update/windows_package_staging.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/update/windows_update_launcher.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/update/updateclient.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/update/updatepolicy.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/update/windows_update_coordinator.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/update/windows_shutdown_handoff.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/update/windows_managed_transaction.cpp)
    target_include_directories(tri_update_windows_coordinator_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/update)
    target_link_libraries(tri_update_windows_coordinator_tests PRIVATE Qt5::Core bcrypt)
    target_compile_definitions(tri_update_windows_coordinator_tests PRIVATE TRIANGLES_UPDATE_INSECURE_TESTING TRIANGLES_UPDATE_RESTART_INSTALL_REVIEWED)
    add_test(NAME tri_update_windows_coordinator_tests
        COMMAND tri_update_windows_coordinator_tests)
    set_tests_properties(tri_update_windows_coordinator_tests PROPERTIES TIMEOUT 120)
endif()

# Actual helper entry point with disposable-only gates, never a release target.
if(WIN32)
    add_executable(tri_update_test_coordinator_helper
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/update/windows_update_helper_main.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/update/updateclient.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/update/updatepolicy.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/update/windows_managed_transaction.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/update/windows_shutdown_handoff.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/update/windows_update_coordinator.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/update/windows_package_staging.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/update/windows_update_launcher.cpp)
    target_include_directories(tri_update_test_coordinator_helper PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src
        ${CMAKE_CURRENT_SOURCE_DIR}/../../src/update)
    target_link_libraries(tri_update_test_coordinator_helper PRIVATE Qt5::Core bcrypt)
    target_compile_definitions(tri_update_test_coordinator_helper PRIVATE
        TRIANGLES_UPDATE_INSECURE_TESTING TRIANGLES_UPDATE_RESTART_INSTALL_REVIEWED)
    set_target_properties(tri_update_test_coordinator_helper PROPERTIES OUTPUT_NAME tri-update-coordinator)
endif()
