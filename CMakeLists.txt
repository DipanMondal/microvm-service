
cmake_minimum_required(VERSION 3.28)

project(microvm_service
    VERSION 0.2.0
    LANGUAGES CXX
)

# ==================================================
# C++ Configuration
# ==================================================

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

# ==================================================
# External Dependencies
# ==================================================

find_package(PkgConfig REQUIRED)

pkg_check_modules(
    KRUN REQUIRED
    IMPORTED_TARGET libkrun=1.19.8
)

# ==================================================
# Common Target Configuration
# ==================================================

function(configure_target target)

    target_compile_features(
        ${target}
        PUBLIC cxx_std_23
    )

    target_compile_options(
        ${target}
        PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Wconversion
            -Wshadow
    )

endfunction()

# ==================================================
# Platform Library
# ==================================================

add_library(microvm_platform STATIC
    src/platform/unique_fd.cpp
)

target_include_directories(
    microvm_platform
    PUBLIC
        "${PROJECT_SOURCE_DIR}/include"
)

configure_target(microvm_platform)

# ==================================================
# Runtime Library
# ==================================================

add_library(microvm_runtime STATIC
    src/runtime/krun_context.cpp
    src/runtime/vm_config.cpp
    src/runtime/vm_runner.cpp
)

target_include_directories(
    microvm_runtime
    PUBLIC
        "${PROJECT_SOURCE_DIR}/include"
)

target_link_libraries(
    microvm_runtime
    PRIVATE
        PkgConfig::KRUN
)

configure_target(microvm_runtime)

# ==================================================
# VM Runner Executable
# ==================================================

add_executable(vm_runner
    src/vm_runner_main.cpp
)

target_link_libraries(
    vm_runner
    PRIVATE
        microvm_runtime
        PkgConfig::KRUN
)

configure_target(vm_runner)

# ==================================================
# Testing Configuration
# ==================================================

include(CTest)

if(BUILD_TESTING)

    find_package(GTest CONFIG REQUIRED)

    include(GoogleTest)

    # ----------------------------------------------
    # Unit Tests
    # ----------------------------------------------

    add_executable(microvm_tests
        tests/unit/resource_tests.cpp
        tests/unit/vm_config_test.cpp
    )

    target_link_libraries(
        microvm_tests
        PRIVATE
            microvm_platform
            microvm_runtime
            PkgConfig::KRUN
            GTest::gtest_main
    )

    configure_target(microvm_tests)

    gtest_discover_tests(microvm_tests
        DISCOVERY_MODE PRE_TEST
        PROPERTIES
            TIMEOUT 10
    )

    # ----------------------------------------------
    # Original Context Integration Test
    # ----------------------------------------------

    add_executable(krun_smoke
        tests/krun_smoke.cpp
    )

    target_link_libraries(
        krun_smoke
        PRIVATE
            PkgConfig::KRUN
    )

    configure_target(krun_smoke)

    add_test(
        NAME krun_context_test
        COMMAND krun_smoke
    )

    # ----------------------------------------------
    # Guest Boot Integration Test
    # ----------------------------------------------

    add_test(
        NAME guest_boot_test
        COMMAND bash
            "${PROJECT_SOURCE_DIR}/scripts/test_guest.sh"
            $<TARGET_FILE:vm_runner>
            0
    )

    # ----------------------------------------------
    # Guest Exit Code Integration Test
    # ----------------------------------------------

    add_test(
        NAME guest_exit_code_test
        COMMAND bash
            "${PROJECT_SOURCE_DIR}/scripts/test_guest.sh"
            $<TARGET_FILE:vm_runner>
            23
    )

    set_tests_properties(
        guest_boot_test
        guest_exit_code_test
        PROPERTIES
            TIMEOUT 40
            RUN_SERIAL TRUE
    )

endif()
