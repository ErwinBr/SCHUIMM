#include "Dialogs.h"
#include <wx/spinctrl.h>
#include "Design.h"
#include "Platform/FileSystem/Path.h"
#include <array>

#include <wx/filepicker.h>
#include <wx/spinctrl.h>

namespace kit {
using namespace schuimm;

Candidate newProject(wxWindow* parent)
{
    wxDialog dialog(parent, wxID_ANY, "New Project", wxDefaultPosition, wxDefaultSize,
                    wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    const int pad = dialog.FromDIP(margin);
    auto* layout = new wxBoxSizer(wxVERTICAL);
    auto* fields = new wxFlexGridSizer(2, dialog.FromDIP(gap), pad);
    fields->AddGrowableCol(1);
    auto* name = new wxTextCtrl(&dialog, wxID_ANY, "My Adventure");
    name->SetMinSize(dialog.FromDIP(wxSize(330, -1)));
    auto* id = new wxTextCtrl(&dialog, wxID_ANY, "my_adventure");
    auto* folder = new wxDirPickerCtrl(&dialog, wxID_ANY, wxGetHomeDir(), "Choose parent folder");
    auto dimension = [&](int initial) {
        return new wxSpinCtrl(&dialog, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxSP_ARROW_KEYS,
                              16, 8192, initial);
    };
    auto* width = dimension(640);
    auto* height = dimension(360);
    auto* pixels = new wxCheckBox(&dialog, wxID_ANY, "Pixel-perfect rendering");
    pixels->SetValue(true);
    auto* choice = new wxChoice(&dialog, wxID_ANY);
    choice->Append("Empty Game");
    choice->Append("Starter Adventure");
    choice->SetSelection(0);
    choice->Bind(wxEVT_CHOICE, [=](wxCommandEvent&) {
        const bool fixed = choice->GetSelection() == 1;
        if (fixed) { width->SetValue(640); height->SetValue(360); }
        width->Enable(!fixed);
        height->Enable(!fixed);
    });
    property(fields, choice, "Template");
    property(fields, name, "Game name");
    property(fields, id, "Game ID");
    property(fields, folder, "Parent folder");
    property(fields, width, "Virtual width");
    property(fields, height, "Virtual height");
    property(fields, pixels, "");
    layout->Add(fields, 1, wxALL | wxEXPAND, pad);
    layout->Add(new wxStaticText(&dialog, wxID_ANY, "A new folder will be created using the game name."),
                0, wxLEFT | wxRIGHT, pad);
    layout->Add(dialog.CreateButtonSizer(wxOK | wxCANCEL), 0, wxALL | wxEXPAND, pad);
    dialog.FindWindow(wxID_OK)->SetLabel("Create Project");
    dialog.SetSizerAndFit(layout);
    while (dialog.ShowModal() == wxID_OK) {
        auto result = editor::createProject({utf8(folder->GetPath()), utf8(name->GetValue()), utf8(id->GetValue()),
                                             width->GetValue(), height->GetValue(), pixels->GetValue(), choice->GetSelection() == 1});
        if (result) return result;
        wxMessageBox(text(result.error().message), "Cannot create project", wxOK | wxICON_ERROR, parent);
    }
    return {};
}

Candidate associate(wxWindow* parent)
{
    wxFileDialog choose(parent, "Choose game definition", "", "", "Game definitions (*.game.json)|*.game.json",
                        wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (choose.ShowModal() != wxID_OK) return {};
    wxDirDialog directory(parent, "Choose the asset root containing this game", choose.GetDirectory(),
                          wxDD_DEFAULT_STYLE | wxDD_DIR_MUST_EXIST);
    if (directory.ShowModal() != wxID_OK) return {};
    const auto root = path::normalise(utf8(directory.GetPath()));
    const auto game = path::normalise(utf8(choose.GetPath()));
    if (!game.starts_with(root + "/") || path::fileName(root).empty())
        return makeError(ErrorCode::InvalidArgument, "Choose an asset folder containing the game file.");
    const auto name = path::fileName(game);
    const auto file = path::join(path::parent(root), name.substr(0, name.size() - 10) + std::string(editor::projectSuffix));
    if (wxMessageBox("Create this project file beside the asset folder?\n\n" + text(file) +
                     "\n\nExisting assets will be left in place.", "Associate Existing Game",
                     wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION, parent) != wxYES) return {};
    return editor::associateGame(file, path::fileName(root), game.substr(root.size()+1));
}

bool preferences(wxWindow* parent, schuimm::editor::Preferences& prefs)
{
    auto& appearance = prefs.appearance;
    auto source = prefs.source;
    wxDialog dialog(parent, wxID_ANY, "Preferences");
    auto* layout = new wxBoxSizer(wxVERTICAL);
    const int pad = dialog.FromDIP(margin);
    auto* fields = new wxFlexGridSizer(2, dialog.FromDIP(gap), pad);
    auto* theme = new wxChoice(&dialog, wxID_ANY);
    theme->Append("System");
#ifdef __WXOSX__
    if (supportsAppearance()) {
        theme->Append("Light");
        theme->Append("Dark");
    }
#endif
    const bool selectable = theme->GetCount() > 1;
    theme->Enable(selectable);
    theme->SetSelection(!selectable ? 0 : appearance == "dark" ? 2 : appearance == "light" ? 1 : 0);
    property(fields, theme, "Appearance");
    auto number = [&](const char* label, int value, int lo, int hi) {
        auto* field = new wxSpinCtrl(&dialog, wxID_ANY);
        field->SetRange(lo, hi);
        field->SetValue(value);
        property(fields, field, label);
        return field;
    };
    auto* size = number("Source font size", source.points, 8, 36);
    auto* width = number("Tab display width", source.tabs, 1, 12);
    auto option = [&](const char* label, bool& value) {
        auto* field = new wxCheckBox(&dialog, wxID_ANY, label);
        field->SetValue(value);
        field->Bind(wxEVT_CHECKBOX, [&value](wxCommandEvent& event) { value = event.IsChecked(); });
        property(fields, field, "Source");
    };
    option("Line numbers", source.numbers);
    option("Show whitespace", source.whitespace);
    option("Highlight current line", source.current);
    option("Wrap text", source.wrap);
    option("Script folding", source.folding);
    auto* clear = new wxCheckBox(&dialog, wxID_ANY, "Clear recent projects on OK");
    property(fields, clear, "History");
    layout->Add(fields, 1, wxALL | wxEXPAND, pad);
    layout->Add(dialog.CreateButtonSizer(wxOK | wxCANCEL), 0, wxLEFT | wxRIGHT | wxBOTTOM | wxEXPAND, pad);
    dialog.SetSizerAndFit(layout);
    if (dialog.ShowModal() != wxID_OK) return false;
#ifdef __WXOSX__
    appearance = std::array{"system", "light", "dark"}[static_cast<std::size_t>(theme->GetSelection())];
    applyAppearance(appearance);
#endif
    source.points = size->GetValue();
    source.tabs = width->GetValue();
    prefs.source = source;
    notifyAppearance();
    return clear->IsChecked();
}
} // namespace kit
