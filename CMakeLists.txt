# Build definition for the GPL-2.0-or-later RealMask thin OBS bridge plugin.
# The default build finds libobs; protocol-only test builds may set
# REALMASK_BUILD_PLUGIN=OFF and still build and run the portable tests.

cmake_minimum_required(VERSION 3.24)
project(realmask-source-for-obs VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(REALMASK_BUILD_PLUGIN "Build the OBS module (requires libobs)" ON)
option(REALMASK_BUILD_TESTS "Build protocol and bridge tests" ON)

add_library(rm_bridge STATIC
    src/bridge.cpp
    src/bridge.hpp
    src/protocol.hpp
)
target_include_directories(rm_bridge PUBLIC src)
target_compile_definitions(rm_bridge PRIVATE
    NOMINMAX
    UNICODE
    _UNICODE
    _WIN32_WINNT=0x0A00
)

if(MSVC)
    target_compile_options(rm_bridge PRIVATE /W4 /WX /permissive-)
else()
    target_compile_options(rm_bridge PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

if(REALMASK_BUILD_PLUGIN)
    find_package(libobs REQUIRED)

    add_library(realmask-source-for-obs MODULE
        src/plugin.cpp
    )
    target_include_directories(realmask-source-for-obs PRIVATE
        src
        ${LIBOBS_INCLUDE_DIRS}
    )
    target_link_libraries(realmask-source-for-obs PRIVATE
        rm_bridge
        OBS::libobs
        d3d11
        dxgi
    )
    target_compile_definitions(realmask-source-for-obs PRIVATE
        NOMINMAX
        UNICODE
        _UNICODE
        _WIN32_WINNT=0x0A00
    )
    if(MSVC)
        target_compile_options(realmask-source-for-obs PRIVATE /W4 /WX /permissive-)
    else()
        target_compile_options(realmask-source-for-obs PRIVATE
            -Wall -Wextra -Wpedantic -Werror
        )
    endif()
    set_target_properties(realmask-source-for-obs PROPERTIES
        PREFIX ""
        OUTPUT_NAME "realmask-source-for-obs"
    )
    install(TARGETS realmask-source-for-obs
        LIBRARY DESTINATION obs-plugins/64bit
        RUNTIME DESTINATION obs-plugins/64bit
    )
endif()

if(REALMASK_BUILD_TESTS)
    enable_testing()

    add_executable(protocol-tests tests/protocol_tests.cpp)
    target_include_directories(protocol-tests PRIVATE src)
    if(MSVC)
        target_compile_options(protocol-tests PRIVATE /W4 /WX /permissive-)
    else()
        target_compile_options(protocol-tests PRIVATE
            -Wall -Wextra -Wpedantic -Werror
        )
    endif()
    add_test(NAME protocol-tests COMMAND protocol-tests)

    add_executable(bridge-probe tests/bridge_probe.cpp)
    target_link_libraries(bridge-probe PRIVATE rm_bridge d3d11 dxgi)
    target_compile_definitions(bridge-probe PRIVATE
        NOMINMAX
        UNICODE
        _UNICODE
        _WIN32_WINNT=0x0A00
    )
    if(MSVC)
        target_compile_options(bridge-probe PRIVATE /W4 /WX /permissive-)
    else()
        target_compile_options(bridge-probe PRIVATE
            -Wall -Wextra -Wpedantic -Werror
        )
    endif()

    add_library(plugin-syntax-check OBJECT src/plugin.cpp)
    target_include_directories(plugin-syntax-check PRIVATE
        tests/stubs
        src
    )
    target_compile_definitions(plugin-syntax-check PRIVATE
        NOMINMAX
        UNICODE
        _UNICODE
        _WIN32_WINNT=0x0A00
    )
    if(MSVC)
        target_compile_options(plugin-syntax-check PRIVATE
            /W4
            /WX
            /permissive-
        )
    else()
        target_compile_options(plugin-syntax-check PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror
        )
    endif()
endif()
