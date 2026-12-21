cmake_minimum_required(VERSION 3.25)
project(ONIFlux VERSION 0.1.0 LANGUAGES CXX)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
    message(FATAL_ERROR "The initial SimDLL ABI profile requires x86_64 Linux")
endif()

find_package(OpenSSL 3 REQUIRED COMPONENTS Crypto)
add_executable(oni-sim-init src/sim_init.cpp)
target_compile_features(oni-sim-init PRIVATE cxx_std_23)
set_target_properties(oni-sim-init PROPERTIES CXX_EXTENSIONS OFF)
target_compile_options(oni-sim-init PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(oni-sim-init PRIVATE OpenSSL::Crypto ${CMAKE_DL_LIBS})

include(CTest)
if(BUILD_TESTING)
    foreach(variant IN ITEMS valid missing callback null)
        add_library(sim-fixture-${variant} SHARED tests/sim_fixture.cpp)
        target_compile_features(sim-fixture-${variant} PRIVATE cxx_std_23)
        target_compile_definitions(sim-fixture-${variant} PRIVATE "FIXTURE_${variant}=1")
    endforeach()
    foreach(case IN ITEMS valid hash_mismatch missing callback null non_elf wrong_arch existing_report)
        set(variant valid)
        if(case MATCHES "^(missing|callback|null)$")
            set(variant ${case})
        endif()
        add_test(NAME sim-init-${case}
            COMMAND ${CMAKE_COMMAND}
                -DLOADER=$<TARGET_FILE:oni-sim-init>
                -DLIBRARY=$<TARGET_FILE:sim-fixture-${variant}>
                -DCASE=${case}
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/test-${case}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_sim_init.cmake)
        set_tests_properties(sim-init-${case} PROPERTIES TIMEOUT 15)
    endforeach()
    find_program(GDB_EXECUTABLE gdb REQUIRED)
    add_library(sim-capture-fixture SHARED tests/capture_fixture.cpp)
    target_compile_features(sim-capture-fixture PRIVATE cxx_std_23)
    # Keep the synthetic C-export calls available to the debugger.
    target_compile_options(sim-capture-fixture PRIVATE -g -O0)
    add_executable(sim-capture-driver tests/capture_driver.cpp)
    target_compile_features(sim-capture-driver PRIVATE cxx_std_23)
    target_link_libraries(sim-capture-driver PRIVATE ${CMAKE_DL_LIBS})
    foreach(case IN ITEMS valid valid_detach incomplete invalid reinitialize hash_mismatch crash)
        add_test(NAME setup-capture-${case}
            COMMAND ${CMAKE_COMMAND}
                -DDRIVER=$<TARGET_FILE:sim-capture-driver>
                -DLIBRARY=$<TARGET_FILE:sim-capture-fixture>
                -DCASE=${case} -DGDB=${GDB_EXECUTABLE}
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/test-capture-${case}
                -DCAPTURE_SCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/tools/capture_setup.cmake
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_setup_capture.cmake)
        set_tests_properties(setup-capture-${case} PROPERTIES TIMEOUT 20)
    endforeach()
endif()
