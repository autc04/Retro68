# Round-trip test for the data-only DeRez (Step 0).
#
#   1. Rez  source.r      -> a.rsrc
#   2. DeRez a.rsrc       -> a.r
#   3. Rez  a.r           -> b.rsrc
#   4. DeRez b.rsrc       -> b.r
#   5. compare a.r and b.r
#
# This validates that the data-only output preserves resource type, ID, name,
# attributes and data.

if(NOT DEFINED REZ OR NOT DEFINED DEREZ OR NOT DEFINED SOURCE OR NOT DEFINED WORK)
    message(FATAL_ERROR "REZ, DEREZ, SOURCE and WORK must be defined")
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

    # On non-Apple hosts, Rez writes the data fork to <output> and the resource
    # fork to <dir>/.rsrc/<basename>.
    get_filename_component(output_name "${output}" NAME)
    get_filename_component(output_dir "${output}" DIRECTORY)
    set(resource_file "${output_dir}/.rsrc/${output_name}")
    if(NOT EXISTS "${resource_file}")
        set(resource_file "${output}")
    endif()
    if(NOT EXISTS "${resource_file}")
        message(FATAL_ERROR "Rez did not produce a resource file for ${output}")
    endif()

    set(RESOURCE_FILE "${resource_file}" PARENT_SCOPE)
endfunction()

function(run_derez input output)
    execute_process(
        COMMAND "${DEREZ}" "${input}" OUTPUT_FILE "${output}"
        RESULT_VARIABLE result
        ERROR_VARIABLE error_text)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "DeRez failed for ${input} (${result}):\n${error_text}")
    endif()
endfunction()

run_rez("${SOURCE}" "${WORK}/a.rsrc")
set(resource_a "${RESOURCE_FILE}")
run_derez("${resource_a}" "${WORK}/a.r")

run_rez("${WORK}/a.r" "${WORK}/b.rsrc")
set(resource_b "${RESOURCE_FILE}")
run_derez("${resource_b}" "${WORK}/b.r")

execute_process(
    COMMAND "${CMAKE_COMMAND}" -E compare_files "${WORK}/a.r" "${WORK}/b.r"
    RESULT_VARIABLE result)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "DeRez round-trip mismatch:\n  ${WORK}/a.r\n  ${WORK}/b.r")
endif()
