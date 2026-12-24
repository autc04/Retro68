# add_disk_image(<target>
#     OUTPUT <file>
#     VOLUME <name>
#     FILES <file.bin>...
#     [FORMAT plainvolume|diskcopy42|ndif|ndifcompressed]
#     [DESKTOP <file.bin>]
#     [DEPENDS <target or file>...])
#
# Builds a disk image containing several Mac files, such as an application and
# its documentation. <target> is a new target that is built by default.
#
#   OUTPUT   the image, relative to the current binary directory
#   VOLUME   the name of the volume, at most 27 characters
#   FILES    the files to put on the volume, as MacBinary, relative to the
#            current binary directory. Their names on the volume are the ones
#            inside the MacBinary files.
#   FORMAT   plainvolume  a raw HFS volume as used by emulators, in multiples of
#                         800 KB (default)
#            diskcopy42   an 800 KB or 1440 KB image for Disk Copy. Disk Copy
#                         only opens files with the right type and creator, so
#                         use an OUTPUT that ends in .bin to get a MacBinary file
#                         that includes them.
#            ndif         an uncompressed image for Disk Copy 6, in multiples of
#                         800 KB. OUTPUT needs to end in .bin.
#            ndifcompressed   the same, but compressed.
#   DESKTOP  the Finder's Desktop file, as MacBinary, relative to the current
#            binary directory. It has the type FNDR and the creator ERIK, and
#            contains the BNDL and icon resources collected from all applications
#            on the volume; making it is up to the caller.
#            It is copied to the volume as an invisible file named "Desktop",
#            which the Finder needs to show the applications' icons when the
#            image is mounted. It can't create the file on a read-only volume,
#            and shows generic icons without it.
#            According to the documentation, volumes larger than 2 MB need a
#            desktop database (the files "Desktop DB" and "Desktop DF") instead,
#            but in practice, the Desktop file works for them, too.
#   DEPENDS  what needs to be built first. For the .bin file made by
#            add_application(<name>), this is <name>_APPL.
#
# This file is also the script that makes the image at build time, when the
# sizes of the files are known. It is a single file so that it can be included
# from anywhere without having to find the script.

if(CMAKE_SCRIPT_MODE_FILE)

    # Arguments: OUTPUT, VOLUME, FILES (separated by |), FORMAT, DESKTOP (may be
    # empty), HFSUTILS_DIR and CONVERT_DISK_IMAGE

    function(run)
        execute_process(COMMAND ${ARGN}
            RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output)
        if(NOT "${result}" STREQUAL "0")
            string(REPLACE ";" " " command "${ARGN}")
            message(FATAL_ERROR "${command} failed (${result}):\n${output}")
        endif()
    endfunction()

    string(REPLACE "|" ";" FILES "${FILES}")

    set(file_count 0)
    set(file_bytes 0)
    foreach(f ${FILES} ${DESKTOP})
        # file(SIZE) needs CMake 3.14
        file(READ "${f}" contents HEX)
        string(LENGTH "${contents}" digits)
        math(EXPR file_bytes "${file_bytes} + ${digits} / 2")
        math(EXPR file_count "${file_count} + 1")
    endforeach()

    # Does everything fit on a volume of this many KB?
    function(check_size kilobytes result)
        # A volume has at most 65535 allocation blocks, and each of the two
        # forks of a file is rounded up to a whole block.
        math(EXPR block_size "(${kilobytes} * 2 / 65536 + 1) * 512")
        # The catalog and extents files take 1/128 of the volume each. Leave
        # some room for the other structures, and for a growing catalog.
        math(EXPR needed "${file_bytes} + ${file_count} * (2 * ${block_size} + 1024)
            + ${kilobytes} * 1024 / 64 + 16384")
        math(EXPR available "${kilobytes} * 1024")
        if(needed GREATER available)
            set(${result} FALSE PARENT_SCOPE)
        else()
            set(${result} TRUE PARENT_SCOPE)
        endif()
    endfunction()

    set(kilobytes 800)
    check_size(${kilobytes} fits)
    if(FORMAT STREQUAL "diskcopy42")
        if(NOT fits)
            set(kilobytes 1440)
            check_size(${kilobytes} fits)
        endif()
        if(NOT fits)
            message(FATAL_ERROR "${OUTPUT}: the files have ${file_bytes} bytes, "
                "which is too much for a Disk Copy 4.2 image (1440 KB)")
        endif()
    else()
        while(NOT fits)
            math(EXPR kilobytes "${kilobytes} + 800")
            check_size(${kilobytes} fits)
        endwhile()
    endif()

    # hmount stores the current volume in $HOME/.hcwd. Use a separate directory
    # for each image, so that several of them can be built at the same time.
    set(work_dir "${OUTPUT}.tmp")
    set(volume_file "${work_dir}/volume.dsk")
    file(REMOVE_RECURSE "${work_dir}")
    file(REMOVE "${OUTPUT}")
    file(MAKE_DIRECTORY "${work_dir}")
    set(ENV{HOME} "${work_dir}")

    run(dd if=/dev/zero "of=${volume_file}" bs=1024 count=${kilobytes})
    run("${HFSUTILS_DIR}/hformat" -l "${VOLUME}" "${volume_file}")
    run("${HFSUTILS_DIR}/hmount" "${volume_file}")
    foreach(f ${FILES})
        run("${HFSUTILS_DIR}/hcopy" -m "${f}" :)
    endforeach()
    if(DESKTOP)
        # This works for volumes larger than 2 MB, too; see DESKTOP above.
        run("${HFSUTILS_DIR}/hcopy" -m "${DESKTOP}" :Desktop)
        run("${HFSUTILS_DIR}/hattrib" +i :Desktop)
    endif()
    run("${HFSUTILS_DIR}/humount")

    if(FORMAT STREQUAL "plainvolume")
        file(RENAME "${volume_file}" "${OUTPUT}")
    else()
        run("${CONVERT_DISK_IMAGE}" --from=plainvolume --to=${FORMAT}
            "${volume_file}" "${OUTPUT}")
    endif()
    file(REMOVE_RECURSE "${work_dir}")

    return()
endif()


include(CMakeParseArguments)

set(RETRO68_DISK_IMAGE_SCRIPT "${CMAKE_CURRENT_LIST_FILE}")

function(add_disk_image name)

    set(oneValueArgs OUTPUT VOLUME FORMAT DESKTOP)
    set(multiValueArgs FILES DEPENDS)
    cmake_parse_arguments(ARGS "" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    if(ARGS_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "add_disk_image(${name}): unknown arguments: ${ARGS_UNPARSED_ARGUMENTS}")
    endif()
    if(NOT ARGS_OUTPUT OR NOT ARGS_VOLUME OR NOT ARGS_FILES)
        message(FATAL_ERROR "add_disk_image(${name}): OUTPUT, VOLUME and FILES are required")
    endif()
    string(LENGTH "${ARGS_VOLUME}" volume_length)
    if(volume_length GREATER 27 OR ARGS_VOLUME MATCHES ":")
        message(FATAL_ERROR "add_disk_image(${name}): VOLUME can have at most 27 characters, and no colons")
    endif()
    if(NOT ARGS_FORMAT)
        set(ARGS_FORMAT plainvolume)
    endif()
    if(NOT ARGS_FORMAT MATCHES "^(plainvolume|diskcopy42|ndif|ndifcompressed)$")
        message(FATAL_ERROR "add_disk_image(${name}): FORMAT is plainvolume, diskcopy42, ndif or ndifcompressed, not ${ARGS_FORMAT}")
    endif()
    if(ARGS_FORMAT MATCHES "^ndif" AND NOT ARGS_OUTPUT MATCHES "\\.bin$")
        message(FATAL_ERROR "add_disk_image(${name}): for FORMAT ${ARGS_FORMAT}, OUTPUT needs to end in .bin")
    endif()

    get_filename_component(output "${ARGS_OUTPUT}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
    set(files)
    foreach(f ${ARGS_FILES})
        get_filename_component(f "${f}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
        list(APPEND files "${f}")
    endforeach()
    string(REPLACE ";" "|" files_arg "${files}")
    set(desktop)
    if(ARGS_DESKTOP)
        get_filename_component(desktop "${ARGS_DESKTOP}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")
    endif()

    add_custom_command(
        OUTPUT "${output}"
        COMMAND ${CMAKE_COMMAND}
                "-DOUTPUT=${output}"
                "-DVOLUME=${ARGS_VOLUME}"
                "-DFILES=${files_arg}"
                "-DFORMAT=${ARGS_FORMAT}"
                "-DDESKTOP=${desktop}"
                "-DHFSUTILS_DIR=${HFSUTILS_DIR}"
                "-DCONVERT_DISK_IMAGE=${CONVERT_DISK_IMAGE}"
                -P "${RETRO68_DISK_IMAGE_SCRIPT}"
        DEPENDS ${files} ${desktop} ${ARGS_DEPENDS} "${RETRO68_DISK_IMAGE_SCRIPT}"
        COMMENT "Building disk image ${ARGS_OUTPUT}"
        VERBATIM)
    add_custom_target(${name} ALL DEPENDS "${output}")

endfunction()
