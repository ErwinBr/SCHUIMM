#pragma once
#include "Editor/Rigs.h"
#include <functional>
#include <optional>
#include <string>
#include <vector>
#include <wx/window.h>

namespace kit {
// Asks for a node name until `check` accepts it. Empty when cancelled.
std::optional<std::string> askNodeName(wxWindow* parent, const wxString& title, std::string initial,
                                       const std::function<schuimm::Status(const std::string&)>& check);
// What happens to the `attached` nodes below `removed`, which is attached to `above`, empty for a root. Empty when cancelled.
std::optional<schuimm::editor::visual::Children> askChildren(wxWindow* parent, const std::string& removed, std::size_t attached,
                                                             const std::string& above);
// One of these, by its place in the list. Empty when cancelled.
std::optional<std::size_t> askOne(wxWindow* parent, const wxString& title, const wxString& question, const std::vector<std::string>& options,
                                  std::size_t initial = 0);
// Publishes the edit, after the designer has decided what happens to the keyframe clips that use its renamed
// and deleted nodes. Asks nothing when no decision is needed. False when called off, or when it cannot be
// done: then the reason has been shown and nothing has changed.
bool commitRig(wxWindow* parent, schuimm::editor::Session& owner, const std::string& rig, const schuimm::editor::visual::RigEdit& edit);
// The JSON of a new rig, with a first node when one is wanted. Empty when cancelled.
std::optional<std::string> createRig(wxWindow* parent);
} // namespace kit
