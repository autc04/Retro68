# Regression test for GitHub issue #250.
#
# The FONT schema computes a string length using $$Word() peeks at labels whose
# values are ordinary integer fields. The old two-pass compiler resolved those
# peeks during the zeroed pre-pass and produced a wrong Offset field (48
# instead of 192). The symbolic core must produce 192.

if(NOT DEFINED REZ OR NOT DEFINED DEREZ OR NOT DEFINED SOURCE OR NOT DEFINED WORK OR NOT DEFINED RINCLUDES)
    message(FATAL_ERROR "REZ, DEREZ, SOURCE, WORK and RINCLUDES must be defined")
endif()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")

execute_process(
    COMMAND "${REZ}" -I "${RINCLUDES}" -o "${WORK}/font.rsrc" "${SOURCE}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output_text
    ERROR_VARIABLE error_text)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "Rez failed for ${SOURCE} (${result}):\n${output_text}\n${error_text}")
endif()

execute_process(
    COMMAND "${DEREZ}" "${WORK}/font.rsrc" OUTPUT_FILE "${WORK}/font.r"
    RESULT_VARIABLE result
    ERROR_VARIABLE error_text)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "DeRez failed (${result}):\n${error_text}")
endif()

file(READ "${WORK}/font.r" generated_text)

if(NOT generated_text MATCHES "data 'FONT' \\(128\\)")
    message(FATAL_ERROR "Unexpected DeRez output:\n${generated_text}")
endif()

# Offset = (WidthTable - Offset) / 16 = (3200 - 128) / 16 = 192 = 0x00C0.
if(NOT generated_text MATCHES "00C0 0010")
    message(FATAL_ERROR "FONT Offset was not computed correctly:\n${generated_text}")
endif()

# The whole resource is 486 bytes: 26-byte header, 288-byte bitmap, and two
# 86-byte tables.
string(REGEX MATCHALL "\\$\\\"[0-9A-F ]+\\\"" hex_lines "${generated_text}")
set(total_bytes 0)
foreach(line IN LISTS hex_lines)
    string(REGEX REPLACE "[^0-9A-F]" "" digits "${line}")
    string(LENGTH "${digits}" digit_count)
    math(EXPR total_bytes "${total_bytes} + ${digit_count} / 2")
endforeach()
if(NOT total_bytes EQUAL 486)
    message(FATAL_ERROR "FONT resource has ${total_bytes} bytes, expected 486")
endif()
