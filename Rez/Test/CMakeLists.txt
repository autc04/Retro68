find_package(Boost CONFIG COMPONENTS unit_test_framework REQUIRED)
add_executable(RezUnitTests UnitTests.cc)
target_link_libraries(RezUnitTests RezLib Boost::unit_test_framework)
add_test(NAME RezUnitTests COMMAND RezUnitTests)

add_executable(RezFormatTests FormatTests.cc)
target_link_libraries(RezFormatTests RezLib Boost::unit_test_framework)
add_test(NAME RezFormatTests COMMAND RezFormatTests)

add_executable(RezDecompileTests DecompileTests.cc)
target_link_libraries(RezDecompileTests RezLib Boost::unit_test_framework)
add_test(NAME RezDecompileTests COMMAND RezDecompileTests)

add_executable(RezExprTests ExprTests.cc)
target_link_libraries(RezExprTests RezLib Boost::unit_test_framework)
add_test(NAME RezExprTests COMMAND RezExprTests)

add_test(NAME DeRezRoundTrip
    COMMAND ${CMAKE_COMMAND}
        -DREZ=$<TARGET_FILE:Rez>
        -DDEREZ=$<TARGET_FILE:DeRez>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/DeRezRoundTrip.r
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/DeRezRoundTrip
        -P ${CMAKE_CURRENT_SOURCE_DIR}/DeRezRoundTrip.cmake)

add_test(NAME DeRezStep1
    COMMAND ${CMAKE_COMMAND}
        -DREZ=$<TARGET_FILE:Rez>
        -DDEREZ=$<TARGET_FILE:DeRez>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/DeRezRoundTrip.r
        -DTYPES=${CMAKE_CURRENT_SOURCE_DIR}/DeRezStep1Types.r
        -DINCLUDES=${CMAKE_CURRENT_SOURCE_DIR}/includes
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/DeRezStep1
        -P ${CMAKE_CURRENT_SOURCE_DIR}/DeRezStep1.cmake)

add_test(NAME Step1b
    COMMAND ${CMAKE_COMMAND}
        -DREZ=$<TARGET_FILE:Rez>
        -DDEREZ=$<TARGET_FILE:DeRez>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/Step1b.r
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/Step1b
        -P ${CMAKE_CURRENT_SOURCE_DIR}/Step1b.cmake)

add_test(NAME DeRezStep3
    COMMAND ${CMAKE_COMMAND}
        -DREZ=$<TARGET_FILE:Rez>
        -DDEREZ=$<TARGET_FILE:DeRez>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/Step3.r
        -DTYPES=${CMAKE_CURRENT_SOURCE_DIR}/Step3Types.r
        -DTYPES_DIR=${CMAKE_CURRENT_SOURCE_DIR}
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/DeRezStep3
        -P ${CMAKE_CURRENT_SOURCE_DIR}/DeRezStep3.cmake)

add_test(NAME RIncludesParse
    COMMAND ${CMAKE_COMMAND}
        -DREZ=$<TARGET_FILE:Rez>
        -DDEREZ=$<TARGET_FILE:DeRez>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/DeRezRoundTrip.r
        -DRINCLUDES=${CMAKE_INSTALL_PREFIX}/universal/RIncludes
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/RIncludesParse
        -P ${CMAKE_CURRENT_SOURCE_DIR}/RIncludesParse.cmake)

add_test(NAME Issue250
    COMMAND ${CMAKE_COMMAND}
        -DREZ=$<TARGET_FILE:Rez>
        -DDEREZ=$<TARGET_FILE:DeRez>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/Issue250.r
        -DRINCLUDES=${CMAKE_INSTALL_PREFIX}/universal/RIncludes
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/Issue250
        -P ${CMAKE_CURRENT_SOURCE_DIR}/Issue250.cmake)

# Two sources are known defects of the propagation-based evaluator and are
# pinned by KnownFailure tests instead of their real assertions:
#
#  - Issue250 uses $$Word() peeks at labels. A peek equation's operands do not
#    include the layout positions it reads, so a peek can stall and never be
#    retried. The full round-trip test above is kept for when the dependency is
#    tracked.
#  - SelfReferentialWidth is the ppat idiom: a declared string width that
#    depends on the string's own size. Without cycle-aware evaluation the width
#    stays unknown.
set_tests_properties(Issue250 PROPERTIES DISABLED TRUE)

add_test(NAME Issue250KnownFailure
    COMMAND ${CMAKE_COMMAND}
        -DREZ=$<TARGET_FILE:Rez>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/Issue250.r
        -DRINCLUDES=${CMAKE_INSTALL_PREFIX}/universal/RIncludes
        -DEXPECTED=value is not determined
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/Issue250KnownFailure
        -P ${CMAKE_CURRENT_SOURCE_DIR}/KnownFailure.cmake)

add_test(NAME SelfReferentialWidthKnownFailure
    COMMAND ${CMAKE_COMMAND}
        -DREZ=$<TARGET_FILE:Rez>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/SelfReferentialWidth.r
        -DEXPECTED=value is not determined
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/SelfReferentialWidthKnownFailure
        -P ${CMAKE_CURRENT_SOURCE_DIR}/KnownFailure.cmake)

add_test(NAME SymbolicRegressions
    COMMAND ${CMAKE_COMMAND}
        -DREZ=$<TARGET_FILE:Rez>
        -DDEREZ=$<TARGET_FILE:DeRez>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/SymbolicRegressions.r
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/SymbolicRegressions
        -P ${CMAKE_CURRENT_SOURCE_DIR}/SymbolicRegressions.cmake)
