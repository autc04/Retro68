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
