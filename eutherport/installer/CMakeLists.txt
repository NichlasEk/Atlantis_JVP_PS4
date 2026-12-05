cmake_minimum_required(VERSION 3.20)
project(AtlantisEutherPort LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(ORBIS_PROVISIONER_BUILD_TESTS OFF CACHE BOOL "")
set(ORBIS_PROVISIONER_BUILD_HARNESS OFF CACHE BOOL "")

add_subdirectory("${EUTHERPORT_ROOT}" provisioner EXCLUDE_FROM_ALL)

# Use the upstream presentation and font code with Atlantis's own scene.
set(renderer "${EUTHERPORT_ROOT}/src/cracktro_ui.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${renderer}")
file(READ "${renderer}" renderer_source)
string(FIND "${renderer_source}" "void CracktroUi::DrawFrameToBuffer(" first)
string(FIND "${renderer_source}" "bool CracktroUi::RenderFrame(" last)
if(first LESS 0 OR last LESS_EQUAL first)
    message(FATAL_ERROR "Unsupported EutherPort framebuffer renderer")
endif()
string(SUBSTRING "${renderer_source}" 0 ${first} before_scene)
string(SUBSTRING "${renderer_source}" ${last} -1 after_scene)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/tv.cpp"
     "${before_scene}#include \"sea.inc\"\n${after_scene}")

add_executable(atlantis_installer
    "${CMAKE_CURRENT_BINARY_DIR}/tv.cpp"
    main.cpp
    game_package.cpp
    "${EUTHERPORT_ROOT}/worms/mdns.cpp"
)
target_include_directories(atlantis_installer PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${EUTHERPORT_ROOT}/src"
    "${EUTHERPORT_ROOT}/worms"
)
target_compile_options(atlantis_installer PRIVATE -maes -msse4.1)
target_link_libraries(atlantis_installer PRIVATE OrbisRecompProvisioner)

if(ORBIS)
    target_link_libraries(atlantis_installer PRIVATE SceSystemService --gc-sections)
    orbis_add_eboot(atlantis_installer "${CMAKE_BINARY_DIR}/app")
endif()
