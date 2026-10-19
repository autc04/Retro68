find_package(Boost CONFIG COMPONENTS unit_test_framework REQUIRED)
add_executable(RezUnitTests UnitTests.cc)
target_link_libraries(RezUnitTests RezLib Boost::unit_test_framework)
add_test(NAME RezUnitTests COMMAND RezUnitTests)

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

add_test(NAME Issue250
    COMMAND ${CMAKE_COMMAND}
        -DREZ=$<TARGET_FILE:Rez>
        -DDEREZ=$<TARGET_FILE:DeRez>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/Issue250.r
        -DRINCLUDES=${CMAKE_INSTALL_PREFIX}/universal/RIncludes
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/Issue250
        -P ${CMAKE_CURRENT_SOURCE_DIR}/Issue250.cmake)

add_test(NAME SymbolicRegressions
    COMMAND ${CMAKE_COMMAND}
        -DREZ=$<TARGET_FILE:Rez>
        -DDEREZ=$<TARGET_FILE:DeRez>
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/SymbolicRegressions.r
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/SymbolicRegressions
        -P ${CMAKE_CURRENT_SOURCE_DIR}/SymbolicRegressions.cmake)
