#include "Adventure/GameBuild.h"
#include "Adventure/GameExport.h"
#include "Room/ObjectAnimation.h"

#include "Resource/Audio/VorbisDecoder.h"
#include "Resource/Audio/WavDecoder.h"

#include "Adventure/AdventureInterface.h"
#include "Core/Common/StringBuilder.h"
#include "Script/Bytecode/BytecodeWriter.h"
#include "Room/ActorLibrary.h"
#include "Room/RoomLibrary.h"
#include "Room/RoomResourceLoader.h"
#include "Room/RoomScript.h"

#include <algorithm>
#include <map>
#include <string>

namespace schuimm::adventure {

namespace {

constexpr std::uint64_t maxSourceBytes = 16u << 20;

const char* roleName(script::ScriptRole role)
{
    switch (role) {
    case script::ScriptRole::Global: return "a global script";
    case script::ScriptRole::Room: return "a room script";
    case script::ScriptRole::Actor: return "an actor script";
    case script::ScriptRole::Item: return "an item script";
    case script::ScriptRole::Interface: return "an interface script";
    }
    return "a script";
}

// Validate conventions that require a linked game and its authored resources.
void validateGameProgram(GameBuild& build)
{
    script::CompileResult& result = build.result;
    const script::SemanticModel& semantics = result.semantics;
    const auto declaration = [&](std::string_view source, std::string_view name) -> script::SourceRange {
        for (const script::BehaviourSemantics& behaviour : semantics.behaviours()) {
            if (behaviour.kind == script::BehaviourKind::Object && behaviour.name == name &&
                semantics.sources()[behaviour.source].name == source && behaviour.declaration != nullptr) {
                return behaviour.declaration->nameRange;
            }
        }
        return {};
    };
    for (const GameRoom& room : build.sources.rooms) {
        const room::RoomResource& resource = *room.resource;
        for (const std::string& name : room::undefinedScriptObjects(resource, result.module)) {
            std::string objects;
            for (const room::RoomObjectDefinition& object : resource.objects) {
                objects += concat(objects.empty() ? "" : ", ", "'", object.id, "'");
            }
            result.diagnostics.error(
                script::DiagnosticPhase::Semantic, declaration(resource.script->view(), name),
                concat("Room '", resource.id, "' (", room.path.view(), ") has no object '", name, "'."),
                {objects.empty() ? concat("The room defines no objects.") : concat("The room's objects are ", objects, "."),
                 "An object declaration names an object of the room resource, by its id."});
        }
    }
    for (std::size_t i = 0; i < build.sources.items.size(); ++i) {
        const auto& item = *build.sources.items[i];
        if (!item.script) continue;
        const auto source = std::ranges::find(semantics.sources(), item.script->view(), &script::SourceSemantics::name);
        if (source == semantics.sources().end()) continue;
        const auto index = static_cast<std::uint32_t>(source - semantics.sources().begin());
        const auto hasBehaviour = [index](const script::BehaviourSemantics& behaviour) {
            return behaviour.kind == script::BehaviourKind::Item && behaviour.source == index;
        };
        if (!std::ranges::any_of(semantics.behaviours(), hasBehaviour)) {
            result.diagnostics.error(script::DiagnosticPhase::Semantic, {source->file, {0, 1, 1}, 0},
                                     concat("Item '", item.id, "' (", build.sources.game.items[i].view(),
                                            ") requires an 'item:' declaration in '", item.script->view(), "'."));
        }
    }
    for (const auto& loaded : build.sources.interfaces) {
        const auto& scene = *loaded.resource;
        if (auto status = room::validateInterfaceScript(scene, result.module); !status) {
            const auto source = std::ranges::find(semantics.sources(), scene.script->view(), &script::SourceSemantics::name);
            const script::SourceRange at = source == semantics.sources().end()
                ? script::SourceRange{} : script::SourceRange{source->file, {0, 1, 1}, 0};
            result.diagnostics.error(script::DiagnosticPhase::Semantic, at, status.error().message);
        }
    }
    // Lifecycle handlers: the engine calls them with nothing and expects nothing back.
    for (const script::BehaviourEntry& behaviour : result.module.behaviours) {
        for (const script::HandlerEntry& handler : behaviour.handlers) {
            const std::string& name = result.module.string(handler.nameIndex);
            if (!isLifecycleHandler(behaviour.kind, name) || hasLifecycleSignature(result.module.functions[handler.function])) {
                continue;
            }
            const auto& handlerDeclaration = semantics.functions()[handler.function].declaration;
            result.diagnostics.error(script::DiagnosticPhase::Semantic,
                                     handlerDeclaration != nullptr ? handlerDeclaration->nameRange : script::SourceRange{},
                                     concat("The ", script::toString(behaviour.kind), " handler '", name,
                                            "' must take no arguments and return nothing."),
                                     {"The engine calls it during the lifecycle (Adventure.md)."});
        }
    }
    for (std::size_t i = 0; i < semantics.functions().size(); ++i) {
        const auto& function = semantics.functions()[i];
        if (function.isHandler()) continue;
        if (function.declaration->name == startGameFunction && !hasLifecycleSignature(result.module.functions[i])) {
            result.diagnostics.error(script::DiagnosticPhase::Semantic, function.declaration->nameRange,
                                     "Invalid start_game signature. Expected func start_game() with no parameters and no return value.",
                                     {"The engine calls start_game() once when a game session starts."});
        }
        for (const auto& signature : inputHandlers()) {
            if (function.declaration->name == signature.name &&
                !matchesInputHandler(result.module, result.module.functions[i], signature)) {
                result.diagnostics.error(script::DiagnosticPhase::Semantic, function.declaration->nameRange,
                                         inputHandlerSignatureError(signature));
            }
        }
    }
    // Recordings named by literals: play_sound("door"), play_music("theme") and the voice of say(hero, "Hi.", "hero_001").
    for (const script::Expr* call : semantics.nativeCalls()) {
        const auto& signature = semantics.natives()[semantics.expression(*call).callee];
        if (signature.interfaceName != adventureInterface().name) continue;
        const script::Expr* recording = nullptr;
        if (signature.name == "play_sound" || signature.name == "play_music") recording = call->arguments.front().get();
        const auto& parameters = signature.parameters;
        const bool voiced = signature.name == "say" && parameters.size() >= 2 && parameters.back() == script::Type::String &&
                            (parameters.size() == 3 || parameters.front() == script::Type::String);
        if (voiced) recording = call->arguments.back().get();
        if (recording == nullptr || recording->kind != script::ExprKind::StringLiteral ||
            build.sources.game.findAudio(recording->text) != nullptr) {
            continue;
        }
        result.diagnostics.error(script::DiagnosticPhase::Semantic, recording->range,
                                 concat("Unknown audio '", recording->text, "' in game '", build.sources.game.id, "'."),
                                 {"Declare the recording in the game resource's \"audio\"."});
    }
    // Interfaces named by literals: load_interface("inventory").
    for (const script::Expr* call : semantics.nativeCalls()) {
        const auto& signature = semantics.natives()[semantics.expression(*call).callee];
        if (signature.name != "load_interface" || signature.interfaceName != adventureInterface().name) continue;
        const auto& argument = *call->arguments.front();
        if (argument.kind != script::ExprKind::StringLiteral) continue;
        const bool known = std::ranges::any_of(build.sources.interfaces, [&](const auto& loaded) { return loaded.resource->id == argument.text; });
        if (known) continue;
        result.diagnostics.error(script::DiagnosticPhase::Semantic, argument.range,
                                 concat("Unknown interface '", argument.text, "' in game '", build.sources.game.id, "'."),
                                 {"Declare the interface resource in the game resource's \"interfaces\"."});
    }
    // Rooms named by literals: get_room("kitchen").
    for (const script::Expr* call : semantics.nativeCalls()) {
        const auto& signature = semantics.natives()[semantics.expression(*call).callee];
        if (signature.name != "get_room" || signature.interfaceName != adventureInterface().name) continue;
        const auto& argument = *call->arguments.front();
        if (argument.kind != script::ExprKind::StringLiteral) continue;
        const bool known = std::ranges::any_of(build.sources.rooms, [&](const GameRoom& room) { return room.resource->id == argument.text; });
        if (known) continue;
        result.diagnostics.error(script::DiagnosticPhase::Semantic, argument.range,
                                 concat("Unknown room '", argument.text, "' in game '", build.sources.game.id, "'."),
                                 {"A room's id is the \"id\" of its room resource, listed in the game resource's \"rooms\"."});
    }
    // Entry objects named by literals: change_room(kitchen, "back_door"), with the room named by
    // its authored identifier or a literal get_room("kitchen").
    for (const script::Expr* call : semantics.nativeCalls()) {
        const auto& signature = semantics.natives()[semantics.expression(*call).callee];
        if (signature.name != "change_room" || signature.interfaceName != adventureInterface().name) continue;
        if (call->arguments.size() < 2 || signature.parameters.size() < 2 || signature.parameters[1] != script::Type::String) continue;
        const script::Expr& target = *call->arguments[0];
        const script::Expr& entry = *call->arguments[1];
        if (entry.kind != script::ExprKind::StringLiteral) continue;
        std::string roomId;
        if (target.kind == script::ExprKind::Name) {
            roomId = target.text;
        } else if (target.kind == script::ExprKind::Call && target.text == "get_room" && target.arguments.size() == 1 &&
                   target.arguments[0]->kind == script::ExprKind::StringLiteral) {
            roomId = target.arguments[0]->text;
        }
        const auto room = std::ranges::find_if(build.sources.rooms, [&](const GameRoom& r) { return r.resource->id == roomId; });
        if (room == build.sources.rooms.end()) continue; // A variable, or not a room: checked when it runs.
        const auto& objects = room->resource->objects;
        if (std::ranges::find(objects, entry.text, &room::RoomObjectDefinition::id) != objects.end()) continue;
        result.diagnostics.error(script::DiagnosticPhase::Semantic, entry.range,
                                 concat("The room '", roomId, "' has no object '", entry.text, "' to enter by."),
                                 {"An entry point is the id of an object of the destination room."});
    }
    for (const script::Expr* call : semantics.nativeCalls()) {
        const auto& signature = semantics.natives()[semantics.expression(*call).callee];
        if (signature.name != "set_cursor" || signature.interfaceName != adventureInterface().name) continue;
        const auto& argument = *call->arguments.front();
        if (argument.kind != script::ExprKind::StringLiteral || argument.text.empty() ||
            build.sources.game.findCursor(argument.text)) continue;
        result.diagnostics.error(script::DiagnosticPhase::Semantic, argument.range,
                                 concat("Unknown cursor '", argument.text, "' in game '", build.sources.game.id, "'."),
                                 {"Declare the cursor in the game resource or pass \"\" to select the system cursor."});
    }
    if (result.diagnostics.hasErrors()) {
        result.success = false;
    }
}

std::unexpected<Error> located(std::string_view asset, std::string property, std::unexpected<Error> failure)
{
    failure.error().location = {std::string(asset), std::move(property)};
    return failure;
}

// The authored identities of the discovered resources, in a fixed order: actors, layers and
// objects room by room, then items, then interfaces with their layers and objects.
Result<std::vector<script::ExternalSymbol>> collectIdentities(const GameSources& sources)
{
    struct Identity {
        script::ScriptType type;
        std::string origin;
        std::string resource; // A recurring actor's actor resource; empty for other kinds.
    };
    std::map<std::string, Identity, std::less<>> seen;
    std::vector<script::ExternalSymbol> out;
    const auto add = [&](const std::string& id, script::ScriptType type, std::string kind, std::string_view where,
                         std::string property = "id", std::string resource = {}) -> Status {
        std::string origin = concat(kind, " '", id, "' (", where, ")");
        if (const auto existing = seen.find(id); existing != seen.end()) {
            const Identity& first = existing->second;
            if (type == script::ScriptType::Actor && first.type == type) {
                if (first.resource == resource) return {}; // A recurring actor: the same identity.
                return located(where, std::move(property), makeError(ErrorCode::InvalidData,
                                 concat(origin, " uses the actor resource '", resource, "', but ", first.origin,
                                        " uses '", first.resource,
                                        "': placements with the same id must be the same actor")));
            }
            return located(where, std::move(property), makeError(ErrorCode::InvalidData,
                             concat(origin, " has the same id as ", first.origin,
                                    ": every entity needs its own id, because scripts name it directly")));
        }
        seen.emplace(id, Identity{type, origin, std::move(resource)});
        out.push_back({id, type, std::move(origin)});
        return {};
    };
    for (const GameRoom& room : sources.rooms) {
        if (auto status = add(room.resource->id, script::ScriptType::Room, "room", room.path.view()); !status) {
            return std::unexpected(status.error());
        }
    }
    for (const GameRoom& room : sources.rooms) {
        for (std::size_t j = 0; j < room.resource->actors.size(); ++j) {
            const auto& placement = room.resource->actors[j];
            if (auto status = add(placement.id, script::ScriptType::Actor, "actor", room.path.view(),
                                  concat("actors[", j, "].id"),
                                  std::string(placement.actor.view()));
                !status) {
                return std::unexpected(status.error());
            }
        }
        for (std::size_t j = 0; j < room.resource->layers.size(); ++j) {
            const auto& layer = room.resource->layers[j];
            if (auto status = add(layer.id, script::ScriptType::Layer, "layer", room.path.view(),
                                  concat("layers[", j, "].id")); !status) {
                return std::unexpected(status.error());
            }
        }
        for (std::size_t j = 0; j < room.resource->objects.size(); ++j) {
            const auto& object = room.resource->objects[j];
            if (auto status = add(object.id, script::ScriptType::Object, "object", room.path.view(),
                                  concat("objects[", j, "].id")); !status) {
                return std::unexpected(status.error());
            }
        }
    }
    for (std::size_t i = 0; i < sources.items.size(); ++i) {
        if (auto status = add(sources.items[i]->id, script::ScriptType::Item, "item", sources.game.items[i].view()); !status) {
            return std::unexpected(status.error());
        }
    }
    for (std::size_t i = 0; i < sources.interfaces.size(); ++i) {
        const room::InterfaceResource& scene = *sources.interfaces[i].resource;
        const std::string_view where = sources.game.interfaces[i].view();
        if (auto status = add(scene.id, script::ScriptType::Interface, "interface", where); !status) {
            return std::unexpected(status.error());
        }
        for (std::size_t j = 0; j < scene.layers.size(); ++j) {
            const auto& layer = scene.layers[j];
            if (auto status = add(layer.id, script::ScriptType::Layer, "interface layer", where,
                                  concat("layers[", j, "].id")); !status) {
                return std::unexpected(status.error());
            }
        }
        for (std::size_t j = 0; j < scene.objects.size(); ++j) {
            const auto& object = scene.objects[j];
            if (auto status = add(object.id, script::ScriptType::Object, "interface object", where,
                                  concat("objects[", j, "].id")); !status) {
                return std::unexpected(status.error());
            }
        }
    }
    return out;
}

} // namespace

Result<GameSources> discoverGameSources(const AssetLocator& locator, const AssetPath& game, GameResourceSources sources)
{
    auto resource = loadGameResource(locator, game, nullptr, sources, sources.game);
    if (!resource) return std::unexpected(resource.error());
    // The export icon is no game content (nothing loads it at runtime), but a broken one is
    // found now rather than when the game is exported.
    if (resource->exportSettings) {
        if (auto status = checkExportIconImage(locator, resource->exportSettings->icon); !status) {
            auto failure = makeError(status.error().code, concat(game.view(), ": export.icon: ", status.error().message));
            failure.error().location.asset = resource->exportSettings->icon.string();
            return failure;
        }
    }
    GameSources out{std::move(*resource), {}, {}, {}};

    // Path -> role, and who first referred to it (for messages).
    std::map<std::string, std::pair<script::ScriptRole, std::string>, std::less<>> roles;
    const auto add = [&](const AssetPath& path, script::ScriptRole role, const std::string& by) -> Status {
        if (const auto existing = roles.find(path.view()); existing != roles.end()) {
            if (existing->second.first != role) {
                return located(by, "script", makeError(ErrorCode::InvalidData,
                                 concat(by, ": '", path.view(), "' is used as ", roleName(role), ", but ",
                                        existing->second.second, " uses it as ", roleName(existing->second.first))));
            }
            return {}; // Shared: it takes part once.
        }
        auto bytes = locator.readBytes(path, maxSourceBytes);
        if (!bytes) {
            auto failure = makeError(bytes.error().code, concat(by, ": script '", path.view(), "': ", bytes.error().message));
            failure.error().location.asset = path.string();
            return failure;
        }
        roles.emplace(std::string(path.view()), std::make_pair(role, by));
        out.files.push_back(std::make_unique<script::SourceFile>(
            std::string(path.view()), std::string(reinterpret_cast<const char*>(bytes->data()), bytes->size()),
            static_cast<std::uint32_t>(out.files.size())));
        out.sources.push_back({out.files.back().get(), role});
        return {};
    };

    const std::string gameName(game.view());
    for (const AssetPath& script : out.game.globalScripts) {
        if (auto status = add(script, script::ScriptRole::Global, gameName); !status) return std::unexpected(status.error());
    }
    room::RoomLibrary assets(locator, {}, sources);
    auto& actors = assets.actors();
    for (const AssetPath& roomPath : out.game.rooms) {
        auto room = sources.loadRoom(locator, roomPath);
        if (!room) return makeError(room.error().code, concat(gameName, ": ", room.error().message));
        const std::string roomName(roomPath.view());
        if (room->script) {
            if (auto status = add(*room->script, script::ScriptRole::Room, roomName); !status) {
                return std::unexpected(status.error());
            }
        }
        GameRoom gameRoom{roomPath, std::make_shared<const room::RoomResource>(std::move(*room)), {}};
        const auto& placements = gameRoom.resource->actors;
        for (std::size_t i = 0; i < placements.size(); ++i) {
            const room::ActorPlacement& placement = placements[i];
            auto actor = actors.load(placement.actor);
            if (!actor) {
                return located(roomName, concat("actors[", i, "].actor"),
                    makeError(actor.error().code, concat(roomName, ": actors[", i, "] ('", placement.id, "'): ",
                                                            actor.error().message)));
            }
            if ((*actor)->script) {
                if (auto status = add(*(*actor)->script, script::ScriptRole::Actor, std::string(placement.actor.view()));
                    !status) {
                    return std::unexpected(status.error());
                }
            }
            gameRoom.actors.push_back(std::move(*actor));
        }
        // The placements against their actor resources: the same check as when the room loads.
        const room::LoadedRoom placed{gameRoom.resource, nullptr, gameRoom.actors, nullptr, {}, {}};
        if (auto status = room::validateRoomActors(placed); !status) {
            return located(roomName, "actors",
                    makeError(status.error().code, concat(roomName, ": ", status.error().message)));
        }
        out.rooms.push_back(std::move(gameRoom));
    }
    auto items = loadGameItems(locator, out.game.items, sources, sources.items);
    if (!items) return makeError(items.error().code, concat(gameName, ": ", items.error().message));
    out.items = std::move(*items);
    for (std::size_t i = 0; i < out.items.size(); ++i) {
        if (const auto& script = out.items[i]->script) {
            if (auto status = add(*script, script::ScriptRole::Item, std::string(out.game.items[i].view())); !status) {
                return std::unexpected(status.error());
            }
        }
    }
    auto interfaces = assets.loadInterfaces(out.game.interfaces);
    if (!interfaces) return makeError(interfaces.error().code, concat(gameName, ": ", interfaces.error().message));
    out.interfaces = std::move(*interfaces);
    for (std::size_t i = 0; i < out.interfaces.size(); ++i) {
        if (const auto& script = out.interfaces[i].resource->script) {
            if (auto status = add(*script, script::ScriptRole::Interface, std::string(out.game.interfaces[i].view())); !status) {
                return std::unexpected(status.error());
            }
        }
    }
    // The animations of every scene's layers and objects, resolved as the runtime resolves them
    // when the room or interface is shown (RoomLibrary): each animation resource loads (with
    // compiled assets, this compiles it) and each mapping names a clip it has. On every build, so
    // a reused room still fails when an animation resource it uses loses a clip.
    const room::AnimationLoader loadAnimation = [&](const AssetPath& path) { return actors.loadAnimation(path); };
    const auto loadAnimations = [&](const auto& scene, std::string_view where) -> Status {
        const auto resolve = [&](const auto& element, std::string_view kind, std::size_t i) -> Status {
            if (!element.animation) return {};
            if (auto set = room::resolveObjectAnimations(*element.animation, loadAnimation); !set) {
                return located(where, concat(kind, "[", i, "].animations"),
                    makeError(set.error().code,
                                 concat(where, ": ", kind, "[", i, "] ('", element.id, "'): ", set.error().message)));
            }
            return {};
        };
        for (std::size_t i = 0; i < scene.objects.size(); ++i) {
            if (auto status = resolve(scene.objects[i], "objects", i); !status) return status;
        }
        for (std::size_t i = 0; i < scene.layers.size(); ++i) {
            if (auto status = resolve(scene.layers[i], "layers", i); !status) return status;
        }
        return {};
    };
    for (const GameRoom& gameRoom : out.rooms) {
        if (auto status = loadAnimations(*gameRoom.resource, gameRoom.path.view()); !status) return std::unexpected(status.error());
    }
    for (std::size_t i = 0; i < out.interfaces.size(); ++i) {
        if (auto status = loadAnimations(*out.interfaces[i].resource, out.game.interfaces[i].view()); !status) {
            return std::unexpected(status.error());
        }
    }
    // Text objects name the game's fonts.
    const auto checkFonts = [&](const std::vector<room::RoomObjectDefinition>& objects, std::string_view where) -> Status {
        for (std::size_t i = 0; i < objects.size(); ++i) {
            if (objects[i].text && out.game.findFont(objects[i].text->font) == nullptr) {
                return located(where, concat("objects[", i, "].text.font"),
                    makeError(ErrorCode::InvalidData, concat(where, ": objects[", i, "] ('", objects[i].id, "'): text.font: unknown font '",
                                                                objects[i].text->font, "' (declare it in the game's \"fonts\")")));
            }
            if (objects[i].speech.font && out.game.findFont(*objects[i].speech.font) == nullptr) {
                return located(where, concat("objects[", i, "].speech.font"),
                    makeError(ErrorCode::InvalidData, concat(where, ": objects[", i, "] ('", objects[i].id, "'): speech.font: unknown font '",
                                                                *objects[i].speech.font, "' (declare it in the game's \"fonts\")")));
            }
        }
        return {};
    };
    const auto checkSpeechFont = [&](const room::SpeechStyle& speech, std::string_view where) -> Status {
        if (speech.font && out.game.findFont(*speech.font) == nullptr) {
            return located(where, "speech.font",
                    makeError(ErrorCode::InvalidData, concat(where, ": speech.font: unknown font '", *speech.font,
                                                            "' (declare it in the game's \"fonts\")")));
        }
        return {};
    };
    for (const GameRoom& room : out.rooms) {
        if (auto status = checkFonts(room.resource->objects, room.path.view()); !status) return std::unexpected(status.error());
        for (std::size_t i = 0; i < room.actors.size(); ++i) {
            if (auto status = checkSpeechFont(room.actors[i]->speech, room.resource->actors[i].actor.view()); !status) {
                return std::unexpected(status.error());
            }
        }
    }
    for (std::size_t i = 0; i < out.items.size(); ++i) {
        if (auto status = checkSpeechFont(out.items[i]->speech, out.game.items[i].view()); !status) return std::unexpected(status.error());
    }
    for (std::size_t i = 0; i < out.interfaces.size(); ++i) {
        if (auto status = checkFonts(out.interfaces[i].resource->objects, out.game.interfaces[i].view()); !status) {
            return std::unexpected(status.error());
        }
    }
    // Every recording exists and decodes (its headers; the audio is decoded when it plays).
    for (std::size_t i = 0; i < out.game.audio.size(); ++i) {
        const AudioDefinition& audio = out.game.audio[i];
        auto bytes = locator.readBytes(audio.file);
        if (!bytes) {
            auto failure = makeError(bytes.error().code, concat(gameName, ": audio[", i, "] ('", audio.id, "'): ", bytes.error().message));
            failure.error().location.asset = audio.file.string();
            return failure;
        }
        std::optional<Error> problem;
        if (audio.file.extension() == ".ogg") {
            if (auto duration = vorbisDuration(*bytes, audio.file.view()); !duration) problem = duration.error();
        } else if (auto decoded = decodeWav(*bytes, audio.file.view()); !decoded) {
            problem = decoded.error();
        }
        if (problem) {
            auto failure = makeError(problem->code, concat(gameName, ": audio[", i, "] ('", audio.id, "'): ", problem->message));
            failure.error().location.asset = audio.file.string();
            return failure;
        }
    }
    auto identities = collectIdentities(out);
    if (!identities) {
        identities.error().message = concat(gameName, ": ", identities.error().message);
        return std::unexpected(identities.error());
    }
    out.identities = std::move(*identities);
    return out;
}

Result<std::unique_ptr<GameBuild>> compileGame(const AssetLocator& locator, const AssetPath& game, bool optimize,
                                               CompiledAssetCache* compiledAssets)
{
    const GameResourceSources resourceSources =
        compiledAssets != nullptr ? compiledAssets->sources(locator) : GameResourceSources{};
    auto sources = discoverGameSources(locator, game, resourceSources);
    if (!sources) return std::unexpected(sources.error());
    auto build = std::unique_ptr<GameBuild>(new GameBuild{std::move(*sources), {}});
    script::CompileOptions options;
    options.optimize = optimize;
    options.interfaces = {&adventureInterface()};
    options.externals = build->sources.identities;
    build->result = script::compileProject(build->sources.sources, options);
    if (build->result.success) {
        validateGameProgram(*build);
    }
    if (build->result.success && compiledAssets != nullptr) {
        // The runtime manifest, from the compiled resources (all converted or reused by now) and
        // the program this build produced; published with them, the program and the media.
        auto bytecode = script::writeBytecode(build->result.module);
        if (!bytecode) return std::unexpected(bytecode.error());
        auto manifest = buildGameManifest(locator, game, resourceSources, std::span<const std::byte>(*bytecode));
        if (!manifest) return std::unexpected(manifest.error());
        // The complete game, prepared beside the previous output; the caller commits it once
        // everything it does with the build has succeeded too.
        if (auto status = compiledAssets->prepare(locator, game, *manifest, *bytecode); !status) {
            return std::unexpected(status.error());
        }
        build->manifest = std::move(*manifest);
    }
    return build;
}

} // namespace schuimm::adventure
