# The game build's compiled resources through schuimmc (CompiledAssets.h): a first build into an
# empty cache converts every spritesheet, animation resource, rig, keyframe clip, room, interface,
# actor, item and the game definition, a repeat build converts none, and a second clean cache gets
# byte-identical outputs: the two published Output directories hold the same files (compiled
# resources, the runtime manifest ActorDemo.manifestb, the program and the media) with the same
# bytes, and a repeat build leaves the output alone. Run with
# -DSCHUIMMC=<schuimmc> -DASSETS=<asset root> -DWORK=<scratch>.
file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")

function(compile_game cache out)
    execute_process(COMMAND "${SCHUIMMC}" --game ActorDemo.game.json --assets "${ASSETS}" --compiled-assets "${cache}"
                    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "schuimmc failed (${result}):\n${output}${errors}")
    endif()
    message(STATUS "${output}")
    set(${out} "${output}" PARENT_SCOPE)
endfunction()

compile_game("${WORK}/A" first)
if(NOT first MATCHES "compiled resources: ([1-9][0-9]*) converted, 0 reused")
    message(FATAL_ERROR "the first build converted nothing: ${first}")
endif()
set(resource_count "${CMAKE_MATCH_1}")
if(NOT first MATCHES "published ([1-9][0-9]*) files, ([1-9][0-9]*) changed, 0 removed")
    message(FATAL_ERROR "the first build published nothing: ${first}")
endif()
set(published_count "${CMAKE_MATCH_1}")
if(NOT CMAKE_MATCH_2 EQUAL published_count)
    message(FATAL_ERROR "the first build did not write every file: ${first}")
endif()
compile_game("${WORK}/A" second)
if(NOT second MATCHES "compiled resources: 0 converted, ${resource_count} reused")
    message(FATAL_ERROR "the repeat build converted resources: ${second}")
endif()
if(NOT second MATCHES "output up to date: ${published_count} files")
    message(FATAL_ERROR "the repeat build published again: ${second}")
endif()
if(NOT second MATCHES "runtime manifest: [1-9][0-9]* files, 5 rooms")
    message(FATAL_ERROR "no runtime manifest reported: ${second}")
endif()
compile_game("${WORK}/B" clean)

file(GLOB_RECURSE outputs RELATIVE "${WORK}/A/Output" "${WORK}/A/Output/*.clipb" "${WORK}/A/Output/*.roomb"
     "${WORK}/A/Output/*.interfaceb" "${WORK}/A/Output/*.spritesb" "${WORK}/A/Output/*.rigb"
     "${WORK}/A/Output/*.animb" "${WORK}/A/Output/*.actorb" "${WORK}/A/Output/*.itemb"
     "${WORK}/A/Output/*.gameb")
list(LENGTH outputs count)
if(NOT count EQUAL resource_count)
    message(FATAL_ERROR "expected ${resource_count} outputs, found ${count}")
endif()
foreach(kind clipb roomb interfaceb spritesb rigb animb actorb itemb gameb)
    file(GLOB_RECURSE of_kind "${WORK}/A/Output/*.${kind}")
    if(NOT of_kind)
        message(FATAL_ERROR "no *.${kind} outputs")
    endif()
endforeach()
file(GLOB_RECURSE everything RELATIVE "${WORK}/A/Output" "${WORK}/A/Output/*")
file(GLOB_RECURSE everything_clean RELATIVE "${WORK}/B/Output" "${WORK}/B/Output/*")
list(SORT everything)
list(SORT everything_clean)
if(NOT everything STREQUAL everything_clean)
    message(FATAL_ERROR "the clean and incremental outputs hold different files")
endif()
list(LENGTH everything total)
if(NOT total EQUAL published_count)
    message(FATAL_ERROR "expected ${published_count} files in the output, found ${total}")
endif()
foreach(output IN LISTS everything)
    file(SHA256 "${WORK}/A/Output/${output}" incremental)
    file(SHA256 "${WORK}/B/Output/${output}" fresh)
    if(NOT incremental STREQUAL fresh)
        message(FATAL_ERROR "${output} differs between the two builds")
    endif()
endforeach()
message(STATUS "${total} published files (${count} compiled resources): repeat build converted and published "
               "nothing, clean and incremental outputs identical")
