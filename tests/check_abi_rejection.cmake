file(MAKE_DIRECTORY "${WORK}")
file(READ "${HEADER}" header)
string(REPLACE "struct Element {" "struct Element { int extra;" header "${header}")
file(WRITE "${WORK}/wrong.hpp" "${header}")
execute_process(COMMAND "${COMPILER}" -std=c++23 -fsyntax-only
    "-DONI_SIM_ABI_HEADER=\"${WORK}/wrong.hpp\"" "${SOURCE}"
    RESULT_VARIABLE result OUTPUT_VARIABLE stdout ERROR_VARIABLE stderr TIMEOUT 10)
if(result EQUAL 0 OR NOT stderr MATCHES "static assertion")
    message(FATAL_ERROR "ABI layout drift was not rejected by the expected check: ${stderr}")
endif()
