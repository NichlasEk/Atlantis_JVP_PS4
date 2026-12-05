cmake_minimum_required(VERSION 3.20)
project(atlantis_recomp C)
find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
set(gen "${CMAKE_CURRENT_BINARY_DIR}/generated" CACHE PATH "Directory for generated Atlantis C and module images")
set(game "${CMAKE_CURRENT_SOURCE_DIR}/data/installed/Atlantis")
set(chunks)
foreach(i RANGE 0 63)
    if(i LESS 10)
        set(i "0${i}")
    endif()
    list(APPEND chunks "${gen}/chunk_${i}.c")
endforeach()
add_custom_command(
    OUTPUT ${chunks} "${gen}/dispatch.c" "${gen}/funcs.h" "${gen}/profile.h"
           "${gen}/lithtech.exe.img" "${gen}/client.dll.img" "${gen}/cshell.dll.img" "${gen}/object.lto.img"
           "${gen}/d3d.ren.img" "${gen}/server.dll.img" "${gen}/ltmsg.dll.img" "${gen}/CRes.dll.img" "${gen}/SRes.dll.img" "${gen}/clientfx.fxd.img"
    COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tools/build_profile.py" "${gen}"
    DEPENDS tools/build_profile.py recompiler/lift_x86.py recompiler/x86_decode.py
            "${game}/lithtech.exe" "${game}/myproj/client.dll"
            "${game}/myproj/cshell.dll" "${game}/myproj/object.lto"
            "${game}/d3d.ren" "${game}/server.dll" "${game}/ltmsg.dll" "${game}/myproj/CRes.dll" "${game}/myproj/SRes.dll" "${game}/myproj/clientfx.fxd"
    VERBATIM)
set(runtime_sources runtime/host.c runtime/profile_ini.c runtime/bink.c runtime/heap.c runtime/win32.c runtime/platform.c runtime/resource.c runtime/files.c runtime/threads.c runtime/gdi.c runtime/miles.c runtime/cdaudio.c runtime/input.c runtime/draw.c runtime/dxt.c runtime/hal_sdl_gl.c)
if(CMAKE_CROSSCOMPILING AND CMAKE_SYSTEM_NAME STREQUAL "Generic" AND OPENORBIS)
    add_library(atlantis-ps4-core STATIC ${chunks} "${gen}/dispatch.c")
    target_include_directories(atlantis-ps4-core PRIVATE runtime "${gen}")
    include(ps4/game.cmake)
    return()
endif()
find_package(SDL2 REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET libavformat libavcodec libavutil libswscale libswresample)
add_executable(atlantis-host ${runtime_sources} ${chunks} "${gen}/dispatch.c" "${gen}/profile.h")
set_source_files_properties(runtime/cdaudio.c PROPERTIES COMPILE_DEFINITIONS "MEDIA_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/data\"")
set_source_files_properties(runtime/files.c PROPERTIES COMPILE_DEFINITIONS "GAME_ROOT=\"${CMAKE_CURRENT_SOURCE_DIR}/data/play\"")
target_include_directories(atlantis-host PRIVATE runtime "${gen}")
target_compile_definitions(atlantis-host PRIVATE IMAGE_DIR="${gen}/")
target_compile_features(atlantis-host PRIVATE c_std_99)
target_link_libraries(atlantis-host PRIVATE m GL cairo fontconfig SDL2::SDL2 PkgConfig::FFMPEG)
enable_testing()
add_test(NAME shell-abi COMMAND atlantis-host --shell-test)
add_test(NAME module-lifetime COMMAND atlantis-host --module-test)

add_executable(bink-playback-test tests/bink_playback.c runtime/bink.c runtime/heap.c runtime/files.c)
target_include_directories(bink-playback-test PRIVATE runtime)
target_link_libraries(bink-playback-test PRIVATE PkgConfig::FFMPEG m)
foreach(clip IN ITEMS DI_Logo AtlantisIntro "atlantis trailer" credit_list)
    string(REPLACE " " "-" test_name "${clip}")
    add_test(NAME "bink-${test_name}" COMMAND bink-playback-test "${clip}.bik")
endforeach()

add_executable(profile-ini-test tests/profile_ini_test.c runtime/profile_ini.c)
target_include_directories(profile-ini-test PRIVATE runtime)
add_test(NAME save-index COMMAND profile-ini-test)

add_executable(dxt-test tests/dxt_test.c runtime/dxt.c)
target_include_directories(dxt-test PRIVATE runtime)
add_test(NAME dxt-textures COMMAND dxt-test)
