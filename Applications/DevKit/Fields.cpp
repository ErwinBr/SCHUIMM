#include "Fields.h"
#include <wx/choicdlg.h>
#include <wx/colordlg.h>
#include <wx/textdlg.h>

namespace kit {
void fieldWarning(wxWindow* parent, const std::string& message)
{
    wxMessageBox(text(message),"Design",wxOK | wxICON_WARNING,parent);
}
std::string askIdentifier(wxWindow* parent, const wxString& label, const wxString& title, std::string initial,
                          const std::function<std::string(const std::string&)>& problem)
{
    for (;;) {
        initial = utf8(wxGetTextFromUser(label,title,text(initial),parent));
        const auto objection = initial.empty() ? std::string{} : problem(initial);
        if (objection.empty()) return initial;
        wxMessageBox(text(objection),title,wxOK | wxICON_WARNING,parent);
    }
}
std::string fallback(const std::string& key)
{
    if (key == "color" || key == "tint") return "#FFFFFF";
    if (key == "outline_color") return "#000000";
    if (key == "horizontal_alignment") return "left";
    if (key == "vertical_alignment") return "top";
    if (key == "max_width") return "No wrapping";
    if (key == "depth") return "Automatic (Y)";
    if (key == "opacity" || key == "zoom_factor" || key == "px" || key == "py") return "1";
    if (key == "outline_width" || key == "line_spacing") return "0";
    if (key == "name") return "Unnamed";
    if (key == "value") return "Empty";
    return "Choose...";
}

bool colourKey(const std::string& key)
{
    return key == "tint" || key == "color" || key == "outline_color" || key=="speech/color" || key=="speech/outline_color";
}

wxString selectColour(wxWindow* parent, wxString value, bool alpha)
{
    wxColourData options;
    if (value.size() == 7 || value.size() == 9) {
        auto rgb = wxColour(value.Left(7));
        if (rgb.IsOk()) options.SetColour(rgb);
    }
    options.SetChooseFull(true);
    wxColourDialog picker(parent,&options);
    if (picker.ShowModal() != wxID_OK) return {};
    auto rgb = picker.GetColourData().GetColour().GetAsString(wxC2S_HTML_SYNTAX);
    if (alpha && value.size() == 9) rgb += value.Right(2);
    return rgb;
}

std::optional<std::string> chooseOne(wxWindow* parent, const wxString& label, const Options& options)
{
    if (options.empty()) {
        fieldWarning(parent,"No compatible entries for " + utf8(label) + ". Add a resource in Project Explorer first.");
        return {};
    }
    wxArrayString choices;
    for (const auto& item : options) choices.Add(text(item));
    wxSingleChoiceDialog dialog(parent,label,"Scene composition",choices);
    if (dialog.ShowModal() != wxID_OK) return {};
    return utf8(dialog.GetStringSelection());
}
} // namespace kit
