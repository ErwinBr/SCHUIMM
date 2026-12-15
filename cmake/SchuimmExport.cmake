# Exporting a game as a branded release (Milestone 5, Phase 4; Documentation/Architecture/Releasing.md).
#
#   schuimm_export_game(TARGET <target> ASSETS <asset root> GAME <game definition>)
#
# reads the game definition's export settings ("export": name, identifier, icon, file) and adds
# <target>: a launcher built from the game player (Applications/GamePlayer) with the game's name,
# identifier and icon, and beside it the game file, in
#
#   <build>/Export/<target>/<config>/
#     Windows   <file>.exe (icon and version information) and <file>.schuimm
#     macOS     <file>.app, with <file>.schuimm and <file>.icns in Contents/Resources
#     Linux     <file>, <file>.schuimm, icons/hicolor/..., <identifier>.desktop.in and
#               install-desktop-entry.sh
#
# Building <target> compiles the game (an incremental cache in the build tree), writes the game
# file only when its bytes change, and writes the icons only when the icon changes, so a
# content-only change leaves the launcher's bytes as they were. The export settings are read
# when CMake configures (and again whenever the game definition changes); schuimmc checks them
# fully when it builds.

function(schuimm_export_escape out kind value)
    if(kind STREQUAL "cpp")
        string(REPLACE "\\" "\\\\" value "${value}")
        string(REPLACE "\"" "\\\"" value "${value}")
    elseif(kind STREQUAL "xml")
        string(REPLACE "&" "&amp;" value "${value}")
        string(REPLACE "<" "&lt;" value "${value}")
        string(REPLACE ">" "&gt;" value "${value}")
    elseif(kind STREQUAL "rc")
        string(REPLACE "\\" "\\\\" value "${value}")
        string(REPLACE "\"" "\"\"" value "${value}")
    elseif(kind STREQUAL "desktop")
        string(REPLACE "\\" "\\\\" value "${value}")
    endif()
    set(${out} "${value}" PARENT_SCOPE)
endfunction()

function(schuimm_export_game)
    cmake_parse_arguments(EXPORT "" "TARGET;ASSETS;GAME" "" ${ARGN})
    foreach(argument TARGET ASSETS GAME)
        if(NOT EXPORT_${argument})
            message(FATAL_ERROR "schuimm_export_game: ${argument} is required")
        endif()
    endforeach()
    set(definition "${EXPORT_ASSETS}/${EXPORT_GAME}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${definition}")
    file(READ "${definition}" json)
    string(JSON settings ERROR_VARIABLE missing GET "${json}" export)
    if(missing)
        message(FATAL_ERROR "${definition}: the game has no export settings (\"export\": name, identifier, icon, file)")
    endif()
    foreach(field name identifier icon file)
        string(JSON value ERROR_VARIABLE missing GET "${settings}" ${field})
        if(missing)
            message(FATAL_ERROR "${definition}: export.${field}: missing required property")
        endif()
        set(export_${field} "${value}")
    endforeach()
    # The checks the paths below rely on; schuimmc checks every field when it builds.
    if(NOT export_file MATCHES "^[A-Za-z0-9][A-Za-z0-9_-]*$")
        message(FATAL_ERROR "${definition}: export.file: expected a file name of letters, digits, '-' and '_', found '${export_file}'")
    endif()
    if(NOT export_identifier MATCHES "^[A-Za-z][A-Za-z0-9-]*(\\.[A-Za-z][A-Za-z0-9-]*)+$")
        message(FATAL_ERROR "${definition}: export.identifier: expected a reverse-DNS identifier, found '${export_identifier}'")
    endif()
    if(NOT export_icon MATCHES "\\.png$")
        message(FATAL_ERROR "${definition}: export.icon: an icon is a PNG image (.png), found '${export_icon}'")
    endif()

    set(target "${EXPORT_TARGET}")
    set(work "${CMAKE_CURRENT_BINARY_DIR}/${target}")
    set(SCHUIMM_EXPORT_GAME_SOURCE "${EXPORT_GAME}")
    set(SCHUIMM_EXPORT_FILE "${export_file}")
    set(SCHUIMM_EXPORT_IDENTIFIER "${export_identifier}")
    set(SCHUIMM_EXPORT_VERSION "${PROJECT_VERSION}")
    string(REPLACE "." "," SCHUIMM_EXPORT_VERSION_COMMAS "${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}.${PROJECT_VERSION_PATCH}.0")
    schuimm_export_escape(SCHUIMM_EXPORT_NAME_CPP cpp "${export_name}")
    schuimm_export_escape(SCHUIMM_EXPORT_GAME_CPP cpp "${EXPORT_GAME}")
    schuimm_export_escape(SCHUIMM_EXPORT_NAME_XML xml "${export_name}")
    schuimm_export_escape(SCHUIMM_EXPORT_NAME_RC rc "${export_name}")
    schuimm_export_escape(SCHUIMM_EXPORT_NAME_DESKTOP desktop "${export_name}")
    set(templates "${PROJECT_SOURCE_DIR}/cmake/Export")

    # The launcher: the game player with the game's identity.
    configure_file("${templates}/LauncherMain.cpp.in" "${work}/LauncherMain.cpp" @ONLY)
    add_executable(${target} "${work}/LauncherMain.cpp")
    target_link_libraries(${target} PRIVATE schuimm_game_player)
    schuimm_configure_target(${target})
    set(release "${CMAKE_BINARY_DIR}/Export/${target}/$<CONFIG>")
    set_target_properties(${target} PROPERTIES OUTPUT_NAME "${export_file}" RUNTIME_OUTPUT_DIRECTORY "${release}")

    # The icons, from the one PNG, written only when they change.
    set(icons "${work}/Icons/$<CONFIG>")
    add_custom_command(
        OUTPUT "${icons}/${export_file}.ico" "${icons}/${export_file}.icns"
        COMMAND "$<TARGET_FILE:schuimmc>" --game "${EXPORT_GAME}" --assets "${EXPORT_ASSETS}" --export-icons "${icons}"
        DEPENDS "${EXPORT_ASSETS}/${export_icon}" "${definition}" schuimmc
        COMMENT "Writing the ${export_name} icons"
        VERBATIM)
    add_custom_target(${target}Icons DEPENDS "${icons}/${export_file}.ico" "${icons}/${export_file}.icns")
    add_dependencies(${target} ${target}Icons)

    # Where the game file goes, and the platform's packaging of the launcher.
    set(extra_commands)
    if(APPLE)
        configure_file("${templates}/Info.plist.in" "${work}/Info.plist" @ONLY)
        set_target_properties(${target} PROPERTIES MACOSX_BUNDLE TRUE MACOSX_BUNDLE_INFO_PLIST "${work}/Info.plist")
        set(resources "$<TARGET_BUNDLE_CONTENT_DIR:${target}>/Resources")
        set(game_file "${resources}/${export_file}.schuimm")
        list(APPEND extra_commands
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${resources}"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${icons}/${export_file}.icns" "${resources}/${export_file}.icns")
    elseif(WIN32)
        # The icon and version information; the GUI subsystem (no console window) with main().
        # The icon path, set before configure_file fills it in; $<CONFIG> stays in it for
        # file(GENERATE), and the backslashes are doubled for the resource compiler's strings.
        set(SCHUIMM_EXPORT_ICO_RC "${icons}/${export_file}.ico")
        string(REPLACE "/" "\\\\" SCHUIMM_EXPORT_ICO_RC "${SCHUIMM_EXPORT_ICO_RC}")
        configure_file("${templates}/Launcher.rc.in" "${work}/Launcher.rc.in" @ONLY)
        file(READ "${work}/Launcher.rc.in" rc)
        file(GENERATE OUTPUT "${work}/Launcher-$<CONFIG>.rc" CONTENT "${rc}")
        target_sources(${target} PRIVATE "${work}/Launcher-$<CONFIG>.rc")
        set_source_files_properties("${work}/Launcher-$<CONFIG>.rc" PROPERTIES
            OBJECT_DEPENDS "${icons}/${export_file}.ico")
        set_target_properties(${target} PROPERTIES WIN32_EXECUTABLE TRUE)
        if(MSVC)
            target_link_options(${target} PRIVATE /ENTRY:mainCRTStartup)
        endif()
        set(game_file "${release}/${export_file}.schuimm")
    else()
        configure_file("${templates}/desktop.in" "${work}/${export_identifier}.desktop.in" @ONLY)
        configure_file("${templates}/install-desktop-entry.sh.in" "${work}/install-desktop-entry.sh" @ONLY
            FILE_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
        set(game_file "${release}/${export_file}.schuimm")
        list(APPEND extra_commands
            COMMAND "${CMAKE_COMMAND}" -E copy_directory "${icons}/hicolor" "${release}/icons/hicolor"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${work}/${export_identifier}.desktop.in"
                    "${work}/install-desktop-entry.sh" "${release}")
    endif()

    # The game file: the game compiled through its own cache, published as one file. Runs on
    # every build (an unchanged game converts nothing and leaves the file alone).
    add_custom_target(${target}Game
        COMMAND "$<TARGET_FILE:schuimmc>" --game "${EXPORT_GAME}" --assets "${EXPORT_ASSETS}"
                --compiled-assets "${work}/Cache/$<CONFIG>" --archive "${game_file}"
        ${extra_commands}
        DEPENDS schuimmc
        COMMENT "Compiling the ${export_name} game file"
        VERBATIM)
    add_dependencies(${target}Game ${target}Icons)
    add_dependencies(${target} ${target}Game)
endfunction()
