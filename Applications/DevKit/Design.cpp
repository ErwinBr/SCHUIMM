#include "Design.h"

namespace kit {
void onAppearance(wxWindow& window, std::function<void()> apply)
{
    apply();
    window.Bind(wxEVT_SYS_COLOUR_CHANGED, [apply = std::move(apply)](wxSysColourChangedEvent& event) {
        apply();
        event.Skip(); // Preserve native handling and propagation to children.
    });
}

void notifyAppearance()
{
    for (auto* window : wxTopLevelWindows) {
        if (window->IsBeingDeleted()) continue;
        wxSysColourChangedEvent event;
        event.SetEventObject(window);
        window->HandleWindowEvent(event);
    }
}

#ifndef __WXOSX__
bool supportsAppearance() { return false; }
void applyAppearance(const std::string&) { notifyAppearance(); }
#endif

wxColour colour(Role role)
{
#ifdef __WXMSW__
    // wxMSW 3.2 IsDark() reads AppsUseLightTheme even when native controls
    // are still light. Match the actual window and text colours instead.
    const bool dark = wxSystemSettings::GetAppearance().IsUsingDarkBackground();
#else
    const bool dark = wxSystemSettings::GetAppearance().IsDark();
#endif
    switch (role) {
        case Role::Canvas: return wxColour(dark ? "#171922" : "#E8EAF0");
        case Role::Grid: return wxColour(dark ? "#424759" : "#A1A7B4");
        case Role::Selection: return wxSystemSettings::GetColour(wxSYS_COLOUR_HIGHLIGHT);
        case Role::Focus: return wxSystemSettings::GetColour(wxSYS_COLOUR_HOTLIGHT);
        case Role::Disabled: return wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT);
        case Role::Warning: return wxColour(dark ? "#FFCA65" : "#855200");
        case Role::Error: return wxColour(dark ? "#FF8989" : "#B02136");
        case Role::Success: return wxColour(dark ? "#68DBA0" : "#12663D");
        case Role::Modified: return wxColour(dark ? "#97B9FF" : "#2055B0");
    }
    return wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT);
}

wxFont font(wxWindow& parent, Style style)
{
    auto result = parent.GetFont();
    if (style == Style::Heading) return result.Bold().Larger();
    if (style == Style::Code) return wxFont(wxFontInfo(result.GetPointSize()).Family(wxFONTFAMILY_TELETYPE));
    return result;
}

wxStaticText* diagnostic(wxWindow* parent, Role role, const wxString& message)
{
    auto* label = new wxStaticText(parent, wxID_ANY, message);
    onAppearance(*label, [label, role] { label->SetForegroundColour(colour(role)); });
    return label;
}

wxButton* compactButton(wxWindow* parent, const wxString& title, const wxString& help)
{
    auto* button = new wxButton(parent,wxID_ANY,title,wxDefaultPosition,wxDefaultSize,wxBU_EXACTFIT);
    button->SetToolTip(help);
    button->SetName(help);
    return button;
}

wxTextCtrl* numericField(wxWindow* parent, const wxString& value)
{
    auto* number = new wxTextCtrl(parent, wxID_ANY, value, wxDefaultPosition, wxDefaultSize, wxTE_RIGHT);
    number->SetMinSize(parent->FromDIP(wxSize(96, -1)));
    number->SetToolTip("Integer or decimal. Use a period as the decimal separator.");
    return number;
}

void property(wxFlexGridSizer* grid, wxWindow* control, const wxString& name)
{
    grid->Add(new wxStaticText(control->GetParent(), wxID_ANY, name), 0, wxALIGN_CENTER_VERTICAL | wxALIGN_RIGHT);
    grid->Add(control, 1, wxEXPAND);
}

void populateGallery(wxDialog& dialog)
{
    auto* stack = new wxBoxSizer(wxVERTICAL);
    const auto pad = dialog.FromDIP(margin);
    auto* title = new wxStaticText(&dialog, wxID_ANY, "DevKit components");
    title->SetFont(font(dialog, Style::Heading));
    stack->Add(title, 0, wxALL, pad);
    auto* grid = new wxFlexGridSizer(2, dialog.FromDIP(gap), pad);
    auto* value = new wxTextCtrl(&dialog, wxID_ANY, "start_game()");
    value->SetFont(font(dialog, Style::Code));
    value->SetMinSize(dialog.FromDIP(wxSize(192, -1)));
    property(grid, value, "Script");
    auto* disabled = new wxTextCtrl(&dialog, wxID_ANY, "Read only");
    disabled->Disable();
    property(grid, disabled, "Disabled");
    property(grid, numericField(&dialog, "320"), "Position X");
    property(grid,compactButton(&dialog,"Fit","Fit document bounds"),"Viewport");
    auto* toggle = new wxCheckBox(&dialog, wxID_ANY, "Visible");
    toggle->SetValue(true);
    property(grid, toggle, "Layer");
    auto* direction = new wxComboBox(&dialog, wxID_ANY, "east");
    direction->Append("east");
    direction->Append("west");
    property(grid, direction, "Facing");
    property(grid, new wxButton(&dialog, wxID_ANY, "Choose…"), "Image");
    for (const auto& [role, label] : std::initializer_list<std::pair<Role, const char*>>{
            {Role::Canvas,"Canvas"}, {Role::Grid,"Grid"}, {Role::Selection,"Selection"}, {Role::Focus,"Focus"},
            {Role::Disabled,"Disabled"}, {Role::Modified,"Modified *"}, {Role::Success,"Success"},
            {Role::Warning,"Warning"}, {Role::Error,"Error"}}) {
        auto* swatch = new wxPanel(&dialog, wxID_ANY, wxDefaultPosition, dialog.FromDIP(wxSize(48, icon)));
        swatch->SetName(label);
        onAppearance(*swatch, [swatch, role] { swatch->SetBackgroundColour(colour(role)); });
        grid->Add(swatch);
        if (role >= Role::Error) grid->Add(diagnostic(&dialog, role, label));
        else grid->Add(new wxStaticText(&dialog, wxID_ANY, label));
    }
    stack->Add(grid, 1, wxLEFT | wxRIGHT, pad);
    stack->Add(dialog.CreateButtonSizer(wxOK), 0, wxALL | wxEXPAND, pad);
    dialog.SetSizerAndFit(stack);
}
} // namespace kit
