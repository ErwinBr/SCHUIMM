#pragma once

// The adventure scripting API as a native interface: the one declaration of every adventure
// function and of its engine enums. Declarations only, so the compiler can use it
// (schuimmc --interface adventure) without linking any engine subsystem; the implementations
// are bound by AdventureContext (Adventure/AdventureContext.h).

#include "Script/Bytecode/Module.h"
#include "Script/Bytecode/NativeInterface.h"

#include <array>

namespace schuimm::adventure {

// The engine enums are scoped to the "adventure" interface.
[[nodiscard]] const script::NativeInterface& adventureInterface();

enum class InputHandler {
    MousePressed,
    MouseReleased,
    MouseMoved,
    MouseScrolled,
    KeyPressed,
    KeyReleased,
    MouseOverChanged,
    InventoryChanged,
    Count,
};

struct InputHandlerSignature {
    std::string_view name;
    std::vector<script::NativeType> parameters;
    bool maySuspend;
};

[[nodiscard]] const std::array<InputHandlerSignature, static_cast<std::size_t>(InputHandler::Count)>& inputHandlers();
[[nodiscard]] bool matchesInputHandler(const script::Module& module, const script::Function& function,
                                       const InputHandlerSignature& signature);
[[nodiscard]] std::string inputHandlerSignatureError(const InputHandlerSignature& signature);

} // namespace schuimm::adventure
