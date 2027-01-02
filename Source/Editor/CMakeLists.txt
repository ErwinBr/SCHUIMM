add_library(schuimm_editor STATIC Definitions.cpp Sheets.cpp Artwork.cpp Animations.cpp Rigs.cpp RigClips.cpp ClipEvents.cpp Timeline.cpp Playback.cpp Thumbnail.cpp Values.cpp References.cpp InterfacePreview.cpp Geometry.cpp Environment.cpp Composition.cpp Preview.cpp Visual.cpp Process.cpp Events.cpp Build.cpp Script.cpp Project.cpp Preferences.cpp Authoring.cpp Validation.cpp Inventory.cpp Documents.cpp Transactions.cpp)
add_library(Schuimm::Editor ALIAS schuimm_editor)
target_link_libraries(schuimm_editor PUBLIC Schuimm::FileSystem PRIVATE Schuimm::Graphics Schuimm::Room Schuimm::ScriptCompiler Schuimm::ScriptLexer Schuimm::AdventureApi Schuimm::GameResource Schuimm::ResourceJson)
schuimm_configure_target(schuimm_editor)

file(READ "${PROJECT_SOURCE_DIR}/cmake/Export/Info.plist.in" PLIST)
file(READ "${PROJECT_SOURCE_DIR}/cmake/Export/desktop.in" DESKTOP)
file(READ "${PROJECT_SOURCE_DIR}/cmake/Export/install-desktop-entry.sh.in" INSTALL_SCRIPT)
configure_file(ReleaseTemplates.h.in ReleaseTemplates.h @ONLY)
target_sources(schuimm_editor PRIVATE Brand.cpp Export.cpp Starter.cpp)
target_include_directories(schuimm_editor PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(schuimm_editor PRIVATE SCHUIMM_PROVENANCE="${SCHUIMM_PROVENANCE}" SCHUIMM_COMPAT="${SCHUIMM_COMPAT}" SCHUIMM_VERSION="${PROJECT_VERSION}"
    "SCHUIMM_VERSION_MS=(${PROJECT_VERSION_MAJOR}u*65536u+${PROJECT_VERSION_MINOR}u)"
    "SCHUIMM_VERSION_LS=(${PROJECT_VERSION_PATCH}u*65536u)")
