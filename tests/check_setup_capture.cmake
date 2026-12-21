string(RANDOM LENGTH 12 ALPHABET 0123456789abcdef nonce)
set(output "${WORK}/${nonce}")
file(SHA256 "${LIBRARY}" hash)
set(detach 0)
if(CASE STREQUAL "valid_detach")
    set(detach 1)
elseif(CASE STREQUAL "hash_mismatch")
    string(REPEAT "0" 64 hash)
endif()
execute_process(COMMAND "${CMAKE_COMMAND}"
    "-DPROGRAM=${DRIVER}" "-DPROGRAM_ARGUMENTS=${LIBRARY};${CASE}"
    "-DLIBRARY=${LIBRARY}" "-DEXPECTED_SHA256=${hash}"
    -DBUILD_LABEL=synthetic-fixture "-DOUTPUT_DIR=${output}"
    -DDETACH_WHEN_COMPLETE=${detach} -DCAPTURE_TIMEOUT=10 "-DGDB_EXECUTABLE=${GDB}"
    -P "${CAPTURE_SCRIPT}"
    RESULT_VARIABLE result OUTPUT_VARIABLE stdout ERROR_VARIABLE stderr TIMEOUT 15)
if(CASE MATCHES "^valid")
    if(NOT "${result}" STREQUAL "0")
        message(FATAL_ERROR "Capture failed: ${stdout} ${stderr}; inspect ${output}")
    endif()
    file(READ "${output}/elements.bin" elements HEX)
    file(READ "${output}/diseases.bin" diseases HEX)
    if(NOT elements STREQUAL "010000002a007fff" OR NOT diseases STREQUAL "010000000dff")
        message(FATAL_ERROR "Captured bytes differ from synthetic input")
    endif()
    file(READ "${output}/manifest.json" manifest)
    string(JSON status GET "${manifest}" status)
    string(JSON steps GET "${manifest}" physics_steps_verified)
    if(NOT status STREQUAL "captured-unvalidated" OR NOT steps EQUAL 0)
        message(FATAL_ERROR "Capture overstated validation")
    endif()
    # Reusing a capture destination must fail before any program is started.
    execute_process(COMMAND "${CMAKE_COMMAND}"
        "-DPROGRAM=${DRIVER}" "-DLIBRARY=${LIBRARY}" "-DEXPECTED_SHA256=${hash}"
        -DBUILD_LABEL=synthetic-fixture "-DOUTPUT_DIR=${output}" -P "${CAPTURE_SCRIPT}"
        RESULT_VARIABLE duplicate OUTPUT_QUIET ERROR_VARIABLE duplicate_error)
    if(duplicate EQUAL 0 OR NOT duplicate_error MATCHES "directory already exists")
        message(FATAL_ERROR "Existing capture directory was not rejected")
    endif()
else()
    if(result EQUAL 0 OR EXISTS "${output}/manifest.json")
        message(FATAL_ERROR "Incomplete or invalid capture incorrectly succeeded")
    endif()
    if(CASE STREQUAL "hash_mismatch")
        if(EXISTS "${output}" OR NOT stderr MATCHES "SHA-256 mismatch")
            message(FATAL_ERROR "Hash mismatch did not prevent program launch")
        endif()
    elseif(NOT stderr MATCHES "No complete same-session table pair")
        message(FATAL_ERROR "Unexpected failure: ${stderr}")
    endif()
endif()
