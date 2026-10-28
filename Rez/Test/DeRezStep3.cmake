# End-to-end test for DeRez Step 3 (fixed-size typed decoding).
#
#   1. Rez  Step3.r              -> a.rsrc
#   2. DeRez a.rsrc Step3Types.r -> a.r
#   3. Rez  a.r Step3Types.r     -> b.rsrc
#   4. DeRez b.rsrc Step3Types.r -> b.r
#   5. compare a.r and b.r
#
# The typed resource must use a `resource` statement and honor named values
# and display attributes. Unsupported schemas must still emit `data`.

if(NOT DEFINED REZ OR NOT DEFINED DEREZ OR NOT DEFINED SOURCE
   OR NOT DEFINED TYPES OR NOT DEFINED TYPES_DIR OR NOT DEFINED WORK)
    message(FATAL_ERROR "REZ, DEREZ, SOURCE, TYPES, TYPES_DIR and WORK must be defined")
endif()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")

function(run_rez output)
    execute_process(
        COMMAND "${REZ}" -I "${TYPES_DIR}" -o "${output}" ${ARGN}
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output_text
        ERROR_VARIABLE error_text)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "Rez failed (${result}):\n${output_text}\n${error_text}")
    endif()
    if(NOT EXISTS "${output}")
        message(FATAL_ERROR "Rez did not produce ${output}")
    endif()
endfunction()

function(run_derez input type_file output)
    execute_process(
        COMMAND "${DEREZ}" "${input}" "${type_file}" -o "${output}" ${ARGN}
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output_text
        ERROR_VARIABLE error_text)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "DeRez failed (${result}):\n${output_text}\n${error_text}")
    endif()
endfunction()

function(expect_contains text needle)
    string(FIND "${text}" "${needle}" position)
    if(position EQUAL -1)
        message(FATAL_ERROR "missing from DeRez output: ${needle}\n${text}")
    endif()
endfunction()

function(expect_missing text needle)
    string(FIND "${text}" "${needle}" position)
    if(NOT position EQUAL -1)
        message(FATAL_ERROR "unexpected in DeRez output: ${needle}\n${text}")
    endif()
endfunction()

run_rez("${WORK}/a.rsrc" "${SOURCE}")
run_derez("${WORK}/a.rsrc" "${TYPES}" "${WORK}/a.r")

file(READ "${WORK}/a.r" generated)

# Typed decoding: scalar, named value, point, hex, binary, literal, bitstring,
# unsigned.
expect_contains("${generated}" "resource 'FIXD'")
expect_contains("${generated}" "seven")
expect_contains("${generated}" "{10, 20}")
expect_contains("${generated}" "$FF")
expect_contains("${generated}" "0b01011010")
expect_contains("${generated}" "'abcd'")
expect_contains("${generated}" "43981")

# An undeclared pstring is sized from its prefix.
expect_contains("${generated}" "resource 'VARI'")
expect_contains("${generated}" "\"hi\"")
expect_missing("${generated}" "data 'VARI'")

# cstrings are sized from their declared width or from their terminator.
expect_contains("${generated}" "resource 'CSTR'")
expect_contains("${generated}" "resource 'VARC'")
expect_missing("${generated}" "data 'CSTR'")
expect_missing("${generated}" "data 'VARC'")

# A switch case is selected by the key constant inside each branch.
expect_contains("${generated}" "resource 'SWCH' (7) {two {42}};")
expect_missing("${generated}" "data 'SWCH'")

# Arrays are decoded: the tail decision grows until the resource ends.
expect_contains("${generated}" "resource 'ARRY' (3) {{1, 2}};")
expect_missing("${generated}" "data 'ARRY'")

# A schema whose last field has no size of its own cannot be decoded without an
# implicit trailing align to reverse, so it falls back to data.
expect_contains("${generated}" "data 'TAIL'")

# --force-byte-alignment drops the implicit align, so the fields end at the
# resource end and the trailing string is sized from it.
run_derez("${WORK}/a.rsrc" "${TYPES}" "${WORK}/forced.r" --force-byte-alignment)
file(READ "${WORK}/forced.r" forced)
expect_contains("${forced}" "resource 'TAIL' (6) {3, \"abc\"};")
expect_missing("${forced}" "data 'TAIL'")

# --debug-comments explains a fallback in the output itself. The comments are
# ordinary Rez comments, so the result still parses.
run_derez("${WORK}/a.rsrc" "${TYPES}" "${WORK}/debug.r" --debug-comments)
file(READ "${WORK}/debug.r" debug_output)
expect_contains("${debug_output}"
    "// DeRez: no interpretation of the resource was found; using data")
expect_contains("${debug_output}" "data 'TAIL'")
run_rez("${WORK}/debug.rsrc" "${TYPES}" "${WORK}/debug.r")

# Without the flag the output carries no diagnostics.
expect_missing("${generated}" "//")

# The typed output must recompile byte-identically (the decoder's oracle
# already checked this) and re-DeRez to the same text.
run_rez("${WORK}/b.rsrc" "${TYPES}" "${WORK}/a.r")
run_derez("${WORK}/b.rsrc" "${TYPES}" "${WORK}/b.r")

execute_process(
    COMMAND "${CMAKE_COMMAND}" -E compare_files "${WORK}/a.r" "${WORK}/b.r"
    RESULT_VARIABLE result)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "DeRez Step 3 round-trip mismatch:\n  ${WORK}/a.r\n  ${WORK}/b.r")
endif()
