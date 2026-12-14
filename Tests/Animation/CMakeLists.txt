# Spritesheets, animation resources, rigs, keyframe clips, pose evaluation, playback and timing. Headless: image sizes come from a fake
# (or from PNG headers in a scratch asset root), no graphics context.
schuimm_add_test(AnimationTests
    SOURCES AnimationRecordTests.cpp AnimationTests.cpp KeyframeClipBinaryTests.cpp RigTests.cpp SpriteSheetTests.cpp
    LIBRARIES Schuimm::Animation
    LABELS unit)
target_include_directories(AnimationTests PRIVATE "${PROJECT_SOURCE_DIR}/Tests/Resource")
target_compile_definitions(AnimationTests PRIVATE
    SCHUIMM_TEST_ASSET_DIR="${PROJECT_SOURCE_DIR}/Tests/Assets"
    SCHUIMM_TEST_OUTPUT_DIR="${CMAKE_CURRENT_BINARY_DIR}"
    SCHUIMM_ACTOR_DEMO_ASSET_DIR="${PROJECT_SOURCE_DIR}/Applications/ActorDemo/Assets")
