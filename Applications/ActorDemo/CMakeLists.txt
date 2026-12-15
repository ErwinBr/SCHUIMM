# ActorDemo: rooms with actors (Applications/ActorDemo/Assets), to see actor resources,
# directional animation, mirroring, pivots, scale, visibility, room lifetime, navigation and
# script-driven adventure behaviour (the courtyard's room script) at work.
add_executable(ActorDemo
    ActorDemo.cpp
    main.cpp
    ../EngineDemo/Screenshot.cpp) # PPM writer for --screenshot
target_link_libraries(ActorDemo PRIVATE
    Schuimm::Application
    Schuimm::GraphicsOpenGL
    Schuimm::Platform
    Schuimm::Adventure
    Schuimm::AudioMiniaudio
    Schuimm::RoomGraphics)
target_include_directories(ActorDemo PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/../EngineDemo")
schuimm_configure_target(ActorDemo)

if(APPLE)
    set_target_properties(ActorDemo PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_GUI_IDENTIFIER "org.schuimm.ActorDemo"
        MACOSX_BUNDLE_BUNDLE_NAME "ActorDemo"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}")
    set(actor_demo_asset_destination "$<TARGET_BUNDLE_CONTENT_DIR:ActorDemo>/Resources/Assets")
    set(actor_demo_compiled_destination "$<TARGET_BUNDLE_CONTENT_DIR:ActorDemo>/Resources/CompiledAssets")
else()
    # Its own directory (bin/ActorDemo/<config>): the asset root is "Assets" next to the
    # executable, and EngineDemo deploys its own Assets next to itself in bin/<config>. Sharing
    # that directory would let each demo's deployment replace the other's assets.
    set_target_properties(ActorDemo PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/ActorDemo")
    set(actor_demo_asset_destination "$<TARGET_FILE_DIR:ActorDemo>/Assets")
    set(actor_demo_compiled_destination "$<TARGET_FILE_DIR:ActorDemo>/CompiledAssets")
endif()

# Compiled resources (GameBuildRoadmap.md, Phases 1 and 2), opt-in: the game build also compiles
# the authored resources (game definition, rooms, interfaces, actors, items, animation resources,
# rigs, spritesheets, keyframe clips) into a cache per configuration (one output per
# resource, reused while its inputs are unchanged) and publishes the complete game (with the
# program and media) to the cache's Output; that output is deployed as CompiledAssets next to
# Assets, where ActorDemo finds it and runs from it alone. Off: ActorDemo loads the JSON files.
#
# The compiled game is a step of its own that runs on every build (ActorDemoCompiledAssets: no
# file stands for its many outputs): schuimmc checks every resource against its record (an
# unchanged game converts nothing and leaves Output alone; a file missing from Output is
# published again), then the deployed CompiledAssets is replaced by Output. So both recover
# from a deleted file without relinking the executable. The step also writes the whole game as
# one file, <cache>/ActorDemo.schuimm (run it with ActorDemo --game FILE); it is not deployed.
option(SCHUIMM_ACTORDEMO_COMPILED_ASSETS "Build and deploy ActorDemo with compiled resources" OFF)
set(actor_demo_compiled_cache "${CMAKE_CURRENT_BINARY_DIR}/CompiledAssets/$<CONFIG>")
if(SCHUIMM_ACTORDEMO_COMPILED_ASSETS)
    add_custom_target(ActorDemoCompiledAssets
        COMMAND "$<TARGET_FILE:schuimmc>" --game ActorDemo.game.json --assets "${CMAKE_CURRENT_SOURCE_DIR}/Assets"
                --compiled-assets "${actor_demo_compiled_cache}" --archive "${actor_demo_compiled_cache}/ActorDemo.schuimm"
        COMMAND "${CMAKE_COMMAND}" -E rm -rf "${actor_demo_compiled_destination}"
        COMMAND "${CMAKE_COMMAND}" -E copy_directory "${actor_demo_compiled_cache}/Output" "${actor_demo_compiled_destination}"
        DEPENDS schuimmc
        COMMENT "Compiling and deploying the ActorDemo game resources"
        VERBATIM)
    add_dependencies(ActorDemo ActorDemoCompiledAssets)
    set(actor_demo_remove_compiled)
else()
    # A CompiledAssets left by an earlier build with the option on would be used: remove it.
    set(actor_demo_remove_compiled "${actor_demo_compiled_destination}")
endif()

# The game's scripts, compiled with schuimmc at build time into one program: the game resource
# Assets/ActorDemo.game.json lists the rooms, and through them the build finds the room scripts
# and the actors' scripts (schuimmc --game, GameBuild.h).
set(actor_demo_scripts_dir "${CMAKE_CURRENT_BINARY_DIR}/Scripts/$<CONFIG>")
set(actor_demo_program "${actor_demo_scripts_dir}/ActorDemo.schb")
file(GLOB_RECURSE actor_demo_script_inputs CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/Assets/*.sch" "${CMAKE_CURRENT_SOURCE_DIR}/Assets/*.json"
    "${CMAKE_CURRENT_SOURCE_DIR}/Assets/*.png" "${CMAKE_CURRENT_SOURCE_DIR}/Assets/*.ppm")
add_custom_command(
    OUTPUT "${actor_demo_program}"
    COMMAND "$<TARGET_FILE:schuimmc>" --game ActorDemo.game.json --assets "${CMAKE_CURRENT_SOURCE_DIR}/Assets"
            -o "${actor_demo_program}" --verify
    DEPENDS ${actor_demo_script_inputs} schuimmc
    COMMENT "Compiling the ActorDemo game scripts"
    VERBATIM)
add_custom_target(ActorDemoScripts DEPENDS "${actor_demo_program}")
add_dependencies(ActorDemo ActorDemoScripts)
set_property(TARGET ActorDemo APPEND PROPERTY LINK_DEPENDS "${actor_demo_program}")

# Deploy the assets where the executable looks for them, replaced on every build.
add_custom_command(TARGET ActorDemo POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "${actor_demo_asset_destination}" ${actor_demo_remove_compiled}
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/Assets" "${actor_demo_asset_destination}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${actor_demo_asset_destination}/Scripts"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${actor_demo_program}"
            "${actor_demo_asset_destination}/Scripts/ActorDemo.schb"
    COMMAND "${CMAKE_COMMAND}" -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/LocalAssets
            -DDESTINATION=${actor_demo_asset_destination}
            -P "${CMAKE_CURRENT_SOURCE_DIR}/Tools/deploy_local_assets.cmake"
    COMMENT "Deploying ActorDemo assets and compiled scripts"
    VERBATIM)

if(WIN32)
    set_target_properties(ActorDemo PROPERTIES VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:ActorDemo>")
endif()

# ActorDemo exported as a release a player launches from the desktop (GameBuildRoadmap.md, Phase
# 4; Releasing.md): the game player branded with the export settings of ActorDemo.game.json, and
# the game file, in <build>/Export/ActorDemoExport/<config>. ActorDemo itself stays the
# development host above.
schuimm_export_game(TARGET ActorDemoExport ASSETS "${CMAKE_CURRENT_SOURCE_DIR}/Assets" GAME ActorDemo.game.json)
