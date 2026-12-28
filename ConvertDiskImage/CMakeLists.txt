find_package(Boost CONFIG COMPONENTS filesystem program_options REQUIRED)

add_library(DiskImageLib
    Adc.h Adc.cc
    DiskCopy42.h DiskCopy42.cc
    Ndif.h Ndif.cc
    Volume.h Volume.cc)
target_link_libraries(DiskImageLib ResourceFiles)
target_include_directories(DiskImageLib PUBLIC .)

add_executable(ConvertDiskImage ConvertDiskImage.cc)
target_link_libraries(ConvertDiskImage DiskImageLib ResourceFiles Boost::filesystem Boost::program_options)

install(TARGETS ConvertDiskImage RUNTIME DESTINATION bin)

add_subdirectory(Test)
