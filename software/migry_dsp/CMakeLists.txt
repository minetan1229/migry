cmake_minimum_required(VERSION 3.16)
project(migry_dsp VERSION 6.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Threads REQUIRED)
find_package(ALSA QUIET)

add_library(migry_dsp_core STATIC
    src/dsp_blocks.cpp
    src/shm_ipc.cpp
    src/rpc_server.cpp
    src/audio_backend.cpp
)

target_include_directories(migry_dsp_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_options(migry_dsp_core PRIVATE
    -O3
    -Wall
    -Wextra
    -Werror
)

target_link_libraries(migry_dsp_core PUBLIC
    Threads::Threads
    rt
)

if(ALSA_FOUND)
    message(STATUS "ALSA found: enabling direct ALSA backend (MIGRY_ENABLE_ALSA)")
    target_compile_definitions(migry_dsp_core PUBLIC MIGRY_ENABLE_ALSA)
    target_link_libraries(migry_dsp_core PUBLIC ALSA::ALSA)
else()
    message(STATUS "ALSA not found: building with dummy software backend only")
endif()

add_executable(migry-dsp
    src/main.cpp
)

target_compile_options(migry-dsp PRIVATE
    -O3
    -Wall
    -Wextra
    -Werror
)

target_link_libraries(migry-dsp PRIVATE migry_dsp_core)

install(TARGETS migry-dsp
    RUNTIME DESTINATION /usr/local/bin
)

enable_testing()
add_executable(test_dsp
    tests/test_dsp.cpp
)
target_compile_options(test_dsp PRIVATE
    -O2
    -Wall
    -Wextra
    -Werror
)
target_link_libraries(test_dsp PRIVATE migry_dsp_core)
add_test(NAME migry_dsp_unit_integration COMMAND test_dsp)
