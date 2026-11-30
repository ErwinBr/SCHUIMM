#include "Script/Bytecode/Module.h"

namespace schuimm::script {

const char* toString(ScriptRole role) noexcept
{
    switch (role) {
    case ScriptRole::Global: return "global";
    case ScriptRole::Room: return "room";
    case ScriptRole::Actor: return "actor";
    case ScriptRole::Item: return "item";
    case ScriptRole::Interface: return "interface";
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
    case BehaviourKind::Interface: return "interface";
    case BehaviourKind::InterfaceObject: return "object";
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
    case BehaviourKind::Interface:
    case BehaviourKind::InterfaceObject: return ScriptRole::Interface;
    }
    return ScriptRole::Global;
}

ScriptType behaviourSelfType(BehaviourKind kind) noexcept
{
    switch (kind) {
    case BehaviourKind::Room: return ScriptType::None;
    case BehaviourKind::Object:
    case BehaviourKind::InterfaceObject: return ScriptType::Object;
    case BehaviourKind::Actor: return ScriptType::Actor;
    case BehaviourKind::Item: return ScriptType::Item;
    case BehaviourKind::Interface: return ScriptType::Interface;
    }
    return ScriptType::None;
}

} // namespace schuimm::script
