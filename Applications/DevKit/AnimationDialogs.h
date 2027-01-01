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
struct NewEvent { std::string name; std::uint64_t frame = 0; };
// Asks for an event of a clip, and suggests names that the animation uses already. A rename
// does not ask for the frame.
std::optional<NewEvent> askEvent(wxWindow* parent, const schuimm::editor::visual::Animation& view,
                                 const schuimm::editor::visual::EventRules& rules, NewEvent initial, bool rename = false);
// What happens to events whose frame disappears. Empty when cancelled.
std::optional<schuimm::editor::visual::EventFix> askDisplaced(wxWindow* parent, const std::vector<schuimm::editor::visual::DisplacedEvent>& events);
// The JSON of a new animation, with a first clip when one is wanted. Empty when cancelled.
std::optional<std::string> createAnimation(wxWindow* parent);
} // namespace kit
