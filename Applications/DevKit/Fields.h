#pragma once
#include "Design.h"
#include "Resource/Json/JsonDecoder.h"
#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <optional>
#include <wx/propgrid/advprops.h>
#include <wx/propgrid/propgrid.h>
#include <wx/scrolwin.h>

// Fields of the Properties pane and of form dialogs, shared by the design views.
namespace kit {
using schuimm::json::Json;
using Options = std::vector<std::string>;
std::string fallback(const std::string& key);
inline std::string counted(std::size_t n, const char* one, const char* many) { return std::to_string(n)+" "+(n==1 ? one : many); }
bool colourKey(const std::string& key);
wxString selectColour(wxWindow* parent, wxString value, bool alpha);
std::optional<std::string> chooseOne(wxWindow* parent, const wxString& label, const Options& options);
void fieldWarning(wxWindow* parent, const std::string& message);
// Asks for an identifier until `problem` has no objection. Empty if the designer cancels.
std::string askIdentifier(wxWindow* parent, const wxString& label, const wxString& title, std::string initial,
                          const std::function<std::string(const std::string&)>& problem);

class ColourField final : public wxStringProperty {
    bool alpha_;
public:
    ColourField(const wxString& label, const std::string& key, const std::string& value)
        : wxStringProperty(label,text(key),text(value)), alpha_(key != "tint")
    {
        SetEditor(wxPGEditor_TextCtrlAndButton);
    }
    bool OnEvent(wxPropertyGrid* grid, wxWindow* editor, wxEvent& event) override
    {
        if (event.GetEventType() != wxEVT_BUTTON) return wxStringProperty::OnEvent(grid,editor,event);
        auto value = GetValueAsString();
        auto chosen = selectColour(grid,value.empty() ? text(fallback(utf8(GetName()))) : value,alpha_);
        if (chosen.empty()) return false;
        SetValueInEvent(chosen);
        return true;
    }
};

struct Inspector {
    wxPropertyGrid& grid;
    std::map<std::string,std::string> defaults;
    std::map<std::string,std::function<Json(const wxVariant&)>> readers;
    void heading(const wxString& title)
    {
        if (grid.GetRoot()->GetChildCount()) {
            // A top-level spacer stays visible when the previous section collapses.
            auto* space = grid.Append(new wxPropertyCategory(wxEmptyString,"space_"+title));
            grid.SetPropertyBackgroundColour(space,grid.GetCellBackgroundColour(),0);
            grid.DisableProperty(space);
        }
        grid.Append(new wxPropertyCategory(title,"section_"+title));
    }
    void input(const std::string& key, const wxString& label, const std::string& value = {},
               bool number = false, bool mixed = false, bool multiline = false)
    {
        wxPGProperty* item = nullptr;
        if (colourKey(key)) item = new ColourField(label,key,value);
        else if (multiline) item = new wxLongStringProperty(label,text(key),text(value));
        else item = new wxStringProperty(label,text(key),text(value));
        grid.Append(item);
        auto hint = defaults.contains(key) ? defaults.at(key) : fallback(key);
        item->SetAttribute(wxPG_ATTR_HINT,mixed ? wxString("Mixed") : text(hint));
        readers[key] = [number,multiline,key](const wxVariant& v) -> Json {
            auto str = v.GetString();
            if (str.empty() && !multiline) return nullptr;
            if (!number) return utf8(str);
            double n = 0;
            if (!str.ToCDouble(&n) || !std::isfinite(n)) return Json(Json::value_t::discarded);
            if ((key == "outline_width" || key=="speech/outline_width") && n >= 0 && n < 1000 && n == std::floor(n)) return int(n);
            return n;
        };
    }
    void choice(const std::string& key, const wxString& label, Options options,
                const std::string& initial = {}, bool mixed = false, bool boolean = false, const Options& labels = {})
    {
        wxArrayString choices;
        if (mixed) choices.Add("Mixed");
        auto def = defaults.contains(key) ? defaults.at(key) : fallback(key);
        choices.Add(def.empty() || def == "Choose..." ? wxString("Choose...") : text("Default ("+def+")"));
        if (!initial.empty() && !std::ranges::contains(options,initial)) options.push_back(initial);
        int index = 0;
        for (std::size_t i = 0; i < options.size(); ++i) {
            if (options[i] == initial) index = static_cast<int>(choices.size());
            choices.Add(text(i < labels.size() ? labels[i] : options[i]));
        }
        grid.Append(new wxEnumProperty(label,text(key),choices,wxArrayInt(),index));
        readers[key] = [options=std::move(options),mixed,boolean](const wxVariant& v) -> Json {
            auto n = v.GetLong()-int(mixed);
            if (n < 0) return Json(Json::value_t::discarded);
            if (!n) return nullptr;
            auto& item = options.at(static_cast<std::size_t>(n-1));
            if (boolean) return item == "true";
            return item;
        };
    }
};

// Store only changed values. Blank optional overrides revert to inheritance.
class FormDialog final : public wxDialog {
    wxScrolledWindow* body;
    wxFlexGridSizer* grid;
    std::vector<std::function<bool(Json&)>> fields;
public:
    std::map<std::string,std::string> defaults;
    // An objection to the changed values keeps the dialog open.
    std::function<std::string(const Json&)> problem;
    FormDialog(wxWindow* parent, const wxString& title)
        : wxDialog(parent,wxID_ANY,title,wxDefaultPosition,wxDefaultSize,wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER)
    {
        body = new wxScrolledWindow(this,wxID_ANY);
        body->SetScrollRate(0,FromDIP(gap));
        grid = new wxFlexGridSizer(2,FromDIP(gap),FromDIP(margin));
        grid->AddGrowableCol(1);
        body->SetSizer(grid);
    }
    void input(const std::string& key, const wxString& label, const std::string& initial = {},
               bool number = false, bool mixed = false, bool multiline = false)
    {
        auto* box = new wxTextCtrl(body,wxID_ANY,text(initial),wxDefaultPosition,
            body->FromDIP(wxSize(235,multiline ? 84 : -1)),multiline ? wxTE_MULTILINE : 0);
        if (!multiline) box->SetHint(mixed ? wxString("Mixed") : text(fallback(key)));
        if (colourKey(key)) {
            auto* row = new wxBoxSizer(wxHORIZONTAL);
            row->Add(box,1,wxALIGN_CENTER_VERTICAL);
            auto* choose = compactButton(body,"...","Choose colour");
            row->Add(choose,0,wxLEFT,FromDIP(gap));
            choose->Bind(wxEVT_BUTTON,[box,key](wxCommandEvent&) {
                auto selected = selectColour(box,box->IsEmpty() ? text(fallback(key)) : box->GetValue(),key != "tint");
                if (!selected.empty()) box->SetValue(selected);
            });
            grid->Add(new wxStaticText(body,wxID_ANY,label),0,wxALIGN_CENTER_VERTICAL | wxALIGN_RIGHT);
            grid->Add(row,1,wxEXPAND);
        } else property(grid,box,label);
        fields.push_back([=](Json& values) {
            auto value = box->GetValue();
            if (value == text(initial)) return true;
            if (value.empty() && !multiline) values[key] = nullptr;
            else if (number) {
                double n = 0;
                if (!value.ToCDouble(&n) || !std::isfinite(n)) { box->SetFocus(); return false; }
                if ((key == "outline_width" || key=="speech/outline_width") && n >= 0 && n < 1000 && n == std::floor(n)) values[key] = int(n);
                else values[key] = n;
            } else values[key] = utf8(value);
            return true;
        });
    }
    void choice(const std::string& key, const wxString& label, Options options,
                const std::string& initial = {}, bool mixed = false, bool boolean = false, const Options& labels = {})
    {
        auto* box = new wxChoice(body,wxID_ANY);
        if (mixed) box->Append("Mixed");
        auto def = defaults.contains(key) ? defaults.at(key) : fallback(key);
        box->Append(def.empty() || def == "Choose..." ? wxString("Choose...") : text("Default ("+def+")"));
        if (!initial.empty() && !std::ranges::contains(options,initial)) options.push_back(initial);
        for (std::size_t i = 0; i < options.size(); ++i)
            box->Append(text(i < labels.size() ? labels[i] : options[i]));
        box->SetSelection(initial.empty() ? 0 : static_cast<int>(std::ranges::find(options,initial)-options.begin()) + 1 + int(mixed));
        const int original = box->GetSelection();
        property(grid,box,label);
        fields.push_back([=](Json& values) {
            const int index = box->GetSelection();
            if (index == original) return true;
            if (index == int(mixed)) values[key] = nullptr;
            else if (boolean) values[key] = box->GetStringSelection() == "true";
            else values[key] = options.at(static_cast<std::size_t>(index-1-int(mixed)));
            return true;
        });
    }
    std::optional<Json> ask()
    {
        auto* stack = new wxBoxSizer(wxVERTICAL);
        stack->Add(body,1,wxEXPAND | wxALL,FromDIP(margin));
        stack->Add(CreateSeparatedButtonSizer(wxOK | wxCANCEL),0,wxEXPAND | wxALL,FromDIP(gap));
        SetSizer(stack);
        auto size = grid->GetMinSize();
        body->SetMinSize({std::max(size.x,FromDIP(430))+FromDIP(24),std::min(size.y+FromDIP(gap),FromDIP(420))});
        Fit();
        CentreOnParent();
        while (ShowModal() == wxID_OK) {
            Json values = Json::object();
            if (!std::ranges::all_of(fields,[&](auto& read) { return read(values); })) {
                fieldWarning(this,"Enter finite numeric values.");
                continue;
            }
            const auto objection = problem ? problem(values) : std::string{};
            if (objection.empty()) return values;
            fieldWarning(this,objection);
        }
        return {};
    }
};
} // namespace kit
