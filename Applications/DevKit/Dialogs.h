#pragma once

#include "Editor/Project.h"
#include "Editor/Preferences.h"
#include <wx/window.h>

namespace kit {
using Candidate = std::optional<schuimm::Result<schuimm::editor::Project>>;
Candidate newProject(wxWindow* parent);
Candidate associate(wxWindow* parent);
bool preferences(wxWindow* parent, schuimm::editor::Preferences& prefs);
} // namespace kit
