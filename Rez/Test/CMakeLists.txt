find_package(Boost CONFIG COMPONENTS unit_test_framework REQUIRED)
add_executable(RezUnitTests UnitTests.cc)
target_link_libraries(RezUnitTests RezLib Boost::unit_test_framework)
add_test(NAME RezUnitTests COMMAND RezUnitTests)

# These host-only checks compile original resource fixtures, without SDK headers.
find_program(REZ_TEST_PYTHON NAMES python3)
if(REZ_TEST_PYTHON AND NOT CMAKE_CROSSCOMPILING AND NOT CMAKE_VERSION VERSION_LESS 3.16)
    add_test(NAME RezBuildDependencies
        COMMAND "${REZ_TEST_PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/BuildDependencies.py"
            --rez $<TARGET_FILE:Rez>
            --module "${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/add_application.cmake"
            --generator "${CMAKE_GENERATOR}")
endif()
