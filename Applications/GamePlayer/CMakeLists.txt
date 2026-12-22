# The game player (GamePlayer.h): the launcher library every exported game links
# (cmake/SchuimmExport.cmake, schuimm_export_game). Its own executable is the exported game's.
add_library(schuimm_game_player STATIC GamePlayer.cpp)
target_include_directories(schuimm_game_player PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(schuimm_game_player PUBLIC
    Schuimm::Application
    Schuimm::GraphicsOpenGL
    Schuimm::Platform
    Schuimm::Adventure
    Schuimm::AudioMiniaudio
    Schuimm::RoomGraphics)
schuimm_configure_target(schuimm_game_player)

add_executable(ReleasePlayer Release.cpp)
target_link_libraries(ReleasePlayer PRIVATE schuimm_game_player)
schuimm_configure_target(ReleasePlayer)
if(WIN32)
    set(platform Windows-x64)
    set(minimum "7")
    set_target_properties(ReleasePlayer PROPERTIES WIN32_EXECUTABLE TRUE)
    target_link_options(ReleasePlayer PRIVATE /ENTRY:wmainCRTStartup /INCREMENTAL:NO)
    # Private, fixed-size slots. The exporter only writes these leaf resources.
    add_executable(BrandSlots Slots.cpp)
    target_compile_definitions(BrandSlots PRIVATE _CRT_SECURE_NO_WARNINGS)
    add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/Brand.res"
        COMMAND BrandSlots DEPENDS BrandSlots VERBATIM)
    set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/Brand.res" PROPERTIES GENERATED TRUE EXTERNAL_OBJECT TRUE)
    target_sources(ReleasePlayer PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/Brand.res")
elseif(APPLE)
    if(CMAKE_OSX_ARCHITECTURES STREQUAL "x86_64" OR (NOT CMAKE_OSX_ARCHITECTURES AND CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64"))
        set(platform macOS-x64)
        set(minimum "10.13")
    else()
        set(platform macOS-arm64)
        set(minimum "11.0")
    endif()
else()
    set(platform Linux-x64)
    set(minimum "Linux X11, glibc 2.38, GLIBCXX 3.4.31, CXXABI 1.3.15")
endif()
add_custom_target(RuntimePackage
    COMMAND "${CMAKE_COMMAND}" "-DROOT=${PROJECT_SOURCE_DIR}" "-DPLAYER=$<TARGET_FILE:ReleasePlayer>"
        "-DOUT=${CMAKE_BINARY_DIR}/Runtimes/${platform}" "-DTARGET_ID=${platform}"
        "-DMINIMUM=${minimum}" "-DVERSION=${PROJECT_VERSION}" "-DCOMPAT=${SCHUIMM_COMPAT}"
        "-DPROVENANCE=${SCHUIMM_PROVENANCE}" "-DTOOLCHAIN=${CMAKE_CXX_COMPILER_ID}-${CMAKE_CXX_COMPILER_VERSION}"
        "-DCONFIG=$<CONFIG>" "-DLINKER=${CMAKE_LINKER}"
        -P "${PROJECT_SOURCE_DIR}/cmake/PackageRuntime.cmake"
    DEPENDS ReleasePlayer VERBATIM)
