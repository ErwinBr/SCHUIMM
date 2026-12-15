# The adventure layer.
#   schuimm_adventure_api   <- schuimm_script_bytecode   the interface declaration only (the compiler links it)
#   schuimm_game_resource   <- resource, room            the game resource (*.game.json), items, their
#                              compiled records, the runtime manifest and the runtime's compiled sources
#   schuimm_game_build      <- compiler, room, game_resource, adventure_api
#                              the game build: source discovery, project compilation and the
#                              compiled asset cache (tools only)
#   schuimm_adventure       <- room, graphics, script runtime, adventure_api, game_resource
#                              AdventureContext, AdventureNatives, AdventureRuntime, GameSession
add_library(schuimm_adventure_api STATIC AdventureInterface.cpp)
add_library(Schuimm::AdventureApi ALIAS schuimm_adventure_api)
target_link_libraries(schuimm_adventure_api PUBLIC Schuimm::ScriptBytecode)
schuimm_configure_target(schuimm_adventure_api)

add_library(schuimm_game_resource STATIC GameResource.cpp GameManifest.cpp ItemResource.cpp GameRecords.cpp
            GameResourceSources.cpp RuntimeManifest.cpp)
add_library(Schuimm::GameResource ALIAS schuimm_game_resource)
target_link_libraries(schuimm_game_resource PUBLIC Schuimm::Resource Schuimm::Room PRIVATE Schuimm::ResourceJson)
schuimm_configure_target(schuimm_game_resource)

add_library(schuimm_game_build STATIC CompiledAssets.cpp GameBuild.cpp GameExport.cpp GameOutput.cpp)
add_library(Schuimm::GameBuild ALIAS schuimm_game_build)
target_link_libraries(schuimm_game_build PUBLIC Schuimm::GameResource Schuimm::ScriptCompiler Schuimm::Room Schuimm::AdventureApi)
schuimm_configure_target(schuimm_game_build)

add_library(schuimm_adventure STATIC AdventureContext.cpp AppearanceNatives.cpp CameraNatives.cpp EnvironmentNatives.cpp AdventureInput.cpp AdventureRuntime.cpp AuthoredIdentifiers.cpp GameAudio.cpp GameFonts.cpp GameSession.cpp Interactions.cpp InterfaceLifecycle.cpp InterfaceScene.cpp Inventory.cpp MusicPlayer.cpp RoomNatives.cpp RoomTransition.cpp Speech.cpp AudioNatives.cpp CaptureNatives.cpp ImageNatives.cpp PauseNatives.cpp PropertyOperations.cpp SaveNatives.cpp SessionSnapshot.cpp SaveContainer.cpp SaveRepository.cpp SessionSnapshotCodec.cpp SessionSnapshotWorld.cpp TextNatives.cpp)
add_library(Schuimm::Adventure ALIAS schuimm_adventure)
target_link_libraries(schuimm_adventure PUBLIC Schuimm::AdventureApi Schuimm::GameResource Schuimm::Room Schuimm::Graphics
                      Schuimm::ScriptRuntime Schuimm::PlatformInterface Schuimm::GraphicsResources Schuimm::Audio
                      PRIVATE Schuimm::RoomGraphics Schuimm::ThirdParty::ZLIB)
schuimm_configure_target(schuimm_adventure)
