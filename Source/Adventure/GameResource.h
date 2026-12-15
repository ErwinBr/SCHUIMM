#pragma once

// The game resource (*.game.json), format version 1: a game's scripting environment and
// optional cursor and pixel snapping settings.
//
//   { "version": 1,
//     "id": "kitchen_demo",
//     "program": "Scripts/Game.schb",
//     "global_scripts": ["Scripts/Global.sch", "Scripts/Interface.sch"],
//     "rooms": ["Rooms/Kitchen/Kitchen.room.json", "Rooms/Garden/Garden.room.json"] }
//
//   * program: the game's compiled program (.schb), which holds every script of the game. The
//     runtime loads it; the build writes it.
//   * global_scripts: script sources (.sch) with game-wide declarations only. Room scripts and
//     actor scripts are found through the rooms' resources (their "script" and their actor
//     placements' actor resources), so they are not listed here.
//   * rooms: the room resources (.room.json) of the game, in a fixed order (the build compiles
//     their scripts; the runtime only enters these rooms).
//   * No duplicates in either list. At least one room.
//
// Source level and runtime use the same file: the build reads the sources (global_scripts and,
// through rooms, the room and actor scripts) and writes `program`; the shipped runtime reads
// `program`, `rooms` and the optional settings, and never compiles anything.
// Unknown properties and other versions are errors ("<source>: <path>: <reason>", InvalidData).

#include "Animation/AnimationResource.h"
#include "Core/Common/Error.h"
#include "Core/Common/Geometry.h"
#include "Resource/AssetLocator.h"
#include "Resource/AssetPath.h"
#include "Room/ActorLibrary.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace schuimm {
class Image;
template <typename T> class ResourceCache;
}

namespace schuimm::adventure {

inline constexpr int gameResourceVersion = 1;

// A software cursor: an image with its hotspot, or a clip of an animation resource whose
// frames' pivots are the hotspot (Adventure.md, "Animated cursors").
struct CursorDefinition {
    std::string id;
    std::optional<AssetPath> image; // A static cursor's.
    Vec2 hotspot;                   // A static cursor's.
    std::optional<AssetPath> animation; // An animated cursor's .anim.json,
    std::string clip;                   // and its clip,
    animation::AnimationClipRef resolved; // resolved by loadGameResource (invalid until then).

    [[nodiscard]] bool isAnimated() const noexcept { return animation.has_value(); }
};

// A named font: a font file at one pixel size. Text objects and speech refer to it by id.
struct FontDefinition {
    std::string id;
    AssetPath file;
    int size = 0; // Pixels, 1..maxFontSize.
};

inline constexpr int maxFontSize = 256;

// A named recording (`"audio"`): an id and a WAV or Ogg Vorbis file. The same recording can be a
// sound effect, a voice line or music; how it is played decides its bus.
struct AudioDefinition {
    std::string id;
    AssetPath file;
};

// How room transitions look by default (`"transition"`): change_room() and fade_in()/fade_out()
// use these unless a call says otherwise (Adventure.md, "Room fades").
enum class TransitionEffect : std::uint8_t { Immediate, Fade }; // The script enum Transition, in order.
// The longest room transition phase or fade (room or interface), in seconds: the game resource's
// "transition.duration" and the natives' durations stay within it.
inline constexpr double maxFadeSeconds = 3600.0;

// A transition colour is opaque: a fully faded transition hides the room swap.
[[nodiscard]] constexpr bool isOpaqueColor(std::uint32_t rgba) noexcept { return (rgba & 0xFFu) == 0xFFu; }

struct TransitionSettings {
    TransitionEffect effect = TransitionEffect::Immediate;
    float duration = 0.5f;              // Seconds per fade phase (out, then in).
    std::uint32_t color = 0x000000FFu;  // RGBA.
};

// The game-wide speech settings (`"speech"`): how lines look, where they may go, how long they
// stay. Entities override the look (room::SpeechStyle); scripts change the speed and advancement.
struct SpeechSettings {
    std::optional<std::string> font;   // A font id; default: the first declared font.
    std::uint32_t color = 0xFFFFFFFFu;
    std::uint32_t outlineColor = 0x000000FFu;
    int outlineWidth = 2;
    float maxWidth = 600.0f;           // Virtual-screen pixels.
    float margin = 20.0f;              // Kept free at every screen edge.
    float speed = 20.0f;               // Characters (code points) per second.
    bool autoAdvance = true;
};

inline constexpr float minSpeechSpeed = 1.0f;
inline constexpr float maxSpeechSpeed = 1000.0f;

// capture_thumbnail() (Adventure.md, "Thumbnails"): the image fits in a bounding box, the game's
// `"thumbnail": {"width", "height"}` (default 320 x 180) or the native's explicit size, each side
// 1 to maxThumbnailSize pixels.
inline constexpr int maxThumbnailSize = 4096;
// The game's virtual resolution (`"resolution": {"width", "height"}`, default 640 x 360): the size
// of the screen its rooms and interfaces are authored for, which the host scales to the window
// (nearest-pixel when `"pixel_perfect"`, smooth otherwise). Each side 16 to 8192 pixels.
inline constexpr Extent2D defaultGameResolution{640, 360};
inline constexpr int minGameResolution = 16;
inline constexpr int maxGameResolution = 8192;
inline constexpr Extent2D defaultThumbnailSize{320, 180};
// The size of a thumbnail of a `virtualSize` game that fits in `bounds`: the game's aspect ratio
// is kept, it is never enlarged, and each side is at least 1 pixel. A 4:3 game in 320 x 180
// gives 240 x 180.
[[nodiscard]] Extent2D thumbnailSize(Extent2D virtualSize, Extent2D bounds) noexcept;

// How the game is exported as a branded release (`"export"`; Releasing.md): build-time packaging
// settings, not used by the running game. The game build checks them; the CMake export reads
// them for the launcher's name, identifier, icon and file names.
struct ExportSettings {
    std::string name;       // The application's display name (window title, bundle and file metadata).
    std::string identifier; // Reverse-DNS application id ("org.example.mygame").
    AssetPath icon;         // A square PNG, at least minExportIconSize pixels.
    std::string file;       // The base name of the executable, bundle and game file ("MyGame").

    friend bool operator==(const ExportSettings&, const ExportSettings&) = default;
};

inline constexpr std::size_t maxExportNameLength = 64;
inline constexpr std::size_t maxExportIdentifierLength = 128;
inline constexpr std::size_t maxExportFileLength = 64;
inline constexpr int minExportIconSize = 256;

// Each check of ExportSettings, shared by the JSON decoder and the compiled reader: the reason a
// value is refused, or nothing. A name: 1 to 64 bytes of UTF-8 without control characters, not
// blank at either end. An identifier: at most 128 characters, at least two dot-separated labels
// of ASCII letters, digits and '-', each starting with a letter. A file name: 1 to 64 ASCII
// letters, digits, '-' and '_', starting with a letter or digit. The icon: a .png asset.
[[nodiscard]] std::optional<std::string> checkExportName(std::string_view name);
[[nodiscard]] std::optional<std::string> checkExportIdentifier(std::string_view identifier);
[[nodiscard]] std::optional<std::string> checkExportFile(std::string_view file);
[[nodiscard]] std::optional<std::string> checkExportIcon(const AssetPath& icon);

// Each list of a game definition (global scripts, rooms, cursors, items, interfaces, fonts,
// audio): enforced by the JSON loader and the compiled reader.
inline constexpr std::size_t maxGameEntries = 65536;

struct GameResource {
    std::string id;
    AssetPath program;
    std::vector<AssetPath> globalScripts;
    std::vector<AssetPath> rooms;
    std::vector<CursorDefinition> cursors;
    std::optional<std::size_t> defaultCursor;
    bool pixelPerfect = false;
    std::vector<AssetPath> items{};
    std::vector<AssetPath> interfaces{};
    std::vector<FontDefinition> fonts{};
    SpeechSettings speech{};
    TransitionSettings transition{};
    std::vector<AudioDefinition> audio{};
    Extent2D thumbnail = defaultThumbnailSize; // The bounds of capture_thumbnail().
    Extent2D resolution = defaultGameResolution; // The virtual screen (see defaultGameResolution).
    std::optional<ExportSettings> exportSettings{}; // `"export"`: absent, the game is not exportable.

    [[nodiscard]] bool hasRoom(const AssetPath& room) const noexcept;
    [[nodiscard]] const FontDefinition* findFont(std::string_view fontId) const noexcept;
    [[nodiscard]] const AudioDefinition* findAudio(std::string_view audioId) const noexcept;
    [[nodiscard]] std::optional<std::size_t> findCursor(std::string_view cursorId) const noexcept;
};

// Where the game's definition comes from: decoded and validated, not yet resolved (cursor clips
// invalid, fonts and images unchecked). Empty: its JSON (decodeGameResource).
using GameDefinitionSource = std::function<Result<GameResource>(const AssetPath& game)>;

inline constexpr std::uint64_t maxGameDefinitionBytes = 1u << 20; // A *.game.json file.

[[nodiscard]] Result<GameResource> decodeGameResource(std::span<const std::byte> data, std::string_view sourceName);
// Reads and decodes `asset` (at most 1 MiB; or takes its definition from `source`), validates
// cursor image data and hotspot bounds, resolves animated cursors' clips
// (CursorDefinition::resolved), and loads every font file once to check that it is a supported
// font (TrueType or OpenType). A supplied image cache shares the decoded assets with the caller;
// animated cursors' resources come from `librarySources` (empty: the JSON loaders;
// room/ActorLibrary.h).
[[nodiscard]] Result<GameResource> loadGameResource(const AssetLocator& locator, const AssetPath& asset,
                                                    ResourceCache<Image>* images = nullptr,
                                                    room::ActorLibrarySources librarySources = {},
                                                    const GameDefinitionSource& source = {});

} // namespace schuimm::adventure
