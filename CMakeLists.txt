
cmake_minimum_required(VERSION 3.28)

project(microvm_service
    VERSION 0.5.0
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
# Dependencies
# ==================================================

find_package(PkgConfig REQUIRED)

pkg_check_modules(
    KRUN REQUIRED
    IMPORTED_TARGET libkrun=1.19.8
)

set(THREADS_PREFER_PTHREAD_FLAG ON)

find_package(Threads REQUIRED)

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
    src/platform/child_process.cpp
    src/platform/process_supervisor.cpp
)

target_include_directories(
    microvm_platform
    PUBLIC "${PROJECT_SOURCE_DIR}/include"
)

target_compile_definitions(
    microvm_platform
    PRIVATE _GNU_SOURCE
)

target_link_libraries(
    microvm_platform
    PUBLIC Threads::Threads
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
    PUBLIC "${PROJECT_SOURCE_DIR}/include"
)

target_link_libraries(
    microvm_runtime
    PRIVATE PkgConfig::KRUN
)

configure_target(microvm_runtime)

# ==================================================
# Storage Library
# ==================================================

add_library(microvm_storage STATIC
    src/storage/root_filesystem.cpp
    src/storage/rootfs_factory.cpp
)

target_include_directories(
    microvm_storage
    PUBLIC "${PROJECT_SOURCE_DIR}/include"
)

configure_target(microvm_storage)

# ==================================================
# Concurrency Library
# ==================================================

add_library(microvm_concurrency STATIC
    src/concurrency/worker_pool.cpp
)

target_include_directories(
    microvm_concurrency
    PUBLIC "${PROJECT_SOURCE_DIR}/include"
)

target_link_libraries(
    microvm_concurrency
    PUBLIC Threads::Threads
)

configure_target(microvm_concurrency)

# ==================================================
# VM Runner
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
# Process Supervisor Demonstration
# ==================================================

add_executable(supervisor_demo
    src/supervisor_demo.cpp
)

target_link_libraries(
    supervisor_demo
    PRIVATE microvm_platform
)

add_dependencies(
    supervisor_demo
    vm_runner
)

configure_target(supervisor_demo)

# ==================================================
# Root Filesystem Demonstration
# ==================================================

add_executable(rootfs_demo
    src/rootfs_demo.cpp
)

target_link_libraries(
    rootfs_demo
    PRIVATE
        microvm_storage
        microvm_platform
)

add_dependencies(
    rootfs_demo
    vm_runner
)

configure_target(rootfs_demo)

# ==================================================
# Benchmarks
# ==================================================

option(
    BUILD_BENCHMARKS
    "Build microVM service benchmarks"
    ON
)

if(BUILD_BENCHMARKS)

    add_executable(worker_pool_benchmark
        benchmarks/worker_pool_benchmark.cpp
    )

    target_link_libraries(
        worker_pool_benchmark
        PRIVATE microvm_concurrency
    )

    configure_target(worker_pool_benchmark)

endif()

# ==================================================
# Tests
# ==================================================

include(CTest)

if(BUILD_TESTING)

    find_package(GTest CONFIG REQUIRED)

    find_program(
        BUSYBOX_EXECUTABLE
        NAMES busybox
        REQUIRED
    )

    include(GoogleTest)

    # ----------------------------------------------
    # Runtime and Resource Tests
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

    gtest_discover_tests(
        microvm_tests
        DISCOVERY_MODE PRE_TEST
        PROPERTIES TIMEOUT 10
    )

    # ----------------------------------------------
    # Process Management Tests
    # ----------------------------------------------

    add_executable(process_tests
        tests/unit/child_process_test.cpp
        tests/unit/process_supervisor_test.cpp
    )

    target_link_libraries(
        process_tests
        PRIVATE
            microvm_platform
            GTest::gtest_main
    )

    configure_target(process_tests)

    gtest_discover_tests(
        process_tests
        DISCOVERY_MODE PRE_TEST
        PROPERTIES TIMEOUT 15
    )

    # ----------------------------------------------
    # Storage Tests
    # ----------------------------------------------

    add_executable(storage_tests
        tests/unit/rootfs_test.cpp
    )

    target_link_libraries(
        storage_tests
        PRIVATE
            microvm_storage
            GTest::gtest_main
    )

    configure_target(storage_tests)

    gtest_discover_tests(
        storage_tests
        DISCOVERY_MODE PRE_TEST
        PROPERTIES TIMEOUT 10
    )

    # ----------------------------------------------
    # Worker Pool Tests
    # ----------------------------------------------

    add_executable(concurrency_tests
        tests/unit/worker_pool_test.cpp
    )

    target_link_libraries(
        concurrency_tests
        PRIVATE
            microvm_concurrency
            GTest::gtest_main
    )

    configure_target(concurrency_tests)

    gtest_discover_tests(
        concurrency_tests
        DISCOVERY_MODE PRE_TEST
        PROPERTIES TIMEOUT 15
    )

    # ----------------------------------------------
    # Original Context Smoke Test
    # ----------------------------------------------

    add_executable(krun_smoke
        tests/krun_smoke.cpp
    )

    target_link_libraries(
        krun_smoke
        PRIVATE PkgConfig::KRUN
    )

    configure_target(krun_smoke)

    add_test(
        NAME krun_context_test
        COMMAND krun_smoke
    )

    # ----------------------------------------------
    # Direct Guest Integration Tests
    # ----------------------------------------------

    add_test(
        NAME guest_boot_test
        COMMAND bash
            "${PROJECT_SOURCE_DIR}/scripts/test_guest.sh"
            $<TARGET_FILE:vm_runner>
            0
    )

    add_test(
        NAME guest_exit_code_test
        COMMAND bash
            "${PROJECT_SOURCE_DIR}/scripts/test_guest.sh"
            $<TARGET_FILE:vm_runner>
            23
    )

    # ----------------------------------------------
    # Supervised Guest Tests
    # ----------------------------------------------

    add_test(
        NAME supervised_guest_boot_test
        COMMAND bash
            "${PROJECT_SOURCE_DIR}/scripts/test_guest.sh"
            $<TARGET_FILE:supervisor_demo>
            0
    )

    add_test(
        NAME supervised_guest_exit_code_test
        COMMAND bash
            "${PROJECT_SOURCE_DIR}/scripts/test_guest.sh"
            $<TARGET_FILE:supervisor_demo>
            23
    )

    # ----------------------------------------------
    # C++ Provisioned Guest Tests
    # ----------------------------------------------

    add_test(
        NAME provisioned_guest_boot_test
        COMMAND bash
            "${PROJECT_SOURCE_DIR}/scripts/test_provisioned_guest.sh"
            $<TARGET_FILE:rootfs_demo>
            "${BUSYBOX_EXECUTABLE}"
            0
    )

    add_test(
        NAME provisioned_guest_exit_code_test
        COMMAND bash
            "${PROJECT_SOURCE_DIR}/scripts/test_provisioned_guest.sh"
            $<TARGET_FILE:rootfs_demo>
            "${BUSYBOX_EXECUTABLE}"
            23
    )

    set_tests_properties(
        guest_boot_test
        guest_exit_code_test
        supervised_guest_boot_test
        supervised_guest_exit_code_test
        provisioned_guest_boot_test
        provisioned_guest_exit_code_test
        PROPERTIES
            TIMEOUT 40
            RUN_SERIAL TRUE
    )

endif()
