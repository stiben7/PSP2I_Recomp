
cmake_minimum_required(VERSION 3.22)
project(psp2i_android C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(PORT ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(PSPRECOMP_DIR ${PORT}/../psprecomp)
if(NOT SDL_DIR OR NOT EXISTS ${SDL_DIR}/CMakeLists.txt)
    message(FATAL_ERROR "SDL_DIR must point at SDL3's source (app/build.gradle fetches it)")
endif()

add_subdirectory(${SDL_DIR} SDL EXCLUDE_FROM_ALL)
add_subdirectory(${PSPRECOMP_DIR} psprecomp EXCLUDE_FROM_ALL)
add_subdirectory(${PORT}/../psp2i_atrac atrac_dll)

if(EXISTS ${PORT}/gen/recomp_funcs.c)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    set(SPLIT_DIR ${CMAKE_BINARY_DIR}/gen_split)
    execute_process(COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/split_gen.py
                            ${PORT}/gen/recomp_funcs.c ${SPLIT_DIR} 24
                    RESULT_VARIABLE split_rc)
    if(NOT split_rc EQUAL 0)
        message(FATAL_ERROR "split_gen.py could not split port/gen/recomp_funcs.c")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${PORT}/gen/recomp_funcs.c
                 ${CMAKE_CURRENT_SOURCE_DIR}/split_gen.py ${CMAKE_CURRENT_SOURCE_DIR}/cheat_funcs.txt ${PORT}/fixes.txt ${PORT}/switches.txt)
    file(GLOB GEN_PARTS ${SPLIT_DIR}/recomp_part_*.c)
    set(GAME_SOURCES ${GEN_PARTS} ${PORT}/gen/recomp_imports.c)
    set_source_files_properties(${GEN_PARTS} PROPERTIES COMPILE_OPTIONS "-O2;-g0")
    set(HAVE_GAME_CODE ON)
    message(STATUS "PSP2i: building with the game code in port/gen")
else()
    set(GAME_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/gen_stub.c)
    set(HAVE_GAME_CODE OFF)
    message(STATUS "PSP2i: no port/gen; the app will build but cannot start the game")
endif()

add_library(main SHARED
    ${PORT}/host/sdl_main.c
    ${PORT}/host/gl_ge.c
    ${PORT}/host/gl_load.c
    ${PORT}/host/atrac_at3.c
    ${PORT}/host/psu_music.c
    ${PORT}/host/psu_song.c
    ${PORT}/host/psu_sfx.c ${PORT}/host/enemy_pitch.c ${PORT}/host/psu_import.c ${PORT}/host/psu_archive.c
    ${PORT}/host/camera.c
    ${PORT}/host/framerate.c
    ${PORT}/host/menu.c
    ${PORT}/host/multi.c
    ${PORT}/host/adhoc_link.c
    ${PORT}/host/join_prompt.c
    ${PORT}/host/game_kb.c ${PORT}/host/buttons.c ${PORT}/host/menu_sounds.c
    ${PORT}/host/savekeys.c
    ${PORT}/net/crypto.c
    ${PORT}/host/ui_android.c
    ${PORT}/host/perf_android.c
    ${PORT}/host/texpack.c
    ${PORT}/host/texfetch.c
    ${PORT}/host/hitch.c
    ${PORT}/host/bglog.c
    ${PORT}/host/compose.c ${PORT}/host/extram.c ${PORT}/host/pool.c
    ${PORT}/host/cheats.c
    ${PORT}/host/mods.c
    ${PORT}/host/mods_builtin.c
    ${PSPRECOMP_DIR}/tools/allegrexrecomp/decode.c
    ${PORT}/host/movie_hd.c
    ${PORT}/host/font_hd.c
    ${PORT}/host/textlog.c
    ${PORT}/host/dlc_text.c
    ${PORT}/host/pa_colour.c ${PORT}/host/terrain.c
    ${PORT}/host/parec.c
    ${PORT}/host/extra_pa.c
    ${PORT}/host/eyepatch.c
    ${PORT}/host/race_mod.c ${PORT}/host/name_mod.c ${PORT}/host/tint_mod.c
    ${PORT}/host/target_lock.c
    ${PORT}/host/h264_mediacodec.c
    ${GAME_SOURCES})
target_include_directories(main PRIVATE ${PORT}/host ${PORT}/net ${PORT}/gen ${CMAKE_BINARY_DIR}/gen_split
                           ${PSPRECOMP_DIR}/tools/allegrexrecomp)
target_compile_definitions(main PRIVATE PSP2I_GLES)
option(PSP2I_PAREC "Photon Art input recorder (diagnostic, slower)" OFF)
if(PSP2I_PAREC)
    target_compile_definitions(main PRIVATE PSP2I_TRACE_ENTER PSP2I_PAREC)
endif()
if(NOT HAVE_GAME_CODE)
    target_compile_definitions(main PRIVATE PSP2I_NO_GAME_CODE)
endif()
# calls inside the library go straight to the function instead of through its import table
target_link_options(main PRIVATE -Wl,-Bsymbolic)
target_link_libraries(main PRIVATE psprecomp SDL3::SDL3 android log m dl mediandk)

# the save-data keys, when this copy of the source has them: saves from PPSSPP and a PSP then open without a keys file
if(EXISTS ${PORT}/host/savekeys_builtin.c)
    target_sources(main PRIVATE ${PORT}/host/savekeys_builtin.c)
    target_compile_definitions(main PRIVATE PSP2I_BUILTIN_KEYS=1)
endif()
