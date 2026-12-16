#pragma once

#include <wx/wx.h>

namespace kit {
inline wxString text(const std::string& value) { return wxString::FromUTF8(value); }
inline std::string utf8(const wxString& value) { return value.ToStdString(wxConvUTF8); }

enum class Role { Canvas, Grid, Selection, Focus, Disabled, Error, Warning, Success, Modified };
enum class Style { Body, Heading, Code };

inline constexpr int gap = 8, margin = 16, icon = 20;
wxColour colour(Role role);
wxFont font(wxWindow& parent, Style style);
wxStaticText* diagnostic(wxWindow* parent, Role role, const wxString& message);
void property(wxFlexGridSizer* grid, wxWindow* control, const wxString& name);
void gallery(wxWindow* parent);
void applyAppearance(const std::string& appearance);
bool supportsAppearance();
} // namespace kit
