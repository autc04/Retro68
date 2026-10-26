# Numeric expression and field-width regressions.
#
# The valid fixture exercises the 32-bit signed expression model, field range
# checks, peek sign extension, and one-shot alignment. The invalid fixtures
# check that out-of-range widths, values, and constants are rejected. Expected
# values were observed with Apple Rez/DeRez; see
# docs/ai/2026-10-18-rez-language-notes.md.

if(NOT DEFINED REZ OR NOT DEFINED DEREZ OR NOT DEFINED SOURCE OR NOT DEFINED WORK)
    message(FATAL_ERROR "REZ, DEREZ, SOURCE and WORK must be defined")
endif()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}/invalid")

execute_process(
    COMMAND "${REZ}" -o "${WORK}/regressions.rsrc" "${SOURCE}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output_text
    ERROR_VARIABLE rez_error_text)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "Rez failed (${result}):\n${output_text}\n${rez_error_text}")
endif()

execute_process(
    COMMAND "${DEREZ}" "${WORK}/regressions.rsrc" -o "${WORK}/regressions.r"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output_text
    ERROR_VARIABLE error_text)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "DeRez failed (${result}):\n${output_text}\n${error_text}")
endif()

file(READ "${WORK}/regressions.r" generated_text)
string(REGEX REPLACE "[ \t\r\n]" "" compact "${generated_text}")
# DeRez prints hex data as adjacent string literals. Remove the markers so each
# resource can be matched as one hex stream.
string(REPLACE "$\"" "" compact "${compact}")
string(REPLACE "\"" "" compact "${compact}")

function(expect_data code hex)
    string(FIND "${compact}" "data'${code}'(1){${hex}};" position)
    if(position EQUAL -1)
        message(FATAL_ERROR
            "expected ${code} to be ${hex}; generated output:\n${generated_text}")
    endif()
endfunction()

function(expect_warning needle)
    string(FIND "${rez_error_text}" "${needle}" position)
    if(position EQUAL -1)
        message(FATAL_ERROR
            "expected a Rez warning containing \"${needle}\";\nstderr:\n${rez_error_text}")
    endif()
endfunction()

# 32-bit signed expression semantics.
expect_data(E001 FFFFFFFF)  # 4294967295
expect_data(E002 FFFFFFFF)  # -1
expect_data(E003 00000000)  # 4294967295 / 2
expect_data(E004 00000000)  # -1 / 2
expect_data(E005 FFFFFFFD)  # -7 / 2
expect_data(E006 FFFFFFFF)  # -7 % 2
expect_data(E007 FFFFFFFD)  # 7 / -2
expect_data(E008 00000001)  # 7 % -2
expect_data(E009 00000000)  # 4294967295 > 0 (signed)
expect_data(E010 00000001)  # 4294967295 < 0 (signed)
expect_data(E011 00000001)  # 4294967295 == -1
expect_data(E012 FFFFFFFF)  # -1 >> 1 (arithmetic)
expect_data(E013 FFFFFFFE)  # -8 >> 2
expect_data(E014 FFFFFFFF)  # -1 >> 32
expect_data(E015 00000000)  # 1 << 32
expect_data(E016 00000000)  # 1 << -1
expect_data(E017 80000000)  # 2147483647 + 1 (wrap)
expect_data(E018 FFFFFFFE)  # 4294967295 * 2 (wrap)
expect_data(E019 00000000)  # 65536 * 65536 (wrap)
expect_data(E020 7FFFFFFF)  # -2147483649 (unary minus on wrapped magnitude)
expect_data(E021 00000001)  # -4294967295
expect_data(E022 FFFFFFFF)  # 4294967295 % 2
expect_data(E023 00000001)  # 4294967295 / -1
expect_data(E024 00000000)  # 0xFFFFFFFF / 2
expect_data(E025 80000000)  # 2147483648
expect_data(E026 80000000)  # INT_MIN / -1 wraps to INT_MIN
expect_data(E027 00000000)  # INT_MIN % -1 is zero

# Field widths and both spellings of a bit pattern.
expect_data(W001 FF)        # byte 255
expect_data(W002 FF)        # byte -1
expect_data(W003 FF)        # byte 4294967295
expect_data(W004 FFFF)      # integer 65535
expect_data(W005 80000000)  # longint -2147483648
expect_data(W006 FF)        # bitstring[8] 255
expect_data(W007 FF)        # bitstring[8] -1
expect_data(W008 FF)        # unsigned byte -1
expect_data(W009 80)        # boolean -1 + 7 fill bits
expect_data(W010 80)        # bitstring[1] 1 + 7 fill bits
expect_data(W011 FF)        # unsigned bitstring[8] 255
expect_data(W012 FFFF)      # unsigned integer 65535

# Peek functions sign-extend from the requested width.
expect_data(P001 FFFFFFFFFFFFFFFF)  # $$BitField(l, 0, 1) over a set bit
expect_data(P002 FF000000FFFFFFFF)  # $$Byte(l) over 0xFF000000
expect_data(P003 FFFF0000FFFFFFFF)  # $$Word(l) over 0xFFFF0000

# align pads once and is not a persistent mode.
expect_data(A001 1100223344)
expect_data(A002 1122)

# char takes a string.
expect_data(C001 41)

# String prefixes, padding, and truncation.
expect_data(S001 036162630000)  # pstring[5] "abc": prefix 3, padded to 5
expect_data(S002 03616263)      # pstring "abc"
expect_data(S003 026162)        # pstring[2] "abc": truncated
expect_data(S004 000000000000)  # pstring[5] "": prefix 0, five NULs
expect_data(S005 00036162630000) # wstring[5] "abc": 16-bit prefix 3
expect_data(S006 6162630000)    # cstring[5] "abc"
expect_data(S007 026162000000)  # pstring[5] "ab": prefix 2, padded
expect_data(S008 056162636465)  # pstring[5] "abcdefg": truncated to 5
expect_data(S009 056162636465)  # pstring[5] "abcde": exact
expect_data(S010 6162)          # cstring[2] "abc": no room for '\0'
expect_data(S011 6162)          # cstring[2] "ab": fills exactly
expect_data(S012 616200)        # cstring[3] "ab": terminator fits
expect_data(S013 6162)          # string[2] "abc": truncated
expect_data(S014 00026162)      # wstring[2] "abc": truncated

# Truncation warnings (warnings must not fail the compile).
expect_warning("Pascal string too large, 1 characters truncated.")
expect_warning("Pascal string too large, 2 characters truncated.")
expect_warning("Word string too large, 1 characters truncated.")
expect_warning("String too large, 1 bytes truncated.")
expect_warning("C string too large, 1 characters truncated.")
expect_warning("the terminating ")

# Invalid schemas: Rez must reject them. The optional third argument is a
# substring of the expected diagnostic.
function(expect_rez_failure name source)
    set(path "${WORK}/invalid/${name}.r")
    file(WRITE "${path}" "${source}\n")
    execute_process(
        COMMAND "${REZ}" -o "${WORK}/invalid/${name}.rsrc" "${path}"
        RESULT_VARIABLE bad_result
        OUTPUT_VARIABLE bad_output
        ERROR_VARIABLE bad_error)
    if(bad_result EQUAL 0)
        message(FATAL_ERROR "Rez accepted invalid input ${name}")
    endif()
    if(ARGC GREATER 2)
        set(diagnostics "${bad_output}\n${bad_error}")
        if(NOT diagnostics MATCHES "${ARGV2}")
            message(FATAL_ERROR
                "missing diagnostic '${ARGV2}' for ${name}:\n${diagnostics}")
        endif()
    endif()
endfunction()

expect_rez_failure(bitstring33 [[type 'B001' { bitstring[33]; };
resource 'B001' (1) { 0 };]] "Bitstring size out of range")
expect_rez_failure(bitstring0 [[type 'B002' { bitstring[0]; };
resource 'B002' (1) { 0 };]] "Bitstring size out of range")
expect_rez_failure(bitstring_expr33 [[type 'B003' { bitstring[30 + 3]; };
resource 'B003' (1) { 0 };]] "Bitstring size out of range")
expect_rez_failure(byte256 [[type 'B004' { byte = 256; };
resource 'B004' (1) { };]] "too big to fit")
expect_rez_failure(byte_minus129 [[type 'B005' { byte = -129; };
resource 'B005' (1) { };]] "too big to fit")
expect_rez_failure(byte_expr256 [[type 'B006' { byte = 255 + 1; };
resource 'B006' (1) { };]] "too big to fit")
expect_rez_failure(integer65536 [[type 'B007' { integer = 65536; };
resource 'B007' (1) { };]] "too big to fit")
expect_rez_failure(bitstring1_value2 [[type 'B008' { bitstring[1] = 2; };
resource 'B008' (1) { };]] "too big to fit")
expect_rez_failure(bitstring31_highbit [[type 'B009' { bitstring[31] = 0x80000000; };
resource 'B009' (1) { };]] "too big to fit")
expect_rez_failure(char_literal [[type 'B010' { char = 'A'; };
resource 'B010' (1) { };]] "expected a string")
expect_rez_failure(string_zero [[type 'B011' { string[0]; };
resource 'B011' (1) { "" };]] "String out of range")
expect_rez_failure(string_minus_one [[type 'B012' { string[-1]; };
resource 'B012' (1) { "" };]] "negative string length")
expect_rez_failure(string_number [[type 'B013' { string[3] = 65; };
resource 'B013' (1) { };]] "expected a string")
expect_rez_failure(pstring_zero [[type 'B014' { pstring[0]; };
resource 'B014' (1) { "" };]] "Pstring out of range")
expect_rez_failure(pstring256 [[type 'B015' { pstring[256]; };
resource 'B015' (1) { "" };]] "Pstring out of range")
expect_rez_failure(wstring65536 [[type 'B016' { wstring[65536]; };
resource 'B016' (1) { "" };]] "Wstring out of range")
expect_rez_failure(cstring_zero [[type 'B017' { cstring[0]; };
resource 'B017' (1) { "" };]] "Cstring out of range")
expect_rez_failure(decimal_overflow [[type 'B018' { longint = 4294967296; };
resource 'B018' (1) { };]] "Invalid number")
expect_rez_failure(hex_overflow [[type 'B019' { longint = 0x100000000; };
resource 'B019' (1) { };]] "Invalid number")

# The data output must recompile byte-identically.
execute_process(
    COMMAND "${REZ}" -o "${WORK}/roundtrip.rsrc" "${WORK}/regressions.r"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output_text
    ERROR_VARIABLE error_text)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "Rez failed on its own data output (${result}):\n${output_text}\n${error_text}")
endif()

execute_process(
    COMMAND "${DEREZ}" "${WORK}/roundtrip.rsrc" -o "${WORK}/roundtrip.r"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output_text
    ERROR_VARIABLE error_text)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "DeRez failed on the round-trip file (${result}):\n${output_text}\n${error_text}")
endif()

execute_process(
    COMMAND "${CMAKE_COMMAND}" -E compare_files
            "${WORK}/regressions.r" "${WORK}/roundtrip.r"
    RESULT_VARIABLE result)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "data round-trip mismatch:\n  ${WORK}/regressions.r\n  ${WORK}/roundtrip.r")
endif()
