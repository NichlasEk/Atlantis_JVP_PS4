set(PACBREW "/opt/pacbrew/ps4/openorbis/usr" CACHE PATH "Target FFmpeg, FreeType and SDL2")
set(mesa "${CMAKE_CURRENT_BINARY_DIR}/deps/Mesa-6.5.3")
add_custom_command(OUTPUT "${mesa}/lib/libOSMesa.a"
    COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/ps4/build-mesa.sh" "${CMAKE_CURRENT_BINARY_DIR}/deps"
    DEPENDS ps4/build-mesa.sh ps4/mesa-rgba-filter.patch VERBATIM)
add_custom_target(ps4-mesa DEPENDS "${mesa}/lib/libOSMesa.a")
set(ps4_sdl "${CMAKE_CURRENT_BINARY_DIR}/deps/libSDL2-atlantis.a")
add_custom_command(OUTPUT "${ps4_sdl}"
    COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/ps4/build-sdl-audio.sh" "${CMAKE_CURRENT_BINARY_DIR}/deps"
    DEPENDS ps4/sdl-video.patch ps4/build-sdl-audio.sh "${OPENORBIS}/lib/libSDL2.a" VERBATIM)
add_custom_target(ps4-sdl DEPENDS "${ps4_sdl}")
set(CMAKE_ASM_COMPILER clang)
set(CMAKE_ASM_COMPILER_TARGET x86_64-pc-freebsd12-elf)
enable_language(ASM)
add_executable(atlantis-ps4 ${runtime_sources} ps4/context.S ps4/pad.c ps4/storage.c ps4/sdl_rwops.c ps4/sdl_semaphore.c)
# DirectDraw's pixel conversion, blits and 2->3 upscaling run on the Jaguar CPU.
set_source_files_properties(runtime/draw.c runtime/hal_sdl_gl.c PROPERTIES COMPILE_OPTIONS "-O3;-march=btver2")
add_dependencies(atlantis-ps4 ps4-mesa ps4-sdl atlantis-ps4-core)
target_include_directories(atlantis-ps4 PRIVATE runtime ps4 "${gen}" "${mesa}/include"
    "${PACBREW}/include" "${PACBREW}/include/SDL2")
target_compile_definitions(atlantis-ps4 PRIVATE SDL_BYTEORDER=1234 GAME_ROOT="/data/AtlantisJVP")
file(READ "${OPENORBIS}/link.x" link_script)
string(REPLACE "*(.data)" "*(.data .data.*)" link_script "${link_script}")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/link.x" "${link_script}")
set(CMAKE_C_LINK_EXECUTABLE "ld.lld --wrap=fprintf --error-limit=0 -m elf_x86_64 -pie -z max-page-size=0x4000 -T ${CMAKE_CURRENT_BINARY_DIR}/link.x --eh-frame-hdr -L${PACBREW}/lib -L${OPENORBIS}/lib ${OPENORBIS}/lib/crt1.o <OBJECTS> -o <TARGET> --start-group <LINK_LIBRARIES> --end-group")
target_link_libraries(atlantis-ps4 PRIVATE atlantis-ps4-core "${mesa}/lib/libOSMesa.a"
    avformat avcodec swscale swresample avutil SDL2_ttf freetype "${ps4_sdl}" png bz2 z
    m c c++ c++abi unwind kernel ScePosix SceVideoOut SceAudioOut SceUserService ScePad
    SceNet SceSysmodule SceSystemService SceFios2 clang_rt.builtins-x86_64)
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/eboot.bin"
    COMMAND ${CMAKE_COMMAND} -E env "OO_PS4_TOOLCHAIN=${OPENORBIS}" "${OPENORBIS}/bin/linux/create-fself" -in "$<TARGET_FILE:atlantis-ps4>"
        -out "${CMAKE_CURRENT_BINARY_DIR}/atlantis.oelf" -eboot "${CMAKE_CURRENT_BINARY_DIR}/eboot.bin"
        --paid 0x3800000000000011
    DEPENDS atlantis-ps4 VERBATIM)
add_custom_target(ps4-eboot ALL DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/eboot.bin")
