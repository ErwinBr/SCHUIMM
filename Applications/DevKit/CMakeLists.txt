include(FetchContent)
set(wxBUILD_SHARED OFF CACHE BOOL "DevKit wx option")
set(wxBUILD_INSTALL OFF CACHE BOOL "DevKit wx option")
set(wxUSE_PROPGRID ON CACHE BOOL "DevKit room properties")
set(wxUSE_STC ON CACHE BOOL "DevKit source editors")
set(wxUSE_OPENGL ON CACHE BOOL "DevKit wx option")
set(wxUSE_GLCANVAS_EGL OFF CACHE BOOL "DevKit wx option")
set(wxUSE_WEBVIEW OFF CACHE BOOL "DevKit wx option")
set(wxUSE_MEDIACTRL OFF CACHE BOOL "DevKit wx option")
set(wxUSE_LIBSDL OFF CACHE BOOL "Do not use SDL")
set(wxBUILD_SAMPLES OFF CACHE STRING "Skip wx samples")
set(wxBUILD_TESTS OFF CACHE STRING "Skip wx tests")
set(wxUSE_LIBPNG builtin CACHE STRING "DevKit dependency")
set(wxUSE_ZLIB builtin CACHE STRING "DevKit dependency")
FetchContent_Declare(wxWidgets
    URL https://github.com/wxWidgets/wxWidgets/releases/download/v3.2.9/wxWidgets-3.2.9.tar.bz2
    URL_HASH SHA256=fb90f9538bffd6a02edbf80037a0c14c2baf9f509feac8f76ab2a5e4321f112b
    SYSTEM)
FetchContent_MakeAvailable(wxWidgets)

# Bundled Scintilla uses std::fill without including <algorithm>.
if(APPLE AND TARGET wxscintilla)
    target_compile_options(wxscintilla PRIVATE -include algorithm)
endif()
if(UNIX AND TARGET wxzlib)
    target_compile_definitions(wxzlib PRIVATE HAVE_UNISTD_H)
endif()
add_library(devkit_controls STATIC Design.cpp)
target_link_libraries(devkit_controls PUBLIC wx::core wx::base)
schuimm_configure_target(devkit_controls)

add_executable(DevKit WIN32 MACOSX_BUNDLE App.cpp RecordingPreview.cpp DefinitionTools.cpp Canvas.cpp Landscape.cpp Dialogs.cpp Properties.cpp DocumentPage.cpp Composition.cpp RoomTools.cpp Artwork.cpp ToolRow.cpp Fields.cpp ReferenceDialogs.cpp SheetDialogs.cpp SheetPanel.cpp SheetSmoke.cpp Thumbnails.cpp TimelineView.cpp EventStrip.cpp ExposureLane.cpp ArtworkDialog.cpp AnimationDialogs.cpp AnimationPanel.cpp AnimationSmoke.cpp RigDialogs.cpp RigCanvas.cpp RigPanel.cpp RigSmoke.cpp VisualCanvas.cpp VisualPanel.cpp SourceView.cpp Explorers.cpp Declarations.cpp ResourceDesk.cpp BuildDesk.cpp ExportDialog.cpp)
target_link_libraries(DevKit PRIVATE Schuimm::AudioMiniaudio devkit_controls Schuimm::Editor Schuimm::GraphicsOpenGL Schuimm::RoomGraphics Schuimm::ResourceJson wx::propgrid wx::aui wx::stc wx::gl wx::core wx::base)
if(APPLE)
    target_sources(DevKit PRIVATE Mac.mm)
    set_target_properties(DevKit PROPERTIES MACOSX_BUNDLE_GUI_IDENTIFIER org.schuimm.devkit
        MACOSX_BUNDLE_BUNDLE_NAME "SCHUIMM DevKit")
elseif(MSVC)
    target_sources(DevKit PRIVATE DevKit.manifest)
elseif(UNIX)
    find_package(OpenGL REQUIRED)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(DEVKIT_GDK REQUIRED IMPORTED_TARGET gdk-x11-3.0)
    target_link_libraries(DevKit PRIVATE OpenGL::GLX PkgConfig::DEVKIT_GDK)
    # Keep private static dependencies out of the ELF dynamic symbol table.
    # Otherwise GdkPixbuf can resolve part of its system libpng API to our copy.
    target_link_options(DevKit PRIVATE "LINKER:--exclude-libs,ALL")
endif()
schuimm_configure_target(DevKit)
add_executable(DevelopmentPlayer ../GamePlayer/Development.cpp)
target_link_libraries(DevelopmentPlayer PRIVATE schuimm_game_player)
schuimm_configure_target(DevelopmentPlayer)
# Always refresh bundled tools, even if only a tool was relinked.
set(host_tools "$<TARGET_FILE_DIR:DevKit>/Tools")
add_custom_target(DevKitTools
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${host_tools}"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:schuimmc>" "$<TARGET_FILE:DevelopmentPlayer>" "${host_tools}"
    DEPENDS schuimmc DevelopmentPlayer VERBATIM)
add_dependencies(DevKit DevKitTools)
if(SCHUIMM_BUILD_TESTS)
    add_test(NAME DevKit-actor COMMAND DevKit --test-actor
        "${PROJECT_SOURCE_DIR}/Applications/ActorDemo/ActorDemo.schuimm-project.json")
    add_test(NAME DevKit-composition COMMAND DevKit --test-composition
        "${PROJECT_SOURCE_DIR}/Applications/ActorDemo/ActorDemo.schuimm-project.json")
    set_tests_properties(DevKit-actor DevKit-composition PROPERTIES LABELS "integration;devkit" RUN_SERIAL TRUE TIMEOUT 60)
    add_test(NAME DevKit-bundle COMMAND "${CMAKE_COMMAND}"
        "-DAPP=$<TARGET_FILE:DevKit>" "-DROOT=${CMAKE_CURRENT_BINARY_DIR}"
        -P "${PROJECT_SOURCE_DIR}/Tests/Editor/Bundle.cmake")
    add_test(NAME DevKit-build COMMAND DevKit --test-build)
    add_test(NAME DevKit-play-actor COMMAND DevKit --test-play-actor
        "${PROJECT_SOURCE_DIR}/Applications/ActorDemo/ActorDemo.schuimm-project.json")
    set_tests_properties(DevKit-bundle DevKit-build DevKit-play-actor PROPERTIES LABELS "integration;devkit" RUN_SERIAL TRUE TIMEOUT 120)
    set(devkit_modes sheet animation rig design design-failure workspace documents scripts preview failure backend format native context activation device loss appearance)
    if(APPLE)
        list(APPEND devkit_modes dark)
    endif()
    foreach(mode IN LISTS devkit_modes)
        add_test(NAME DevKit-${mode} COMMAND DevKit --test-${mode})
        set_tests_properties(DevKit-${mode} PROPERTIES LABELS "integration;devkit" RUN_SERIAL TRUE TIMEOUT 40)
    endforeach()
endif()

# Packaging is explicit. Developer builds may have only a subset of targets.
if(SCHUIMM_RUNTIMES)
    add_custom_target(DevKitPackages
        COMMAND "${CMAKE_COMMAND}" -E copy_directory "${SCHUIMM_RUNTIMES}" "$<TARGET_FILE_DIR:DevKit>/Runtimes"
        VERBATIM)
    add_dependencies(DevKit DevKitPackages)
    add_executable(CheckRuntimes EXCLUDE_FROM_ALL CheckRuntimes.cpp)
    target_link_libraries(CheckRuntimes PRIVATE Schuimm::Editor)
    schuimm_configure_target(CheckRuntimes)
    add_custom_target(DevKitDistribution
        COMMAND "$<TARGET_FILE:CheckRuntimes>" "${SCHUIMM_RUNTIMES}"
        COMMAND "${CMAKE_COMMAND}" "-DROOT=${PROJECT_SOURCE_DIR}" "-DAPP=$<TARGET_FILE:DevKit>"
            "-DLINKER=${CMAKE_LINKER}" "-DCHECK=$<TARGET_FILE:CheckRuntimes>" "-DWX=${wxWidgets_SOURCE_DIR}" "-DPACKAGES=${SCHUIMM_RUNTIMES}"
            "-DOUT=${CMAKE_BINARY_DIR}/Distribution/$<CONFIG>" "-DCONFIG=$<CONFIG>"
            -P "${PROJECT_SOURCE_DIR}/cmake/Distribution.cmake"
        DEPENDS DevKit CheckRuntimes VERBATIM)
endif()
