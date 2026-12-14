# Room resources and instances: JSON parsing and validation, asset verification, script
# association, object handles and coroutine cleanup; actor resources, actor instances and actors
# in rooms. Headless: scripts and image assets are prepared in a scratch asset root.
schuimm_add_test(RoomTests
    SOURCES ActorTests.cpp EnvironmentMapTests.cpp HitTestTests.cpp MovementTests.cpp ObjectAnimationTests.cpp PerspectiveSceneTests.cpp RiggedActorTests.cpp RoomTests.cpp SceneCompositionTests.cpp SceneRecordTests.cpp EntityProjectionTests.cpp
    LIBRARIES Schuimm::GameBuild Schuimm::ThirdParty::Json Schuimm::ThirdParty::ZLIB # GameBuild brings the room layer and the compiler
    LABELS unit)
target_include_directories(RoomTests PRIVATE
    "${PROJECT_SOURCE_DIR}/Tests/Resource"
    "${PROJECT_SOURCE_DIR}/Tests/Script")
target_compile_definitions(RoomTests PRIVATE
    SCHUIMM_TEST_ASSET_DIR="${PROJECT_SOURCE_DIR}/Tests/Assets"
    SCHUIMM_TEST_OUTPUT_DIR="${CMAKE_CURRENT_BINARY_DIR}"
    SCHUIMM_ROOM_EXAMPLES_DIR="${PROJECT_SOURCE_DIR}/Documentation/Rooms/Examples"
    SCHUIMM_ACTOR_DEMO_ASSET_DIR="${PROJECT_SOURCE_DIR}/Applications/ActorDemo/Assets")
