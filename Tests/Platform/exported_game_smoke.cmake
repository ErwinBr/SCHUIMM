# The exported game (schuimm_export_game; Releasing.md) as a player gets it: the release folder
# copied to a folder of its own (whose name has a space), the launcher started without a game
# argument, finding its game file beside itself (in the bundle on macOS). Then the launch errors:
# a damaged and a missing game file stop the launcher with exit code 1 and the reason in its log.
# On Linux the desktop entry script installs an entry whose Exec names the moved launcher.
#
# -DRELEASE=<the release folder> -DLAUNCHER=<the launcher, inside RELEASE> -DWORK=<scratch>
#   -DIDENTIFIER=<application identifier> -DFILE=<game file base name>

foreach(variable RELEASE LAUNCHER WORK IDENTIFIER FILE)
    if(NOT DEFINED ${variable})
        message(FATAL_ERROR "exported_game_smoke.cmake needs -D${variable}=...")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK}")
set(moved "${WORK}/Moved Release")
file(MAKE_DIRECTORY "${moved}")
file(COPY "${RELEASE}/" DESTINATION "${moved}")
file(RELATIVE_PATH relative "${RELEASE}" "${LAUNCHER}")
set(launcher "${moved}/${relative}")
if(APPLE)
    set(game_file "${moved}/${FILE}.app/Contents/Resources/${FILE}.schuimm")
    set(log "${WORK}/home/Library/Application Support/${IDENTIFIER}/Launcher.log")
else()
    set(game_file "${moved}/${FILE}.schuimm")
    set(log "${WORK}/data/${IDENTIFIER}/Launcher.log")
    if(WIN32)
        # Windows takes the folder from the user's profile, not from the environment set below.
        file(TO_CMAKE_PATH "$ENV{LOCALAPPDATA}/${IDENTIFIER}/Launcher.log" log)
    endif()
endif()
if(NOT EXISTS "${game_file}")
    message(FATAL_ERROR "the release has no game file at ${game_file}")
endif()
# The launcher's user data (its log, the default saves) goes to the scratch folder.
set(environment HOME=${WORK}/home XDG_DATA_HOME=${WORK}/data)

function(launch expected_code output)
    execute_process(COMMAND "${CMAKE_COMMAND}" -E env ${environment}
                            "${launcher}" --frames 120 --no-audio --no-error-dialog --save-dir "${WORK}/Saves"
                    RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 60)
    if(NOT code EQUAL expected_code)
        message(FATAL_ERROR "the launcher exited with ${code}, expected ${expected_code}:\n${out}\n${err}")
    endif()
    set(${output} "${out}${err}" PARENT_SCOPE)
endfunction()

launch(0 started)
if(NOT started MATCHES "Game file: ${game_file}")
    message(FATAL_ERROR "the launcher did not run its own game file:\n${started}")
endif()
message(STATUS "the moved release ran its game file without arguments")

file(RENAME "${game_file}" "${WORK}/good.schuimm")
file(WRITE "${game_file}" "not a game")
launch(1 damaged)
file(READ "${log}" logged)
if(NOT logged MATCHES "The game file could not be opened: InvalidData: game file '[^']*': not a SCHUIMM game archive")
    message(FATAL_ERROR "the launch log does not name the damaged game file:\n${logged}")
endif()
file(REMOVE "${game_file}")
launch(1 missing)
file(READ "${log}" logged)
if(NOT logged MATCHES "The game file could not be opened: NotFound")
    message(FATAL_ERROR "the launch log does not report the missing game file:\n${logged}")
endif()
message(STATUS "a damaged and a missing game file stop the launch with the reason in ${log}")
file(RENAME "${WORK}/good.schuimm" "${game_file}")

if(NOT APPLE AND NOT WIN32)
    execute_process(COMMAND "${CMAKE_COMMAND}" -E env ${environment} sh "${moved}/install-desktop-entry.sh"
                    RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT code EQUAL 0)
        message(FATAL_ERROR "install-desktop-entry.sh failed:\n${out}\n${err}")
    endif()
    set(entry "${WORK}/data/applications/${IDENTIFIER}.desktop")
    file(READ "${entry}" desktop)
    if(NOT desktop MATCHES "\nExec=\"${moved}/${FILE}\"\n" OR NOT desktop MATCHES "\nIcon=${IDENTIFIER}\n"
       OR NOT desktop MATCHES "\nStartupWMClass=${IDENTIFIER}\n")
        message(FATAL_ERROR "unexpected desktop entry:\n${desktop}")
    endif()
    if(NOT EXISTS "${WORK}/data/icons/hicolor/256x256/apps/${IDENTIFIER}.png")
        message(FATAL_ERROR "install-desktop-entry.sh installed no icons")
    endif()
    find_program(validate desktop-file-validate)
    if(validate)
        execute_process(COMMAND "${validate}" "${entry}" RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err)
        if(NOT code EQUAL 0)
            message(FATAL_ERROR "desktop-file-validate: ${out}${err}")
        endif()
        message(STATUS "desktop-file-validate accepts the entry")
    endif()
    message(STATUS "the desktop entry names the moved launcher: ${entry}")
endif()
