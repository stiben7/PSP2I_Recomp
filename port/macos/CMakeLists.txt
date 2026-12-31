cmake_minimum_required(VERSION 3.22)
project(psp2i_macos C CXX)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(PORT ${CMAKE_CURRENT_SOURCE_DIR}/..)
find_package(SDL3 CONFIG REQUIRED)
find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_subdirectory(${PORT}/../psprecomp psprecomp EXCLUDE_FROM_ALL)
add_subdirectory(${PORT}/../psp2i_atrac atrac_dll)
if(NOT EXISTS ${PORT}/gen/recomp_funcs.c)
    message(FATAL_ERROR "Generate port/gen from EBOOT.BIN with allegrexrecomp first")
endif()
set(SPLIT_DIR ${CMAKE_BINARY_DIR}/gen_split)
execute_process(COMMAND ${Python3_EXECUTABLE} ${PORT}/android/split_gen.py
    ${PORT}/gen/recomp_funcs.c ${SPLIT_DIR} 24 RESULT_VARIABLE split_rc)
if(NOT split_rc EQUAL 0)
    message(FATAL_ERROR "Could not split generated game code")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${PORT}/gen/recomp_funcs.c)
file(GLOB GEN_PARTS ${SPLIT_DIR}/recomp_part_*.c)
set_source_files_properties(${GEN_PARTS} PROPERTIES COMPILE_OPTIONS "-O1;-g0")
add_executable(psp2i ${PORT}/host/sdl_main.c ${PORT}/host/gl_ge.c ${PORT}/host/texpack.c
    ${PORT}/host/gl_load.c ${PORT}/host/atrac_at3.c ${PORT}/host/psu_music.c ${PORT}/host/psu_song.c ${PORT}/host/psu_sfx.c ${PORT}/host/enemy_pitch.c ${PORT}/host/psu_import.c ${PORT}/host/psu_archive.c ${PORT}/host/camera.c
    ${PORT}/host/framerate.c ${PORT}/host/menu.c ${PORT}/host/hitch.c ${PORT}/host/bglog.c ${PORT}/host/texfetch.c
    ${PORT}/host/compose.c ${PORT}/host/extram.c ${PORT}/host/pool.c ${PORT}/host/cheats.c ${PORT}/host/mods.c ${PORT}/host/mods_builtin.c
    ${PORT}/host/font_hd.c ${PORT}/host/textlog.c ${PORT}/host/dlc_text.c ${PORT}/host/pa_colour.c ${PORT}/host/terrain.c
    ${PORT}/host/extra_pa.c ${PORT}/host/eyepatch.c ${PORT}/host/race_mod.c ${PORT}/host/name_mod.c ${PORT}/host/tint_mod.c ${PORT}/host/target_lock.c
   
    ${PORT}/../psprecomp/tools/allegrexrecomp/decode.c
    ${PORT}/host/ui_android.c
    ${PORT}/host/perf_desktop.c
    ${PORT}/host/multi.c ${PORT}/host/adhoc_link.c ${PORT}/host/join_prompt.c ${PORT}/host/game_kb.c ${PORT}/host/buttons.c ${PORT}/host/savekeys.c ${PORT}/net/crypto.c
    ${GEN_PARTS} ${PORT}/gen/recomp_imports.c)
target_include_directories(psp2i PRIVATE ${PORT}/host ${PORT}/net ${PORT}/gen ${SPLIT_DIR})
set_source_files_properties(${PORT}/host/cheats.c PROPERTIES INCLUDE_DIRECTORIES ${PORT}/../psprecomp/tools/allegrexrecomp)
target_link_libraries(psp2i PRIVATE psprecomp SDL3::SDL3)
if(TARGET psp2i_atrac)
    add_dependencies(psp2i psp2i_atrac)
    add_custom_command(TARGET psp2i POST_BUILD COMMAND ${CMAKE_COMMAND} -E
        copy_if_different $<TARGET_FILE:psp2i_atrac> $<TARGET_FILE_DIR:psp2i>)
endif()

option(PSP2I_LIBAV "Decode movie video with FFmpeg" ON)
if(PSP2I_LIBAV)
    find_path(AVCODEC_INCLUDE_DIR libavcodec/avcodec.h REQUIRED)
    find_library(AVCODEC_LIBRARY avcodec REQUIRED)
    find_library(AVUTIL_LIBRARY avutil REQUIRED)
    find_library(SWSCALE_LIBRARY swscale REQUIRED)
    add_library(psp2i_video STATIC ${PORT}/host/h264_libav.c)
    target_include_directories(psp2i_video PRIVATE ${AVCODEC_INCLUDE_DIR}
        ${PORT}/../psprecomp/include PUBLIC ${PORT}/host)
    target_link_libraries(psp2i_video PUBLIC ${AVCODEC_LIBRARY} ${AVUTIL_LIBRARY} ${SWSCALE_LIBRARY})
    target_compile_definitions(psp2i PRIVATE PSP2I_LIBAV)
    target_link_libraries(psp2i PRIVATE psp2i_video)
endif()
if(PSP2I_LIBAV)
    add_executable(video_decode EXCLUDE_FROM_ALL ${PORT}/tests/video_decode.c)
    target_include_directories(video_decode PRIVATE ${AVCODEC_INCLUDE_DIR} ${PORT}/../psprecomp/include)
    target_link_libraries(video_decode PRIVATE psp2i_video)
endif()

# the save-data keys, when this copy of the source has them: saves from PPSSPP and a PSP then open without a keys file
if(EXISTS ${PORT}/host/savekeys_builtin.c)
    target_sources(psp2i PRIVATE ${PORT}/host/savekeys_builtin.c)
    target_compile_definitions(psp2i PRIVATE PSP2I_BUILTIN_KEYS=1)
endif()
