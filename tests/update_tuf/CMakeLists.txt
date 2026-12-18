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
# The suite serves synthetic TUF fixtures over file://, which only debug builds
# accept (release builds refuse non-https update repositories and ignore the
# TRIANGLES_UPDATE_VERIFIER env override). Compile the tests as a debug build
# and pair them with a debug (cargo build, not --release) verifier binary.
target_compile_definitions(tri_update_tests PRIVATE QT_DEBUG)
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

enable_testing()
add_test(NAME tri_update_tests COMMAND tri_update_tests)
