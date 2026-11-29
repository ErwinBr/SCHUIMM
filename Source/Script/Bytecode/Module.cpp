#include "Script/Bytecode/Module.h"

namespace schuimm::script {

const char* toString(ScriptRole role) noexcept
{
    switch (role) {
    case ScriptRole::Global: return "global";
    case ScriptRole::Room: return "room";
    case ScriptRole::Actor: return "actor";
    case ScriptRole::Item: return "item";
    }
    return "?";
}

const char* toString(BehaviourKind kind) noexcept
{
    switch (kind) {
    case BehaviourKind::Room: return "room";
    case BehaviourKind::Actor: return "actor";
    case BehaviourKind::Object: return "object";
    case BehaviourKind::Item: return "item";
    }
    return "?";
}

ScriptRole behaviourRole(BehaviourKind kind) noexcept
{
    switch (kind) {
    case BehaviourKind::Room:
    case BehaviourKind::Object: return ScriptRole::Room;
    case BehaviourKind::Actor: return ScriptRole::Actor;
    case BehaviourKind::Item: return ScriptRole::Item;
    }
    return ScriptRole::Global;
}

ScriptType behaviourSelfType(BehaviourKind kind) noexcept
{
    switch (kind) {
    case BehaviourKind::Room: return ScriptType::None;
    case BehaviourKind::Object: return ScriptType::Object;
    case BehaviourKind::Actor: return ScriptType::Actor;
    case BehaviourKind::Item: return ScriptType::Item;
    }
    return ScriptType::None;
}

} // namespace schuimm::script
