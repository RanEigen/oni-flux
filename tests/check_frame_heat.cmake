file(MAKE_DIRECTORY "${WORK}")
foreach(case IN ITEMS captured_heat captured_invalid_mass captured)
    file(REMOVE "${WORK}/check.json")
    execute_process(COMMAND "${WRITER}" "${WORK}" "${case}" COMMAND_ERROR_IS_FATAL ANY)
    execute_process(COMMAND "${VALIDATOR}" "${WORK}" "${WORK}/check.json" COMMAND_ERROR_IS_FATAL ANY)
    file(SHA256 "${WORK}/check.json" hash)
    execute_process(COMMAND "${HEAT}" --first-frame "${WORK}" "${hash}"
        RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(case STREQUAL "captured_heat")
        # 300 K and 400 K, capacities 4 and 2. Transfer 25 J in 0.25 s.
        if(NOT result STREQUAL "0" OR NOT out MATCHES "dt_s=0[.]25 "
           OR NOT out MATCHES "3x2 steps=1 bit_equal=1 first_step_changed=2 max_change_K=12[.]5 max_error_K=0 max_relative_energy_drift=0")
            message(FATAL_ERROR "Unexpected frame heat result: ${out} ${err}")
        endif()
        string(REPEAT "0" 64 wrong)
        execute_process(COMMAND "${HEAT}" --first-frame "${WORK}" "${wrong}"
            RESULT_VARIABLE result ERROR_VARIABLE err)
        if(NOT result STREQUAL "1" OR NOT err MATCHES "SHA-256 mismatch")
            message(FATAL_ERROR "Wrong frame fingerprint accepted")
        endif()
    elseif(case STREQUAL "captured_invalid_mass")
        if(NOT result STREQUAL "1" OR NOT err MATCHES "negative temperature or mass at cell 0")
            message(FATAL_ERROR "Negative mass not rejected")
        endif()
    elseif(NOT result STREQUAL "1" OR NOT err MATCHES "no positive heat capacity")
        message(FATAL_ERROR "Empty heat grid not rejected")
    endif()
endforeach()

file(SHA256 "${ABI_HEADER}" abi)
foreach(case IN ITEMS captured_heat captured_bad_heat)
    file(REMOVE "${WORK}/check.json")
    execute_process(COMMAND "${WRITER}" "${WORK}" "${case}" COMMAND_ERROR_IS_FATAL ANY)
    execute_process(COMMAND "${VALIDATOR}" "${WORK}" "${WORK}/check.json" COMMAND_ERROR_IS_FATAL ANY)
    file(SHA256 "${WORK}/check.json" hash)
    execute_process(COMMAND "${MATERIAL}" --material-frame "${WORK}" "${hash}" "${abi}"
        RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(case STREQUAL "captured_heat")
        # Capacities 4*2 and 2*8, harmonic factor 1.5, dt=1/3, transfer=50.
        if(NOT result STREQUAL "0" OR NOT out MATCHES "specific_heat_offset=12 conductivity_offset=16 interface=harmonic "
           OR NOT out MATCHES "bit_equal=1 first_step_changed=2 max_change_K=6[.]25 max_error_K=0 max_relative_energy_drift=0")
            message(FATAL_ERROR "Unexpected material heat result: ${out} ${err}")
        endif()
        execute_process(COMMAND "${MATERIAL}" --ordered-frame "${WORK}" "${hash}" "${abi}"
            RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
        if(NOT result STREQUAL "0" OR NOT out MATCHES "model=ordered-full-grid"
           OR NOT out MATCHES "steps=1 max_change_K=1[.]66666 energy_delta=-0[.]000244141")
            message(FATAL_ERROR "Unexpected ordered material result: ${out} ${err}")
        endif()
        execute_process(COMMAND "${MATERIAL}" --material-frame "${WORK}" "${hash}" "${wrong}"
            RESULT_VARIABLE result ERROR_VARIABLE err)
        if(NOT result STREQUAL "1" OR NOT err MATCHES "heat ABI fingerprint mismatch")
            message(FATAL_ERROR "Wrong ABI accepted")
        endif()
    elseif(NOT result STREQUAL "1" OR NOT err MATCHES "invalid specific heat at element index 1")
        message(FATAL_ERROR "Zero specific heat accepted for positive mass")
    endif()
endforeach()
