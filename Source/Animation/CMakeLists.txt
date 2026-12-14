# 2D animation: reusable sprites and spritesheets (*.sprites.json), immutable animation resources
# (*.anim.json), rigs of hierarchical nodes (*.rig.json) with keyframe clips (*.clip.json) and pose
# evaluation, playback state and the conversion from engine time to animation time
# (flicks). Independent of actors, rooms, scripts and the GPU. JSON decoding
# (Schuimm::ResourceJson) is private.
add_library(schuimm_animation STATIC
    AnimationPlayer.cpp
    AnimationRecords.cpp
    AnimationResource.cpp
    AnimationResourceLoader.cpp
    AnimationTime.cpp
    ClipEventDecoder.cpp
    KeyframeClip.cpp
    KeyframeClipBinary.cpp
    KeyframeClipLoader.cpp
    NodeValueDecoder.cpp
    Pose.cpp
    Rig.cpp
    RigLoader.cpp
    SpriteReferenceDecoder.cpp
    SpriteSheet.cpp
    SpriteSheetLoader.cpp)
add_library(Schuimm::Animation ALIAS schuimm_animation)
target_link_libraries(schuimm_animation
    PUBLIC Schuimm::Resource
    PRIVATE Schuimm::ResourceJson)
schuimm_configure_target(schuimm_animation)
