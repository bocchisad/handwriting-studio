cmake_minimum_required(VERSION 3.28)

project(HandwritingStudio VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(HW_BUILD_GUI "Build the Qt Widgets application (introduced in M3)" OFF)
option(HW_BUILD_TESTS "Build unit and integration tests" ON)
option(HW_BUILD_BENCHMARKS "Build benchmarks (introduced in M2)" OFF)
option(HW_ENABLE_SCAN_IMPORT "Build scan import (introduced in M7)" OFF)
option(HW_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

if(HW_BUILD_GUI)
    message(FATAL_ERROR "The GUI target is not part of M0; keep HW_BUILD_GUI=OFF until M3.")
endif()

add_library(hw_project_options INTERFACE)
if(MSVC)
    target_compile_options(hw_project_options INTERFACE /W4 /permissive-)
elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(hw_project_options INTERFACE
        -Wall
        -Wextra
        -Wpedantic
        -Wconversion
        -Wsign-conversion
    )
endif()

if(HW_ENABLE_SANITIZERS)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
        message(FATAL_ERROR "HW_ENABLE_SANITIZERS requires Clang or GCC.")
    endif()
    target_compile_options(hw_project_options INTERFACE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(hw_project_options INTERFACE -fsanitize=address,undefined)
endif()

add_library(hw_domain STATIC src/domain/result.cpp)
add_library(hw::domain ALIAS hw_domain)
target_include_directories(hw_domain PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_compile_features(hw_domain PUBLIC cxx_std_23)
target_link_libraries(hw_domain PRIVATE hw_project_options)

if(HW_BUILD_TESTS)
    include(CTest)
    find_package(GTest CONFIG REQUIRED)

    add_executable(hw_domain_tests tests/unit/result_tests.cpp)
    target_link_libraries(hw_domain_tests PRIVATE hw::domain GTest::gtest_main hw_project_options)
    include(GoogleTest)
    gtest_discover_tests(hw_domain_tests DISCOVERY_TIMEOUT 30)
endif()
