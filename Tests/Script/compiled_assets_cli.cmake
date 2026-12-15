# The game build's compiled resources through schuimmc (CompiledAssets.h): a first build into an
# empty cache converts every spritesheet, animation resource, rig, keyframe clip, room, interface,
# actor, item and the game definition, a repeat build converts none, and a second clean cache gets
# byte-identical outputs, the runtime manifest (ActorDemo.manifestb) included. Run with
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
compile_game("${WORK}/A" second)
if(NOT second MATCHES "compiled resources: 0 converted, ${resource_count} reused")
    message(FATAL_ERROR "the repeat build converted resources: ${second}")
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
list(APPEND outputs ActorDemo.manifestb)
foreach(output IN LISTS outputs)
    file(SHA256 "${WORK}/A/Output/${output}" incremental)
    file(SHA256 "${WORK}/B/Output/${output}" fresh)
    if(NOT incremental STREQUAL fresh)
        message(FATAL_ERROR "${output} differs between the two builds")
    endif()
endforeach()
message(STATUS "${count} compiled resources and the runtime manifest: repeat build converted 0, clean and incremental "
               "outputs identical")
