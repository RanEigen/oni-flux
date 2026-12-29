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

add_executable(oni-validate-frame-inputs src/validate_frame_inputs.cpp src/frame_inputs.cpp)
target_compile_features(oni-validate-frame-inputs PRIVATE cxx_std_23)
set_target_properties(oni-validate-frame-inputs PROPERTIES CXX_EXTENSIONS OFF)
target_compile_options(oni-validate-frame-inputs PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(oni-validate-frame-inputs PRIVATE OpenSSL::Crypto)

function(add_replay_tool name header kind)
    get_filename_component(header "${header}" REALPATH)
    file(SHA256 "${header}" fingerprint)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${header}")
    add_executable(${name} src/sim_replay.cpp src/abi_check.cpp src/frame_inputs.cpp)
    target_compile_features(${name} PRIVATE cxx_std_23)
    set_target_properties(${name} PROPERTIES CXX_EXTENSIONS OFF)
    target_compile_options(${name} PRIVATE -Wall -Wextra -Wpedantic -Werror)
    target_compile_definitions(${name} PRIVATE
        ONI_SIM_ABI_HEADER="${header}" ONI_ABI_SHA256="${fingerprint}" ONI_ABI_KIND="${kind}")
    target_link_libraries(${name} PRIVATE OpenSSL::Crypto ${CMAKE_DL_LIBS})
endfunction()

# No game-derived header is required by the default build or its tests.
set(ONI_SIM_ABI_HEADER "" CACHE FILEPATH "Private metadata header for the real replay target")
if(ONI_SIM_ABI_HEADER)
    add_replay_tool(oni-sim-replay "${ONI_SIM_ABI_HEADER}" private-metadata)
endif()

# Select a verified float member from the same build's private metadata.
set(ONI_SPECIFIC_HEAT_MEMBER "" CACHE STRING "Verified Element specific heat member name")
function(enable_material_heat target header member)
    if(NOT member MATCHES "^[A-Za-z_][A-Za-z0-9_]*$")
        message(FATAL_ERROR "Expected a single Element member name")
    endif()
    get_filename_component(header "${header}" REALPATH)
    file(SHA256 "${header}" fingerprint)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${header}")
    target_compile_definitions(${target} PRIVATE
        ONI_HEAT_HEADER="${header}" ONI_HEAT_SHA256="${fingerprint}" ONI_HEAT_MEMBER=${member})
endfunction()

function(add_germ_frame target header member)
    if(NOT member MATCHES "^[A-Za-z_][A-Za-z0-9_]*$")
        message(FATAL_ERROR "Expected a single DiseaseCell count member name")
    endif()
    get_filename_component(header "${header}" REALPATH)
    file(SHA256 "${header}" fingerprint)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${header}")
    add_executable(${target} src/germ_frame.cpp src/frame_inputs.cpp)
    target_compile_features(${target} PRIVATE cxx_std_23)
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
    target_compile_definitions(${target} PRIVATE ONI_SIM_ABI_HEADER="${header}"
        ONI_ABI_SHA256="${fingerprint}" ONI_GERM_COUNT_MEMBER=${member})
    target_link_libraries(${target} PRIVATE OpenSSL::Crypto)
endfunction()

set(ONI_GERM_COUNT_MEMBER "" CACHE STRING "Verified signed DiseaseCell count field")
if(ONI_GERM_COUNT_MEMBER)
    if(NOT ONI_SIM_ABI_HEADER)
        message(FATAL_ERROR "Game counter import requires ONI_SIM_ABI_HEADER")
    endif()
    add_germ_frame(oni-germ-frame "${ONI_SIM_ABI_HEADER}" "${ONI_GERM_COUNT_MEMBER}")
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(germ-merge-test tests/germ_merge.cpp)
    target_include_directories(germ-merge-test PRIVATE src)
    target_compile_features(germ-merge-test PRIVATE cxx_std_23)
    target_compile_options(germ-merge-test PRIVATE -Wall -Wextra -Wpedantic -Werror -ffp-contract=off)
    add_test(NAME germ-merge-host COMMAND germ-merge-test)

    option(ONI_CUDA_GERM "Compare ordered game counter merges on CUDA" OFF)
    if(ONI_CUDA_GERM)
        enable_language(CUDA)
        add_executable(germ-cuda-test tests/germ_merge.cpp src/germ_merge.cu)
        target_include_directories(germ-cuda-test PRIVATE src)
        target_compile_features(germ-cuda-test PRIVATE cxx_std_23)
        target_compile_definitions(germ-cuda-test PRIVATE ONI_TEST_CUDA)
        target_compile_options(germ-cuda-test PRIVATE
            $<$<COMPILE_LANGUAGE:CXX>:-ffp-contract=off>
            $<$<COMPILE_LANGUAGE:CUDA>:--fmad=false>)
        set_target_properties(germ-cuda-test PROPERTIES CUDA_STANDARD 20 CUDA_STANDARD_REQUIRED ON)
        add_test(NAME germ-merge-cuda COMMAND germ-cuda-test)
        set_tests_properties(germ-merge-cuda PROPERTIES SKIP_RETURN_CODE 77)
    endif()

    add_executable(heat-step-test src/heat_step.cpp tests/heat_step.cpp)
    target_include_directories(heat-step-test PRIVATE src)
    target_compile_features(heat-step-test PRIVATE cxx_std_23)
    set_target_properties(heat-step-test PROPERTIES CXX_EXTENSIONS OFF)
    target_compile_options(heat-step-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
    add_test(NAME heat-step COMMAND heat-step-test)

    add_executable(heat-cell-test src/heat_step.cpp src/frame_inputs.cpp tests/heat_compare.cpp)
    target_link_libraries(heat-cell-test PRIVATE OpenSSL::Crypto)
    target_include_directories(heat-cell-test PRIVATE src)
    target_compile_features(heat-cell-test PRIVATE cxx_std_23)
    set_target_properties(heat-cell-test PROPERTIES CXX_EXTENSIONS OFF)
    target_compile_options(heat-cell-test PRIVATE -Wall -Wextra -Wpedantic -Werror)
    if(ONI_SPECIFIC_HEAT_MEMBER)
        if(NOT ONI_SIM_ABI_HEADER)
            message(FATAL_ERROR "Material heat requires ONI_SIM_ABI_HEADER")
        endif()
        enable_material_heat(heat-cell-test "${ONI_SIM_ABI_HEADER}" "${ONI_SPECIFIC_HEAT_MEMBER}")
    endif()
    add_test(NAME heat-cell-host COMMAND heat-cell-test)

    option(ONI_CUDA_HEAT "Build CUDA heat correctness tests" OFF)
    if(ONI_CUDA_HEAT)
        enable_language(CUDA)
        add_executable(heat-cuda-test src/heat_step.cpp src/cuda_heat.cu src/frame_inputs.cpp tests/heat_compare.cpp)
        target_link_libraries(heat-cuda-test PRIVATE OpenSSL::Crypto)
        target_include_directories(heat-cuda-test PRIVATE src)
        target_compile_definitions(heat-cuda-test PRIVATE ONI_TEST_CUDA)
        target_compile_options(heat-cuda-test PRIVATE
            $<$<COMPILE_LANGUAGE:CUDA>:--fmad=false>)
        set_target_properties(heat-cuda-test PROPERTIES
            CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
            CUDA_STANDARD 20 CUDA_STANDARD_REQUIRED ON CUDA_EXTENSIONS OFF)
        if(ONI_SPECIFIC_HEAT_MEMBER)
            enable_material_heat(heat-cuda-test "${ONI_SIM_ABI_HEADER}" "${ONI_SPECIFIC_HEAT_MEMBER}")
        endif()
        add_test(NAME heat-cuda-bits COMMAND heat-cuda-test)
        add_test(NAME heat-cuda-absolute COMMAND heat-cuda-test 1e-9)
        set_tests_properties(heat-cuda-bits heat-cuda-absolute PROPERTIES
            SKIP_RETURN_CODE 77 TIMEOUT 180 RUN_SERIAL TRUE)
    endif()

    add_test(NAME sim-replay-reject-abi-layout
        COMMAND ${CMAKE_COMMAND} -DCOMPILER=${CMAKE_CXX_COMPILER}
            -DHEADER=${CMAKE_CURRENT_SOURCE_DIR}/tests/replay_abi_fixture.hpp
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/abi_check.cpp
            -DWORK=${CMAKE_CURRENT_BINARY_DIR}/test-wrong-abi
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_abi_rejection.cmake)
    set_tests_properties(sim-replay-reject-abi-layout PROPERTIES TIMEOUT 15)
    add_replay_tool(sim-replay-test "${CMAKE_CURRENT_SOURCE_DIR}/tests/replay_abi_fixture.hpp" synthetic-fixture)
    add_executable(sim-replay-inputs tests/replay_inputs.cpp)
    add_germ_frame(germ-frame-fixture tests/replay_abi_fixture.hpp fixtureCount)
    add_test(NAME germ-frame COMMAND ${CMAKE_COMMAND}
        -DWRITER=$<TARGET_FILE:sim-replay-inputs> -DVALIDATOR=$<TARGET_FILE:oni-validate-frame-inputs>
        -DIMPORTER=$<TARGET_FILE:germ-frame-fixture>
        -DABI_HEADER=${CMAKE_CURRENT_SOURCE_DIR}/tests/replay_abi_fixture.hpp
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/test-germ-frame
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_germ_frame.cmake)
    target_compile_features(sim-replay-inputs PRIVATE cxx_std_23)
    add_executable(heat-material-fixture src/heat_step.cpp src/frame_inputs.cpp tests/heat_compare.cpp)
    target_include_directories(heat-material-fixture PRIVATE src)
    target_compile_features(heat-material-fixture PRIVATE cxx_std_23)
    target_link_libraries(heat-material-fixture PRIVATE OpenSSL::Crypto)
    enable_material_heat(heat-material-fixture "${CMAKE_CURRENT_SOURCE_DIR}/tests/replay_abi_fixture.hpp" fixtureHeat)
    add_test(NAME heat-first-frame
        COMMAND ${CMAKE_COMMAND} -DHEAT=$<TARGET_FILE:heat-cell-test>
            -DMATERIAL=$<TARGET_FILE:heat-material-fixture>
            -DABI_HEADER=${CMAKE_CURRENT_SOURCE_DIR}/tests/replay_abi_fixture.hpp
            -DVALIDATOR=$<TARGET_FILE:oni-validate-frame-inputs>
            -DWRITER=$<TARGET_FILE:sim-replay-inputs>
            -DWORK=${CMAKE_CURRENT_BINARY_DIR}/test-heat-first-frame
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_frame_heat.cmake)
    foreach(variant IN ITEMS valid snapshot_size snapshot_header snapshot_change null_update counter callback)
        add_library(replay-fixture-${variant} SHARED tests/replay_fixture.cpp)
        target_compile_features(replay-fixture-${variant} PRIVATE cxx_std_23)
        target_compile_definitions(replay-fixture-${variant} PRIVATE REPLAY_${variant}=1)
    endforeach()
    foreach(case IN ITEMS captured captured_mass captured_invalid_mass captured_element captured_drift captured_bad_call captured_changed valid abi_mismatch elements_hash diseases_hash oversized_count truncated_elements
            missing_vacuum empty_diseases snapshot_size snapshot_header snapshot_change null_update counter callback existing_report)
        set(variant valid)
        if(case MATCHES "^(snapshot_size|snapshot_header|snapshot_change|null_update|counter|callback)$")
            set(variant ${case})
        endif()
        add_test(NAME sim-replay-${case}
            COMMAND ${CMAKE_COMMAND} -DREPLAY=$<TARGET_FILE:sim-replay-test>
                -DVALIDATOR=$<TARGET_FILE:oni-validate-frame-inputs>
                -DLIBRARY=$<TARGET_FILE:replay-fixture-${variant}>
                -DWRITER=$<TARGET_FILE:sim-replay-inputs>
                -DABI_HEADER=${CMAKE_CURRENT_SOURCE_DIR}/tests/replay_abi_fixture.hpp
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/test-replay-${case} -DCASE=${case}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_sim_replay.cmake)
        set_tests_properties(sim-replay-${case} PROPERTIES TIMEOUT 15)
    endforeach()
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
    foreach(case IN ITEMS frame_valid frame_unknown frame_truncated frame_bad_visibility
            frame_zero_time frame_missing frame_order frame_order_detach frame_reinitialize frame_nan)
        add_test(NAME first-frame-capture-${case}
            COMMAND ${CMAKE_COMMAND} -DDRIVER=$<TARGET_FILE:sim-capture-driver>
                -DLIBRARY=$<TARGET_FILE:sim-capture-fixture> -DCASE=${case}
                -DGDB=${GDB_EXECUTABLE} -DVALIDATOR=$<TARGET_FILE:oni-validate-frame-inputs>
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/test-first-frame-${case}
                -DCAPTURE_SCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/tools/capture_setup.cmake
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_frame_capture.cmake)
        set_tests_properties(first-frame-capture-${case} PROPERTIES TIMEOUT 30)
    endforeach()
endif()
