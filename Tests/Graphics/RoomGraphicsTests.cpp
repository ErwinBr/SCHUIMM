// Drawing rooms: textures for a room's actors and sprite submission of its draw list, on the fake
// renderer (no GPU).

#include "FakeRenderer.h"
#include "TestAssets.h"
#include "TestFramework.h"

#include "Animation/AnimationResourceLoader.h"
#include "Animation/AnimationTime.h"
#include "Animation/KeyframeClipLoader.h"
#include "Animation/RigLoader.h"
#include "Animation/SpriteSheetLoader.h"
#include "Core/Logging/Logger.h"
#include "Resource/Image/ImageLoader.h"
#include "Room/ActorResourceLoader.h"
#include "Graphics/Common/Camera2D.h"
#include "Room/RoomInstance.h"
#include "RoomGraphics/RoomRenderer.h"
#include "RoomGraphics/RoomTextures.h"
#include "Script/Runtime/ScriptHost.h"

#include <cmath>
#include <cstdio>
#include <memory>
#include <string_view>

using namespace schuimm;
using namespace schuimm::room;
using namespace schuimm::test;

namespace {

std::span<const std::byte> bytesOf(std::string_view text)
{
    return std::as_bytes(std::span(text.data(), text.size()));
}

// rgba_4x2.png is 4 x 2 pixels; rgb_3x1.png 3 x 1.
constexpr std::string_view animationText = R"({ "version": 1, "clips": {
  "idle": { "fps": 60, "loop": true, "frames": [
    { "image": "Images/rgba_4x2.png", "source": [0, 0, 2, 2], "pivot": [1, 2], "hold": 2 },
    { "image": "Images/rgba_4x2.png", "source": [2, 0, 2, 2], "pivot": [0, 2], "hold": 2 } ] },
  "glow": { "fps": 60, "loop": true, "frames": [ { "image": "Images/rgb_3x1.png", "hold": 1 } ] } } })";

constexpr std::string_view actorText = R"({ "version": 1, "id": "blob",
  "animation_resources": { "main": "Anim/blob.anim.json" },
  "animations": {
    "idle": { "west": { "resource": "main", "clip": "idle" },
              "east": { "resource": "main", "clip": "idle", "flip_x": true }, "fallback": "west" },
    "glow": { "any": { "resource": "main", "clip": "glow" } } },
  "default_animation": "idle", "default_facing": "west" })";

struct Scene {
    Logger logger{LogLevel::Error};
    script::ScriptHost host{logger};
    LoadedRoom room;

    explicit Scene(std::string_view animation = animationText, std::string_view spriteSheet = {})
    {
        const AssetLocator locator = testAssetLocator();
        const animation::ImageSizeFunction sizes = [&locator](const AssetPath& image) -> Result<Extent2D> {
            auto info = loadImageInfo(locator, image);
            if (!info) return std::unexpected(info.error());
            return info->size;
        };
        // One optional spritesheet, Anim/blob.sprites.json, decoded with the real image sizes.
        animation::SpriteSheetFunction sheets;
        if (!spriteSheet.empty()) {
            auto sheet = animation::decodeSpriteSheet(bytesOf(spriteSheet), "blob.sprites.json", sizes);
            REQUIRE(sheet.has_value());
            sheets = [shared = std::make_shared<const animation::SpriteSheet>(std::move(*sheet))](const AssetPath& path)
                -> Result<std::shared_ptr<const animation::SpriteSheet>> {
                if (path.view() != "Anim/blob.sprites.json") return makeError(ErrorCode::NotFound, "no such sheet");
                return shared;
            };
        }
        auto decoded = animation::decodeAnimationResource(bytesOf(animation), "blob.anim.json", sizes, sheets);
        REQUIRE(decoded.has_value());
        const auto shared = std::make_shared<const animation::AnimationResource>(std::move(*decoded));
        const AnimationResolver resolver = [shared](const AssetPath&) -> Result<std::shared_ptr<const animation::AnimationResource>> {
            return shared;
        };
        auto actor = decodeActorResource(bytesOf(actorText), "blob.actor.json", resolver);
        REQUIRE(actor.has_value());
        const auto actorResource = std::make_shared<const ActorResource>(std::move(*actor));

        RoomResource resource;
        resource.id = "test";
        resource.size = {100, 100};
        const AssetPath actorPath = AssetPath::parse("Actors/blob.actor.json").value();
        resource.actors.push_back(ActorPlacement{"front", actorPath, {10, 50}, std::nullopt, std::nullopt, Vec2{2.0f, 2.0f}, std::nullopt, std::nullopt});
        resource.actors.push_back(ActorPlacement{"back", actorPath, {30, 20}, Facing::East, std::nullopt, std::nullopt, std::nullopt, std::nullopt});
        resource.actors.push_back(ActorPlacement{"hidden", actorPath, {50, 90}, std::nullopt, std::string("glow"), std::nullopt, false, std::nullopt});
        room = LoadedRoom{std::make_shared<const RoomResource>(std::move(resource)), nullptr,
                          {actorResource, actorResource, actorResource}, nullptr, {}, {}};
    }
};

} // namespace

SCHUIMM_TEST(RoomGraphics_PreparesOneTexturePerImage)
{
    Scene scene;
    FakeRenderer renderer;
    const AssetLocator locator = testAssetLocator();
    ResourceCache<Image> images(locator, loadImage);
    TextureCache textures(renderer, images);
    {
        auto prepared = RoomTextures::prepare(textures, scene.room);
        REQUIRE(prepared.has_value());
        CHECK_EQ(prepared->size(), std::size_t{2}); // Three actors, three clips, two images.
        CHECK_EQ(renderer.texturesCreated, 2);
        CHECK(prepared->find(AssetPath::parse("Images/rgba_4x2.png").value()) != nullptr);
        CHECK(prepared->find(AssetPath::parse("Images/other.png").value()) == nullptr);
        // Preparing again (another room using the same images) reuses the textures.
        auto again = RoomTextures::prepare(textures, scene.room);
        REQUIRE(again.has_value());
        CHECK_EQ(renderer.texturesCreated, 2);
        // The decoded images are not needed any more.
        images.unloadAll();
        textures.unloadAll();
        CHECK_EQ(renderer.liveTextures, 2); // Kept alive by the RoomTextures.
    }
    CHECK_EQ(renderer.liveTextures, 0);
}

SCHUIMM_TEST(RoomGraphics_RejectsFramesThatDoNotFitTheTexture)
{
    // The header said 8 x 2 (a stale size); the texture is 4 x 2.
    Scene scene;
    RoomResource resource = *scene.room.resource;
    auto clip = *scene.room.actors[0]->animationResources.at("main").resource;
    clip.clips[1].frames[0].sprite.source = RectI{2, 0, 4, 2};
    auto changedAnimation = std::make_shared<const animation::AnimationResource>(clip);
    ActorResource actor = *scene.room.actors[0];
    actor.animationResources.at("main").resource = changedAnimation;
    LoadedRoom room = scene.room;
    room.actors = {std::make_shared<const ActorResource>(actor)};
    room.resource = std::make_shared<const RoomResource>(RoomResource{resource.id, resource.size, {}, {}, {}, {}, {},
                                                                      {}, {resource.actors[0]}});

    FakeRenderer renderer;
    const AssetLocator locator = testAssetLocator();
    ResourceCache<Image> images(locator, loadImage);
    TextureCache textures(renderer, images);
    const auto prepared = RoomTextures::prepare(textures, room);
    REQUIRE(!prepared.has_value());
    CHECK(prepared.error().code == ErrorCode::InvalidData);
    CHECK(prepared.error().message.find("clips.idle.frames[0]: source rectangle does not fit the 4x2 texture") !=
          std::string::npos);
}

SCHUIMM_TEST(RoomGraphics_SubmitsVisibleActorsBackToFront)
{
    Scene scene;
    FakeRenderer renderer;
    const AssetLocator locator = testAssetLocator();
    ResourceCache<Image> images(locator, loadImage);
    TextureCache textures(renderer, images);
    const auto prepared = RoomTextures::prepare(textures, scene.room).value();
    const auto instance = RoomInstance::create(scene.room, scene.host).value();

    REQUIRE(drawRoom(renderer, instance->drawList(), prepared, 5).has_value());
    // "hidden" is invisible; "back" (y 20) is drawn before "front" (y 50).
    REQUIRE(renderer.sprites.size() == 2);
    const Sprite& back = renderer.sprites[0];
    const Sprite& front = renderer.sprites[1];
    const Texture* sheet = prepared.find(AssetPath::parse("Images/rgba_4x2.png").value());
    CHECK(back.texture == sheet);
    CHECK(front.texture == sheet);
    CHECK_EQ(back.layer, 5);
    // back: facing east, idle mirrored; frame 0 source [0, 0, 2, 2], pivot [1, 2] -> mirrored 1.
    CHECK(back.flipX);
    CHECK(back.source == (RectF{0, 0, 2, 2}));
    CHECK(back.destination == (RectF{29, 18, 2, 2}));
    // front: scale 2, facing west; pivot [1, 2].
    CHECK(!front.flipX);
    CHECK(front.destination == (RectF{8, 46, 4, 4}));

    // Drawing again without updating gives the same sprites; updating changes frames.
    renderer.sprites.clear();
    REQUIRE(drawRoom(renderer, instance->drawList(), prepared).has_value());
    CHECK(renderer.sprites[1].source == (RectF{0, 0, 2, 2}));
    instance->update(2.0 / 60.0);
    renderer.sprites.clear();
    REQUIRE(drawRoom(renderer, instance->drawList(), prepared).has_value());
    // Frame 1: source [2, 0, 2, 2], pivot [0, 2]: the ground point (10, 50) stays put.
    CHECK(renderer.sprites[1].source == (RectF{2, 0, 2, 2}));
    CHECK(renderer.sprites[1].destination == (RectF{10, 46, 4, 4}));
    // The invisible actor animated too.
    CHECK_EQ(instance->actor("hidden")->player().timelineFrame(), std::uint64_t{0}); // 1-tick loop: 2 % 1.
    CHECK_EQ(instance->actor("front")->player().timelineFrame(), std::uint64_t{2});
}

SCHUIMM_TEST(RoomGraphics_MissingTexturesSubmitNothing)
{
    Scene scene;
    FakeRenderer renderer;
    const auto instance = RoomInstance::create(scene.room, scene.host).value();
    const RoomTextures empty;
    const auto status = drawRoom(renderer, instance->drawList(), empty);
    REQUIRE(!status.has_value());
    CHECK(status.error().code == ErrorCode::NotFound);
    CHECK(renderer.sprites.empty());
}

SCHUIMM_TEST(RoomGraphics_DrawsLayersAndRoomArtworkInDepthOrder)
{
    Scene scene;
    RoomResource resource = *scene.room.resource;
    const AssetPath background = AssetPath::parse("Images/rgb_3x1.png").value();
    const AssetPath sheet = AssetPath::parse("Images/rgba_4x2.png").value();
    SceneryLayerDefinition backdrop;
    backdrop.id = "backdrop";
    backdrop.sprite = background; // At the origin (y 0): behind everything else.
    SceneryLayerDefinition rock;
    rock.id = "rock";
    rock.sprite = sheet;
    rock.position = {20, 60}; // In front of "front" (y 50).
    rock.pivot = {2, 2};
    resource.layers = {backdrop, rock};
    LoadedRoom room = scene.room;
    room.resource = std::make_shared<const RoomResource>(resource);
    room.imageSizes = {{background, {3, 1}}, {sheet, {4, 2}}};

    FakeRenderer renderer;
    const AssetLocator locator = testAssetLocator();
    ResourceCache<Image> images(locator, loadImage);
    TextureCache textures(renderer, images);
    const auto prepared = RoomTextures::prepare(textures, room).value();
    CHECK_EQ(prepared.size(), std::size_t{2}); // The rock shares the actors' sheet.
    const auto instance = RoomInstance::create(room, scene.host).value();
    REQUIRE(drawRoom(renderer, instance->drawList(), prepared).has_value());
    REQUIRE(renderer.sprites.size() == 4);
    CHECK(renderer.sprites[0].texture == prepared.find(background));
    CHECK(renderer.sprites[0].destination == (RectF{0, 0, 3, 1}));
    CHECK(renderer.sprites[3].destination == (RectF{18, 58, 4, 2})); // The rock, last (deepest y).

    // A header size that does not match the texture is caught when preparing.
    room.imageSizes[background] = {6, 1};
    const auto mismatch = RoomTextures::prepare(textures, room);
    REQUIRE(!mismatch.has_value());
    CHECK(mismatch.error().code == ErrorCode::InvalidData);
}

SCHUIMM_TEST(RoomGraphics_DrawsProjectionRotationTintAndOpacity)
{
    Scene scene;
    RoomResource resource = *scene.room.resource;
    const AssetPath sheet = AssetPath::parse("Images/rgba_4x2.png").value();
    SceneryLayerDefinition sky; // Fixed on the screen, tinted and translucent.
    sky.id = "sky";
    sky.sprite = sheet;
    sky.position = {0, -10};
    sky.appearance.parallax = {0, 0};
    sky.appearance.zoomFactor = 0;
    sky.appearance.tint = 0xFF8000FFu;
    sky.appearance.opacity = 0.5f;
    SceneryLayerDefinition sign; // Turned a quarter and mirrored around its anchor.
    sign.id = "sign";
    sign.sprite = sheet;
    sign.position = {40, 5};
    sign.pivot = {1, 2};
    sign.appearance.rotation = 90.0f;
    sign.appearance.flipX = true;
    SceneryLayerDefinition ghost; // Transparent: not drawn.
    ghost.id = "ghost";
    ghost.sprite = sheet;
    ghost.position = {60, 6};
    ghost.appearance.opacity = 0.0f;
    resource.layers = {sky, sign, ghost};
    LoadedRoom room = scene.room;
    room.resource = std::make_shared<const RoomResource>(resource);
    room.imageSizes = {{sheet, {4, 2}}};

    FakeRenderer renderer;
    const AssetLocator locator = testAssetLocator();
    ResourceCache<Image> images(locator, loadImage);
    TextureCache textures(renderer, images);
    const auto prepared = RoomTextures::prepare(textures, room).value();
    const auto instance = RoomInstance::create(room, scene.host).value();

    Camera2D camera({200, 100});
    camera.setZoom(2.0f);
    camera.setPosition({70, 30});
    // The room's normal projection is exactly the camera's.
    const SceneView view = sceneView(camera);
    CHECK(sceneProjection(view) == camera.viewTransform());
    camera.setPixelSnap(true);
    camera.setPosition({70.3f, 30.6f});
    CHECK(sceneProjection(sceneView(camera)) == camera.viewTransform());
    camera.setPixelSnap(false);
    camera.setPosition({70, 30});

    renderer.setView(camera.viewTransform());
    REQUIRE(drawRoom(renderer, instance->drawList(view), prepared).has_value());
    CHECK(renderer.view() == camera.viewTransform()); // The caller's view is restored.
    REQUIRE(renderer.sprites.size() == 4);           // sky, sign, back, front; not the ghost.
    const Sprite& drawnSky = renderer.sprites[0];
    CHECK(renderer.spriteViews[0] == Transform2D::identity()); // p = 0, f = 0: room = screen.
    CHECK(drawnSky.tint == (Color{1.0f, 128.0f / 255.0f, 0.0f, 0.5f}));
    const Sprite& drawnSign = renderer.sprites[1];
    CHECK(renderer.spriteViews[1] == camera.viewTransform());
    CHECK(drawnSign.flipX);
    CHECK(drawnSign.destination == (RectF{37, 3, 4, 2})); // Mirrored around x 40: pivot 1 of 4 → 3 left of it.
    CHECK(drawnSign.origin == (Vec2{3, 2}));
    CHECK(std::fabs(drawnSign.rotation - 1.5707964f) < 1e-6f);
    CHECK(drawnSign.tint == Color::white());
}

// Milestone 4.9 Part II: the environmental light multiplies the manual tint; the opacity stays
// the alpha (the batch premultiplies once), and white light is no light.
SCHUIMM_TEST(RoomGraphics_LightMultipliesTheManualTint)
{
    const LightColor light{0.5f, 1.0f, 0.25f};
    CHECK(tintColor(0xFF8000FFu, 0.5f, light) == (Color{0.5f, 128.0f / 255.0f, 0.0f, 0.5f}));
    CHECK(tintColor(0xFFFFFFFFu, 1.0f, light) == (Color{0.5f, 1.0f, 0.25f, 1.0f}));
    CHECK(tintColor(0x336699FFu, 0.75f, neutralLight) == tintColor(0x336699FFu, 0.75f));
    CHECK(tintColor(0x336699FFu, 0.75f, {0.0f, 0.0f, 0.0f}) == (Color{0.0f, 0.0f, 0.0f, 0.75f}));
    Sprite sprite;
    applyAppearance(sprite, {}, 0.0f, 0x808080FFu, 0.25f, {1.0f, 0.0f, 0.5f});
    CHECK(sprite.tint == (Color{128.0f / 255.0f, 0.0f, 64.0f / 255.0f, 0.25f}));
    TextAppearance text;
    text.color = 0xFFFFFFFFu;
    text.outlineColor = 0x00000080u;
    const TextPaint paint = textPaint(text, 0, 0xFFFFFFFFu, 0.5f, light);
    CHECK(paint.fill == (Color{0.5f, 1.0f, 0.25f, 0.5f}));
    CHECK(paint.outline.a == 128.0f / 255.0f * 0.5f);
}

SCHUIMM_TEST(RoomGraphics_TextScalesAndTurnsAboutItsAnchor)
{
    RoomDrawItem item;
    item.anchor = {100, 50};
    item.rotation = 90.0f;
    item.textScale = {2.0f, 2.0f};
    const Transform2D base = Transform2D::translation({-10, -20});
    const Transform2D view = textView(base, item);
    const auto near = [](Vec2 a, Vec2 b) { return std::fabs(a.x - b.x) < 1e-4f && std::fabs(a.y - b.y) < 1e-4f; };
    CHECK(near(view.apply({100, 50}), {90, 30}));  // The anchor stays (then the projection).
    CHECK(near(view.apply({103, 50}), {90, 36}));  // 3 to the right: twice as far, turned clockwise.
    item.textScale = {1.0f, 1.0f};
    item.rotation = 0.0f;
    CHECK(textView(base, item) == base);
}

SCHUIMM_TEST(RoomGraphics_PreparesAndDrawsAnimatedObjects)
{
    // An animated room object (no actors): its frames' images are prepared with the room, and
    // it is drawn with its current frame, pivot on its position.
    Scene scene;
    const auto animation = scene.room.actors[0]->animationResources.at("main").resource;
    ObjectAnimationConfig config;
    config.resources.emplace("main", AssetPath::parse("Anim/blob.anim.json").value());
    config.animations.emplace("idle", ObjectClipMapping{"main", "idle"});
    config.defaultAnimation = "idle";
    const AnimationLoader load = [animation](const AssetPath&) -> Result<std::shared_ptr<const animation::AnimationResource>> {
        return animation;
    };
    auto set = resolveObjectAnimations(config, load);
    REQUIRE(set.has_value());
    RoomResource resource;
    resource.id = "objects";
    resource.size = {100, 100};
    resource.objects.push_back(RoomObjectDefinition{"fan", std::nullopt, config, std::nullopt, {}, {40, 60}, {}});
    const LoadedRoom room{std::make_shared<const RoomResource>(std::move(resource)), nullptr, {}, nullptr, {}, {*set}};

    FakeRenderer renderer;
    const AssetLocator locator = testAssetLocator();
    ResourceCache<Image> images(locator, loadImage);
    TextureCache textures(renderer, images);
    const auto prepared = RoomTextures::prepare(textures, room);
    REQUIRE(prepared.has_value());
    CHECK_EQ(prepared->size(), std::size_t{2}); // Every clip of the resource: rgba_4x2 and rgb_3x1.
    const auto instance = RoomInstance::create(room, scene.host).value();
    REQUIRE(drawRoom(renderer, instance->drawList(), *prepared).has_value());
    REQUIRE(renderer.sprites.size() == 1);
    CHECK(renderer.sprites[0].texture == prepared->find(AssetPath::parse("Images/rgba_4x2.png").value()));
    CHECK(renderer.sprites[0].source == (RectF{0, 0, 2, 2}));
    CHECK(renderer.sprites[0].destination == (RectF{39, 58, 2, 2})); // Pivot (1, 2) on (40, 60).
    instance->update(2.0 / 60.0);
    renderer.sprites.clear();
    REQUIRE(drawRoom(renderer, instance->drawList(), *prepared).has_value());
    CHECK(renderer.sprites[0].source == (RectF{2, 0, 2, 2}));
    CHECK(renderer.sprites[0].destination == (RectF{40, 58, 2, 2})); // Pivot (0, 2).
    CHECK_EQ(renderer.texturesCreated, 2); // Playback never creates textures.
}

// Milestone 4.10 Part I: an idle clip on two pages of a spritesheet (rgba_4x2.png and
// interlaced_rgba_5x5.png), and a standalone image.
constexpr std::string_view pagedSheet = R"({ "version": 1,
  "pages": { "small": "Images/rgba_4x2.png", "large": "Images/interlaced_rgba_5x5.png" },
  "sprites": { "one": { "page": "small", "source": [0, 0, 2, 2], "pivot": [1, 2] },
               "two": { "page": "large", "source": [1, 1, 3, 4], "pivot": [1, 4] } } })";
constexpr std::string_view pagedAnimation = R"({ "version": 1, "spritesheets": { "blob": "Anim/blob.sprites.json" }, "clips": {
  "idle": { "fps": 30, "loop": true, "frames": [ { "sheet": "blob", "sprite": "one" }, { "sheet": "blob", "sprite": "two" } ] },
  "glow": { "fps": 60, "loop": true, "frames": [ { "image": "Images/rgb_3x1.png" } ] } } })";

SCHUIMM_TEST(RoomGraphics_SwitchesTexturePagesAsTheClipAdvances)
{
    Scene scene(pagedAnimation, pagedSheet);
    FakeRenderer renderer;
    const AssetLocator locator = testAssetLocator();
    ResourceCache<Image> images(locator, loadImage);
    TextureCache textures(renderer, images);
    const auto prepared = RoomTextures::prepare(textures, scene.room).value();
    CHECK_EQ(renderer.texturesCreated, 3); // Both pages and the glow image, each once.
    const Texture* small = prepared.find(AssetPath::parse("Images/rgba_4x2.png").value());
    const Texture* large = prepared.find(AssetPath::parse("Images/interlaced_rgba_5x5.png").value());
    REQUIRE(small != nullptr);
    REQUIRE(large != nullptr);
    const auto instance = RoomInstance::create(scene.room, scene.host).value();
    const std::uint64_t generation = instance->actor("front")->player().playbackGeneration();

    const auto draw = [&] {
        renderer.sprites.clear();
        REQUIRE(drawRoom(renderer, instance->drawList(), prepared).has_value());
        REQUIRE(renderer.sprites.size() == 2);
    };
    // Page "small": back (mirrored, at 30, 20) then front (scale 2, at 10, 50).
    draw();
    CHECK(renderer.sprites[0].texture == small);
    CHECK(renderer.sprites[0].flipX);
    CHECK(renderer.sprites[0].source == (RectF{0, 0, 2, 2}));
    CHECK(renderer.sprites[0].destination == (RectF{29, 18, 2, 2}));
    CHECK(renderer.sprites[1].texture == small);
    CHECK(renderer.sprites[1].destination == (RectF{8, 46, 4, 4}));
    // Page "large": the other texture, its own source and pivot; the order stays back to front.
    instance->update(1.0 / 30.0);
    draw();
    CHECK(renderer.sprites[0].texture == large);
    CHECK(renderer.sprites[0].source == (RectF{1, 1, 3, 4}));
    // Mirrored: the pivot becomes 3 - 1 = 2 from the left edge, the ground point stays at x 30.
    CHECK(renderer.sprites[0].flipX);
    CHECK(renderer.sprites[0].destination == (RectF{28, 16, 3, 4}));
    CHECK(renderer.sprites[1].texture == large);
    CHECK(renderer.sprites[1].destination == (RectF{8, 42, 6, 8}));
    // Back to the first page; playback was never restarted by a change of page.
    instance->update(1.0 / 30.0);
    draw();
    CHECK(renderer.sprites[0].texture == small);
    CHECK(renderer.sprites[1].source == (RectF{0, 0, 2, 2}));
    CHECK_EQ(instance->actor("front")->player().playbackGeneration(), generation);
    CHECK_EQ(instance->actor("front")->player().position(), std::uint64_t{0});
    CHECK_EQ(renderer.texturesCreated, 3);
}

SCHUIMM_TEST(RoomGraphics_AnOversizedPageFailsWithItsPath)
{
    // Loading reads only the page headers; the texture is what the GPU refuses.
    Scene scene(pagedAnimation, pagedSheet);
    FakeRenderer renderer;
    renderer.maxTextureSize = 4; // The 5 x 5 page is too large.
    const AssetLocator locator = testAssetLocator();
    ResourceCache<Image> images(locator, loadImage);
    TextureCache textures(renderer, images);
    const auto prepared = RoomTextures::prepare(textures, scene.room);
    REQUIRE(!prepared.has_value());
    CHECK(prepared.error().message.contains("Images/interlaced_rgba_5x5.png"));
}

// Milestone 4.10 Part II: a rigged actor. Its rig's rest sprites and its clips' sprites are all
// prepared with the room (a sprite only a clip switches to as well); it is drawn as its node
// sprites, back to front, each with its full transform and its node's opacity and tint.
SCHUIMM_TEST(RoomGraphics_PreparesAndDrawsRiggedActors)
{
    const AssetLocator locator = testAssetLocator();
    const animation::ImageSizeFunction sizes = [&locator](const AssetPath& image) -> Result<Extent2D> {
        auto info = loadImageInfo(locator, image);
        if (!info) return std::unexpected(info.error());
        return info->size;
    };
    auto rig = animation::decodeRig(bytesOf(R"({ "version": 1, "nodes": [
        { "name": "body", "opacity": 0.5, "tint": "#808080", "draw_order": 1,
          "sprite": { "image": "Images/rgba_4x2.png", "pivot": [2, 2] } },
        { "name": "hat", "parent": "body", "position": [0, -2], "rotation": 90,
          "sprite": { "image": "Images/rgb_3x1.png", "pivot": [0, 1] } } ] })"),
                                    "blob.rig.json", sizes, {});
    REQUIRE(rig.has_value());
    auto clip = animation::decodeKeyframeClip(bytesOf(R"({ "version": 1, "fps": 10, "length": 10, "loop": true, "tracks": [
        { "node": "hat", "property": "sprite", "keyframes": [
          { "frame": 0, "value": { "image": "Images/rgb_3x1.png", "pivot": [0, 1] } },
          { "frame": 5, "value": { "image": "Images/interlaced_rgba_5x5.png", "pivot": [0, 5] } } ] } ] })"),
                                              "blob.clip.json", sizes, {});
    REQUIRE(clip.has_value());
    const auto sharedRig = std::make_shared<const animation::Rig>(std::move(*rig));
    const auto sharedClip = std::make_shared<const animation::KeyframeClip>(std::move(*clip));
    const RigResolvers rigs{
        [sharedRig](const AssetPath&) -> Result<std::shared_ptr<const animation::Rig>> { return sharedRig; },
        [sharedClip](const AssetPath&) -> Result<std::shared_ptr<const animation::KeyframeClip>> { return sharedClip; }};
    auto actor = decodeActorResource(bytesOf(R"({ "version": 1, "id": "blob", "rig": "Anim/blob.rig.json",
        "animations": { "idle": { "any": { "clip": "Anim/blob.clip.json" } } },
        "default_animation": "idle", "default_facing": "south" })"),
                                     "blob.actor.json", {}, rigs);
    if (!actor) std::fprintf(stderr, "%s\n", actor.error().message.c_str());
    REQUIRE(actor.has_value());
    RoomResource resource;
    resource.id = "rigged";
    resource.size = {100, 100};
    resource.actors.push_back(ActorPlacement{"blob", AssetPath::parse("Actors/blob.actor.json").value(), {40, 60},
                                             std::nullopt, std::nullopt, Vec2{2.0f, 2.0f}, std::nullopt, std::nullopt});
    const LoadedRoom room{std::make_shared<const RoomResource>(std::move(resource)), nullptr,
                          {std::make_shared<const ActorResource>(std::move(*actor))}, nullptr, {}, {}};

    FakeRenderer renderer;
    ResourceCache<Image> images(locator, loadImage);
    TextureCache textures(renderer, images);
    const auto prepared = RoomTextures::prepare(textures, room);
    REQUIRE(prepared.has_value());
    CHECK_EQ(prepared->size(), std::size_t{3});
    CHECK(prepared->find(AssetPath::parse("Images/interlaced_rgba_5x5.png").value()) != nullptr);

    Logger logger{LogLevel::Error};
    script::ScriptHost host{logger};
    const auto instance = RoomInstance::create(room, host).value();
    REQUIRE(drawRoom(renderer, instance->drawList(), *prepared).has_value());
    REQUIRE(renderer.sprites.size() == 2);
    // The hat first (draw order 0), turned a quarter clockwise about its pivot, then the body.
    const Sprite& hat = renderer.sprites[0];
    const Sprite& body = renderer.sprites[1];
    CHECK(hat.texture == prepared->find(AssetPath::parse("Images/rgb_3x1.png").value()));
    CHECK(hat.destination == (RectF{0, 0, 3, 1}));
    REQUIRE(hat.transform.has_value() && body.transform.has_value());
    // Body: pivot (2, 2) on the ground point, scaled by 2.
    const Vec2 bodyCorner = body.transform->apply({0, 0});
    CHECK_NEAR(bodyCorner.x, 36, 1e-4);
    CHECK_NEAR(bodyCorner.y, 56, 1e-4);
    // Hat: its pivot (0, 1) on (0, -2) of the body, turned: (3, 1) - pivot = (3, 0) -> (0, 3).
    const Vec2 hatPivot = hat.transform->apply({0, 1});
    CHECK_NEAR(hatPivot.x, 40, 1e-4);
    CHECK_NEAR(hatPivot.y, 56, 1e-4);
    const Vec2 hatTip = hat.transform->apply({3, 1});
    CHECK_NEAR(hatTip.x, 40, 1e-4);
    CHECK_NEAR(hatTip.y, 62, 1e-4);
    // Opacity and tint are inherited by the hat; tint is premultiplied later, in the batcher.
    CHECK_NEAR(body.tint.a, 0.5, 1e-4);
    CHECK_NEAR(hat.tint.a, 0.5, 1e-4);
    CHECK_NEAR(hat.tint.r, 128.0 / 255.0, 1e-4);
    // Milestone 4.10 Part IV: the whole rig turns about the ground point (40, 60); the body's
    // corner (-4, -4) from it comes to (4, -4).
    ActorInstance* blob = instance->actor("blob");
    REQUIRE(blob != nullptr);
    Appearance turned = blob->appearance();
    turned.rotation = 90.0f;
    REQUIRE(blob->setAppearance(turned).has_value());
    renderer.sprites.clear();
    REQUIRE(drawRoom(renderer, instance->drawList(), *prepared).has_value());
    REQUIRE(renderer.sprites.size() == 2);
    REQUIRE(renderer.sprites[1].transform.has_value());
    const Vec2 turnedCorner = renderer.sprites[1].transform->apply({0, 0});
    CHECK_NEAR(turnedCorner.x, 44, 1e-4);
    CHECK_NEAR(turnedCorner.y, 56, 1e-4);
    turned.rotation = 0.0f;
    REQUIRE(blob->setAppearance(turned).has_value());
    // Half way through the clip the hat switches to a sprite only the clip names.
    instance->update(0.5);
    renderer.sprites.clear();
    REQUIRE(drawRoom(renderer, instance->drawList(), *prepared).has_value());
    REQUIRE(renderer.sprites.size() == 2);
    CHECK(renderer.sprites[0].texture == prepared->find(AssetPath::parse("Images/interlaced_rgba_5x5.png").value()));
    CHECK_EQ(renderer.texturesCreated, 3);
}
