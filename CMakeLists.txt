cmake_minimum_required(VERSION 3.28)
project(microvm_service VERSION 0.7.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

find_package(PkgConfig REQUIRED)
pkg_check_modules(KRUN REQUIRED IMPORTED_TARGET libkrun=1.19.8)
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)

function(configure_target target)
    target_compile_features(${target} PUBLIC cxx_std_23)
    target_compile_options(${target} PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
endfunction()

function(configure_library target)
    target_include_directories(${target} PUBLIC "${PROJECT_SOURCE_DIR}/include")
    configure_target(${target})
endfunction()

add_library(microvm_platform STATIC
    src/platform/unique_fd.cpp
    src/platform/child_process.cpp
    src/platform/process_supervisor.cpp)
configure_library(microvm_platform)
target_compile_definitions(microvm_platform PRIVATE _GNU_SOURCE)
target_link_libraries(microvm_platform PUBLIC Threads::Threads)

add_library(microvm_runtime STATIC
    src/runtime/krun_context.cpp
    src/runtime/vm_config.cpp
    src/runtime/vm_runner.cpp)
configure_library(microvm_runtime)
target_link_libraries(microvm_runtime PRIVATE PkgConfig::KRUN)

add_library(microvm_storage STATIC
    src/storage/root_filesystem.cpp
    src/storage/rootfs_factory.cpp)
configure_library(microvm_storage)

add_library(microvm_concurrency STATIC src/concurrency/worker_pool.cpp)
configure_library(microvm_concurrency)
target_link_libraries(microvm_concurrency PUBLIC Threads::Threads)

add_library(microvm_service STATIC src/service/vm_manager.cpp)
configure_library(microvm_service)
target_link_libraries(microvm_service PUBLIC
    microvm_platform microvm_storage microvm_concurrency Threads::Threads)

add_executable(vm_runner src/vm_runner_main.cpp)
target_link_libraries(vm_runner PRIVATE microvm_runtime PkgConfig::KRUN)
configure_target(vm_runner)

add_executable(supervisor_demo src/supervisor_demo.cpp)
target_link_libraries(supervisor_demo PRIVATE microvm_platform)
add_dependencies(supervisor_demo vm_runner)
configure_target(supervisor_demo)

add_executable(rootfs_demo src/rootfs_demo.cpp)
target_link_libraries(rootfs_demo PRIVATE microvm_storage microvm_platform)
add_dependencies(rootfs_demo vm_runner)
configure_target(rootfs_demo)

add_executable(manager_demo src/manager_demo.cpp)
target_link_libraries(manager_demo PRIVATE microvm_service)
add_dependencies(manager_demo vm_runner)
configure_target(manager_demo)

option(BUILD_HTTP_API "Build localhost Drogon REST API" ON)
if(BUILD_HTTP_API)
    cmake_policy(PUSH)

    if(POLICY CMP0153)
        cmake_policy(SET CMP0153 OLD)
    endif()

    find_package(Drogon 1.9 CONFIG REQUIRED)

    cmake_policy(POP)
    add_library(microvm_http STATIC src/http/vm_api.cpp)
    configure_library(microvm_http)
    target_link_libraries(microvm_http PUBLIC microvm_service Drogon::Drogon)

    add_executable(microvm_server src/server_main.cpp)
    target_link_libraries(microvm_server PRIVATE microvm_http)
    add_dependencies(microvm_server vm_runner)
    configure_target(microvm_server)
endif()

option(BUILD_BENCHMARKS "Build microVM service benchmarks" ON)
if(BUILD_BENCHMARKS)
    add_executable(worker_pool_benchmark benchmarks/worker_pool_benchmark.cpp)
    target_link_libraries(worker_pool_benchmark PRIVATE microvm_concurrency)
    configure_target(worker_pool_benchmark)
endif()

include(CTest)
if(BUILD_TESTING)
    find_package(GTest CONFIG REQUIRED)
    find_program(BUSYBOX_EXECUTABLE NAMES busybox REQUIRED)
    include(GoogleTest)

    add_executable(microvm_tests
        tests/unit/resource_tests.cpp
        tests/unit/vm_config_test.cpp)
    target_link_libraries(microvm_tests PRIVATE
        microvm_platform microvm_runtime PkgConfig::KRUN GTest::gtest_main)
    configure_target(microvm_tests)
    gtest_discover_tests(microvm_tests DISCOVERY_MODE PRE_TEST PROPERTIES TIMEOUT 10)

    add_executable(process_tests
        tests/unit/child_process_test.cpp
        tests/unit/process_supervisor_test.cpp)
    target_link_libraries(process_tests PRIVATE microvm_platform GTest::gtest_main)
    configure_target(process_tests)
    gtest_discover_tests(process_tests DISCOVERY_MODE PRE_TEST PROPERTIES TIMEOUT 15)

    add_executable(storage_tests tests/unit/rootfs_test.cpp)
    target_link_libraries(storage_tests PRIVATE microvm_storage GTest::gtest_main)
    configure_target(storage_tests)
    gtest_discover_tests(storage_tests DISCOVERY_MODE PRE_TEST PROPERTIES TIMEOUT 10)

    add_executable(concurrency_tests tests/unit/worker_pool_test.cpp)
    target_link_libraries(concurrency_tests PRIVATE microvm_concurrency GTest::gtest_main)
    configure_target(concurrency_tests)
    gtest_discover_tests(concurrency_tests DISCOVERY_MODE PRE_TEST PROPERTIES TIMEOUT 15)

    add_executable(manager_tests tests/unit/vm_manager_test.cpp)
    target_link_libraries(manager_tests PRIVATE microvm_service GTest::gtest_main)
    configure_target(manager_tests)
    gtest_discover_tests(manager_tests DISCOVERY_MODE PRE_TEST PROPERTIES TIMEOUT 15)

    add_executable(krun_smoke tests/krun_smoke.cpp)
    target_link_libraries(krun_smoke PRIVATE PkgConfig::KRUN)
    configure_target(krun_smoke)
    add_test(NAME krun_context_test COMMAND krun_smoke)

    add_test(NAME guest_boot_test COMMAND bash
        "${PROJECT_SOURCE_DIR}/scripts/test_guest.sh" $<TARGET_FILE:vm_runner> 0)
    add_test(NAME guest_exit_code_test COMMAND bash
        "${PROJECT_SOURCE_DIR}/scripts/test_guest.sh" $<TARGET_FILE:vm_runner> 23)
    add_test(NAME supervised_guest_boot_test COMMAND bash
        "${PROJECT_SOURCE_DIR}/scripts/test_guest.sh" $<TARGET_FILE:supervisor_demo> 0)
    add_test(NAME supervised_guest_exit_code_test COMMAND bash
        "${PROJECT_SOURCE_DIR}/scripts/test_guest.sh" $<TARGET_FILE:supervisor_demo> 23)
    add_test(NAME provisioned_guest_boot_test COMMAND bash
        "${PROJECT_SOURCE_DIR}/scripts/test_provisioned_guest.sh"
        $<TARGET_FILE:rootfs_demo> "${BUSYBOX_EXECUTABLE}" 0)
    add_test(NAME provisioned_guest_exit_code_test COMMAND bash
        "${PROJECT_SOURCE_DIR}/scripts/test_provisioned_guest.sh"
        $<TARGET_FILE:rootfs_demo> "${BUSYBOX_EXECUTABLE}" 23)
    add_test(NAME managed_guest_test COMMAND bash
        "${PROJECT_SOURCE_DIR}/scripts/test_managed_guest.sh"
        $<TARGET_FILE:manager_demo> "${BUSYBOX_EXECUTABLE}")

    set_tests_properties(guest_boot_test guest_exit_code_test
        supervised_guest_boot_test supervised_guest_exit_code_test
        provisioned_guest_boot_test provisioned_guest_exit_code_test
        PROPERTIES TIMEOUT 40 RUN_SERIAL TRUE)
    set_tests_properties(managed_guest_test PROPERTIES TIMEOUT 75 RUN_SERIAL TRUE)
    if(BUILD_HTTP_API)
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
        add_test(NAME http_api_integration_test COMMAND
            "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/scripts/test_http_api.py"
            $<TARGET_FILE:microvm_server> "${BUSYBOX_EXECUTABLE}")
        set_tests_properties(http_api_integration_test PROPERTIES TIMEOUT 100 RUN_SERIAL TRUE)
    endif()
endif()
