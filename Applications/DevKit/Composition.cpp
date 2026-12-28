// Read the room APIs before Windows headers define the interface macro.
#include "Editor/Composition.h"
#include "VisualPanel.h"
#include "Properties.h"
#include "Room/Facing.h"
#include <algorithm>
#include <wx/choicdlg.h>
#include <wx/colordlg.h>
#include <wx/propgrid/propgrid.h>
#include <wx/propgrid/advprops.h>
#include <wx/scrolwin.h>

namespace kit {
using namespace schuimm;
using namespace schuimm::editor;
using namespace schuimm::editor::visual;
using json::Json;
struct RoomClipboard { Clipboard entries; };
std::shared_ptr<RoomClipboard> makeRoomClipboard() { return std::make_shared<RoomClipboard>(); }

namespace {
using Options = std::vector<std::string>;
Options directions()
{
    Options result;
    for (auto direction : room::allFacings) result.emplace_back(room::facingName(direction));
    return result;
}
Options names(const Json& value)
{
    Options out;
    if (value.is_object()) for (auto it = value.begin(); it != value.end(); ++it) out.push_back(it.key());
    return out;
}
Json data(const Session& owner, const std::string& path)
{
    auto parsed = json::Decoder(path).parse(std::as_bytes(std::span(owner.source(path))));
    return parsed && parsed->is_object() ? *parsed : Json::object();
}
Json field(const Json& object, const std::string& key)
{
    return object.contains(key) ? object.at(key) : Json(nullptr);
}
std::string valueOf(const Json& value)
{
    if (value.is_string()) return value.get<std::string>();
    if (value.is_number_float()) return utf8(wxString::FromCDouble(value.get<double>()));
    return value.is_null() ? "" : value.dump();
}
void warn(wxWindow* parent, const std::string& message)
{
    wxMessageBox(text(message),"Room composition",wxOK | wxICON_WARNING,parent);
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
    return key == "tint" || key == "color" || key == "outline_color";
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
            if (key == "outline_width" && n >= 0 && n < 1000 && n == std::floor(n)) return int(n);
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
                if (key == "outline_width" && n >= 0 && n < 1000 && n == std::floor(n)) values[key] = int(n);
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
            if (std::ranges::all_of(fields,[&](auto& read) { return read(values); })) return values;
            warn(this,"Enter finite numeric values.");
        }
        return {};
    }
};

std::optional<std::string> chooseOne(wxWindow* parent, const wxString& label, const Options& options)
{
    if (options.empty()) {
        warn(parent,"No compatible entries for " + utf8(label) + ". Add a resource in Project Explorer first.");
        return {};
    }
    wxArrayString choices;
    for (const auto& item : options) choices.Add(text(item));
    wxSingleChoiceDialog dialog(parent,label,"Room composition",choices);
    if (dialog.ShowModal() != wxID_OK) return {};
    return utf8(dialog.GetStringSelection());
}

void textFields(auto& dialog, const Json& value, const PreviewResources& resources)
{
    Options fonts, labels;
    for (const auto& [name,info] : resources.fonts) {
        fonts.push_back(name);
        labels.push_back(name + " (" + std::to_string(info.second) + " px)");
    }
    auto id = valueOf(field(value,"font"));
    dialog.choice("font","Game font",fonts,id,false,false,labels);
    dialog.input("value","Text",valueOf(field(value,"value")),false,false,true);
    dialog.input("color","Colour (#RRGGBBAA)",valueOf(field(value,"color")));
    dialog.input("outline_color","Outline colour",valueOf(field(value,"outline_color")));
    dialog.input("outline_width","Outline width",valueOf(field(value,"outline_width")),true);
    dialog.choice("horizontal_alignment","Horizontal",{"left","center","right"},valueOf(field(value,"horizontal_alignment")));
    dialog.choice("vertical_alignment","Vertical",{"top","middle","bottom"},valueOf(field(value,"vertical_alignment")));
    dialog.input("max_width","Wrap width",valueOf(field(value,"max_width")),true);
    dialog.input("line_spacing","Line spacing",valueOf(field(value,"line_spacing")),true);
}
const Keys textKeys{"font","value","color","outline_color","outline_width","horizontal_alignment",
                    "vertical_alignment","max_width","line_spacing"};
void mergeText(Json& value, Json& changes)
{
    for (const auto& key : textKeys) if (changes.contains(key)) {
        if (changes.at(key).is_null()) value.erase(key);
        else value[key] = changes.at(key);
        changes.erase(key);
    }
}
} // namespace

void VisualPanel::publish(Result<Keys> result, bool focus)
{
    if (!result) { warn(this,result.error().message); return; }
    owner_.validate();
    sync(false);
    selection_.selected = std::move(*result);
    if (focus) activeTool_ = Tool::Move;
    refresh();
    changed_();
    picked_();
    if (focus) canvas_->SetFocus();
}

void VisualPanel::addElement(std::string group, Form form, std::string source, std::optional<Vec2> point)
{
    cancel();
    if (failed_ || readOnly_ || scene_.revision != sourceRevision(doc_->text)) { warn(this,"Open an editable room in Design first."); return; }
    Composition transaction(owner_,doc_,selection_);
    PreviewResources resources(owner_);
    const bool actor = form == Form::Actor;
    Json value = Json::object();
    auto position = point.value_or(view_.center);
    if (!point && settings_.snap) position = Viewport::snap(position,settings_.spacing);
    if (actor || form == Form::Sprite || form == Form::Animated) {
        if (source.empty()) {
            const auto paths = owner_.choices(actor ? Kind::Actor : form == Form::Sprite ? Kind::Image : Kind::Animation);
            if (paths.empty()) { warn(this,"Import a compatible resource in File Explorer first."); return; }
            auto selected = pickResource(this,paths,actor ? "Actor resource" : form == Form::Sprite ? "Image" : "Animation resource");
            if (!selected) return;
            source = *selected;
        }
        if (form == Form::Animated) {
            const auto clips = names(field(data(owner_,source),"clips"));
            auto clip = chooseOne(this,"Initial clip",clips);
            if (!clip) return;
            value["animation_resources"] = {{"main",source}};
            value["animations"] = {{"idle",{{"resource","main"},{"clip",*clip}}}};
            value["default_animation"] = "idle";
        } else value[actor ? "actor" : "sprite"] = source;
    }
    const auto id = transaction.unique(group,actor ? "actor" : group == "/layers" ? "layer" : "object");
    value["id"] = id;
    FormDialog dialog(this,actor ? "Place actor" : group == "/layers" ? "New scenery layer" : "New room object");
    dialog.input("id","Identifier",id);
    dialog.input("x","Position X",valueOf(position.x),true);
    dialog.input("y","Position Y",valueOf(position.y),true);
    if (actor) {
        auto definition = data(owner_,source);
        dialog.defaults["facing"] = valueOf(field(definition,"default_facing"));
        dialog.defaults["animation"] = valueOf(field(definition,"default_animation"));
        dialog.choice("facing","Facing",directions());
        dialog.choice("animation","Initial animation",names(field(definition,"animations")));
    }
    if (form == Form::Text) {
        if (resources.fonts.empty()) { warn(this,"Declare a font under Fonts in Project Explorer first."); return; }
        value["text"] = {{"font",resources.fonts.begin()->first},{"value","Text"}};
        textFields(dialog,value["text"],resources);
    }
    auto edits = dialog.ask();
    if (!edits || readOnly_) return;
    value["position"] = Json::array({edits->contains("x") ? edits->at("x") : Json(position.x),
                                    edits->contains("y") ? edits->at("y") : Json(position.y)});
    edits->erase("x");
    edits->erase("y");
    if (form == Form::Text) mergeText(value["text"],*edits);
    value.update(*edits);
    publish(transaction.apply(owner_,Operation::Create,{{group,value}}));
}

void VisualPanel::previewOptions()
{
    if (selected().size() != 1) { warn(this,"Select one animated element."); return; }
    const auto pointer = primary();
    auto* entry = scene_.find(pointer);
    if (!entry || !entry->appearance || !entry->appearance->player) { warn(this,"Select an animated object, layer or actor."); return; }
    FormDialog dialog(this,"Preview only");
    auto items = Composition(owner_,doc_,selection_).copy();
    if (items.empty()) return;
    auto& value = items.front().value;
    auto definition = data(owner_,valueOf(field(value,"actor")));
    auto inherited = [&](const char* key) {
        return valueOf(value.contains(key) ? field(value,key) : field(definition,std::string("default_")+key));
    };
    dialog.defaults["animation"] = entry->form == Form::Actor ? inherited("animation") : valueOf(field(value,"default_animation"));
    dialog.defaults["facing"] = inherited("facing");
    dialog.choice("animation","Animation",{entry->appearance->animations.begin(),entry->appearance->animations.end()});
    if (entry->form == Form::Actor) dialog.choice("facing","Facing",directions());
    auto revision = scene_.revision;
    auto choices = dialog.ask();
    if (!choices || revision != scene_.revision) return;
    for (auto& e : scene_.elements) if (e.pointer == pointer) {
        auto result = restart(e,choices->value("animation",""),choices->value("facing",""));
        if (!result) warn(this,result.error().message);
    }
}

bool VisualPanel::canModifyEntries() const
{
    if (failed_ || readOnly_ || selected().empty()) return false;
    return std::ranges::all_of(selected(),[this](const auto& pointer) {
        const auto* entry = scene_.find(pointer);
        return entry && !selection_.locked.contains(pointer) &&
            (entry->collection == "/objects" || entry->collection == "/layers" || entry->collection == "/actors");
    });
}

void VisualPanel::perform(Action action)
{
    cancel();
    if (failed_ || readOnly_ || scene_.revision != sourceRevision(doc_->text)) return;
    Composition transaction(owner_,doc_,selection_);
    const auto& entries = transaction.copy();
    if (action == Action::Paste) {
        if (clipboard) publish(transaction.apply(owner_,Operation::Paste,clipboard->entries));
        return;
    }
    if (entries.empty() || entries.size() != selected().size()) return;
    if (action == Action::Copy) {
        if (clipboard) clipboard->entries = entries;
        return;
    }
    if (!canModifyEntries()) return;
    if (action == Action::Duplicate) { publish(transaction.apply(owner_,Operation::Paste,entries)); return; }
    if (action == Action::Delete) {
        if (wxMessageBox("Delete the selected room elements? Check scripts for references. Scripts will stay unchanged.",
                         "Delete room elements",wxYES_NO | wxNO_DEFAULT | wxICON_WARNING,this) == wxYES && !readOnly_)
            publish(transaction.apply(owner_,Operation::Erase));
        return;
    }
    const auto& first = entries.front().value;
    if (action == Action::Rename) {
        if (entries.size() != 1) return;
        auto id = valueOf(field(first,"id"));
        auto next = utf8(wxGetTextFromUser("New identifier. Check scripts for references to the old ID.\nScripts will stay unchanged.",
                                          "Rename room element",text(id),this));
        if (!next.empty() && next != id && !readOnly_) publish(transaction.apply(owner_,Operation::Update,{},{{"id",next}}));
        return;
    }
}

VisualPanel::ChangeField VisualPanel::inspect(wxPropertyGrid& grid)
{
    Composition transaction(owner_,doc_,selection_);
    const auto& entries = transaction.copy();
    if (entries.empty() || entries.size() != selected().size()) return {};
    const auto& first = entries.front().value;
    if (std::ranges::any_of(entries,[](const auto& entry) { return !entry.value.is_object(); })) return {};
    Inspector dialog{grid,{},{}};
    dialog.heading(entries.size() == 1 ? wxString("Element") : wxString::Format("%zu elements",entries.size()));
    if (entries.size() == 1) dialog.input("id","Identifier",valueOf(field(first,"id")));
    using Access = std::function<float&(Placement&)>;
    std::map<std::string,Access> axes;
    auto axis = [&](const char* key,const char* label,Access get) {
        std::string value;
        bool mixed = false;
        for (auto& e : scene_.elements) if (selected().contains(e.pointer)) {
            auto next = valueOf(get(e.placement));
            if (!value.empty() && next != value) mixed = true;
            value = next;
        }
        dialog.input(key,label,mixed ? "" : value,true,mixed);
        axes[key] = get;
    };
    auto unlocked = selection_;
    unlocked.locked.clear();
    auto caps = unlocked.common(scene_);
    if (caps.numeric()) dialog.heading("Transform");
    if (caps.move) {
        axis("x","Position X",[](Placement& p)->float& {return p.position.x;});
        axis("y","Position Y",[](Placement& p)->float& {return p.position.y;});
    }
    if (caps.rotate) axis("angle","Rotation (deg)",[](Placement& p)->float& {return p.rotation;});
    if (caps.scale) {
        axis("sx","Scale X",[](Placement& p)->float& {return p.scale.x;});
        axis("sy","Scale Y",[](Placement& p)->float& {return p.scale.y;});
    }
    if (caps.pivot) {
        axis("cx","Pivot X",[](Placement& p)->float& {return p.pivot.x;});
        axis("cy","Pivot Y",[](Placement& p)->float& {return p.pivot.y;});
    }
    const auto gameRoom = data(owner_,doc_->path);
    for (auto key : {"light_map_enabled","interactive","visible","blocks_picking","perspective_scale","pauseable"}) {
        std::string resolved;
        for (const auto& entry : entries) {
            std::string name(key);
            bool initial = name == "visible" || name == "interactive" || name == "pauseable";
            if (name == "pauseable" && field(gameRoom,name).is_boolean()) initial = gameRoom.at(name).get<bool>();
            if (entry.collection == "/actors" && (name == "interactive" || name == "light_map_enabled")) {
                auto source = data(owner_,valueOf(field(entry.value,"actor")));
                if (field(source,name).is_boolean()) initial = source.at(name).get<bool>();
                else initial = true;
            }
            std::string next = initial ? "True" : "False";
            if (resolved.empty()) resolved = next;
            else if (resolved != next) { resolved = "varies"; break; }
        }
        dialog.defaults[key] = resolved;
    }
    auto common = [&](const std::string& key, const wxString& label, bool number = false, bool boolean = false) {
        auto initial = field(first,key);
        bool mixed = std::ranges::any_of(entries,[&](const auto& item) { return field(item.value,key) != initial; });
        auto value = mixed ? "" : valueOf(initial);
        if (boolean) dialog.choice(key,label,{"true","false"},value,mixed,true);
        else dialog.input(key,label,value,number,mixed);
    };
    auto all = [&](const std::string& collection) {
        return std::ranges::all_of(entries,[&](const auto& item) { return item.collection == collection; });
    };
    auto none = [&](const std::string& collection) {
        return std::ranges::none_of(entries,[&](const auto& item) { return item.collection == collection; });
    };
    if (caps.flip) {
        // Flips are direct transform values, with no inherited override.
        for (const auto& [key,label] : {std::pair{"flip_x","Flip X"},std::pair{"flip_y","Flip Y"}}) {
            const bool value = field(first,key) == true;
            const bool mixed = std::ranges::any_of(entries,[&](const auto& item) {
                return (field(item.value,key) == true) != value;
            });
            wxArrayString choices;
            if (mixed) choices.Add("Mixed");
            choices.Add("False");
            choices.Add("True");
            grid.Append(new wxEnumProperty(label,key,choices,wxArrayInt(),mixed ? 0 : int(value)));
            dialog.readers[key] = [mixed](const wxVariant& v) -> Json {
                if (mixed && !v.GetLong()) return Json(Json::value_t::discarded);
                return v.GetLong() == 1+int(mixed);
            };
        }
    }
    dialog.heading("Appearance");
    common("depth","Depth",true);
    if (entries.size() > 1) dialog.choice("reset","Depth override",{"Remove for all"});
    common("opacity","Opacity (0-1)",true);
    common("tint","Tint (#RRGGBB)");
    if (none("/objects")) common("visible","Visible",false,true);
    dialog.heading("Environment");
    common("zoom_factor","Zoom factor",true);
    common("light_map_enabled","Light map",false,true);
    if (none("/actors")) common("perspective_scale","Perspective scale",false,true);
    dialog.heading("Gameplay");
    if (none("/layers")) common("interactive","Interactive",false,true);
    if (all("/layers")) common("blocks_picking","Block picking",false,true);
    if (none("/actors")) {
        common("pauseable","Pauseable",false,true);
    }
    if (entries.size() == 1) {
        dialog.heading("Placement");
        if (none("/layers")) common("name","Name");
        auto parallax = field(first,"parallax");
        if (!parallax.is_array() || parallax.size() != 2) parallax = Json::array({1,1});
        dialog.input("px","Parallax X",valueOf(parallax[0]),true);
        dialog.input("py","Parallax Y",valueOf(parallax[1]),true);
        if (first.contains("sprite")) dialog.choice("sprite","Image",owner_.choices(Kind::Image),valueOf(first.at("sprite")));
        if (all("/actors")) {
            auto actor = valueOf(field(first,"actor"));
            auto definition = data(owner_,actor);
            dialog.defaults["facing"] = valueOf(field(definition,"default_facing"));
            dialog.defaults["animation"] = valueOf(field(definition,"default_animation"));
            auto speed = field(field(definition,"movement"),"speed");
            dialog.defaults["walk_speed"] = speed.is_number() ? valueOf(speed) : "100";
            dialog.choice("actor","Actor",owner_.choices(Kind::Actor),actor);
            dialog.choice("animation","Initial animation",names(field(definition,"animations")),valueOf(field(first,"animation")));
            dialog.choice("facing","Facing",directions(),valueOf(field(first,"facing")));
            common("walk_speed","Walk speed",true);
        }
        if (first.contains("text")) {
            dialog.heading("Text");
            textFields(dialog,first.at("text"),PreviewResources(owner_));
        }
        if (first.contains("animation_resources")) {
            for (auto& name : names(first.at("animation_resources")))
                dialog.choice("resource/"+name,text("Animation / " + name),owner_.choices(Kind::Animation),
                              valueOf(first.at("animation_resources").at(name)));
            dialog.choice("default_animation","Initial animation",names(field(first,"animations")),valueOf(field(first,"default_animation")));
        }
    }
    return [this,axes=std::move(axes),readers=std::move(dialog.readers),transaction=std::move(transaction)]
           (const std::string& key, const wxVariant& raw) {
        if (!canModifyEntries() || !readers.contains(key) || scene_.revision != sourceRevision(doc_->text)) return;
        auto value = readers.at(key)(raw);
        if (value.is_discarded()) {
            if (raw.GetType() == "string") warn(this,"Enter a finite number.");
            return;
        }
        if (axes.contains(key) || key == "flip_x" || key == "flip_y") {
            cancel();
            if (!gesture_.begin(doc_,scene_,selection_)) return;
            for (auto& [pointer,p] : gesture_.preview) {
                if (axes.contains(key)) {
                    if (!value.is_number() || std::abs(value.get<double>()) > 1048576) {
                        cancel();
                        warn(this,"Enter a number in range.");
                        return;
                    }
                    axes.at(key)(p) = value.get<float>();
                } else (key == "flip_x" ? p.flipX : p.flipY) = value.is_boolean() && value.get<bool>();
            }
            finish();
            return;
        }
        if (key == "id" && wxMessageBox("Rename this element? Check script references separately.",
            "Rename room element",wxYES_NO | wxNO_DEFAULT,this) != wxYES) return;
        auto changes = Json::object();
        changes[key] = std::move(value);
        const auto& targets = transaction.copy();
        const auto& original = targets.front().value;
        if (changes.erase("reset")) changes["depth"] = nullptr;
        if (changes.contains("px") || changes.contains("py")) {
            auto pair = field(original,"parallax");
            if (!pair.is_array() || pair.size() != 2) pair = Json::array({1,1});
            if (changes.contains("px")) pair[0] = changes.at("px");
            if (changes.contains("py")) pair[1] = changes.at("py");
            changes.erase("px");
            changes.erase("py");
            changes["parallax"] = pair;
        }
        if (targets.size() == 1 && original.contains("text") && textKeys.contains(key)) {
            auto content = original.at("text");
            if (!content.is_object()) { warn(this,"Repair the text definition in Source."); return; }
            mergeText(content,changes);
            changes["text"] = content;
        }
        if (targets.size() == 1 && key.starts_with("resource/") && original.contains("animation_resources")) {
            auto resources = original.at("animation_resources");
            auto mappings = field(original,"animations");
            for (auto& name : names(resources)) if (changes.contains("resource/"+name)) {
                resources[name] = changes.at("resource/"+name);
                changes.erase("resource/"+name);
                auto clips = names(field(data(owner_,valueOf(resources[name])),"clips"));
                for (auto& logical : names(mappings)) if (field(mappings[logical],"resource") == name) {
                    auto selectedClip = chooseOne(this,text("Clip for " + logical),clips);
                    if (!selectedClip) return;
                    mappings[logical]["clip"] = *selectedClip;
                }
            }
            changes["animation_resources"] = resources;
            changes["animations"] = mappings;
        }
        if (!readOnly_) publish(transaction.apply(owner_,Operation::Update,{},changes),false);
    };
}

void VisualPanel::menu(wxMenu& target, std::string group)
{
    const bool writable = !failed_ && !readOnly_;
    auto item = [&](const wxString& label, bool enabled, std::function<void()> handler) {
        auto* command = target.Append(wxID_ANY,label);
        command->Enable(enabled);
        target.Bind(wxEVT_MENU,[handler](wxCommandEvent&) { handler(); },command->GetId());
    };
    if (group.empty() || group == "/layers") {
        item("New Sprite Layer...",writable,[this] { addElement("/layers",Form::Sprite); });
        item("New Animated Layer...",writable,[this] { addElement("/layers",Form::Animated); });
    }
    if (group.empty() || group == "/objects") {
        item("New Sprite Object...",writable,[this] { addElement("/objects",Form::Sprite); });
        item("New Animated Object...",writable,[this] { addElement("/objects",Form::Animated); });
        item("New Text Object...",writable,[this] { addElement("/objects",Form::Text); });
        item("New Object Without Artwork...",writable,[this] { addElement("/objects",Form::Marker); });
    }
    if (group.empty() || group == "/actors")
        item("Place Actor...",writable,[this] { addElement("/actors",Form::Actor); });
    if (!selected().empty() && (group.empty() || group.find('/',1) != std::string::npos)) {
        const bool enabled = canModifyEntries();
        item("Rename Element...",enabled && selected().size() == 1,[this] { perform(Action::Rename); });
        item("Duplicate Elements",enabled,[this] { perform(Action::Duplicate); });
        item("Copy Elements",writable,[this] { perform(Action::Copy); });
        item("Delete Elements...",enabled,[this] { perform(Action::Delete); });
    }
    if (clipboard && !clipboard->entries.empty() && (group.empty() ||
        std::ranges::all_of(clipboard->entries,[&](const auto& entry) { return entry.collection == group; })))
        item("Paste Elements",writable,[this] { perform(Action::Paste); });
}

bool VisualPanel::drop(const std::string& path, wxPoint screen, std::uint64_t revision)
{
    auto client = canvas_->ScreenToClient(screen);
    if (!canvas_->IsShownOnScreen() || !canvas_->GetClientRect().Contains(client)) return false;
    auto cursor = canvasPoint(*canvas_,client);
    if (!cursor || readOnly_ || failed_ || revision != owner_.revision() || !owner_.index().contains(path)) {
        warn(this,"Drop unavailable. Refresh the project and try again in an editable room.");
        return true;
    }
    auto position = view_.document(*cursor);
    if (settings_.snap != wxGetKeyState(WXK_SHIFT)) position = Viewport::snap(position,settings_.spacing);
    const auto kind = owner_.index().at(path).kind;
    if (kind == Kind::Actor) addElement("/actors",Form::Actor,path,position);
    else if (kind == Kind::Animation || kind == Kind::Image || kind == Kind::Sheet) {
        auto source = path;
        if (kind == Kind::Sheet) {
            Options choices;
            for (const auto& file : owner_.dependents(path)) if (classify(file) == Kind::Animation) choices.push_back(file);
            auto animation = chooseOne(this,"Animations using this spritesheet",choices);
            if (!animation) return true;
            source = *animation;
        }
        auto type = chooseOne(this,"Place as",{"Scenery layer","Room object"});
        if (type && revision != owner_.revision()) warn(this,"Project changed. Retry the drop.");
        else if (type) addElement(*type == "Room object" ? "/objects" : "/layers",
                                                            kind == Kind::Image ? Form::Sprite : Form::Animated,source,position);
    } else warn(this,"Drop an image, animation, referenced spritesheet or actor.");
    return true;
}
} // namespace kit
