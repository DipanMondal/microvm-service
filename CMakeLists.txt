
cmake_minimum_required(VERSION 3.28)

project(microvm_service
    VERSION 0.1.0
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(PkgConfig REQUIRED)

pkg_check_modules(
    KRUN REQUIRED
    IMPORTED_TARGET libkrun=1.19.8
)

function(configure_target target)
    target_link_libraries(
        ${target}
        PRIVATE PkgConfig::KRUN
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

add_executable(
    vm_runner
    src/vm_runner.cpp
)

configure_target(vm_runner)

add_executable(
    krun_smoke
    tests/krun_smoke.cpp
)

configure_target(krun_smoke)

enable_testing()

add_test(
    NAME krun_context_test
    COMMAND krun_smoke
)

add_test(
    NAME guest_boot_test
    COMMAND bash
        ${CMAKE_SOURCE_DIR}/scripts/test_guest.sh
        $<TARGET_FILE:vm_runner>
        0
)

add_test(
    NAME guest_exit_code_test
    COMMAND bash
        ${CMAKE_SOURCE_DIR}/scripts/test_guest.sh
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
