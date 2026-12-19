cmake_minimum_required(VERSION 3.24)
project(LlamaShare VERSION 1.0.0 LANGUAGES C CXX)

option(LLAMASHARE_BUILD_APP "Build the desktop app (host and client)" ON)
option(LLAMASHARE_BUILD_SIGNALING "Build the signaling service" ON)
option(LLAMASHARE_BUILD_TESTS "Build the tests" ON)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

# C++20 is the minimum standard and required in every target of our own.
function(llamashare_target target)
    set_target_properties(${target} PROPERTIES
        CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF AUTOMOC ON)
    target_compile_features(${target} PUBLIC cxx_std_20)
    target_compile_definitions(${target} PRIVATE
        QT_NO_CAST_FROM_ASCII QT_NO_KEYWORDS LLAMASHARE_VERSION="${PROJECT_VERSION}")
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /utf-8 /permissive- /Zc:__cplusplus)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra)
    endif()
endfunction()

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Network WebSockets)

add_subdirectory(src/signaling)
if(LLAMASHARE_BUILD_APP OR LLAMASHARE_BUILD_TESTS)
    include(cmake/Dependencies.cmake)
    add_subdirectory(src/core)
    add_subdirectory(src/cli)
endif()
if(LLAMASHARE_BUILD_APP)
    find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Svg)
    add_subdirectory(src/app)
endif()
if(LLAMASHARE_BUILD_TESTS)
    find_package(Qt6 6.5 REQUIRED COMPONENTS Test)
    enable_testing()
    add_subdirectory(tests)
endif()
