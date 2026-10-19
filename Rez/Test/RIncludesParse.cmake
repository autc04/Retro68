# Parse-coverage test for the universal RIncludes.
#
# SIOW.r is deliberately exempt: it defines concrete resources for an Apple
# library that Retro68 does not support, and it is not a type declaration
# header. The original Universal Interfaces package is used as-is, so the file
# cannot be removed.

if(NOT DEFINED REZ OR NOT DEFINED DEREZ OR NOT DEFINED SOURCE
   OR NOT DEFINED RINCLUDES OR NOT DEFINED WORK)
    message(FATAL_ERROR "REZ, DEREZ, SOURCE, RINCLUDES and WORK must be defined")
endif()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")

execute_process(
    COMMAND "${REZ}" -o "${WORK}/dummy.rsrc" "${SOURCE}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output_text
    ERROR_VARIABLE error_text)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "Could not create dummy resource: ${output_text}\n${error_text}")
endif()

file(GLOB rincludes "${RINCLUDES}/*.r")
list(SORT rincludes)
set(ignored "SIOW.r")

set(parsed 0)
set(failed 0)
foreach(input ${rincludes})
    get_filename_component(name "${input}" NAME)
    set(skip FALSE)
    foreach(ignored_name ${ignored})
        if(name STREQUAL ignored_name)
            set(skip TRUE)
        endif()
    endforeach()
    if(skip)
        continue()
    endif()

    execute_process(
        COMMAND "${DEREZ}" "${WORK}/dummy.rsrc" -I "${RINCLUDES}" "${input}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output_text
        ERROR_VARIABLE error_text)
    if(NOT result EQUAL 0)
        message(SEND_ERROR "Failed to parse ${name} (${result}):\n${error_text}")
        math(EXPR failed "${failed} + 1")
    else()
        math(EXPR parsed "${parsed} + 1")
    endif()
endforeach()

if(NOT failed EQUAL 0)
    message(FATAL_ERROR "${failed} RIncludes failed to parse")
endif()

list(LENGTH rincludes total)
list(LENGTH ignored ignored_count)
math(EXPR expected "${total} - ${ignored_count}")
if(NOT parsed EQUAL expected)
    message(FATAL_ERROR "Parsed ${parsed} RIncludes, expected ${expected}")
endif()
