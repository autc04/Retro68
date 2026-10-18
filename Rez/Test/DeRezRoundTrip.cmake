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

    # Rez's output path is the logical file name; ResourceFile resolves the
    # actual resource fork itself (a .rsrc sidecar on non-Apple hosts, a named
    # fork or MacBinary resource fork elsewhere). DeRez must be given this path,
    # not the sidecar, or autodetection will look for a nested .rsrc directory.
    if(NOT EXISTS "${output}")
        message(FATAL_ERROR "Rez did not produce ${output}")
    endif()

    set(RESOURCE_FILE "${output}" PARENT_SCOPE)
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

# The fixture has one resource with the purgeable bit (0x20) and one with the
# reserved 0x81 bits; check that attributes are decoded where possible and
# fall back to numeric for the rest.
file(READ "${WORK}/a.r" generated_text)
if(NOT generated_text MATCHES "purgeable")
    message(FATAL_ERROR "DeRez did not decode the purgeable attribute")
endif()
if(NOT generated_text MATCHES "0x81")
    message(FATAL_ERROR "DeRez did not fall back to numeric attributes")
endif()

run_rez("${WORK}/a.r" "${WORK}/b.rsrc")
set(resource_b "${RESOURCE_FILE}")
run_derez("${resource_b}" "${WORK}/b.r")

execute_process(
    COMMAND "${CMAKE_COMMAND}" -E compare_files "${WORK}/a.r" "${WORK}/b.r"
    RESULT_VARIABLE result)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "DeRez round-trip mismatch:\n  ${WORK}/a.r\n  ${WORK}/b.r")
endif()
