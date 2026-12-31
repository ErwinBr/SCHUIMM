#pragma once

#include <wx/wx.h>
#include <functional>

namespace kit {
inline wxString text(const std::string& value) { return wxString::FromUTF8(value); }
inline std::string utf8(const wxString& value) { return value.ToStdString(wxConvUTF8); }

enum class Role { Canvas, Grid, Selection, Focus, Disabled, Error, Warning, Success, Modified };
enum class Style { Body, Heading, Code };

inline constexpr int gap = 8, margin = 16, icon = 20;
wxColour colour(Role role);
// Apply now and on system colour changes. The subscription belongs to the window.
void onAppearance(wxWindow& window, std::function<void()> apply);
void notifyAppearance();
wxFont font(wxWindow& parent, Style style);
wxStaticText* diagnostic(wxWindow* parent, Role role, const wxString& message);
wxButton* compactButton(wxWindow* parent, const wxString& title, const wxString& help);
#ifdef __APPLE__
void matchButtonBezel(wxWindow& toggle, wxButton& reference);
#endif
wxTextCtrl* numericField(wxWindow* parent, const wxString& value);
void property(wxFlexGridSizer* grid, wxWindow* control, const wxString& name);
void populateGallery(wxDialog& dialog);
void applyAppearance(const std::string& appearance);
bool supportsAppearance();
#ifdef __WXOSX__
// The event being handled comes from a trackpad or another touch surface.
bool preciseScrolling();
#endif
} // namespace kit
