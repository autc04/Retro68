find_package(Boost CONFIG COMPONENTS program_options REQUIRED)

add_library(DiskImageLib
    Adc.h Adc.cc
    Ndif.h Ndif.cc)
target_link_libraries(DiskImageLib ResourceFiles)
target_include_directories(DiskImageLib PUBLIC .)

add_executable(ConvertDiskImage ConvertDiskImage.cc)
target_link_libraries(ConvertDiskImage DiskImageLib ResourceFiles Boost::program_options)

install(TARGETS ConvertDiskImage RUNTIME DESTINATION bin)

add_subdirectory(Test)
