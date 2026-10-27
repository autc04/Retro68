# Regression tests for symbolic-core-only behaviour.
#
# EVIL/EVI2 require forward $$CountOf and forward label references. The xyzy
# cases exercise all-constant array elements whose count comes from the
# separators alone.

if(NOT DEFINED REZ OR NOT DEFINED DEREZ OR NOT DEFINED SOURCE OR NOT DEFINED WORK)
    message(FATAL_ERROR "REZ, DEREZ, SOURCE and WORK must be defined")
endif()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")

execute_process(
    COMMAND "${REZ}" -o "${WORK}/regressions.rsrc" "${SOURCE}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output_text
    ERROR_VARIABLE error_text)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "Rez failed (${result}):\n${output_text}\n${error_text}")
endif()

execute_process(
    COMMAND "${DEREZ}" "${WORK}/regressions.rsrc" OUTPUT_FILE "${WORK}/regressions.r"
    RESULT_VARIABLE result
    ERROR_VARIABLE error_text)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "DeRez failed (${result}):\n${error_text}")
endif()

file(READ "${WORK}/regressions.r" generated_text)
string(REGEX REPLACE "[ \t\r\n]" "" compact "${generated_text}")
# Hex data is printed as adjacent string literals. Remove the literal markers so
# multi-line resources can be matched as one hex stream.
string(REPLACE "$\"" "" compact "${compact}")
string(REPLACE "\"" "" compact "${compact}")

# EVIL: string (5) + five integers + trailing label offset 40 (0x0028).
string(FIND "${compact}" "0102030405000A0014001E002800320028" evil_pos)
if(evil_pos EQUAL -1)
    message(FATAL_ERROR "EVIL compiled incorrectly:\n${generated_text}")
endif()

# EVI2: string (5), forward label offset 56 (0x0038), five integers,
# trailing label offset 56. Both references must agree.
string(FIND "${compact}" "01020304050038000A0014001E002800320038" evi2_pos)
if(evi2_pos EQUAL -1)
    message(FATAL_ERROR "EVI2 compiled incorrectly:\n${generated_text}")
endif()

# All-constant arrays: 0 elements, 2 elements (comma), 2 elements (semicolons),
# 1 element (single semicolon).
string(FIND "${compact}" "data'xyzy'(0){};" xyzy0_pos)
if(xyzy0_pos EQUAL -1)
    message(FATAL_ERROR "xyzy (0) should have no data:\n${generated_text}")
endif()

set(pair_count 0)
string(REGEX MATCHALL "00010002" pairs "${compact}")
list(LENGTH pairs pair_count)
if(NOT pair_count EQUAL 2)
    message(FATAL_ERROR "xyzy (1) and (3) should each have two elements:\n${generated_text}")
endif()

set(expected4 "data'xyzy'(4){0001};")
string(FIND "${compact}" "${expected4}" xyzy4_pos)
if(xyzy4_pos EQUAL -1)
    message(FATAL_ERROR "xyzy (4) should have one element:\n${generated_text}")
endif()

# A declared count is checked against the realized element count through its
# equation, for named and unnamed arrays alike.
string(FIND "${compact}" "data'DCNT'(1){000A0014};" dcnt_pos)
if(dcnt_pos EQUAL -1)
    message(FATAL_ERROR "DCNT with a matching declared count:\n${generated_text}")
endif()

string(FIND "${compact}" "data'DCNU'(1){001E0028};" dcnu_pos)
if(dcnu_pos EQUAL -1)
    message(FATAL_ERROR "DCNU with a matching declared count:\n${generated_text}")
endif()

# Self-referential string length falls back to the supplied content length.
string(FIND "${compact}" "01020304050607080000" ppat_pos)
if(ppat_pos EQUAL -1)
    message(FATAL_ERROR "PPAT self-referential length was not resolved from content:\n${generated_text}")
endif()

# The resource-size limit must reject an oversized resource cleanly.
execute_process(
    COMMAND "${REZ}" --max-resource-size 1 -o "${WORK}/too-big.rsrc" "${SOURCE}"
    RESULT_VARIABLE limit_result
    OUTPUT_VARIABLE limit_output
    ERROR_VARIABLE limit_error)
if(limit_result EQUAL 0)
    message(FATAL_ERROR "Rez accepted a resource larger than --max-resource-size")
endif()
if(NOT limit_error MATCHES "exceeds the limit")
    message(FATAL_ERROR "Missing size-limit diagnostic:\n${limit_output}\n${limit_error}")
endif()

# A huge declared string length must fail before trying to allocate it.
get_filename_component(source_dir "${SOURCE}" DIRECTORY)
execute_process(
    COMMAND "${REZ}" -o "${WORK}/huge-string.rsrc" "${source_dir}/HugeString.r"
    RESULT_VARIABLE huge_result
    OUTPUT_VARIABLE huge_output
    ERROR_VARIABLE huge_error)
if(huge_result EQUAL 0)
    message(FATAL_ERROR "Rez accepted a multi-gigabyte string length")
endif()
if(NOT huge_error MATCHES "exceeds the resource size limit")
    message(FATAL_ERROR "Missing string size-limit diagnostic:\n${huge_output}\n${huge_error}")
endif()
