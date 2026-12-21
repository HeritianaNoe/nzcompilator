# nzc --check must reject CASE with exit code 1 and print the text given in its "// EXPECT:" line.
file(STRINGS "${CASE}" first LIMIT_COUNT 1)
string(REPLACE "// EXPECT: " "" expected "${first}")
get_filename_component(dir "${CASE}" DIRECTORY)
execute_process(COMMAND "${NZC}" --check "${CASE}" WORKING_DIRECTORY "${dir}" TIMEOUT 30
                RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT code STREQUAL "1")
    message(FATAL_ERROR "expected exit code 1, got '${code}'\n${out}${err}")
endif()
string(FIND "${out}${err}" "${expected}" pos)
if(pos EQUAL -1)
    message(FATAL_ERROR "missing '${expected}' in:\n${out}${err}")
endif()
