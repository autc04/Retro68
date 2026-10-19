# Regression test for DeRez Step 1:
#
#   - the DeRez preprocessor mode (DeRez/derez = 1, Rez/rez = 0),
#   - types-only parsing (resource statements in type files are ignored),
#   - -D and -I,
#   - no type files means data-only output.
#
# The resource bytes and data-only output must remain unchanged.

if(NOT DEFINED REZ OR NOT DEFINED DEREZ OR NOT DEFINED SOURCE
   OR NOT DEFINED TYPES OR NOT DEFINED INCLUDES OR NOT DEFINED WORK)
    message(FATAL_ERROR "REZ, DEREZ, SOURCE, TYPES, INCLUDES and WORK must be defined")
endif()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")

function(run_rez input output)
    execute_process(
        COMMAND "${REZ}" -o "${output}" "${input}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output_text
        ERROR_VARIABLE error_text)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "Rez failed for ${input} (${result}):\n${output_text}\n${error_text}")
    endif()
    if(NOT EXISTS "${output}")
        message(FATAL_ERROR "Rez did not produce ${output}")
    endif()
endfunction()

function(run_derez)
    execute_process(
        COMMAND "${DEREZ}" ${ARGN}
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output_text
        ERROR_VARIABLE error_text)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "DeRez failed (${result}):\n${output_text}\n${error_text}")
    endif()
endfunction()

function(compare_files a b)
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E compare_files "${a}" "${b}"
        RESULT_VARIABLE result)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "Files differ:\n  ${a}\n  ${b}")
    endif()
endfunction()

run_rez("${SOURCE}" "${WORK}/a.rsrc")

# No type files: this is the data-only path.
run_derez("${WORK}/a.rsrc" -o "${WORK}/plain.r")

# A type file must parse in DeRez mode. It uses -D and -I, and contains a
# resource whose type is undefined; types-only mode must ignore it.
run_derez(
    "${WORK}/a.rsrc"
    -D STEP1_DEFINE
    -I "${INCLUDES}"
    "${TYPES}"
    -o "${WORK}/typed.r")
compare_files("${WORK}/plain.r" "${WORK}/typed.r")
