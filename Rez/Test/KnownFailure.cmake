# Assert that Rez rejects a source with one specific diagnostic.
#
# This is for sources that ought to compile but cannot be resolved by the
# symbolic core yet. Such a test fails as soon as the defect is fixed, which is
# the signal to replace it with the real assertion.

if(NOT DEFINED REZ OR NOT DEFINED SOURCE OR NOT DEFINED WORK OR NOT DEFINED EXPECTED)
    message(FATAL_ERROR "REZ, SOURCE, WORK and EXPECTED must be defined")
endif()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")

set(rez_args "${REZ}")
if(DEFINED RINCLUDES)
    list(APPEND rez_args -I "${RINCLUDES}")
endif()
list(APPEND rez_args -o "${WORK}/out.rsrc" "${SOURCE}")

execute_process(
    COMMAND ${rez_args}
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output_text
    ERROR_VARIABLE error_text)

if(result EQUAL 0)
    message(FATAL_ERROR
        "Rez accepted ${SOURCE}. The known defect is fixed, so replace this "
        "test with the real assertion for this source.")
endif()

if(NOT error_text MATCHES "${EXPECTED}")
    message(FATAL_ERROR
        "Rez failed without the expected diagnostic '${EXPECTED}':\n"
        "${output_text}\n${error_text}")
endif()
