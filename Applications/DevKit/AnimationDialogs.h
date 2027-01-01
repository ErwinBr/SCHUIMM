#pragma once
#include "Editor/Animations.h"
#include <optional>
#include <string>
#include <wx/window.h>

namespace kit {
struct NewClip { std::string name; int fps = 12; bool loop = true; };
// Asks for a clip of the animation that `view` shows. Only a usable name and FPS can be confirmed.
std::optional<NewClip> askClip(wxWindow* parent, const schuimm::editor::visual::Animation& view);
// The alias that takes the place of `name`. Empty when cancelled or when there is none.
std::optional<std::string> askReplacement(wxWindow* parent, const schuimm::editor::visual::Animation& view,
                                          const schuimm::editor::visual::AnimationAlias& alias);
// The JSON of a new animation, with a first clip when one is wanted. Empty when cancelled.
std::optional<std::string> createAnimation(wxWindow* parent);
} // namespace kit
