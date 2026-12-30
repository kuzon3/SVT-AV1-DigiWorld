#
# Copyright(c) 2019 Intel Corporation
#
# This source code is subject to the terms of the BSD 2 Clause License and
# the Alliance for Open Media Patent License 1.0. If the BSD 2 Clause License
# was not distributed with this source code in the LICENSE file, you can
# obtain it at https://www.aomedia.org/license/software-license. If the Alliance for Open
# Media Patent License 1.0 was not distributed with this source code in the
# PATENTS file, you can obtain it at https://www.aomedia.org/license/patent-license.
#

# APP Directory CMakeLists.txt

# Include Subdirectories
include_directories(${PROJECT_SOURCE_DIR}/Source/API/)

set(all_files
    ../API/EbConfigMacros.h
    ../API/EbDebugMacros.h
    ../API/EbSvtAv1.h
    ../API/EbSvtAv1Enc.h
    ../API/EbSvtAv1ErrorCodes.h
    ../API/EbSvtAv1Formats.h
    ../API/EbSvtAv1Metadata.h
    app_config.c
    app_config.h
    app_film_grain.c
    app_film_grain.h
    app_context.c
    app_context.h
    app_input_y4m.c
    app_input_y4m.h
    app_main.c
    app_output_ivf.c
    app_output_ivf.h
    app_process_cmd.c
    svt_time.c
    svt_time.h
    )

# App Source Files
add_executable(SvtAv1EncApp
    ${all_files})

# Expose pthread_setname_np on glibc for the app's main-thread naming.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_compile_definitions(SvtAv1EncApp PRIVATE _GNU_SOURCE)
endif()

if(TARGET safestringlib)
    target_sources(SvtAv1EncApp PRIVATE $<TARGET_OBJECTS:safestringlib>)
endif()

if(DW_MEDIA_SDK)
    target_sources(SvtAv1EncApp PRIVATE dw_media.c dw_maps.c dw_tiles.c dw_grain.c)
    set_source_files_properties(dw_tiles.c PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
    target_include_directories(SvtAv1EncApp SYSTEM PRIVATE "${DW_MEDIA_SDK}/include")
    foreach(component avformat avcodec swscale avutil)
        target_link_libraries(SvtAv1EncApp PRIVATE "${DW_MEDIA_SDK}/bin/${component}.lib")
    endforeach()
    foreach(component avformat-63 avcodec-63 swscale-10 avutil-61)
        add_custom_command(TARGET SvtAv1EncApp POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${DW_MEDIA_SDK}/bin/${component}.dll" "$<TARGET_FILE_DIR:SvtAv1EncApp>" VERBATIM)
    endforeach()
endif()

#********** SET COMPILE FLAGS************
# Link the Encoder App
target_link_libraries(SvtAv1EncApp PRIVATE SvtAv1Enc)

install(TARGETS SvtAv1EncApp RUNTIME COMPONENT Runtime DESTINATION ${CMAKE_INSTALL_BINDIR})

# Strip the binary in minimal build for smallest possible size (lossless).
if(MINIMAL_BUILD AND NOT MSVC AND NOT DEFINED ENV{NO_STRIP})
    add_custom_command(TARGET SvtAv1EncApp POST_BUILD
        COMMAND ${CMAKE_STRIP} $<TARGET_FILE:SvtAv1EncApp>
        COMMENT "Stripping SvtAv1EncApp for minimal build")
endif()
