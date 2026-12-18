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

enable_testing()
add_test(NAME tri_update_tests COMMAND tri_update_tests)
add_test(NAME tri_update_release_gating_tests COMMAND tri_update_release_gating_tests)
