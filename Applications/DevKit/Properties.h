#pragma once

#include "Design.h"
#include "Editor/Resources.h"

namespace kit {
std::optional<std::string> createDefinition(wxWindow*,const schuimm::editor::Session&,
    schuimm::editor::Kind,const std::string&,const std::string&);
bool pickerSmoke(wxWindow* parent);
// Returns a JSON value, including quotes for strings. Cancel has no effect.
std::optional<std::string> editValue(wxWindow* parent, const schuimm::editor::Session& session,
                                    const schuimm::editor::Document& doc, std::size_t index);
std::optional<std::string> pickResource(wxWindow* parent, const std::vector<std::string>& choices,
                                        const wxString& title);
} // namespace kit
