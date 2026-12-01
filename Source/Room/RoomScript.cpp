#include "Room/RoomScript.h"
#include "Room/InterfaceResource.h"

#include "Core/Common/StringBuilder.h"

#include <algorithm>

namespace schuimm::room {

namespace {

Status requireSource(const AssetPath& path, script::ScriptRole role, const script::Program* program, const char* what)
{
    if (program == nullptr) {
        return makeError(ErrorCode::InvalidState, concat(what, " '", path.view(), "' needs the game's program, and none is loaded"));
    }
    const script::Module& module = program->module();
    for (const script::SourceEntry& source : module.sources) {
        if (module.string(source.pathIndex) != path.view()) continue;
        if (source.role != role) {
            const auto article = [](script::ScriptRole r) { return r == script::ScriptRole::Actor ? "an " : "a "; };
            return makeError(ErrorCode::InvalidData, concat(what, " '", path.view(), "' is compiled into '", program->name(),
                                                            "' as ", article(source.role), toString(source.role),
                                                            " script, not as ", article(role), toString(role), " script"));
        }
        return {};
    }
    return makeError(ErrorCode::NotFound, concat(what, " '", path.view(), "' is not part of the program '", program->name(),
                                                 "'; recompile the game"));
}

} // namespace

Status validateRoomScript(const RoomResource& room, const script::Program* program)
{
    if (!room.script) return {};
    if (auto status = requireSource(*room.script, script::ScriptRole::Room, program, "script"); !status) return status;
    const std::vector<std::string> undefined = undefinedScriptObjects(room, program->module());
    if (!undefined.empty()) {
        return makeError(ErrorCode::InvalidData, concat("script '", room.script->view(), "' declares object '",
                                                        undefined.front(), "', which room '", room.id, "' does not define"));
    }
    return {};
}

std::vector<std::string> undefinedScriptObjects(const RoomResource& room, const script::Module& module)
{
    std::vector<std::string> undefined;
    if (!room.script) return undefined;
    for (const script::BehaviourEntry& behaviour : module.behaviours) {
        if (behaviour.kind != script::BehaviourKind::Object || module.sourcePath(behaviour.source) != room.script->view()) {
            continue;
        }
        const std::string& name = module.string(behaviour.nameIndex);
        if (room.findObject(name) == nullptr) undefined.push_back(name);
    }
    return undefined;
}

Status validateActorScript(const ActorResource& actor, const script::Program* program)
{
    if (!actor.script) return {};
    return requireSource(*actor.script, script::ScriptRole::Actor, program, "script");
}

Status validateInterfaceScript(const InterfaceResource& scene, const script::Module& program)
{
    if (!scene.script) return {};
    auto source = std::ranges::find_if(program.sources, [&program, &scene](const script::SourceEntry& entry) {
        return program.string(entry.pathIndex) == scene.script->view();
    });
    const auto fail = [&scene](std::string message) {
        return makeError(ErrorCode::InvalidData, concat("Interface '", scene.id, "' (", scene.script->view(), "): ", message));
    };
    if (source == program.sources.end() || source->role != script::ScriptRole::Interface) {
        return fail("the program has no matching interface script. Recompile the game.");
    }
    const auto index = static_cast<std::uint32_t>(source - program.sources.begin());
    for (const auto& behaviour : program.behaviours) {
        if (behaviour.source != index) continue;
        if (behaviour.kind == script::BehaviourKind::InterfaceObject) {
            const auto& name = program.string(behaviour.nameIndex);
            if (std::ranges::find(scene.objects, name, &RoomObjectDefinition::id) == scene.objects.end()) {
                return fail(concat("no object with id '", name, "'"));
            }
        } else if (behaviour.kind == script::BehaviourKind::Interface) {
            for (const auto& handler : behaviour.handlers) {
                const auto& name = program.string(handler.nameIndex);
                if (name != "init" && name != "exit") continue;
                const script::Function& function = program.functions[handler.function];
                if (!function.parameters.empty() || function.returnType.kind != script::ScriptType::None) {
                    return fail(concat("the ", name, " handler must take no arguments and return nothing"));
                }
            }
        }
    }
    return {};
}

} // namespace schuimm::room
