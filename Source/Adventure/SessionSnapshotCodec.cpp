#include "Adventure/SessionSnapshotCodec.h"

#include "Core/Common/StringBuilder.h"

#include <limits>

namespace schuimm::adventure {

namespace snap = script::snapshot;
using snap::decodeReference;
using snap::decodeValue;
using snap::decodeVector;
using snap::encodeReference;
using snap::encodeValue;
using snap::encodeVector;
using snap::maxRecordsPerDomain;
using snap::SnapshotDecoder;

namespace {

constexpr std::size_t recordCost = 128;
constexpr std::size_t pointCost = 8;
constexpr std::size_t maxFlags = 4096;

// --- primitives --------------------------------------------------------------------------------------

void encodeVec2(ByteWriter& out, Vec2 v)
{
    out.f32(v.x);
    out.f32(v.y);
}

bool decodeVec2(SnapshotDecoder& in, Vec2& v, std::string_view what) { return in.f32(v.x, what) && in.f32(v.y, what); }

template <typename T, typename Encode>
void encodeOptional(ByteWriter& out, const std::optional<T>& value, Encode encode)
{
    out.boolean(value.has_value());
    if (value) encode(out, *value);
}

template <typename T, typename Decode>
bool decodeOptional(SnapshotDecoder& in, std::optional<T>& value, std::string_view what, Decode decode)
{
    bool present = false;
    if (!in.boolean(present, what)) return false;
    value.reset();
    if (!present) return true;
    T decoded{};
    if (!decode(in, decoded)) return false;
    value = std::move(decoded);
    return true;
}

void encodeDigest(ByteWriter& out, const Sha256Digest& digest)
{
    for (const std::uint8_t byte : digest) out.u8(byte);
}

bool decodeDigest(SnapshotDecoder& in, Sha256Digest& digest)
{
    for (std::uint8_t& byte : digest) {
        if (!in.u8(byte, "a fingerprint")) return false;
    }
    return true;
}

// --- world -------------------------------------------------------------------------------------------

void encodePlayback(ByteWriter& out, const animation::AnimationPlayer::State& state)
{
    out.boolean(state.hasClip);
    out.u8(static_cast<std::uint8_t>(state.status));
    out.u64(state.position);
    out.u64(state.generation);
    out.u32(state.speed);
    out.u32(state.remainder);
    out.boolean(state.startPending);
}

bool decodePlayback(SnapshotDecoder& in, animation::AnimationPlayer::State& state)
{
    return in.boolean(state.hasClip, "an animation clip flag") &&
           in.enumeration(state.status, animation::PlaybackStatus::Finished, "an animation status") &&
           in.u64(state.position, "an animation position") && in.u64(state.generation, "an animation generation") &&
           in.u32(state.speed, "an animation speed") && in.u32(state.remainder, "an animation speed remainder") &&
           in.boolean(state.startPending, "an animation start flag");
}

// An entity's playback channels (AnimationChannels.h): every channel in declaration order, then
// the precedence counter.
void encodeChannels(ByteWriter& out, const room::AnimationChannels::State& state)
{
    encodeVector(out, state.channels, [](ByteWriter& o, const room::AnimationChannels::ChannelState& channel) {
        o.string(channel.name);
        o.string(channel.animation);
        o.u8(static_cast<std::uint8_t>(channel.end));
        encodePlayback(o, channel.playback);
        o.u64(channel.precedence);
        o.u64(channel.reportedGeneration);
    });
    out.u64(state.nextPrecedence);
}

bool decodeChannels(SnapshotDecoder& in, room::AnimationChannels::State& state)
{
    return decodeVector(in, state.channels, room::maxAnimationChannels, 43, recordCost, "animation channels",
                        [](SnapshotDecoder& d, room::AnimationChannels::ChannelState& channel) {
                            return d.string(channel.name, "a channel name") && d.string(channel.animation, "a channel animation") &&
                                   d.enumeration(channel.end, room::AnimationEnd::Release, "a completion behaviour") &&
                                   decodePlayback(d, channel.playback) && d.u64(channel.precedence, "a channel precedence") &&
                                   d.u64(channel.reportedGeneration, "a reported generation");
                        }) &&
           in.u64(state.nextPrecedence, "a precedence counter");
}

void encodeMovement(ByteWriter& out, const room::MovementState& movement)
{
    out.u8(static_cast<std::uint8_t>(movement.status));
    out.u64(movement.request);
    encodeVec2(out, movement.requested);
    encodeVec2(out, movement.resolved);
    encodeVector(out, movement.path, encodeVec2);
    out.u64(movement.nextWaypoint);
    out.f64(movement.travelled);
    out.u8(static_cast<std::uint8_t>(movement.mode));
}

bool decodeMovement(SnapshotDecoder& in, room::MovementState& movement)
{
    std::uint64_t next = 0;
    if (!in.enumeration(movement.status, room::MovementStatus::Cancelled, "a movement status") ||
        !in.u64(movement.request, "a movement request") || !decodeVec2(in, movement.requested, "a requested position") ||
        !decodeVec2(in, movement.resolved, "a resolved position") ||
        !decodeVector(in, movement.path, maxRecordsPerDomain, 8, pointCost, "path points",
                      [](SnapshotDecoder& d, Vec2& p) { return decodeVec2(d, p, "a path point"); }) ||
        !in.u64(next, "a waypoint") || !in.f64(movement.travelled, "a travelled distance") ||
        !in.enumeration(movement.mode, room::MovementMode::Forced, "a movement mode")) {
        return false;
    }
    if (next > std::numeric_limits<std::size_t>::max()) return in.fail("a waypoint out of range");
    movement.nextWaypoint = static_cast<std::size_t>(next);
    return true;
}

void encodeText(ByteWriter& out, const room::TextAppearance& text)
{
    out.string(text.value);
    out.string(text.font);
    out.u32(text.color);
    out.u32(text.outlineColor);
    out.i32(text.outlineWidth);
    out.u8(static_cast<std::uint8_t>(text.horizontal));
    out.u8(static_cast<std::uint8_t>(text.vertical));
    out.f32(text.maxWidth);
    out.f32(text.lineSpacing);
}

bool decodeText(SnapshotDecoder& in, room::TextAppearance& text)
{
    std::int32_t outline = 0;
    if (!in.string(text.value, "a text") || !in.string(text.font, "a text font") || !in.u32(text.color, "a text colour") ||
        !in.u32(text.outlineColor, "an outline colour") || !in.i32(outline, "an outline width") ||
        !in.enumeration(text.horizontal, HorizontalAlignment::Right, "a horizontal alignment") ||
        !in.enumeration(text.vertical, VerticalAlignment::Bottom, "a vertical alignment") || !in.f32(text.maxWidth, "a text width") ||
        !in.f32(text.lineSpacing, "a line spacing")) {
        return false;
    }
    text.outlineWidth = outline;
    return true;
}

// Every field, whatever the entity may change: the world checks the capabilities.
void encodeAppearance(ByteWriter& out, const room::Appearance& a)
{
    encodeVec2(out, a.parallax);
    out.f32(a.zoomFactor);
    out.f32(a.opacity);
    out.u32(a.tint);
    encodeVec2(out, a.scale);
    out.f32(a.rotation);
    out.boolean(a.flipX);
    out.boolean(a.flipY);
}

bool decodeAppearance(SnapshotDecoder& in, room::Appearance& a)
{
    return decodeVec2(in, a.parallax, "a parallax") && in.f32(a.zoomFactor, "a zoom factor") && in.f32(a.opacity, "an opacity") &&
           in.u32(a.tint, "a tint") && decodeVec2(in, a.scale, "a scale") && in.f32(a.rotation, "a rotation") && in.boolean(a.flipX, "a horizontal flip") &&
           in.boolean(a.flipY, "a vertical flip");
}

void encodeActor(ByteWriter& out, const ActorRecord& actor)
{
    const room::ActorInstance::State& s = actor.state;
    out.string(actor.id);
    out.string(s.name);
    encodeVec2(out, s.position);
    out.u8(static_cast<std::uint8_t>(s.facing));
    out.boolean(s.visible);
    out.boolean(s.interactive);
    out.boolean(s.pauseable);
    out.boolean(s.perspectiveScaling);
    out.f32(s.walkSpeed);
    out.boolean(s.lightMapEnabled);
    encodeChannels(out, s.channels);
    out.u64(s.animationSelection);
    encodeMovement(out, s.movement);
    encodeOptional(out, s.depth, [](ByteWriter& o, float v) { o.f32(v); });
    encodeAppearance(out, s.appearance);
    encodeReference(out, actor.movementRequest);
    encodeReference(out, actor.behaviour);
}

bool decodeActor(SnapshotDecoder& in, ActorRecord& actor)
{
    room::ActorInstance::State& s = actor.state;
    return in.string(actor.id, "an actor id") && in.string(s.name, "an actor name") && decodeVec2(in, s.position, "an actor position") &&
           in.enumeration(s.facing, room::Facing::NorthWest, "a facing") && in.boolean(s.visible, "an actor visibility") &&
           in.boolean(s.interactive, "an actor interactivity") && in.boolean(s.pauseable, "an actor pauseability") &&
           in.boolean(s.perspectiveScaling, "a perspective flag") &&
           in.f32(s.walkSpeed, "a walk speed") && in.boolean(s.lightMapEnabled, "an actor light map flag") &&
           decodeChannels(in, s.channels) && in.u64(s.animationSelection, "an animation selection") && decodeMovement(in, s.movement) &&
           decodeOptional(in, s.depth, "an actor depth flag", [](SnapshotDecoder& d, float& v) { return d.f32(v, "an actor depth"); }) &&
           decodeAppearance(in, s.appearance) && decodeReference(in, actor.movementRequest) && decodeReference(in, actor.behaviour);
}

void encodeObject(ByteWriter& out, const ObjectRecord& object)
{
    const room::RoomObject::State& s = object.state;
    out.string(object.id);
    out.string(s.name);
    encodeVec2(out, s.position);
    out.boolean(s.visible);
    out.boolean(s.interactive);
    encodeOptional(out, s.pauseable, [](ByteWriter& o, bool v) { o.boolean(v); });
    encodeOptional(out, s.depth, [](ByteWriter& o, float v) { o.f32(v); });
    encodeAppearance(out, s.appearance);
    out.boolean(s.lightMapEnabled);
    out.boolean(s.perspectiveScaling);
    encodeVector(out, s.flags, [](ByteWriter& o, const std::pair<std::string, bool>& flag) {
        o.string(flag.first);
        o.boolean(flag.second);
    });
    encodeOptional(out, s.text, encodeText);
    encodeChannels(out, s.artwork.channels);
    encodeReference(out, object.image);
    encodeVec2(out, object.imageSize);
    encodeReference(out, object.behaviour);
}

bool decodeObject(SnapshotDecoder& in, ObjectRecord& object)
{
    room::RoomObject::State& s = object.state;
    return in.string(object.id, "an object id") && in.string(s.name, "an object name") &&
           decodeVec2(in, s.position, "an object position") && in.boolean(s.visible, "an object visibility") &&
           in.boolean(s.interactive, "an object interactivity") &&
           decodeOptional(in, s.pauseable, "an object pauseability flag",
                          [](SnapshotDecoder& d, bool& v) { return d.boolean(v, "an object pauseability"); }) &&
           decodeOptional(in, s.depth, "an object depth flag", [](SnapshotDecoder& d, float& v) { return d.f32(v, "an object depth"); }) &&
           decodeAppearance(in, s.appearance) && in.boolean(s.lightMapEnabled, "an object light map flag") &&
           in.boolean(s.perspectiveScaling, "an object perspective flag") &&
           decodeVector(in, s.flags, maxFlags, 5, recordCost, "object flags",
                        [](SnapshotDecoder& d, std::pair<std::string, bool>& flag) {
                            return d.string(flag.first, "a flag name") && d.boolean(flag.second, "a flag value");
                        }) &&
           decodeOptional(in, s.text, "an object text flag", decodeText) && decodeChannels(in, s.artwork.channels) &&
           decodeReference(in, object.image) &&
           decodeVec2(in, object.imageSize, "an image size") && decodeReference(in, object.behaviour);
}

void encodeLayer(ByteWriter& out, const LayerRecord& layer)
{
    const room::SceneryLayer::State& s = layer.state;
    out.string(layer.id);
    encodeVec2(out, s.position);
    out.boolean(s.visible);
    encodeOptional(out, s.pauseable, [](ByteWriter& o, bool v) { o.boolean(v); });
    out.boolean(s.blocksPicking);
    encodeOptional(out, s.depth, [](ByteWriter& o, float v) { o.f32(v); });
    encodeAppearance(out, s.appearance);
    out.boolean(s.lightMapEnabled);
    out.boolean(s.perspectiveScaling);
    encodeChannels(out, s.artwork.channels);
}

bool decodeLayer(SnapshotDecoder& in, LayerRecord& layer)
{
    room::SceneryLayer::State& s = layer.state;
    return in.string(layer.id, "a layer id") && decodeVec2(in, s.position, "a layer position") &&
           in.boolean(s.visible, "a layer visibility") &&
           decodeOptional(in, s.pauseable, "a layer pauseability flag",
                          [](SnapshotDecoder& d, bool& v) { return d.boolean(v, "a layer pauseability"); }) &&
           in.boolean(s.blocksPicking, "a layer picking flag") &&
           decodeOptional(in, s.depth, "a layer depth flag", [](SnapshotDecoder& d, float& v) { return d.f32(v, "a layer depth"); }) &&
           decodeAppearance(in, s.appearance) && in.boolean(s.lightMapEnabled, "a layer light map flag") &&
           in.boolean(s.perspectiveScaling, "a layer perspective flag") &&
           decodeChannels(in, s.artwork.channels);
}

void encodeRoom(ByteWriter& out, const RoomRecord& room)
{
    out.string(room.id);
    out.boolean(room.pauseable);
    out.string(room.lightMap);
    encodeReference(out, room.behaviour);
    encodeVector(out, room.actors, encodeActor);
    encodeVector(out, room.layers, encodeLayer);
    encodeVector(out, room.objects, encodeObject);
}

bool decodeRoom(SnapshotDecoder& in, RoomRecord& room)
{
    return in.string(room.id, "a room id") && in.boolean(room.pauseable, "a room pauseability") &&
           in.string(room.lightMap, "a light map name") && decodeReference(in, room.behaviour) &&
           decodeVector(in, room.actors, maxRecordsPerDomain, 60, recordCost, "actors", decodeActor) &&
           decodeVector(in, room.layers, maxRecordsPerDomain, 30, recordCost, "layers", decodeLayer) &&
           decodeVector(in, room.objects, maxRecordsPerDomain, 40, recordCost, "objects", decodeObject);
}

void encodeInterface(ByteWriter& out, const InterfaceRecord& record)
{
    out.string(record.id);
    encodeVec2(out, record.position);
    out.boolean(record.visible);
    out.boolean(record.modal);
    out.i64(record.order);
    out.boolean(record.pauseable);
    out.f32(record.opacity);
    out.f32(record.fadeTarget);
    out.f64(record.fadeRate);
    encodeReference(out, record.fadeToken);
    encodeReference(out, record.behaviour);
    encodeVector(out, record.layers, encodeLayer);
    encodeVector(out, record.objects, encodeObject);
}

bool decodeInterface(SnapshotDecoder& in, InterfaceRecord& record)
{
    return in.string(record.id, "an interface id") && decodeVec2(in, record.position, "an interface position") &&
           in.boolean(record.visible, "an interface visibility") && in.boolean(record.modal, "an interface modality") &&
           in.i64(record.order, "an interface order") && in.boolean(record.pauseable, "an interface pauseability") &&
           in.f32(record.opacity, "an interface opacity") && in.f32(record.fadeTarget, "an interface fade target") &&
           in.f64(record.fadeRate, "an interface fade rate") && decodeReference(in, record.fadeToken) &&
           decodeReference(in, record.behaviour) &&
           decodeVector(in, record.layers, maxRecordsPerDomain, 30, recordCost, "interface layers", decodeLayer) &&
           decodeVector(in, record.objects, maxRecordsPerDomain, 40, recordCost, "interface objects", decodeObject);
}

void encodeItem(ByteWriter& out, const ItemRecord& item)
{
    out.string(item.id);
    out.string(item.name);
    out.boolean(item.visible);
    out.boolean(item.interactive);
    out.boolean(item.pauseable);
    encodeVec2(out, item.position);
    encodeReference(out, item.scene);
    encodeReference(out, item.behaviour);
    encodeAppearance(out, item.appearance);
    encodeOptional(out, item.animation, [](ByteWriter& o, const room::ArtworkAnimation::State& state) {
        encodeChannels(o, state.channels);
    });
}

bool decodeItem(SnapshotDecoder& in, ItemRecord& item)
{
    return in.string(item.id, "an item id") && in.string(item.name, "an item name") && in.boolean(item.visible, "an item visibility") &&
           in.boolean(item.interactive, "an item interactivity") && in.boolean(item.pauseable, "an item pauseability") &&
           decodeVec2(in, item.position, "an item position") && decodeReference(in, item.scene) && decodeReference(in, item.behaviour) &&
           decodeAppearance(in, item.appearance) &&
           decodeOptional(in, item.animation, "an item animation flag", [](SnapshotDecoder& d, room::ArtworkAnimation::State& state) {
               return decodeChannels(d, state.channels);
           });
}

void encodeAnchor(ByteWriter& out, const SpeechAnchorRecord& anchor)
{
    encodeVec2(out, anchor.position);
    out.u8(anchor.space);
}

bool decodeAnchor(SnapshotDecoder& in, SpeechAnchorRecord& anchor)
{
    return decodeVec2(in, anchor.position, "a speech anchor") && in.u8(anchor.space, "a speech space");
}

void encodeOverride(ByteWriter& out, const SpeechOverrideRecord& record)
{
    encodeReference(out, record.entity);
    encodeOptional(out, record.font, [](ByteWriter& o, const std::string& v) { o.string(v); });
    encodeOptional(out, record.color, [](ByteWriter& o, std::uint32_t v) { o.u32(v); });
    encodeOptional(out, record.outlineColor, [](ByteWriter& o, std::uint32_t v) { o.u32(v); });
    encodeOptional(out, record.outlineWidth, [](ByteWriter& o, int v) { o.i32(v); });
    out.u8(record.offsetMode);
    encodeVec2(out, record.offset);
    encodeOptional(out, record.anchor, encodeAnchor);
}

bool decodeOverride(SnapshotDecoder& in, SpeechOverrideRecord& record)
{
    return decodeReference(in, record.entity) &&
           decodeOptional(in, record.font, "a speech font flag", [](SnapshotDecoder& d, std::string& v) { return d.string(v, "a speech font"); }) &&
           decodeOptional(in, record.color, "a speech colour flag", [](SnapshotDecoder& d, std::uint32_t& v) { return d.u32(v, "a speech colour"); }) &&
           decodeOptional(in, record.outlineColor, "a speech outline flag",
                          [](SnapshotDecoder& d, std::uint32_t& v) { return d.u32(v, "a speech outline colour"); }) &&
           decodeOptional(in, record.outlineWidth, "a speech outline width flag",
                          [](SnapshotDecoder& d, int& v) {
                              std::int32_t raw = 0;
                              if (!d.i32(raw, "a speech outline width")) return false;
                              v = raw;
                              return true;
                          }) &&
           in.u8(record.offsetMode, "a speech offset mode") && decodeVec2(in, record.offset, "a speech offset") &&
           decodeOptional(in, record.anchor, "a speech anchor flag", decodeAnchor);
}

void encodeWorld(ByteWriter& out, const WorldSnapshot& world)
{
    encodeVector(out, world.rooms, [](ByteWriter& o, const std::string& id) { o.string(id); });
    encodeOptional(out, world.room, encodeRoom);
    encodeReference(out, world.currentRoom);
    encodeReference(out, world.previousRoom);
    encodeReference(out, world.entryObject);
    encodeVector(out, world.interfaces, encodeInterface);
    encodeVector(out, world.items, encodeItem);
    encodeVector(out, world.inventory, encodeReference);
    out.boolean(world.inventoryChanged);
    encodeOptional(out, world.camera, [](ByteWriter& o, const CameraRecord& camera) {
        encodeVec2(o, camera.position);
        encodeVec2(o, camera.requested);
        o.f32(camera.zoom);
    });
    encodeReference(out, world.cameraTarget);
    out.f32(world.cameraDirection.smoothing);
    encodeVec2(out, world.cameraDirection.deadZone);
    encodeOptional(out, world.cameraDirection.move, [](ByteWriter& o, const CameraMoveRecord& move) {
        encodeVec2(o, move.start);
        encodeVec2(o, move.destination);
        o.f64(move.duration);
        o.f64(move.elapsed);
        o.u8(move.easing);
        encodeReference(o, move.token);
    });
    encodeOptional(out, world.cameraDirection.zoom, [](ByteWriter& o, const CameraZoomRecord& zoom) {
        o.f32(zoom.start);
        o.f32(zoom.destination);
        o.f64(zoom.duration);
        o.f64(zoom.elapsed);
        o.u8(zoom.easing);
        encodeReference(o, zoom.token);
    });
    encodeOptional(out, world.cursor, [](ByteWriter& o, std::uint32_t v) { o.u32(v); });
    encodeOptional(out, world.cursorPlayback, encodePlayback);
    encodeReference(out, world.cursorItem);
    out.boolean(world.cursorVisible);
    out.f32(world.roomFade.amount);
    out.f32(world.roomFade.target);
    out.f64(world.roomFade.rate);
    out.u32(world.roomFade.color);
    encodeReference(out, world.roomFade.token);
    encodeVector(out, world.speechOverrides, encodeOverride);
    encodeOptional(out, world.narrationAnchor, encodeAnchor);
    encodeVector(out, world.pauseKeys, [](ByteWriter& o, const PauseKeyRecord& key) {
        o.u8(static_cast<std::uint8_t>(key.kind));
        encodeReference(o, key.entity);
    });
    encodeVector(out, world.owners, [](ByteWriter& o, const OwnerRecord& owner) {
        o.u8(static_cast<std::uint8_t>(owner.kind));
        o.u32(owner.index);
    });
    for (const std::uint32_t stale : world.stale) out.u32(stale);
}

bool decodeWorld(SnapshotDecoder& in, WorldSnapshot& world)
{
    const bool ok =
        decodeVector(in, world.rooms, maxRecordsPerDomain, 4, recordCost, "rooms",
                     [](SnapshotDecoder& d, std::string& id) { return d.string(id, "a room id"); }) &&
        decodeOptional(in, world.room, "the room flag", decodeRoom) && decodeReference(in, world.currentRoom) &&
        decodeReference(in, world.previousRoom) && decodeReference(in, world.entryObject) &&
        decodeVector(in, world.interfaces, maxRecordsPerDomain, 50, recordCost, "interfaces", decodeInterface) &&
        decodeVector(in, world.items, maxRecordsPerDomain, 25, recordCost, "items", decodeItem) &&
        decodeVector(in, world.inventory, maxRecordsPerDomain, 6, 8, "inventory entries", decodeReference) &&
        in.boolean(world.inventoryChanged, "the inventory change flag") &&
        decodeOptional(in, world.camera, "the camera flag",
                       [](SnapshotDecoder& d, CameraRecord& camera) {
                           return decodeVec2(d, camera.position, "the camera position") &&
                                  decodeVec2(d, camera.requested, "the requested camera position") &&
                                  d.f32(camera.zoom, "the camera zoom");
                       }) &&
        decodeReference(in, world.cameraTarget) &&
        in.f32(world.cameraDirection.smoothing, "the camera smoothing") &&
        decodeVec2(in, world.cameraDirection.deadZone, "the camera dead zone") &&
        decodeOptional(in, world.cameraDirection.move, "the camera movement flag",
                       [](SnapshotDecoder& d, CameraMoveRecord& move) {
                           return decodeVec2(d, move.start, "the camera movement start") &&
                                  decodeVec2(d, move.destination, "the camera movement destination") &&
                                  d.f64(move.duration, "the camera movement duration") &&
                                  d.f64(move.elapsed, "the camera movement time") && d.u8(move.easing, "the camera movement easing") &&
                                  decodeReference(d, move.token);
                       }) &&
        decodeOptional(in, world.cameraDirection.zoom, "the camera zoom flag",
                       [](SnapshotDecoder& d, CameraZoomRecord& zoom) {
                           return d.f32(zoom.start, "the camera zoom start") && d.f32(zoom.destination, "the camera zoom destination") &&
                                  d.f64(zoom.duration, "the camera zoom duration") && d.f64(zoom.elapsed, "the camera zoom time") &&
                                  d.u8(zoom.easing, "the camera zoom easing") && decodeReference(d, zoom.token);
                       }) &&
        decodeOptional(in, world.cursor, "the cursor flag", [](SnapshotDecoder& d, std::uint32_t& v) { return d.u32(v, "the cursor"); }) &&
        decodeOptional(in, world.cursorPlayback, "the cursor animation flag", decodePlayback) &&
        decodeReference(in, world.cursorItem) && in.boolean(world.cursorVisible, "the cursor visibility") &&
        in.f32(world.roomFade.amount, "the room fade") && in.f32(world.roomFade.target, "the room fade target") &&
        in.f64(world.roomFade.rate, "the room fade rate") && in.u32(world.roomFade.color, "the room fade colour") &&
        decodeReference(in, world.roomFade.token) &&
        decodeVector(in, world.speechOverrides, maxRecordsPerDomain, 20, recordCost, "speech overrides", decodeOverride) &&
        decodeOptional(in, world.narrationAnchor, "the narration anchor flag", decodeAnchor) &&
        decodeVector(in, world.pauseKeys, maxRecordsPerDomain, 7, recordCost, "pause keys",
                     [](SnapshotDecoder& d, PauseKeyRecord& key) {
                         return d.enumeration(key.kind, PauseKeyRecord::Kind::Entity, "a pause key kind") && decodeReference(d, key.entity);
                     }) &&
        decodeVector(in, world.owners, maxRecordsPerDomain, 5, 16, "owners", [](SnapshotDecoder& d, OwnerRecord& owner) {
            return d.enumeration(owner.kind, OwnerRecord::Kind::Interface, "an owner kind") && d.u32(owner.index, "an owner index");
        });
    if (!ok) return false;
    for (std::uint32_t& stale : world.stale) {
        if (!in.u32(stale, "a stale count")) return false;
    }
    return true;
}

// --- operations --------------------------------------------------------------------------------------

void encodeOptionalValue(ByteWriter& out, const std::optional<ValueRecord>& value) { encodeOptional(out, value, encodeValue); }

void encodeOperations(ByteWriter& out, const OperationsSnapshot& operations)
{
    encodeVector(out, operations.walks, [](ByteWriter& o, const WalkRecord& walk) {
        encodeReference(o, walk.actor);
        encodeReference(o, walk.request);
        encodeReference(o, walk.token);
        encodeOptionalValue(o, walk.target);
        o.boolean(walk.playerInteraction);
    });
    encodeVector(out, operations.interactions, [](ByteWriter& o, const InteractionRecord& interaction) {
        encodeReference(o, interaction.actor);
        encodeValue(o, interaction.target);
        o.string(interaction.event);
        encodeVector(o, interaction.arguments, encodeValue);
        o.boolean(interaction.roomTarget);
        encodeReference(o, interaction.completion);
        encodeReference(o, interaction.approach);
        encodeOptional(o, interaction.arrivalPosition, encodeVec2);
        encodeOptional(o, interaction.arrivalDirection, [](ByteWriter& w, std::uint8_t v) { w.u8(v); });
        encodeReference(o, interaction.arrivalRequest);
        encodeVec2(o, interaction.arrivalActorPosition);
        encodeReference(o, interaction.handler);
    });
    encodeVector(out, operations.playbacks, [](ByteWriter& o, const PlaybackRecord& playback) {
        encodeReference(o, playback.entity);
        o.boolean(playback.persistent);
        o.string(playback.channel);
        o.u64(playback.generation);
        encodeReference(o, playback.token);
    });
    encodeVector(out, operations.propertyOperations, [](ByteWriter& o, const PropertyOperationRecord& operation) {
        encodeReference(o, operation.target);
        o.boolean(operation.persistent);
        o.u8(operation.property);
        o.u8(static_cast<std::uint8_t>(operation.change.index()));
        std::visit([&o](const auto& change) {
            using Change = std::decay_t<decltype(change)>;
            if constexpr (std::is_same_v<Change, VectorChange>) {
                encodeVec2(o, change.start);
                encodeVec2(o, change.destination);
            } else if constexpr (std::is_same_v<Change, AngleChange>) {
                o.f64(change.start);
                o.f64(change.displacement);
            } else if constexpr (std::is_same_v<Change, LevelChange>) {
                o.f32(change.start);
                o.f32(change.destination);
            } else {
                o.u32(change.start);
                o.u32(change.destination);
            }
        }, operation.change);
        o.f64(operation.duration);
        o.f64(operation.elapsed);
        o.u8(operation.easing);
        encodeReference(o, operation.token);
        o.boolean(operation.hideOnCompletion);
    });
    encodeVector(out, operations.speech, [](ByteWriter& o, const SpeechLineRecord& line) {
        o.u64(line.id);
        encodeValue(o, line.speaker);
        o.string(line.text);
        o.f64(line.remaining);
        o.boolean(line.timed);
        encodeReference(o, line.token);
        o.string(line.font);
        o.u32(line.color);
        o.u32(line.outlineColor);
        o.i32(line.outlineWidth);
        o.boolean(line.showText);
        encodeReference(o, line.voice);
        snap::encodePause(o, line.pause);
        encodeOptional(o, line.talking, [](ByteWriter& w, std::uint64_t v) { w.u64(v); });
        o.u64(line.talkingChannel);
    });
    out.u64(operations.nextSpeechLine);
    encodeVector(out, operations.recorded, encodeReference);
    encodeVector(out, operations.saveErrors, [](ByteWriter& o, const SaveErrorRecord& error) {
        encodeReference(o, error.coroutine);
        o.string(error.message);
    });
}

bool decodeOptionalValue(SnapshotDecoder& in, std::optional<ValueRecord>& value, std::string_view what)
{
    return decodeOptional(in, value, what, decodeValue);
}

bool decodeOperations(SnapshotDecoder& in, OperationsSnapshot& operations)
{
    return decodeVector(in, operations.walks, maxRecordsPerDomain, 20, recordCost, "walks",
                        [](SnapshotDecoder& d, WalkRecord& walk) {
                            return decodeReference(d, walk.actor) && decodeReference(d, walk.request) && decodeReference(d, walk.token) &&
                                   decodeOptionalValue(d, walk.target, "a walk target flag") &&
                                   d.boolean(walk.playerInteraction, "a player interaction flag");
                        }) &&
           decodeVector(in, operations.interactions, maxRecordsPerDomain, 50, recordCost, "interactions",
                        [](SnapshotDecoder& d, InteractionRecord& interaction) {
                            return decodeReference(d, interaction.actor) && decodeValue(d, interaction.target) &&
                                   d.string(interaction.event, "an interaction event") &&
                                   decodeVector(d, interaction.arguments, maxRecordsPerDomain, 1, 64, "interaction arguments", decodeValue) &&
                                   d.boolean(interaction.roomTarget, "a room target flag") && decodeReference(d, interaction.completion) &&
                                   decodeReference(d, interaction.approach) &&
                                   decodeOptional(d, interaction.arrivalPosition, "an arrival position flag",
                                                  [](SnapshotDecoder& e, Vec2& v) { return decodeVec2(e, v, "an arrival position"); }) &&
                                   decodeOptional(d, interaction.arrivalDirection, "an arrival direction flag",
                                                  [](SnapshotDecoder& e, std::uint8_t& v) { return e.u8(v, "an arrival direction"); }) &&
                                   decodeReference(d, interaction.arrivalRequest) &&
                                   decodeVec2(d, interaction.arrivalActorPosition, "an arrival actor position") &&
                                   decodeReference(d, interaction.handler);
                        }) &&
           decodeVector(in, operations.playbacks, maxRecordsPerDomain, 25, recordCost, "playbacks",
                        [](SnapshotDecoder& d, PlaybackRecord& playback) {
                            return decodeReference(d, playback.entity) && d.boolean(playback.persistent, "a persistence flag") &&
                                   d.string(playback.channel, "a playback channel") &&
                                   d.u64(playback.generation, "a playback generation") && decodeReference(d, playback.token);
                        }) &&
           decodeVector(in, operations.propertyOperations, maxRecordsPerDomain, 30, recordCost, "property operations",
                        [](SnapshotDecoder& d, PropertyOperationRecord& operation) {
                            std::uint8_t kind = 0;
                            if (!decodeReference(d, operation.target) || !d.boolean(operation.persistent, "a persistence flag") ||
                                !d.u8(operation.property, "an animated property") || !d.u8(kind, "a kind of change")) {
                                return false;
                            }
                            bool ok = false;
                            switch (kind) {
                            case 0: {
                                VectorChange change;
                                ok = decodeVec2(d, change.start, "a start") && decodeVec2(d, change.destination, "a destination");
                                operation.change = change;
                                break;
                            }
                            case 1: {
                                AngleChange change;
                                ok = d.f64(change.start, "a start angle") && d.f64(change.displacement, "a displacement");
                                operation.change = change;
                                break;
                            }
                            case 2: {
                                LevelChange change;
                                ok = d.f32(change.start, "a start level") && d.f32(change.destination, "a destination level");
                                operation.change = change;
                                break;
                            }
                            case 3: {
                                ColorChange change;
                                ok = d.u32(change.start, "a start colour") && d.u32(change.destination, "a destination colour");
                                operation.change = change;
                                break;
                            }
                            default: return d.fail("an unknown kind of change");
                            }
                            return ok && d.f64(operation.duration, "a duration") && d.f64(operation.elapsed, "an elapsed time") &&
                                   d.u8(operation.easing, "an easing") && decodeReference(d, operation.token) &&
                                   d.boolean(operation.hideOnCompletion, "a hide flag");
                        }) &&
           decodeVector(in, operations.speech, maxRecordsPerDomain, 60, recordCost, "speech lines",
                        [](SnapshotDecoder& d, SpeechLineRecord& line) {
                            std::int32_t outline = 0;
                            const bool ok = d.u64(line.id, "a line id") && decodeValue(d, line.speaker) && d.string(line.text, "a line") &&
                                            d.f64(line.remaining, "a line time") && d.boolean(line.timed, "a timed flag") &&
                                            decodeReference(d, line.token) && d.string(line.font, "a line font") &&
                                            d.u32(line.color, "a line colour") && d.u32(line.outlineColor, "a line outline colour") &&
                                            d.i32(outline, "a line outline width") && d.boolean(line.showText, "a show-text flag") &&
                                            decodeReference(d, line.voice) && snap::decodePause(d, line.pause) &&
                                            decodeOptional(d, line.talking, "a talking flag",
                                                           [](SnapshotDecoder& e, std::uint64_t& v) { return e.u64(v, "a talking selection"); }) &&
                                            d.u64(line.talkingChannel, "a talking channel");
                            line.outlineWidth = outline;
                            return ok;
                        }) &&
           in.u64(operations.nextSpeechLine, "the next line id") &&
           decodeVector(in, operations.recorded, maxRecordsPerDomain, 6, 8, "recorded outcomes", decodeReference) &&
           decodeVector(in, operations.saveErrors, maxRecordsPerDomain, 10, recordCost, "save errors",
                        [](SnapshotDecoder& d, SaveErrorRecord& error) {
                            return decodeReference(d, error.coroutine) && d.string(error.message, "a save error");
                        });
}

// --- audio, lifecycle --------------------------------------------------------------------------------

void encodeAudio(ByteWriter& out, const AudioSnapshot& audio)
{
    encodeVector(out, audio.sounds, [](ByteWriter& o, const SoundRecord& sound) {
        o.string(sound.recording);
        encodeReference(o, sound.owner);
        o.u8(static_cast<std::uint8_t>(sound.bus));
        o.boolean(sound.loop);
        o.boolean(sound.stream);
        o.boolean(sound.paused);
        o.boolean(sound.ended);
        o.f32(sound.volume);
        o.f32(sound.pan);
        o.f64(sound.position);
        encodeOptional(o, sound.pause, snap::encodePause);
        encodeReference(o, sound.token);
    });
    out.string(audio.music.track);
    out.boolean(audio.music.paused);
    for (const MusicVoiceRecord& voice : audio.music.voices) {
        out.boolean(voice.active);
        out.string(voice.track);
        encodeReference(out, voice.sound);
        out.f32(voice.gain);
        out.f32(voice.target);
        out.f64(voice.rate);
    }
}

bool decodeAudio(SnapshotDecoder& in, AudioSnapshot& audio)
{
    const bool ok = decodeVector(in, audio.sounds, maxRecordsPerDomain, 40, recordCost, "sounds", [](SnapshotDecoder& d, SoundRecord& sound) {
        return d.string(sound.recording, "a recording id") && decodeReference(d, sound.owner) &&
               d.enumeration(sound.bus, AudioBus::Music, "an audio bus") && d.boolean(sound.loop, "a loop flag") &&
               d.boolean(sound.stream, "a stream flag") && d.boolean(sound.paused, "a sound pause") && d.boolean(sound.ended, "an end flag") &&
               d.f32(sound.volume, "a volume") && d.f32(sound.pan, "a pan") && d.f64(sound.position, "a sound position") &&
               decodeOptional(d, sound.pause, "a sound pause context flag", snap::decodePause) && decodeReference(d, sound.token);
    });
    if (!ok || !in.string(audio.music.track, "the music track") || !in.boolean(audio.music.paused, "the music pause")) return false;
    for (MusicVoiceRecord& voice : audio.music.voices) {
        if (!in.boolean(voice.active, "a music voice flag") || !in.string(voice.track, "a music voice track") ||
            !decodeReference(in, voice.sound) || !in.f32(voice.gain, "a music gain") || !in.f32(voice.target, "a music target") ||
            !in.f64(voice.rate, "a music rate")) {
            return false;
        }
    }
    return true;
}

} // namespace

// --- whole snapshots ---------------------------------------------------------------------------------

void encodeCompatibility(ByteWriter& out, const SnapshotCompatibility& compatibility)
{
    out.string(compatibility.gameId);
    out.u32(compatibility.schemaVersion);
    out.u32(compatibility.engineVersion);
    encodeDigest(out, compatibility.nativeApi);
    encodeDigest(out, compatibility.program);
    encodeDigest(out, compatibility.resources);
    encodeDigest(out, compatibility.media);
}

bool decodeCompatibility(SnapshotDecoder& in, SnapshotCompatibility& compatibility)
{
    return in.string(compatibility.gameId, "the game id") && in.u32(compatibility.schemaVersion, "the schema version") &&
           in.u32(compatibility.engineVersion, "the engine version") && decodeDigest(in, compatibility.nativeApi) &&
           decodeDigest(in, compatibility.program) && decodeDigest(in, compatibility.resources) && decodeDigest(in, compatibility.media);
}

std::vector<std::byte> encodeSessionSnapshot(const SessionSnapshot& snapshot)
{
    ByteWriter out;
    encodeCompatibility(out, snapshot.compatibility);
    snap::encodeScriptSnapshot(out, snapshot.script);
    encodeWorld(out, snapshot.world);
    encodeOperations(out, snapshot.operations);
    encodeAudio(out, snapshot.audio);
    out.boolean(snapshot.lifecycle.started);
    encodeReference(out, snapshot.lifecycle.startOutcome);
    encodeReference(out, snapshot.lifecycle.ready);
    out.i64(snapshot.playtimeNanoseconds);
    return out.take();
}

Result<SessionSnapshot> decodeSessionSnapshot(std::span<const std::byte> bytes)
{
    SnapshotDecoder in(bytes);
    SessionSnapshot snapshot;
    const bool ok = decodeCompatibility(in, snapshot.compatibility) && snap::decodeScriptSnapshot(in, snapshot.script) &&
                    decodeWorld(in, snapshot.world) && decodeOperations(in, snapshot.operations) && decodeAudio(in, snapshot.audio) &&
                    in.boolean(snapshot.lifecycle.started, "the started flag") && decodeReference(in, snapshot.lifecycle.startOutcome) &&
                    decodeReference(in, snapshot.lifecycle.ready) && in.i64(snapshot.playtimeNanoseconds, "the playtime") && in.finish();
    if (!ok) return std::unexpected(in.error());
    return snapshot;
}

} // namespace schuimm::adventure
