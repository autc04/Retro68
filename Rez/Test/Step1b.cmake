# Regression test for Step 1b semantics:
#
#   - cstring without a declared length appends a NUL;
#   - cstring[n] truncates/pads to n bytes, adding the terminator only when
#     there is room for it;
#   - relational and modulo operators evaluate correctly;
#   - keyword identifiers can be used as named values.
#
# The resource bytes are checked through DeRez's data-only output.

if(NOT DEFINED REZ OR NOT DEFINED DEREZ OR NOT DEFINED SOURCE OR NOT DEFINED WORK)
    message(FATAL_ERROR "REZ, DEREZ, SOURCE and WORK must be defined")
endif()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")

execute_process(
    COMMAND "${REZ}" -o "${WORK}/step1b.rsrc" "${SOURCE}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output_text
    ERROR_VARIABLE error_text)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "Rez failed (${result}):\n${output_text}\n${error_text}")
endif()

execute_process(
    COMMAND "${DEREZ}" "${WORK}/step1b.rsrc" -o "${WORK}/step1b.r"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output_text
    ERROR_VARIABLE error_text)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "DeRez failed (${result}):\n${output_text}\n${error_text}")
endif()

file(READ "${WORK}/step1b.r" generated_text)

function(expect_bytes type_code expected)
    if(NOT generated_text MATCHES "data '${type_code}'[^}]*${expected}")
        message(FATAL_ERROR
            "Expected ${expected} for ${type_code}:\n${generated_text}")
    endif()
endfunction()

expect_bytes("CSTR" "6162 6300")
expect_bytes("CST2" "6162")
expect_bytes("OPS " "000B 0003")
expect_bytes("KWID" "00")
