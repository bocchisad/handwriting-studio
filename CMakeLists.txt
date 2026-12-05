cmake_minimum_required(VERSION 3.28)

project(HandwritingStudio VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(HW_BUILD_GUI "Build the Qt Widgets application" OFF)
option(HW_BUILD_MACOS_PACKAGE "Build an installable local macOS arm64 app bundle" OFF)
option(HW_BUILD_DISTRIBUTION_PACKAGE
    "Include corresponding application and Qt source materials in the macOS package" OFF)
set(HW_QT_SOURCE_ARCHIVE "" CACHE FILEPATH
    "Official Qt 6.12.0 qtbase source archive required for a source-complete macOS package")
option(HW_BUILD_TESTS "Build unit and integration tests" ON)
option(HW_BUILD_BENCHMARKS "Build benchmarks (introduced in M2)" OFF)
option(HW_ENABLE_SCAN_IMPORT "Build scan import (introduced in M7)" OFF)
option(HW_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(HW_BUILD_FUZZERS "Build bounded Clang libFuzzer parser targets" OFF)
set(HW_LIBFUZZER_RUNTIME "" CACHE FILEPATH
    "Optional static libFuzzer runtime for AppleClang toolchains that omit it")

add_library(hw_project_options INTERFACE)
if(MSVC)
    target_compile_options(hw_project_options INTERFACE /W4 /permissive- /utf-8)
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

if(HW_BUILD_FUZZERS)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "HW_BUILD_FUZZERS requires Clang with libFuzzer support; configure with clang++.")
    endif()
    include(CheckCXXSourceCompiles)
    set(_hw_saved_required_flags "${CMAKE_REQUIRED_FLAGS}")
    set(_hw_saved_required_link_options "${CMAKE_REQUIRED_LINK_OPTIONS}")
    set(_hw_saved_required_libraries "${CMAKE_REQUIRED_LIBRARIES}")
    set(CMAKE_REQUIRED_FLAGS "${CMAKE_REQUIRED_FLAGS} -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer")
    set(CMAKE_REQUIRED_LINK_OPTIONS "${CMAKE_REQUIRED_LINK_OPTIONS};-fsanitize=fuzzer,address,undefined")
    check_cxx_source_compiles(
        "#include <cstddef>\n#include <cstdint>\nextern \"C\" int LLVMFuzzerTestOneInput(const std::uint8_t*, std::size_t) { return 0; }"
        HW_HAS_CLANG_LIBFUZZER
    )
    set(CMAKE_REQUIRED_FLAGS "${_hw_saved_required_flags}")
    set(CMAKE_REQUIRED_LINK_OPTIONS "${_hw_saved_required_link_options}")
    if(NOT HW_HAS_CLANG_LIBFUZZER)
        if(CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang" AND NOT HW_LIBFUZZER_RUNTIME)
            file(GLOB _hw_fuzzer_runtime_candidates
                "/opt/homebrew/opt/llvm*/lib/clang/*/lib/darwin/libclang_rt.fuzzer_osx.a"
                "/usr/local/opt/llvm*/lib/clang/*/lib/darwin/libclang_rt.fuzzer_osx.a"
            )
            if(_hw_fuzzer_runtime_candidates)
                list(SORT _hw_fuzzer_runtime_candidates COMPARE NATURAL)
                list(GET _hw_fuzzer_runtime_candidates -1 HW_LIBFUZZER_RUNTIME)
            endif()
        endif()
        if(NOT HW_LIBFUZZER_RUNTIME OR NOT EXISTS "${HW_LIBFUZZER_RUNTIME}")
            message(FATAL_ERROR
                "HW_BUILD_FUZZERS requires Clang libFuzzer with ASan/UBSan. "
                "AppleClang may need HW_LIBFUZZER_RUNTIME set to a compatible libclang_rt.fuzzer_osx.a.")
        endif()

        set(CMAKE_REQUIRED_FLAGS "${_hw_saved_required_flags} -fsanitize=fuzzer-no-link,address,undefined -fno-omit-frame-pointer")
        set(CMAKE_REQUIRED_LINK_OPTIONS "${_hw_saved_required_link_options};-fsanitize=address,undefined")
        set(CMAKE_REQUIRED_LIBRARIES "${_hw_saved_required_libraries};${HW_LIBFUZZER_RUNTIME}")
        check_cxx_source_compiles(
            "#include <cstddef>\n#include <cstdint>\nextern \"C\" int LLVMFuzzerTestOneInput(const std::uint8_t*, std::size_t) { return 0; }"
            HW_HAS_EXTERNAL_CLANG_LIBFUZZER
        )
        if(NOT HW_HAS_EXTERNAL_CLANG_LIBFUZZER)
            message(FATAL_ERROR
                "The configured Clang cannot link HW_LIBFUZZER_RUNTIME with ASan/UBSan. "
                "Choose a matching compiler/runtime pair or leave HW_BUILD_FUZZERS=OFF.")
        endif()
        set(HW_USE_EXTERNAL_LIBFUZZER_RUNTIME ON)
    endif()
    set(CMAKE_REQUIRED_FLAGS "${_hw_saved_required_flags}")
    set(CMAKE_REQUIRED_LINK_OPTIONS "${_hw_saved_required_link_options}")
    set(CMAKE_REQUIRED_LIBRARIES "${_hw_saved_required_libraries}")
    unset(_hw_saved_required_flags)
    unset(_hw_saved_required_link_options)
    unset(_hw_saved_required_libraries)
    unset(_hw_fuzzer_runtime_candidates)
endif()

add_library(hw_domain STATIC src/domain/result.cpp)
add_library(hw::domain ALIAS hw_domain)
target_include_directories(hw_domain PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_compile_features(hw_domain PUBLIC cxx_std_23)
target_link_libraries(hw_domain PRIVATE hw_project_options)

find_package(utf8proc CONFIG REQUIRED)
add_library(hw_unicode STATIC src/unicode/text.cpp)
add_library(hw::unicode ALIAS hw_unicode)
target_include_directories(hw_unicode PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_compile_features(hw_unicode PUBLIC cxx_std_23)
target_link_libraries(hw_unicode PUBLIC hw::domain PRIVATE utf8proc::utf8proc hw_project_options)

add_library(hw_geometry STATIC src/geometry/geometry.cpp)
add_library(hw::geometry ALIAS hw_geometry)
target_include_directories(hw_geometry PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_compile_features(hw_geometry PUBLIC cxx_std_23)
target_link_libraries(hw_geometry PUBLIC hw::domain PRIVATE hw_project_options)

add_library(hw_profile STATIC src/profile/profile.cpp)
add_library(hw::profile ALIAS hw_profile)
target_include_directories(hw_profile PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_compile_features(hw_profile PUBLIC cxx_std_23)
target_link_libraries(hw_profile PUBLIC hw::domain hw::geometry PRIVATE hw_project_options)

add_library(hw_engine STATIC src/engine/generator.cpp src/engine/random.cpp)
add_library(hw::engine ALIAS hw_engine)
target_include_directories(hw_engine PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_compile_features(hw_engine PUBLIC cxx_std_23)
target_link_libraries(hw_engine PUBLIC hw::domain hw::geometry hw::profile
    PRIVATE hw::unicode hw_project_options)

find_package(pugixml CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(libzip CONFIG REQUIRED)
find_package(OpenSSL 3.5 REQUIRED COMPONENTS Crypto)
if(HW_ENABLE_SCAN_IMPORT)
    find_package(OpenCV 4.14.0 EXACT CONFIG REQUIRED
        COMPONENTS core imgproc imgcodecs objdetect
    )
endif()
add_library(hw_io STATIC
    src/io/archive.cpp
    src/io/profile_loader.cpp
    src/io/profile_writer.cpp
    src/io/svg_reader.cpp
    src/io/template_manifest.cpp
)
add_library(hw::io ALIAS hw_io)
target_include_directories(hw_io PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_compile_features(hw_io PUBLIC cxx_std_23)
target_link_libraries(hw_io PUBLIC hw::domain hw::geometry hw::profile
    PRIVATE hw::unicode pugixml::pugixml nlohmann_json::nlohmann_json
            libzip::zip OpenSSL::Crypto hw_project_options)

if(HW_ENABLE_SCAN_IMPORT)
    add_library(hw_import STATIC
        src/import/scan_import.cpp
        src/import/scan_vectorizer.cpp
        src/import/template_generator.cpp
        src/import/template_symbols.cpp
    )
    add_library(hw::import ALIAS hw_import)
    target_include_directories(hw_import PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    )
    target_compile_features(hw_import PUBLIC cxx_std_23)
    target_link_libraries(hw_import PUBLIC hw::domain hw::geometry hw::profile hw::io
        PRIVATE opencv_core opencv_imgcodecs opencv_imgproc opencv_objdetect hw_project_options)
endif()

add_library(hw_application STATIC
    src/application/document_appearance.cpp
    src/application/document_service.cpp
    src/application/profile_edit_session.cpp
    src/application/project_store.cpp
    src/application/scene_codec.cpp
    src/application/scene_edit_session.cpp
)
add_library(hw::application ALIAS hw_application)
target_include_directories(hw_application PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_compile_features(hw_application PUBLIC cxx_std_23)
target_link_libraries(hw_application PUBLIC hw::engine hw::io
    PRIVATE nlohmann_json::nlohmann_json OpenSSL::Crypto hw_project_options)
if(HW_ENABLE_SCAN_IMPORT)
    target_sources(hw_application PRIVATE src/application/scan_import_session.cpp)
    target_link_libraries(hw_application PUBLIC hw::import)
endif()

add_library(hw_cli STATIC src/cli/validate_profile.cpp src/cli/generate.cpp)
add_library(hw::cli ALIAS hw_cli)
target_include_directories(hw_cli PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_compile_features(hw_cli PUBLIC cxx_std_23)
target_link_libraries(hw_cli PUBLIC hw::application hw::io hw::engine PRIVATE hw_project_options)

add_executable(hwcli src/app/hwcli_main.cpp)
target_link_libraries(hwcli PRIVATE hw::cli hw_project_options)

if(HW_BUILD_TESTS)
    include(CTest)
    find_package(GTest CONFIG REQUIRED)

    target_compile_definitions(hw_io PRIVATE HW_ENABLE_IO_TEST_HOOKS=1)

    add_executable(hw_domain_tests tests/unit/result_tests.cpp)
    target_link_libraries(hw_domain_tests PRIVATE hw::domain GTest::gtest_main hw_project_options)
    include(GoogleTest)
    gtest_discover_tests(hw_domain_tests DISCOVERY_TIMEOUT 30)

    add_executable(hw_geometry_tests tests/unit/geometry_tests.cpp)
    target_link_libraries(hw_geometry_tests PRIVATE hw::geometry GTest::gtest_main hw_project_options)
    gtest_discover_tests(hw_geometry_tests DISCOVERY_TIMEOUT 30)

    add_executable(hw_profile_tests tests/unit/profile_tests.cpp)
    target_link_libraries(hw_profile_tests PRIVATE hw::profile GTest::gtest_main hw_project_options)
    gtest_discover_tests(hw_profile_tests DISCOVERY_TIMEOUT 30)

    add_executable(hw_svg_reader_tests tests/unit/svg_reader_tests.cpp)
    target_link_libraries(hw_svg_reader_tests PRIVATE hw::io GTest::gtest_main hw_project_options)
    gtest_discover_tests(hw_svg_reader_tests DISCOVERY_TIMEOUT 30)

    add_executable(hw_profile_loader_tests tests/integration/profile_loader_tests.cpp)
    target_link_libraries(hw_profile_loader_tests PRIVATE hw::io libzip::zip GTest::gtest_main hw_project_options)
    target_compile_definitions(hw_profile_loader_tests PRIVATE
        HW_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    gtest_discover_tests(hw_profile_loader_tests DISCOVERY_TIMEOUT 30)

    add_executable(hw_project_profile_archive_tests tests/integration/project_profile_archive_tests.cpp)
    target_link_libraries(hw_project_profile_archive_tests PRIVATE hw::io libzip::zip
        GTest::gtest_main hw_project_options)
    target_include_directories(hw_project_profile_archive_tests PRIVATE src)
    target_compile_definitions(hw_project_profile_archive_tests PRIVATE
        HW_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    gtest_discover_tests(hw_project_profile_archive_tests DISCOVERY_TIMEOUT 30)

    add_executable(hw_scene_codec_tests tests/unit/scene_codec_tests.cpp)
    target_link_libraries(hw_scene_codec_tests PRIVATE hw::application hw::io nlohmann_json::nlohmann_json
        GTest::gtest_main hw_project_options)
    target_compile_definitions(hw_scene_codec_tests PRIVATE
        HW_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    gtest_discover_tests(hw_scene_codec_tests DISCOVERY_TIMEOUT 30)

    add_executable(hw_project_store_tests tests/integration/project_store_tests.cpp)
    target_link_libraries(hw_project_store_tests PRIVATE hw::application hw::io nlohmann_json::nlohmann_json
        libzip::zip OpenSSL::Crypto GTest::gtest_main hw_project_options)
    target_compile_definitions(hw_project_store_tests PRIVATE
        HW_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    gtest_discover_tests(hw_project_store_tests DISCOVERY_TIMEOUT 30)

    add_executable(hw_profile_edit_tests tests/unit/profile_edit_session_tests.cpp)
    target_link_libraries(hw_profile_edit_tests PRIVATE hw::application hw::io GTest::gtest_main
        hw_project_options)
    target_compile_definitions(hw_profile_edit_tests PRIVATE
        HW_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    gtest_discover_tests(hw_profile_edit_tests DISCOVERY_TIMEOUT 30)

    add_executable(hw_profile_writer_tests tests/integration/profile_writer_tests.cpp)
    target_link_libraries(hw_profile_writer_tests PRIVATE hw::io libzip::zip GTest::gtest_main
        hw_project_options)
    target_compile_definitions(hw_profile_writer_tests PRIVATE
        HW_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    gtest_discover_tests(hw_profile_writer_tests DISCOVERY_TIMEOUT 30)

    add_executable(hw_cli_tests tests/integration/cli_tests.cpp)
    target_link_libraries(hw_cli_tests PRIVATE hw::cli GTest::gtest_main hw_project_options)
    target_compile_definitions(hw_cli_tests PRIVATE
        HW_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    gtest_discover_tests(hw_cli_tests DISCOVERY_TIMEOUT 30)

    add_executable(hw_unicode_tests tests/unit/unicode_tests.cpp)
    target_link_libraries(hw_unicode_tests PRIVATE hw::unicode GTest::gtest_main hw_project_options)
    gtest_discover_tests(hw_unicode_tests DISCOVERY_TIMEOUT 30)

    add_executable(hw_engine_tests tests/unit/engine_tests.cpp)
    target_link_libraries(hw_engine_tests PRIVATE hw::engine GTest::gtest_main hw_project_options)
    gtest_discover_tests(hw_engine_tests DISCOVERY_TIMEOUT 30)

    add_executable(hw_release_property_tests tests/unit/release_property_tests.cpp)
    target_link_libraries(hw_release_property_tests PRIVATE hw::application GTest::gtest_main
        hw_project_options)
    gtest_discover_tests(hw_release_property_tests DISCOVERY_TIMEOUT 30)

    add_executable(hw_cli_generate_tests tests/integration/generate_cli_tests.cpp)
    target_link_libraries(hw_cli_generate_tests PRIVATE hw::cli nlohmann_json::nlohmann_json GTest::gtest_main hw_project_options)
    target_compile_definitions(hw_cli_generate_tests PRIVATE
        HW_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    gtest_discover_tests(hw_cli_generate_tests DISCOVERY_TIMEOUT 30)

    add_executable(hw_application_tests tests/unit/application_tests.cpp)
    target_link_libraries(hw_application_tests PRIVATE hw::application hw::io
        GTest::gtest_main hw_project_options)
    target_compile_definitions(hw_application_tests PRIVATE
        HW_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    gtest_discover_tests(hw_application_tests DISCOVERY_TIMEOUT 30)

    if(HW_ENABLE_SCAN_IMPORT)
        add_executable(hw_template_manifest_tests tests/unit/template_manifest_tests.cpp)
        target_link_libraries(hw_template_manifest_tests PRIVATE hw::io nlohmann_json::nlohmann_json
            GTest::gtest_main hw_project_options)
        gtest_discover_tests(hw_template_manifest_tests DISCOVERY_TIMEOUT 30)

        add_executable(hw_template_generator_tests tests/unit/template_generator_tests.cpp)
        target_link_libraries(hw_template_generator_tests PRIVATE hw::import
            GTest::gtest_main hw_project_options)
        target_include_directories(hw_template_generator_tests SYSTEM PRIVATE ${OpenCV_INCLUDE_DIRS})
        target_compile_definitions(hw_template_generator_tests PRIVATE
            HW_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        )
        gtest_discover_tests(hw_template_generator_tests DISCOVERY_TIMEOUT 30)

        add_executable(hw_scan_registration_tests tests/integration/scan_registration_tests.cpp)
        target_link_libraries(hw_scan_registration_tests PRIVATE hw::import
            opencv_imgcodecs opencv_imgproc opencv_objdetect GTest::gtest_main hw_project_options)
        target_include_directories(hw_scan_registration_tests SYSTEM PRIVATE ${OpenCV_INCLUDE_DIRS})
        target_compile_definitions(hw_scan_registration_tests PRIVATE
            HW_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        )
        gtest_discover_tests(hw_scan_registration_tests DISCOVERY_TIMEOUT 30)

        add_executable(hw_scan_vectorizer_tests tests/unit/scan_vectorizer_tests.cpp)
        target_link_libraries(hw_scan_vectorizer_tests PRIVATE hw::import
            GTest::gtest_main hw_project_options)
        target_include_directories(hw_scan_vectorizer_tests SYSTEM PRIVATE ${OpenCV_INCLUDE_DIRS})
        gtest_discover_tests(hw_scan_vectorizer_tests DISCOVERY_TIMEOUT 30)

        add_executable(hw_scan_import_session_tests tests/integration/scan_import_session_tests.cpp)
        target_link_libraries(hw_scan_import_session_tests PRIVATE hw::application hw::import
            GTest::gtest_main hw_project_options)
        target_compile_definitions(hw_scan_import_session_tests PRIVATE
            HW_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        )
        gtest_discover_tests(hw_scan_import_session_tests DISCOVERY_TIMEOUT 30)
    endif()
endif()

if(HW_BUILD_BENCHMARKS)
    add_executable(hw_engine_bench benchmarks/engine_bench.cpp)
    target_link_libraries(hw_engine_bench PRIVATE hw::engine hw_project_options)
    target_compile_definitions(hw_engine_bench PRIVATE
        HW_BENCH_BUILD_TYPE="${CMAKE_BUILD_TYPE}"
        HW_BENCH_COMPILER_FLAGS="${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_RELEASE} -std=c++23 -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion"
    )
endif()

if(HW_BUILD_FUZZERS)
    add_executable(hw_svg_reader_fuzzer tests/fuzz/svg_reader_fuzzer.cpp)
    target_link_libraries(hw_svg_reader_fuzzer PRIVATE hw::io hw_project_options)

    add_executable(hw_scene_json_fuzzer tests/fuzz/scene_json_fuzzer.cpp)
    target_link_libraries(hw_scene_json_fuzzer PRIVATE hw::application hw_project_options)

    foreach(fuzzer_target IN ITEMS hw_svg_reader_fuzzer hw_scene_json_fuzzer)
        if(HW_USE_EXTERNAL_LIBFUZZER_RUNTIME)
            target_compile_options(${fuzzer_target} PRIVATE
                -fsanitize=fuzzer-no-link,address,undefined -fno-omit-frame-pointer)
            target_link_options(${fuzzer_target} PRIVATE -fsanitize=address,undefined)
            target_link_libraries(${fuzzer_target} PRIVATE "${HW_LIBFUZZER_RUNTIME}")
        else()
            target_compile_options(${fuzzer_target} PRIVATE
                -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer)
            target_link_options(${fuzzer_target} PRIVATE -fsanitize=fuzzer,address,undefined)
        endif()
    endforeach()
endif()

if(HW_BUILD_GUI)
    find_package(Qt6 6.12.0 EXACT CONFIG REQUIRED COMPONENTS Core Gui Widgets)

    add_library(hw_render_qt STATIC src/rendering/renderer.cpp)
    add_library(hw::render_qt ALIAS hw_render_qt)
    target_include_directories(hw_render_qt PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    )
    target_compile_features(hw_render_qt PUBLIC cxx_std_23)
    target_link_libraries(hw_render_qt PUBLIC hw::application hw::engine Qt6::Core Qt6::Gui
        PRIVATE hw_project_options)

    add_library(hw_cli_export_qt STATIC src/cli/export_qt.cpp include/hw/cli/export.hpp)
    add_library(hw::cli_export_qt ALIAS hw_cli_export_qt)
    target_include_directories(hw_cli_export_qt PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    )
    target_compile_features(hw_cli_export_qt PUBLIC cxx_std_23)
    target_link_libraries(hw_cli_export_qt PUBLIC hw::render_qt
        PRIVATE Qt6::Gui hw_project_options)
    target_link_libraries(hwcli PRIVATE hw::cli_export_qt)
    target_compile_definitions(hwcli PRIVATE HW_BUILD_GUI=1)

    add_library(hw_widgets STATIC
        src/ui/bundled_profile_directory.cpp
        src/ui/export_coordinator.cpp
        src/ui/generation_coordinator.cpp
        src/ui/glyph_canvas.cpp
        src/ui/glyph_editor.cpp
        src/ui/ligature_editor.cpp
        src/ui/localization.cpp
        src/ui/main_window.cpp
        src/ui/scene_view.cpp
        include/hw/ui/export_coordinator.hpp
        include/hw/ui/bundled_profile_directory.hpp
        include/hw/ui/generation_coordinator.hpp
        include/hw/ui/glyph_canvas.hpp
        include/hw/ui/glyph_editor.hpp
        include/hw/ui/ligature_editor.hpp
        include/hw/ui/localization.hpp
    )
    add_library(hw::widgets ALIAS hw_widgets)
    set_target_properties(hw_widgets PROPERTIES AUTOMOC ON)
    target_include_directories(hw_widgets PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    )
    target_compile_features(hw_widgets PUBLIC cxx_std_23)
    target_link_libraries(hw_widgets PUBLIC hw::application hw::render_qt Qt6::Widgets
        PRIVATE hw_project_options)
    if(HW_ENABLE_SCAN_IMPORT)
        target_sources(hw_widgets PRIVATE
            src/ui/scan_import_coordinator.cpp
            src/ui/scan_import_dialog.cpp
            src/ui/template_sheet_renderer.cpp
            include/hw/ui/scan_import_coordinator.hpp
            include/hw/ui/scan_import_dialog.hpp
            include/hw/ui/template_sheet_renderer.hpp
        )
        target_link_libraries(hw_widgets PUBLIC hw::import)
        target_compile_definitions(hw_widgets PRIVATE HW_ENABLE_SCAN_IMPORT=1)
    endif()

    add_executable(handwriting-studio src/app/handwriting_studio_main.cpp)
    if(HW_BUILD_DISTRIBUTION_PACKAGE AND NOT HW_BUILD_MACOS_PACKAGE)
        message(FATAL_ERROR "HW_BUILD_DISTRIBUTION_PACKAGE requires HW_BUILD_MACOS_PACKAGE.")
    endif()
    if(HW_BUILD_MACOS_PACKAGE)
        if(NOT APPLE)
            message(FATAL_ERROR "HW_BUILD_MACOS_PACKAGE is supported only on macOS.")
        endif()
        if(NOT CMAKE_BUILD_TYPE STREQUAL "Release")
            message(FATAL_ERROR "HW_BUILD_MACOS_PACKAGE requires CMAKE_BUILD_TYPE=Release.")
        endif()
        if(NOT CMAKE_OSX_ARCHITECTURES STREQUAL "arm64")
            message(FATAL_ERROR "HW_BUILD_MACOS_PACKAGE requires CMAKE_OSX_ARCHITECTURES=arm64.")
        endif()
        if(HW_BUILD_TESTS OR HW_ENABLE_SCAN_IMPORT OR HW_BUILD_BENCHMARKS OR HW_BUILD_FUZZERS)
            message(FATAL_ERROR
                "HW_BUILD_MACOS_PACKAGE requires tests, scan import, benchmarks, and fuzzers to be disabled.")
        endif()
        find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)
        set_target_properties(handwriting-studio PROPERTIES
            MACOSX_BUNDLE TRUE
            MACOSX_BUNDLE_GUI_IDENTIFIER "com.bocchisad.handwriting-studio"
            MACOSX_BUNDLE_BUNDLE_NAME "Handwriting Studio"
            MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
            MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
            INSTALL_RPATH "@executable_path/../Frameworks"
            BUILD_WITH_INSTALL_RPATH TRUE
        )
        get_filename_component(_hw_qt_prefix "${Qt6Core_DIR}/../../.." ABSOLUTE)
        set(_hw_qt_lib_dir "${_hw_qt_prefix}/lib")
        set(_hw_qt_sbom "${_hw_qt_prefix}/sbom/qtbase-${Qt6Core_VERSION}.spdx.json")
        set(_hw_qoffscreen_plugin "${_hw_qt_prefix}/plugins/platforms/libqoffscreen.dylib")
        set(_hw_macdeployqt "${_hw_qt_prefix}/bin/macdeployqt")
        find_program(_hw_ditto_executable ditto REQUIRED)
        if(NOT EXISTS "${_hw_qoffscreen_plugin}")
            message(FATAL_ERROR "The Qt SDK has no offscreen platform plugin: ${_hw_qoffscreen_plugin}")
        endif()
        if(NOT EXISTS "${_hw_macdeployqt}")
            message(FATAL_ERROR "The selected Qt SDK has no macdeployqt: ${_hw_macdeployqt}")
        endif()
        if(NOT EXISTS "${_hw_qt_sbom}")
            message(FATAL_ERROR "The selected Qt SDK has no matching SPDX SBOM: ${_hw_qt_sbom}")
        endif()
        qt_generate_deploy_app_script(
            TARGET handwriting-studio
            OUTPUT_SCRIPT hw_deploy_handwriting_studio
            NO_TRANSLATIONS
            DEPLOY_TOOL_OPTIONS "-libpath=${_hw_qt_lib_dir}" "-no-codesign"
        )
        install(TARGETS handwriting-studio BUNDLE DESTINATION .)
        install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE"
            DESTINATION "handwriting-studio.app/Contents/Resources"
        )
        install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/licenses/Qt/LICENSES/LGPL-3.0-only.txt"
            DESTINATION "handwriting-studio.app/Contents/Resources/licenses/Qt/LICENSES"
        )
        install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE" DESTINATION .)
        install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/licenses/Qt/LICENSES/LGPL-3.0-only.txt"
            DESTINATION "licenses/Qt/LICENSES"
        )
        install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/examples/synthetic-generation-profile/"
            DESTINATION "handwriting-studio.app/Contents/Resources/profiles/synthetic-generation-profile"
        )
        install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/examples/profile/"
            DESTINATION "handwriting-studio.app/Contents/Resources/profiles/profile"
        )
        install(SCRIPT "${hw_deploy_handwriting_studio}")
        install(FILES "${_hw_qoffscreen_plugin}"
            DESTINATION "handwriting-studio.app/Contents/PlugIns/platforms"
        )
        configure_file(
            "${CMAKE_CURRENT_SOURCE_DIR}/cmake/package/restore-qt-runtime.cmake.in"
            "${CMAKE_CURRENT_BINARY_DIR}/restore-qt-runtime.cmake"
            @ONLY
        )
        install(SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/restore-qt-runtime.cmake")

        configure_file(
            "${CMAKE_CURRENT_SOURCE_DIR}/cmake/package/generate-release-metadata.cmake.in"
            "${CMAKE_CURRENT_BINARY_DIR}/generate-release-metadata.cmake"
            @ONLY
        )
        install(SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/generate-release-metadata.cmake")

        if(HW_BUILD_DISTRIBUTION_PACKAGE)
            if(NOT HW_QT_SOURCE_ARCHIVE OR NOT EXISTS "${HW_QT_SOURCE_ARCHIVE}")
                message(FATAL_ERROR
                    "HW_BUILD_DISTRIBUTION_PACKAGE requires HW_QT_SOURCE_ARCHIVE to point at the official Qt 6.12.0 qtbase source archive.")
            endif()
            get_filename_component(_hw_qt_source_name "${HW_QT_SOURCE_ARCHIVE}" NAME)
            if(NOT _hw_qt_source_name STREQUAL "qtbase-everywhere-src-6.12.0.tar.xz")
                message(FATAL_ERROR
                    "HW_QT_SOURCE_ARCHIVE must be qtbase-everywhere-src-6.12.0.tar.xz.")
            endif()
            file(SHA256 "${HW_QT_SOURCE_ARCHIVE}" _hw_qt_source_sha256)
            if(NOT _hw_qt_source_sha256 STREQUAL
               "a951bd163c7b80fc6b8c88d7668fb56abf91c152373e13c10666763238131307")
                message(FATAL_ERROR "HW_QT_SOURCE_ARCHIVE SHA-256 does not match the pinned Qt source archive.")
            endif()
            find_package(Git REQUIRED)
            execute_process(
                COMMAND "${GIT_EXECUTABLE}" -C "${CMAKE_CURRENT_SOURCE_DIR}" rev-parse HEAD
                RESULT_VARIABLE _hw_git_head_result
                OUTPUT_VARIABLE _hw_package_source_revision
                ERROR_VARIABLE _hw_git_head_error
                OUTPUT_STRIP_TRAILING_WHITESPACE
            )
            string(LENGTH "${_hw_package_source_revision}" _hw_package_source_revision_length)
            if(NOT _hw_git_head_result EQUAL 0 OR
               NOT _hw_package_source_revision MATCHES "^[0-9a-f]+$" OR
               NOT _hw_package_source_revision_length EQUAL 40)
                message(FATAL_ERROR "Could not determine the exact Git source revision: ${_hw_git_head_error}")
            endif()
            execute_process(
                COMMAND "${GIT_EXECUTABLE}" -C "${CMAKE_CURRENT_SOURCE_DIR}"
                    status --porcelain=v1 --untracked-files=all
                RESULT_VARIABLE _hw_git_status_result
                OUTPUT_VARIABLE _hw_git_status
                ERROR_VARIABLE _hw_git_status_error
                OUTPUT_STRIP_TRAILING_WHITESPACE
            )
            if(NOT _hw_git_status_result EQUAL 0 OR NOT _hw_git_status STREQUAL "")
                message(FATAL_ERROR
                    "Distribution packaging requires a clean Git source tree. ${_hw_git_status_error}${_hw_git_status}")
            endif()
            configure_file(
                "${CMAKE_CURRENT_SOURCE_DIR}/cmake/package/stage-release-sources.cmake.in"
                "${CMAKE_CURRENT_BINARY_DIR}/stage-release-sources.cmake"
                @ONLY
            )
            install(SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/stage-release-sources.cmake")
        endif()

        set(CPACK_GENERATOR "DragNDrop")
        set(CPACK_PACKAGE_NAME "HandwritingStudio")
        set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
        if(HW_BUILD_DISTRIBUTION_PACKAGE)
            set(CPACK_PACKAGE_FILE_NAME "HandwritingStudio-${PROJECT_VERSION}-macOS-arm64-source")
            set(CPACK_PACKAGE_DESCRIPTION_SUMMARY
                "Local unsigned Handwriting Studio macOS arm64 package with corresponding sources")
        else()
            set(CPACK_PACKAGE_FILE_NAME "HandwritingStudio-${PROJECT_VERSION}-macOS-arm64")
            set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Local unsigned Handwriting Studio macOS arm64 validation package")
        endif()
        set(CPACK_DMG_VOLUME_NAME "Handwriting Studio ${PROJECT_VERSION}")
        set(CPACK_PACKAGE_VENDOR "bocchisad")
        include(CPack)
    endif()
    if(NOT HW_BUILD_MACOS_PACKAGE)
        add_custom_command(TARGET handwriting-studio POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_FILE_DIR:handwriting-studio>/profiles"
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/examples/synthetic-generation-profile"
                "$<TARGET_FILE_DIR:handwriting-studio>/profiles/synthetic-generation-profile"
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/examples/profile"
                "$<TARGET_FILE_DIR:handwriting-studio>/profiles/profile"
            VERBATIM
        )
    endif()
    target_link_libraries(handwriting-studio PRIVATE hw::widgets hw_project_options)

    if(HW_BUILD_TESTS)
        find_package(Qt6 6.12.0 EXACT CONFIG REQUIRED COMPONENTS Test)

        add_executable(hw_glyph_canvas_tests tests/unit/glyph_canvas_tests.cpp)
        target_link_libraries(hw_glyph_canvas_tests PRIVATE hw::widgets GTest::gtest_main
            hw_project_options)
        gtest_discover_tests(hw_glyph_canvas_tests DISCOVERY_TIMEOUT 30)

        add_executable(hw_bundled_profile_directory_tests
            tests/unit/bundled_profile_directory_tests.cpp)
        target_link_libraries(hw_bundled_profile_directory_tests PRIVATE hw::widgets
            GTest::gtest_main hw_project_options)
        gtest_discover_tests(hw_bundled_profile_directory_tests DISCOVERY_TIMEOUT 30)

        add_executable(hw_render_tests tests/unit/render_tests.cpp)
        target_link_libraries(hw_render_tests PRIVATE hw::render_qt hw::application Qt6::Test GTest::gtest
            hw_project_options)
        gtest_discover_tests(hw_render_tests DISCOVERY_TIMEOUT 30
            PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

        add_executable(hw_cli_export_tests tests/integration/export_cli_tests.cpp)
        target_link_libraries(hw_cli_export_tests PRIVATE hw::cli_export_qt Qt6::Test
            GTest::gtest hw_project_options)
        target_compile_definitions(hw_cli_export_tests PRIVATE
            HW_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        )
        gtest_discover_tests(hw_cli_export_tests DISCOVERY_TIMEOUT 30
            PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

        add_executable(hw_m6_visual_qa tests/visual/m6_cursive_comparison.cpp)
        target_link_libraries(hw_m6_visual_qa PRIVATE hw::io hw::render_qt
            Qt6::Gui hw_project_options)

        add_executable(hw_widgets_tests tests/integration/widgets_tests.cpp)
        target_link_libraries(hw_widgets_tests PRIVATE hw::widgets Qt6::Test
            GTest::gtest hw_project_options)
        target_compile_definitions(hw_widgets_tests PRIVATE
            HW_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
            HW_BUNDLED_PROFILE_DIR="$<TARGET_FILE_DIR:handwriting-studio>/profiles"
        )
        add_dependencies(hw_widgets_tests handwriting-studio)
        gtest_discover_tests(hw_widgets_tests DISCOVERY_TIMEOUT 30
            PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

        foreach(scale_factor IN ITEMS 1.0 1.25 1.5 2.0)
            string(REPLACE "." "_" scale_label "${scale_factor}")
            foreach(language IN ITEMS en ru)
                add_test(NAME WidgetsLayoutScale_${scale_label}_${language}
                    COMMAND hw_widgets_tests
                        --gtest_filter=WidgetsTests.LayoutFitsAtConfiguredScaleFactor)
                set_tests_properties(WidgetsLayoutScale_${scale_label}_${language} PROPERTIES
                    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_SCALE_FACTOR=${scale_factor};HW_UI_TEST_LANGUAGE=${language}")
            endforeach()
        endforeach()

        if(HW_ENABLE_SCAN_IMPORT)
            add_executable(hw_scan_import_widgets_tests tests/integration/scan_import_widgets_tests.cpp)
            target_link_libraries(hw_scan_import_widgets_tests PRIVATE hw::widgets hw::io hw::import
                Qt6::Test opencv_imgcodecs opencv_imgproc opencv_objdetect
                GTest::gtest hw_project_options)
            target_include_directories(hw_scan_import_widgets_tests SYSTEM PRIVATE ${OpenCV_INCLUDE_DIRS})
            target_compile_definitions(hw_scan_import_widgets_tests PRIVATE
                HW_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
            )
            gtest_discover_tests(hw_scan_import_widgets_tests DISCOVERY_TIMEOUT 30
                PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        endif()
    endif()
endif()
