#pragma once

#include "Editor/Project.h"
#include <wx/window.h>

namespace kit {
using Candidate = std::optional<schuimm::Result<schuimm::editor::Project>>;
Candidate newProject(wxWindow* parent);
Candidate associate(wxWindow* parent);
bool preferences(wxWindow* parent, std::string& appearance);
} // namespace kit
