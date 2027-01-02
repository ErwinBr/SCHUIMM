#pragma once
#include "Editor/Rigs.h"
#include <functional>
#include <optional>
#include <string>
#include <wx/window.h>

namespace kit {
// Asks for a node name until `check` accepts it. Empty when cancelled.
std::optional<std::string> askNodeName(wxWindow* parent, const wxString& title, std::string initial,
                                       const std::function<schuimm::Status(const std::string&)>& check);
// What happens to the `attached` nodes below `removed`, which is attached to `above`, empty for a root. Empty when cancelled.
std::optional<schuimm::editor::visual::Children> askChildren(wxWindow* parent, const std::string& removed, std::size_t attached,
                                                             const std::string& above);
// The JSON of a new rig, with a first node when one is wanted. Empty when cancelled.
std::optional<std::string> createRig(wxWindow* parent);
} // namespace kit
