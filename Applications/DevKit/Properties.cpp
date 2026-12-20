#include "Properties.h"

#include <wx/clrpicker.h>
#include <wx/srchctrl.h>
#include <wx/spinctrl.h>

namespace kit {
using namespace schuimm::editor;

static std::optional<std::string> picker(wxWindow* parent, const std::vector<std::string>& choices,
                                         const wxString& title, const wxString& simulatedSearch)
{
    wxDialog dialog(parent, wxID_ANY, title, wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    auto* layout = new wxBoxSizer(wxVERTICAL);
    const int pad = dialog.FromDIP(margin);
    auto* search = new wxSearchCtrl(&dialog, wxID_ANY);
    auto* list = new wxListBox(&dialog, wxID_ANY);
    list->SetMinSize(dialog.FromDIP(wxSize(390, 240)));
    auto filter = [&] {
        list->Clear();
        for (const auto& name : choices)
            if (text(name).Lower().Contains(search->GetValue().Lower())) list->Append(text(name));
        if (list->GetCount()) list->SetSelection(0);
    };
    filter();
    search->Bind(wxEVT_TEXT, [&](wxCommandEvent&) { filter(); });
    list->Bind(wxEVT_LISTBOX_DCLICK, [&](wxCommandEvent&) { dialog.EndModal(wxID_OK); });
    layout->Add(search, 0, wxEXPAND | wxALL, pad);
    layout->Add(list, 1, wxEXPAND | wxLEFT | wxRIGHT, pad);
    layout->Add(dialog.CreateButtonSizer(wxOK | wxCANCEL), 0, wxEXPAND | wxALL, pad);
    dialog.SetSizerAndFit(layout);
    if (!simulatedSearch.empty()) {
        search->SetValue(simulatedSearch);
        if (list->GetCount() != 1) return {};
    } else if (dialog.ShowModal() != wxID_OK) return {};
    if (list->GetSelection() == wxNOT_FOUND) return {};
    return utf8(list->GetStringSelection());
}

std::optional<std::string> pickResource(wxWindow* parent, const std::vector<std::string>& choices,
                                        const wxString& title)
{
    return picker(parent, choices, title, {});
}

bool pickerSmoke(wxWindow* parent)
{
    return picker(parent, {"Other.room.json", "Rooms/Start.room.json"}, "Rooms", "START") == "Rooms/Start.room.json";
}

std::optional<std::string> editValue(wxWindow* parent, const Session& session, const Document& doc, std::size_t index)
{
    const auto& f = doc.model.fields.at(index);
    const auto raw = fieldValue(f, doc.text);
    wxDialog dialog(parent, wxID_ANY, "Edit " + text(f.pointer), wxDefaultPosition, wxDefaultSize,
                    wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    auto* stack = new wxBoxSizer(wxVERTICAL);
    const int pad = dialog.FromDIP(margin);
    auto* grid = new wxFlexGridSizer(2, dialog.FromDIP(gap), pad);
    grid->AddGrowableCol(1);
    auto label = f.name.empty() ? wxString("Document") : text(f.name);
    std::function<std::string()> read;
    std::vector<wxTextCtrl*> numbers;
    if (f.type == Value::Array) {
        for (std::size_t i = index + 1; i < doc.model.fields.size() && doc.model.fields[i].begin < f.end; ++i) {
            const auto& part = doc.model.fields[i];
            if (part.type != Value::Number || numbers.size() == 4) { numbers.clear(); break; }
            numbers.push_back(nullptr);
        }
    }
    if (f.type == Value::Boolean) {
        auto* value = new wxCheckBox(&dialog, wxID_ANY, label);
        value->SetValue(raw == "true");
        property(grid, value, "Enabled");
        read = [value] { return value->GetValue() ? "true" : "false"; };
    } else if (numbers.size() == 2 || numbers.size() == 4) {
        constexpr const char* labels[] = {"X", "Y", "Width", "Height"};
        for (std::size_t i = 0; i < numbers.size(); ++i) {
            numbers[i] = numericField(&dialog, text(fieldValue(doc.model.fields[index + 1 + i], doc.text)));
            property(grid, numbers[i], labels[i]);
        }
        read = [numbers] {
            std::string result = "[";
            for (auto* field : numbers) {
                if (result.size() > 1) result += ", ";
                result += utf8(field->GetValue());
            }
            return result + "]";
        };
    } else if (f.type == Value::String && raw.size() == 7 && raw.front() == '#' && wxColour(text(raw)).IsOk()) {
        auto* value = new wxColourPickerCtrl(&dialog, wxID_ANY, wxColour(text(raw)));
        property(grid, value, label);
        read = [value] { return quote(utf8(value->GetColour().GetAsString(wxC2S_HTML_SYNTAX))); };
    } else if (f.type == Value::String && (f.name == "facing" || f.name == "default_facing" || f.name == "property")) {
        auto* value = new wxComboBox(&dialog, wxID_ANY, text(raw));
        for (const auto& option : valueChoices(f.name)) value->Append(text(option));
        property(grid, value, label);
        read = [value] { return quote(utf8(value->GetValue())); };
    } else {
        const bool string = f.type == Value::String || f.picker != Kind::Other;
        const bool multi = f.type == Value::Object || f.type == Value::Array || raw.find('\n') != raw.npos;
        auto* value = f.type == Value::Number ? numericField(&dialog, text(raw)) :
            new wxTextCtrl(&dialog, wxID_ANY, f.type == Value::Null && string ? wxString() : text(raw),
                           wxDefaultPosition, wxDefaultSize, multi ? wxTE_MULTILINE : 0);
        value->SetMinSize(dialog.FromDIP(wxSize(300, multi ? 180 : -1)));
        if (multi) value->SetFont(font(dialog, Style::Code));
        property(grid, value, label);
        if (f.picker != Kind::Other) {
            auto* pick = new wxButton(&dialog, wxID_ANY, "Choose…");
            pick->Bind(wxEVT_BUTTON, [&, value](wxCommandEvent&) {
                if (auto result = pickResource(&dialog, session.choices(f.picker), text(category(f.picker))))
                    value->ChangeValue(text(*result));
            });
            property(grid, pick, text(category(f.picker)));
        }
        read = [value, string] {
            const auto result = utf8(value->GetValue());
            return string ? quote(result) : result;
        };
    }
    stack->Add(grid, 1, wxALL | wxEXPAND, pad);
    stack->Add(dialog.CreateButtonSizer(wxOK | wxCANCEL), 0, wxLEFT | wxBOTTOM | wxRIGHT | wxEXPAND, pad);
    dialog.SetSizerAndFit(stack);
    if (dialog.ShowModal() != wxID_OK) return {};
    return read();
}
} // namespace kit
