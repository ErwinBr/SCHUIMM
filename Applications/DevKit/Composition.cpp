// Read the room APIs before Windows headers define the interface macro.
#include "Editor/Composition.h"
#include "Adventure/GameResource.h"
#include "VisualPanel.h"
#include "Properties.h"
#include "Room/Facing.h"
#include <algorithm>
#include <charconv>
#include <sstream>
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
    wxMessageBox(text(message),"Scene composition",wxOK | wxICON_WARNING,parent);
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
    wxSingleChoiceDialog dialog(parent,label,"Scene composition",choices);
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
    folder_.clear();
    selection_.selected = std::move(*result);
    if (focus) { activeTool_=Tool::Move; detail_.clear(); tools_.mode=RoomTools::Mode::Artwork; }
    refresh();
    changed_();
    picked_();
    if (focus) canvas_->SetFocus();
}

void VisualPanel::publishDeletion(Result<Keys> result)
{
    const auto key=primary();
    const auto node=nodes_.find(key);
    const bool single=result && node && selected().size()==1;
    const auto fallback=single ? nodes_.afterDelete(*node) : std::string{};
    publish(std::move(result));
    // Array indices shift down, so the old key now identifies the next sibling.
    if (single) revealNode(nodes_.find(key) ? key : fallback);
}

void VisualPanel::addElement(std::string group, Form form, std::string source, std::optional<Vec2> point)
{
    cancel();
    if (failed_ || readOnly_ || scene_.revision != sourceRevision(doc_->text)) { warn(this,"Open an editable scene in Design first."); return; }
    Composition transaction(owner_,doc_,{});
    PreviewResources resources(owner_,isInterface());
    const bool actor = form == Form::Actor;
    Json value = Json::object();
    auto position = point.value_or(view_.center);
    if (!point && settings_.snap) position = Viewport::snap(position,settings_.spacing);
    if (isInterface()) position=position-scene_.origin();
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
    FormDialog dialog(this,actor ? "Place actor" : group == "/layers" ? "New scenery layer" : "New object");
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
    if (specialised()) return !readOnly_;
    if (failed_ || readOnly_) return false;
    if (selected().empty()) return isInterface() && primary().empty();
    if (primary()=="/environment") return true;
    const auto* first=scene_.find(primary());
    if (!first) return false;
    const bool area=first->collection==walks || first->collection==regions;
    return std::ranges::all_of(selected(),[this,area](const auto& pointer) {
        const auto* entry = scene_.find(pointer);
        if (entry && area!=(entry->collection==walks || entry->collection==regions)) return false;
        return entry && !selection_.locked.contains(pointer) &&
            (entry->collection == walks || entry->collection == regions || entry->collection == "/objects" || entry->collection == "/layers" || entry->collection == "/actors");
    });
}

void VisualPanel::perform(Action action)
{
    cancel();
    if (failed_ || readOnly_ || nodeKey()!=primary() || scene_.revision != sourceRevision(doc_->text)) return;
    if (auto* e=scene_.find(primary()); e && (e->collection==walks || e->collection==regions)) {
        roomAction(action);
        return;
    }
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
            publishDeletion(transaction.apply(owner_,Operation::Erase));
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

VisualPanel::ChangeField VisualPanel::definitionFields(wxPropertyGrid& grid)
{
    Inspector form{grid,{},{}};
    DefinitionEdit edit(owner_,doc_);
    const auto kind=classify(doc_->path);
    const bool actor=kind==Kind::Actor,game=kind==Kind::Game;
    const auto node=subject_.node;
    auto& root=edit.root;
    using P=Json::json_pointer;
    auto note=[&](const wxString& title,const std::string& id,const std::string& value) {
        grid.SetPropertyReadOnly(grid.Append(new wxStringProperty(title,text(id),text(value))));
    };
    if (!subject_.raw.empty()) {
        auto it=owner_.index().find(subject_.raw);
        form.heading("Media inspection");
        note("Asset","file",subject_.raw);
        if (it!=owner_.index().end()) {
            auto& entry=it->second;
            note("Bytes","bytes",std::to_string(entry.size));
            note("Format","format",subject_.raw.substr(subject_.raw.rfind('.')+1));
            if (!entry.dimensions.isEmpty()) note("Pixels","dimensions",std::to_string(entry.dimensions.width)+" × "+std::to_string(entry.dimensions.height));
            if (!entry.issue.empty()) note("Problem","problem",entry.issue);
        }
        return [](const auto&,const auto&){};
    }
    const bool declaration=game && node.ends_with("/id") && root.contains(P(node));
    if (game && !declaration) return {};
    if (actor && node=="/hit_area" && !scene_.elements.empty() && scene_.elements.front().features) {
        const auto& hit=scene_.elements.front().features->hit;
        if (!hit.points.empty() || tools_.mode==RoomTools::Mode::Shape) return geometryFields(grid,&hit);
    }
    const bool mapping=node.starts_with("/animations/");
    const bool alias=node.starts_with("/animation_resources/");
    if ((mapping || alias) && !root.contains(P(node))) return {};
    const auto base=declaration ? P(node).parent_pointer().to_string() : mapping ? node : "";
    const auto& value=root.at(P(base));
    auto input=[&](const std::string& key,const wxString& label,bool numeric=false) {
        form.input(key,label,valueOf(field(value,key)),numeric);
    };
    auto flag=[&](const std::string& key,const wxString& label,bool def) {
        form.defaults[key]=def?"True":"False";
        form.choice(key,label,{"true","false"},valueOf(field(value,key)),false,true,{"True","False"});
    };
    auto asset=[&](const std::string& key,const wxString& label,Kind family) {
        form.choice(key,label,owner_.choices(family),stringAt(value,key));
    };
    auto vector=[&](const std::string& key,const wxString& label,Json pair,const std::string& def) {
        for (auto i : {0u,1u}) {
            auto id=key+(i==0?"X":"Y");
            form.defaults[id]=def;
            form.input(id,label+(i==0?" X":" Y"),valueOf(pair.is_array() && pair.size()==2 ? pair[i] : pair),true);
        }
    };
    const auto logical=names(field(root,"animations"));
    const auto face=subject_.facing.empty()?stringAt(root,"default_facing"):subject_.facing;
    std::string target=base;
    if (declaration) {
        form.heading("Game declaration");
        note("Identifier","id",stringAt(value,"id"));
        if (node.starts_with("/fonts/")) {
            asset("file","Font file",Kind::Font);
            input("size","Size in pixels",true);
        } else if (node.starts_with("/audio/")) asset("file","Recording",Kind::Audio);
        else {
            note("Default cursor","default",stringAt(root,"default_cursor")==stringAt(value,"id")?"Yes":"No");
            if (value.contains("animation")) {
                asset("animation","Animation",Kind::Animation);
                form.choice("clip","Clip",names(field(data(owner_,stringAt(value,"animation")),"clips")),stringAt(value,"clip"));
            } else {
                asset("image","Image",Kind::Image);
                vector("hotspot","Hotspot",field(value,"hotspot"),"Required");
            }
        }
    } else if (alias) {
        form.heading("Animation resource");
        note("Alias","alias",node.substr(node.rfind('/')+1));
        form.choice("reference","File",owner_.choices(Kind::Animation),valueOf(root.at(P(node))));
    } else if (mapping) {
        form.heading("Logical animation");
        auto name=node.substr(node.rfind('/')+1);
        note("Name","logical",name);
        form.defaults["on_finish"]="hold";
        form.choice("on_finish","On finish",{"hold","release"},stringAt(value,"on_finish"));
        if (actor) {
            flag("preserve_phase","Preserve phase",false);
            if (!value.contains("any")) {
                Options explicitFaces;
                for (auto& dir : directions()) if (value.contains(dir)) explicitFaces.push_back(dir);
                form.defaults["fallback"]="None";
                form.choice("fallback","Fallback",explicitFaces,stringAt(value,"fallback"));
            }
            form.heading("Directional mappings");
            for (const auto& dir : directions()) {
                auto source=field(value,dir);
                auto state=scene_.elements.empty() ? "" : resolvedDirection(scene_.elements.front(),name,dir);
                if (source.is_object()) state+=" "+stringAt(source,"resource")+" "+stringAt(source,"clip");
                note(text(dir),"face/"+dir,state);
            }
            if (value.contains("any")) note("Any","any",stringAt(value.at("any"),"resource")+" "+stringAt(value.at("any"),"clip"));
        } else note("Source","source",stringAt(value,"resource")+" / "+stringAt(value,"clip"));
    } else if (node=="/movement") {
        form.heading("Movement");
        const auto movement=field(root,"movement");
        if (!movement.is_object()) note("Walking","enabled","Not configured");
        else {
            target=node;
            form.input("speed","Pixels per second",valueOf(field(movement,"speed")),true);
            for (auto key : {"walk_animation","idle_animation"})
                form.choice(key,key==std::string_view("walk_animation")?"Walking":"On arrival",logical,stringAt(movement,key));
            form.defaults["perspective_speed"]="True";
            form.choice("perspective_speed","Perspective speed",{"true","false"},valueOf(field(movement,"perspective_speed")),false,true);
        }
    } else if (node=="/interaction") {
        form.heading("Interaction");
        note("Target facing","target",face);
        target=node+"/"+face;
        auto point=field(field(root,"interaction"),face);
        vector("offset","Offset",field(point,"offset"),"Actor origin");
        form.defaults["direction"]="Unspecified";
        form.choice("direction","Approaching actor",directions(),stringAt(point,"direction"));
    } else if (node=="/speech") {
        form.heading("Speech");
        target=node;
        auto speech=field(root,"speech");
        auto defaults=field(data(owner_,owner_.project().game),"speech");
        Options fonts;
        auto declarations=field(data(owner_,owner_.project().game),"fonts");
        for (const auto& f : declarations) fonts.push_back(stringAt(f,"id"));
        for (auto key : {"font","color","outline_color","outline_width"}) {
            auto inherited=valueOf(field(defaults,key));
            if (inherited.empty() && std::string_view(key)=="font" && !fonts.empty()) inherited=fonts.front();
            if (inherited.empty() && std::string_view(key)=="outline_width")
                inherited=std::to_string(adventure::SpeechSettings{}.outlineWidth);
            form.defaults[key]=inherited.empty() ? fallback(key) : inherited;
        }
        form.choice("font","Font",fonts,stringAt(speech,"font"));
        form.input("color","Colour",stringAt(speech,"color"));
        form.input("outline_color","Outline colour",stringAt(speech,"outline_color"));
        form.input("outline_width","Outline width",valueOf(field(speech,"outline_width")),true);
        vector("offset","Offset",field(speech,"offset"),"Above artwork");
        if (actor) {
            form.defaults["animation"]="None";
            form.defaults["channel"]="base";
            form.choice("animation","Speech animation",logical,stringAt(speech,"animation"));
            Options channels{"base"};
            auto extra=field(root,"channels");
            if (extra.is_array()) for (const auto& c : extra) if (c.is_string()) channels.push_back(c.get<std::string>());
            form.choice("channel","Channel",channels,stringAt(speech,"channel"));
        }
    } else {
        form.heading(actor?"Reusable actor":"Inventory item");
        input("id","Identifier");
        input("name","Name");
        form.defaults["script"]="None";
        asset("script","Script",Kind::Script);
        if (actor) flag("interactive","Interactive",true);
        flag("pauseable","Pauseable",true);
        form.heading("Appearance");
        const auto scale=actor?"default_scale":"scale";
        vector(scale,"Scale",field(root,scale),"1");
        if (actor) {
            flag("perspective_scale","Perspective scale",true);
            flag("light_map_enabled","Light maps",true);
            form.choice("default_facing","Default facing",directions(),stringAt(root,"default_facing"));
            if (root.contains("rig")) asset("rig","Rig",Kind::Rig);
        }
        if (!actor && root.contains("sprite")) {
            asset("sprite","Image",Kind::Image);
            vector("hotspot","Hotspot",field(root,"hotspot"),"Image centre");
        } else {
            form.choice("default_animation","Default animation",logical,stringAt(root,"default_animation"));
            std::string channels;
            auto list=field(root,"channels");
            for (auto& c : list) if (c.is_string()) channels+=(channels.empty()?"":" ")+c.get<std::string>();
            form.defaults["channels"]="Base only";
            form.input("channels","Extra channels",channels);
        }
    }
    return [this,edit=std::move(edit),readers=std::move(form.readers),target,node,game,alias](const std::string& key,const wxVariant& raw) mutable {
        if (readOnly_ || !readers.contains(key)) return;
        auto v=readers.at(key)(raw);
        if (v.is_discarded()) return warn(this,"Enter a finite value.");
        if ((key=="id" || key=="reference" || key=="rig" || key=="animation") &&
            wxMessageBox("This change may affect placements, mappings or scripts. Continue?","Edit resource",wxYES_NO|wxNO_DEFAULT,this)!=wxYES) return;
        try {
            if (alias) edit.root.at(P(node))=v;
            else {
                auto& obj=edit.root[P(target)];
                if (!obj.is_null() && !obj.is_object()) return warn(this,"Repair the malformed section first.");
                if (obj.is_null()) obj=Json::object();
                if (game && key=="animation" && v.is_string()) {
                    auto clips=names(field(data(owner_,v.get<std::string>()),"clips"));
                    if (clips.empty()) return warn(this,"Choose an animation with clips.");
                    auto clip=pickResource(this,clips,"Cursor clip");
                    if (!clip) return;
                    obj["clip"]=*clip;
                }
                if (key=="channels" && v.is_string()) {
                    std::istringstream inputStream(v.get<std::string>());
                    std::string word;
                    v=Json::array();
                    while (inputStream>>word) v.push_back(word);
                }
                if ((key=="size" || (game && key.starts_with("hotspot"))) && v.is_number()) {
                    auto n=v.get<double>();
                    if (n!=std::floor(n) || n<0 || n>16384) return warn(this,"Enter a whole pixel value.");
                    v=int(n);
                }
                if (key.ends_with("X") || key.ends_with("Y")) {
                    auto name=key.substr(0,key.size()-1);
                    auto pair=field(obj,name);
                    if (v.is_null()) obj.erase(name);
                    else {
                        if (pair.is_number()) pair=Json::array({pair,pair});
                        if (pair.is_null()) {
                            Vec2 def{};
                            if (name.contains("scale")) def={1,1};
                            if (name=="hotspot" && !scene_.elements.empty()) def=scene_.elements.front().placement.pivot;
                            pair={def.x,def.y};
                        }
                        if (!pair.is_array() || pair.size()!=2) return warn(this,"Repair this coordinate first.");
                        pair[key.ends_with("X")?0:1]=v;
                        obj[name]=pair;
                    }
                } else if (v.is_null()) obj.erase(key);
                else obj[key]=v;
            }
            saveDefinition(edit.commit(owner_));
        } catch (const Json::exception&) { warn(this,"Repair the containing property first."); }
    };
}

VisualPanel::ChangeField VisualPanel::inspect(wxPropertyGrid& grid)
{
    if (specialised()) return definitionFields(grid);
    if (isInterface() && primary().empty()) return interfaceFields(grid);
    const auto* entry=scene_.find(primary());
    const auto node=nodes_.find(nodeKey());
    if (!node) return {};
    if (node->owner=="/environment") return environmentFields(grid,*node);
    if (node->shape && entry && entry->features && selected().size()==1) {
        const auto& f=*entry->features;
        auto kind=*node->shape;
        return geometryFields(grid,kind==ShapeKind::Depth ? &f.depth : kind==ShapeKind::Approach ?
            &f.approach : kind==ShapeKind::Speech ? &f.speech : &f.hit);
    }
    Composition transaction(owner_,doc_,selection_);
    const auto& entries = transaction.copy();
    if (entries.empty() || entries.size() != selected().size()) return {};
    const auto& first = entries.front().value;
    if (std::ranges::any_of(entries,[](const auto& item) { return !item.value.is_object(); })) return {};
    Inspector dialog{grid,{},{}};
    dialog.heading(entries.size() == 1 ? wxString("Element") : wxString::Format("%zu elements",entries.size()));
    if (entries.size() == 1) {
        dialog.input("id","Identifier",valueOf(field(first,"id")));
        if (entry && entry->sample)
            grid.SetPropertyReadOnly(grid.Append(new wxStringProperty("Preview","sample","Sample content")));
    }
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
    if (caps.numeric()) dialog.heading(isInterface() ? "Transform (interface local)" : "Transform");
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
        for (const auto& element : entries) {
            std::string name(key);
            bool initial = name == "visible" || name == "interactive" || name == "pauseable";
            if (name == "pauseable" && field(gameRoom,name).is_boolean()) initial = gameRoom.at(name).get<bool>();
            if (element.collection == "/actors" && (name == "interactive" || name == "light_map_enabled")) {
                auto source = data(owner_,valueOf(field(element.value,"actor")));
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
    if (!isInterface()) {
        dialog.heading("Depth");
        if (entries.size()==1 && entry)
            dialog.defaults["depth"]="Automatic ("+valueOf(entry->placement.position.y)+")";
        common("depth","Depth",true);
        if (entries.size() > 1) dialog.choice("reset","Depth override",{"Remove for all"});
    }
    if (entry && entry->features && entries.size()==1) {
        const auto& features=*entry->features;
        auto summary=[&](const Shape& shape,const wxString& title) {
            const auto key=memberName(shape.kind);
            std::string value=nodes_.lookup.contains(primary()+"/"+key) ? "Defined" : "Automatic";
            if (shape.malformed) value="Invalid coordinates. Repair in JSON.";
            else if (shape.inherited) value="Inherited from actor";
            else if (shape.rectangle) value="Rectangle";
            else if (shape.kind==ShapeKind::Depth || shape.kind==ShapeKind::Hit)
                value=shape.points.empty() ? "None" : std::to_string(shape.points.size())+" points";
            grid.SetPropertyReadOnly(grid.Append(new wxStringProperty(title,text(key+"/shape"),text(value))));
        };
        if (!isInterface() && none("/actors")) summary(features.depth,"Depth Line");
        if (none("/layers")) {
            dialog.heading("Geometry");
            summary(features.hit,"Hit Area");
            if (!isInterface()) summary(features.approach,"Interaction");
            summary(features.speech,"Speech Offset");
        }
    }
    dialog.heading("Appearance");
    common("opacity","Opacity (0-1)",true);
    common("tint","Tint (#RRGGBB)");
    if (none("/objects")) common("visible","Visible",false,true);
    if (!isInterface()) {
        dialog.heading("Environment");
        common("zoom_factor","Zoom factor",true);
        common("light_map_enabled","Light map",false,true);
        if (none("/actors")) common("perspective_scale","Perspective scale",false,true);
    }
    dialog.heading("Gameplay");
    if (none("/layers")) common("interactive","Interactive",false,true);
    if (all("/layers")) common("blocks_picking","Block picking",false,true);
    if (none("/actors")) {
        common("pauseable","Pauseable",false,true);
    }
    if (entries.size() == 1) {
        dialog.heading("Placement");
        if (none("/layers")) common("name","Name");
        if (!isInterface()) {
            auto parallax = field(first,"parallax");
            if (!parallax.is_array() || parallax.size() != 2) parallax = Json::array({1,1});
            dialog.input("px","Parallax X",valueOf(parallax[0]),true);
            dialog.input("py","Parallax Y",valueOf(parallax[1]),true);
        }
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
        if (isInterface() && all("/objects")) {
            dialog.heading("Speech");
            const auto speech=field(first,"speech");
            Options fonts;
            for (const auto& [id,info] : PreviewResources(owner_).fonts) fonts.push_back(id);
            dialog.defaults["speech/font"]="Game font";
            dialog.choice("speech/font","Speech font",fonts,valueOf(field(speech,"font")));
            for (std::string name : {"color","outline_color","outline_width"}) {
                dialog.defaults["speech/"+name]="Inherit";
                dialog.input("speech/"+name,name=="color" ? "Colour" : name=="outline_color" ? "Outline colour" :
                             "Outline width",valueOf(field(speech,name)),name=="outline_width");
            }
        }
        if (first.contains("animation_resources")) {
            for (auto& name : names(first.at("animation_resources")))
                dialog.choice("resource/"+name,text("Animation / " + name),owner_.choices(Kind::Animation),
                              valueOf(first.at("animation_resources").at(name)));
            dialog.choice("default_animation","Initial animation",names(field(first,"animations")),valueOf(field(first,"default_animation")));
            if (isInterface()) {
                std::string channels;
                for (auto& channel : field(first,"channels")) if (channel.is_string()) {
                    if (!channels.empty()) channels+=" ";
                    channels+=valueOf(channel);
                }
                dialog.defaults["channels"]="Base only";
                dialog.input("channels","Extra channels (space separated)",channels);
                auto mappings=field(first,"animations");
                for (const auto& logical : names(mappings)) {
                    const auto& mapping=mappings.at(logical);
                    const auto file=valueOf(field(first.at("animation_resources"),valueOf(field(mapping,"resource"))));
                    dialog.heading(text("Animation / "+logical));
                    dialog.choice("clip/"+logical,"Clip",names(field(data(owner_,file),"clips")),valueOf(field(mapping,"clip")));
                    dialog.defaults["finish/"+logical]="hold";
                    dialog.choice("finish/"+logical,"On finish",{"hold","release"},valueOf(field(mapping,"on_finish")));
                }
            }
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
        if (isInterface() && key.starts_with("speech/")) {
            applySetting(RoomEdit(doc_,selection_).interfaceSpeech(owner_,primary(),key.substr(7),value));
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
        if (key=="channels" && value.is_string()) {
            std::istringstream input(value.get<std::string>());
            auto channels=Json::array();
            for (std::string name; input>>name;) channels.push_back(name);
            changes["channels"]=channels;
        }
        if (key.starts_with("clip/") || key.starts_with("finish/")) {
            const auto logical=key.substr(key.find('/')+1);
            auto mappings=field(original,"animations");
            if (!mappings.contains(logical) || !mappings.at(logical).is_object()) return;
            if (key.starts_with("clip/")) mappings[logical]["clip"]=value;
            else if (value.is_null()) mappings[logical].erase("on_finish");
            else mappings[logical]["on_finish"]=value;
            changes={{"animations",mappings}};
        }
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

VisualPanel::ChangeField VisualPanel::interfaceFields(wxPropertyGrid& grid)
{
    Inspector form{grid,{},{}};
    RoomEdit edit(doc_,selection_);
    const auto& root=edit.source();
    form.heading("Interface");
    form.input("id","Identifier",valueOf(field(root,"id")));
    form.defaults["script"]="None";
    form.choice("script","Script",owner_.choices(Kind::Script),valueOf(field(root,"script")));
    form.heading("Virtual screen");
    const auto origin=scene_.origin();
    form.input("sceneX","Scene X",valueOf(origin.x),true);
    form.input("sceneY","Scene Y",valueOf(origin.y),true);
    form.defaults["order"]="0";
    form.input("order","Stacking order",valueOf(field(root,"order")));
    form.heading("Runtime");
    auto flag=[&](const std::string& id,const wxString& label,bool initial) {
        form.defaults[id]=initial ? "True" : "False";
        form.choice(id,label,{"true","false"},valueOf(field(root,id)),false,true,{"True","False"});
    };
    flag("visible","Initially visible",false);
    flag("modal","Modal",false);
    flag("persistent","Persistent",false);
    flag("pauseable","Pauseable",true);
    form.heading("Preview only");
    auto note=[&](const wxString& label,const char* key,const std::string& value) {
        grid.SetPropertyReadOnly(grid.Append(new wxStringProperty(label,key,text(value))));
    };
    note("Background","backdrop",context_.background.empty() ? "Neutral" : context_.background);
    for (std::size_t n=0;n<context_.scenes.size();++n)
        grid.SetPropertyReadOnly(grid.Append(new wxStringProperty(context_.isolated ? "Excluded" : "Included",
            text("included"+std::to_string(n)),text(context_.scenes[n]))));
    note("Sample items","items",std::to_string(context_.items.size()));
    return [this,edit=std::move(edit),readers=std::move(form.readers)](const std::string& key,const wxVariant& raw) {
        if (readOnly_ || !readers.contains(key)) return;
        auto value=readers.at(key)(raw);
        if (value.is_discarded()) { warn(this,"Enter a finite coordinate."); return; }
        if (key=="order" && value.is_string()) {
            auto str=value.get<std::string>();
            std::int64_t number{};
            const auto end=str.data()+str.size();
            auto parsed=std::from_chars(str.data(),end,number);
            if (parsed.ec!=std::errc{} || parsed.ptr!=end) { warn(this,"Enter a signed 64-bit integer."); return; }
            value=number;
        }
        if (key=="sceneX" || key=="sceneY") {
            auto position=field(edit.source(),"position");
            if (position.is_null()) position=Json::array({0,0});
            if (!position.is_array() || position.size()!=2) { warn(this,"Repair the scene position in JSON first."); return; }
            position[key=="sceneX" ? 0 : 1]=value.is_null() ? Json(0) : value;
            applySetting(edit.interfaceProperty(owner_,"position",position));
        } else {
            if (key=="id" && wxMessageBox("Rename this interface? Check script references.","Interface",
                wxYES_NO|wxNO_DEFAULT,this)!=wxYES) return;
            applySetting(edit.interfaceProperty(owner_,key,value));
        }
    };
}

void VisualPanel::interfaceCommands(Commands& out,const std::string& group)
{
    auto add=[&](const wxString& label,std::function<void()> run,bool enabled=true) {
        out.push_back({label,std::move(run),enabled,"Preview only",true});
    };
    if (group.empty()) {
        out.push_back({"Move Interface",[this] {
            movingScene_=true;
            testingPick_=false;
            tools_.info="Drag to move the interface. Escape cancels.";
            canvas_->SetFocus();
        },!readOnly_ && !failed_,"Interface",true});
        add("Background...",[this] {
            auto options=owner_.choices(Kind::Room);
            options.insert(options.begin(),"Neutral");
            if (auto file=chooseOne(this,"Preview background",options)) {
                context_.background=*file=="Neutral" ? "" : *file;
                reloadContext();
            }
        });
        add("Include Interface...",[this] {
            auto options=owner_.choices(Kind::Interface);
            std::erase_if(options,[&](const auto& file){return file==doc_->path || std::ranges::contains(context_.scenes,file);});
            if (auto file=chooseOne(this,"Include in preview",options)) {
                context_.scenes.push_back(*file);
                context_.isolated=false;
                reloadContext();
            }
        });
        if (!context_.scenes.empty()) {
            add(context_.isolated ? "Show Others" : "Hide Others",[this]{context_.isolated=!context_.isolated;reloadContext();});
            add("Exclude Interface...",[this] {
                if (auto file=chooseOne(this,"Exclude from preview",context_.scenes)) {
                    std::erase(context_.scenes,*file);
                    reloadContext();
                }
            });
        }
        add(testingPick_ ? "Stop Picking Test" : "Test Picking",[this] {
            movingScene_=false;
            testingPick_=!testingPick_;
            tools_.info=testingPick_ ? "Click to inspect runtime picking. Escape exits." : "";
            canvas_->SetFocus();
        });
        add("Sample Item...",[this] {
            auto file=pickResource(this,owner_.choices(Kind::Item),"Preview inventory item");
            if (!file) return;
            auto& items=context_.items;
            auto it=std::ranges::find(items,*file,&SampleItem::file);
            auto value=it==items.end() ? SampleItem{*file,scene_.size*.5f-scene_.origin(),{}} : *it;
            FormDialog dialog(this,"Sample item (preview only)");
            dialog.input("x","Local X",valueOf(value.position.x),true);
            dialog.input("y","Local Y",valueOf(value.position.y),true);
            auto clips=names(field(data(owner_,*file),"animations"));
            if (!clips.empty()) dialog.choice("clip","Animation",clips,value.animation);
            auto changes=dialog.ask();
            if (!changes) return;
            for (auto key : {"x","y"}) if (changes->contains(key)) {
                auto& n=changes->at(key);
                if (!n.is_number() || std::abs(n.get<double>())>1048576) {warn(this,"Enter a valid coordinate.");return;}
                (key[0]=='x' ? value.position.x : value.position.y)=n.get<float>();
            }
            if (changes->contains("clip")) value.animation=valueOf(changes->at("clip"));
            if (it==items.end()) items.push_back(value);
            else *it=value;
            reloadContext();
        });
        if (!context_.items.empty()) add("Remove Sample Item...",[this] {
            Options options;
            for (auto& item : context_.items) options.push_back(item.file);
            if (auto file=chooseOne(this,"Remove sample item",options)) {
                std::erase_if(context_.items,[&](const SampleItem& item){return item.file==*file;});
                reloadContext();
            }
        });
        if (!context_.items.empty() || !context_.text.empty() || !context_.images.empty())
            add("Clear Samples",[this]{context_.clearSamples();reloadContext();});
        return;
    }
    const auto* object=scene_.find(group);
    if (object && object->form==Form::Animated && selected().size()==1) {
        const auto configure=[this](bool remove) {
            Composition transaction(owner_,doc_,selection_);
            if (!canModifyEntries() || transaction.copy().size()!=1) return;
            const auto& entry=transaction.copy().front().value;
            auto resources=field(entry,"animation_resources");
            auto mappings=field(entry,"animations");
            if (!resources.is_object() || !mappings.is_object()) {warn(this,"Repair animation mappings first.");return;}
            if (remove) {
                auto options=names(mappings);
                std::erase(options,valueOf(field(entry,"default_animation")));
                if (options.empty()) {warn(this,"Keep the initial animation. Choose a different initial animation first.");return;}
                auto name=chooseOne(this,"Remove mapping",options);
                if (!name) return;
                mappings.erase(*name);
            } else {
                auto file=pickResource(this,owner_.choices(Kind::Animation),"Animation resource");
                if (!file) return;
                auto clip=chooseOne(this,"Clip",names(field(data(owner_,*file),"clips")));
                if (!clip) return;
                FormDialog dialog(this,"Add logical animation");
                dialog.input("name","Logical name");
                auto values=dialog.ask();
                if (!values) return;
                const auto name=valueOf(field(*values,"name"));
                if (name.empty() || mappings.contains(name)) {warn(this,"Choose a unique animation name.");return;}
                std::string resource=name;
                while (resources.contains(resource) && resources.at(resource)!=*file) resource+="_";
                for (const auto& [alias,path] : resources.items()) if (path==*file) resource=alias;
                resources[resource]=*file;
                mappings[name]={{"resource",resource},{"clip",*clip}};
            }
            if (!readOnly_) publish(transaction.apply(owner_,Operation::Update,{},{{"animation_resources",resources},{"animations",mappings}}),false);
        };
        out.push_back({"Add Animation...",[configure]{configure(false);},canModifyEntries(),"Animation",true});
        out.push_back({"Remove Animation...",[configure]{configure(true);},canModifyEntries(),"Animation",true});
    }
    if (!object || object->collection!="/objects" || selected().size()!=1 || object->id.empty()) return;
    const auto id=object->id;
    if (object->form==Form::Text) add("Sample Text...",[this,id] {
        FormDialog dialog(this,"Sample text (preview only)");
        auto initial=context_.text.contains(id) ? context_.text.at(id) : "";
        dialog.input("value","Multiline text",initial,false,false,true);
        if (auto values=dialog.ask()) {
            context_.images.erase(id);
            context_.text[id]=values->value("value",initial);
            reloadContext();
        }
    });
    add("Sample Image...",[this,id] {
        auto file=pickResource(this,owner_.choices(Kind::Image),"Sample image (preview only)");
        if (!file || !owner_.index().contains(*file)) return;
        auto size=owner_.index().at(*file).dimensions;
        FormDialog dialog(this,"Sample display size");
        dialog.input("width","Width",std::to_string(size.width),true);
        dialog.input("height","Height",std::to_string(size.height),true);
        if (auto values=dialog.ask()) {
            auto w=field(*values,"width"),h=field(*values,"height");
            if (w.is_null()) w=size.width;
            if (h.is_null()) h=size.height;
            if (!w.is_number() || !h.is_number() || w<=0 || h<=0 || w>16384 || h>16384) {
                warn(this,"Enter positive dimensions up to 16384 pixels.");return;
            }
            context_.text.erase(id);
            context_.images[id]={*file,{w.get<float>(),h.get<float>()}};
            reloadContext();
        }
    });
    if (context_.text.contains(id) || context_.images.contains(id)) add("Reset Sample",[this,id]{
        context_.text.erase(id); context_.images.erase(id); reloadContext();
    });
}

VisualPanel::ChangeField VisualPanel::environmentFields(wxPropertyGrid& grid,const RoomNode& node)
{
    Inspector form{grid,{},{}};
    auto& t=tools_;
    auto input=[&](const std::string& id,const std::string& name,float value,bool locked=false) {
        form.input(id,text(name),valueOf(value),true);
        if (locked) grid.DisableProperty(text(id));
    };
    auto pair=[&](const std::string& id,const std::string& label,Vec2 p,bool locked=false) {
        input(id+"0",label+" X",p.x,locked);
        input(id+"1",label+" Y",p.y,locked);
    };
    auto note=[&](const wxString& title,const std::string& id,const std::string& value) {
        auto* item=grid.Append(new wxStringProperty(title,text(id),text(value)));
        grid.SetPropertyReadOnly(item);
    };
    RoomEdit edit(doc_,selection_);
    const auto type=node.kind;
    const auto& env=t.env;
    auto dimensions=[&](const std::string& path) {
        auto asset=owner_.index().find(path);
        if (asset==owner_.index().end() || asset->second.dimensions.isEmpty()) return;
        auto size=asset->second.dimensions;
        note("Image width","width",std::to_string(size.width));
        note("Image height","height",std::to_string(size.height));
    };
    if (type==NodeKind::Camera) {
        form.heading("Camera on Entry");
        pair("position","Position",env.initial.position);
        input("zoom","Zoom",env.initial.zoom);
        input("smoothing","Smoothing",env.initial.smoothing);
        pair("dead_zone","Dead zone",env.initial.deadZone);
        form.heading("Effective Camera");
        pair("clamped","Position",env.camera(scene_.size).position(),true);
        form.heading("Preview Camera");
        pair("preview","Position",t.camera.requestedPosition());
        input("magnify","Zoom",t.camera.zoom());
        pair("effective","Effective",t.camera.position(),true);
    }
    if (type==NodeKind::Environment) {
        form.heading("Camera");
        pair("initial","Position",env.initial.position,true);
        input("initialZoom","Zoom",env.initial.zoom,true);
    }
    if (type==NodeKind::Environment || type==NodeKind::Perspective) {
        form.heading("Perspective");
        note("Scale Map","mapType",env.scale ? (env.scale->image ? "Texture" : "Linear") :
            edit.source().contains("scale_map") ? "Invalid" : "None (100%)");
        if (env.scale && !env.scale->image) note("Points","count",std::to_string(env.scale->points.size()));
    }
    if (type==NodeKind::Linear || type==NodeKind::Texture || type==NodeKind::ScalePoint) {
        form.heading(text(node.label));
        if (!env.scale) note("Scale map","invalid","Invalid. Repair in Source or replace.");
        else if (type==NodeKind::Texture && env.scale->image) {
            const auto path=env.scale->image->string();
            form.choice("image","Scale image",owner_.choices(Kind::Image),path);
            dimensions(path);
            input("min_scale","Minimum scale (x)",env.scale->minScale);
            input("max_scale","Maximum scale (x)",env.scale->maxScale);
        } else if (type==NodeKind::Linear && !env.scale->points.empty()) {
            const auto& points=env.scale->points;
            auto range=std::ranges::minmax_element(points,{},[](const auto& p){return p.scale;});
            note("Points","count",std::to_string(points.size()));
            note("Minimum scale","minimum",valueOf(range.min->scale*100)+"%");
            note("Maximum scale","maximum",valueOf(range.max->scale*100)+"%");
        } else if (node.index>=0 && std::size_t(node.index)<env.scale->points.size()) {
            const auto& p=env.scale->points[std::size_t(node.index)];
            auto id="/points/"+std::to_string(node.index);
            input(id+"/y","Y",p.y);
            input(id+"/scale","Scale (%)",p.scale*100);
        }
    }
    if (type==NodeKind::Environment || type==NodeKind::Lighting) {
        form.heading("Lighting");
        note("Light maps","lights",std::to_string(env.lights.size()));
        if (type==NodeKind::Environment) note("Light Map on Entry","entryMap",env.light.empty() ? "None" : env.light);
        else {
            Options names;
            for (auto& [name,file] : env.lights) names.push_back(name);
            form.defaults["light_map"]="None";
            form.choice("light_map","Light Map on Entry",names,env.light);
            form.heading("Preview");
            form.defaults["temporary"]="Room setting: "+(env.light.empty() ? std::string("None") : env.light);
            form.choice("temporary","Preview Light Map",names,t.previewLight.value_or(""));
            wxArrayString choices;
            choices.Add("Disabled");
            choices.Add("Enabled");
            grid.Append(new wxEnumProperty("Lighting Effect","simulateLight",choices,wxArrayInt(),int(t.lighting)));
        }
    }
    if (type==NodeKind::Light) {
        form.heading("Light Map");
        note("Name","name",node.label);
        if (env.lights.contains(node.label)) {
            auto path=env.lights.at(node.label);
            form.choice("light/"+node.label,"Image",owner_.choices(Kind::Image),path);
            dimensions(path);
        }
        form.heading("Usage");
        note("Used on entry","entry",env.light==node.label ? "Yes" : "No");
        note("Currently previewed","active",previewMap()==node.label ? "Yes" : "No");
    }
    return [this,edit=std::move(edit),readers=std::move(form.readers)](const std::string& id,const wxVariant& raw) {
        if (readOnly_) return;
        if (id=="simulateLight") {
            tools_.lighting=raw.GetLong()!=0;
            ++generation_;
            refresh();
            return;
        }
        if (!readers.contains(id)) return;
        auto value=readers.at(id)(raw);
        if (value.is_discarded()) { warn(this,"Enter a finite number."); return; }
        auto& state=tools_;
        if (id.starts_with("preview") || id=="magnify") {
            if (!value.is_number() || std::abs(value.get<double>())>1048576) { warn(this,"Invalid preview value."); return; }
            state.follow.reset();
            if (id=="magnify") state.camera.setZoom(value.get<float>());
            else {
                auto p=state.camera.requestedPosition();
                (id.back()=='0' ? p.x : p.y)=value.get<float>();
                state.camera.setPosition(p);
            }
            ++generation_;
            refresh();
            return;
        }
        if (id=="temporary") {
            state.previewLight.reset();
            if (value.is_string()) state.previewLight=value.get<std::string>();
            ++generation_;
            refresh();
            return;
        }
        if (id=="light_map") applySetting(edit.setting(owner_,id,value));
        else if (id.starts_with("light/")) {
            if (value.is_string()) applySetting(edit.light(owner_,id.substr(6),id.substr(6),value.get<std::string>(),false));
        } else if (id.starts_with("/") || id=="image" || id.ends_with("_scale")) {
            Json scale=edit.source().at("scale_map");
            if (id.starts_with("/")) {
                if (!value.is_number()) {warn(this,"Enter a number.");return;}
                if (id.ends_with("/scale")) value=value.get<double>()/100;
                scale.at(Json::json_pointer(id))=value;
            }
            else scale[id]=value;
            setScale(edit,scale);
        } else {
            Json camera;
            if (id.starts_with("position") || id.starts_with("dead_zone")) {
                auto p=id.starts_with("position") ? state.env.initial.position : state.env.initial.deadZone;
                Json coordinates=Json::array({p.x,p.y});
                coordinates[id.back()=='0' ? 0 : 1]=value;
                camera[id.substr(0,id.size()-1)]=coordinates;
            } else camera[id]=value;
            applySetting(edit.setting(owner_,"camera",camera));
        }
    };
}

VisualPanel::ChangeField VisualPanel::geometryFields(wxPropertyGrid& grid,const Shape* source)
{
    Inspector form{grid,{},{}};
    auto& t=tools_;
    const auto key=primary();
    const auto node=nodes_.find(nodeKey());
    if (!node) return {};
    auto input=[&](const std::string& id,const std::string& name,float value,bool locked=false) {
        form.input(id,text(name),valueOf(value),true);
        if (locked) grid.DisableProperty(text(id));
    };
    auto pair=[&](const std::string& id,const std::string& label,Vec2 p,bool locked=false) {
        input(id+"0",label+" X",p.x,locked);
        input(id+"1",label+" Y",p.y,locked);
    };
    auto note=[&](const wxString& title,const std::string& id,const std::string& value) {
        grid.SetPropertyReadOnly(grid.Append(new wxStringProperty(title,text(id),text(value))));
    };
    const auto* e=scene_.find(key);
    if (!e || !source) return {};
    auto shape=t.mode==RoomTools::Mode::Shape && !t.creating && t.owner==key &&
        t.shape.kind==source->kind ? t.shape : *source;
    const auto prefix=memberName(shape.kind)+"/";
    const bool area=shape.kind==ShapeKind::Walk || shape.kind==ShapeKind::Region;
    if (node->index>=0) form.heading(text(node->label));
    else if (area) {
        form.heading(shape.kind==ShapeKind::Walk ? "Walkable Area" : "Region");
        form.input(prefix+"id","Identifier",e->id);
    } else {
        const wxString title=shape.kind==ShapeKind::Depth ? "Depth Line" : shape.kind==ShapeKind::Approach ?
            "Interaction" : shape.kind==ShapeKind::Speech ? "Speech Offset" : "Hit Area";
        form.heading(title);
    }
    const bool marker=shape.kind==ShapeKind::Speech || shape.kind==ShapeKind::Approach;
    if (shape.inherited) note("Source",prefix+"source","Inherited from actor");
    if (shape.kind==ShapeKind::Depth && node->index<0) {
        form.defaults["depth"]="Automatic ("+valueOf(e->placement.position.y)+")";
        form.input("depth","Reference depth",e->depth ? valueOf(*e->depth) : "",true);
    }
    if (shape.malformed) note("Geometry",prefix+"shape","Invalid coordinates. Repair in JSON.");
    else if (!marker && node->index<0) note("Shape",prefix+"shape",shape.points.empty() ? "None" : shape.rectangle ? "Rectangle" :
        std::to_string(shape.points.size())+" points");
    if (!shape.malformed && shape.kind==ShapeKind::Approach) {
        form.defaults[prefix+"direction"]="Automatic";
        form.choice(prefix+"direction","Approach facing",directions(),shape.direction);
        if (shape.inherited) grid.DisableProperty(text(prefix+"direction"));
    }
    if (shape.rectangle && shape.points.size()==2) {
        pair(prefix+"p0/","Position",shape.points[0],shape.inherited);
        auto size=shape.points[1]-shape.points[0];
        input(prefix+"p1/0","Width",size.x,shape.inherited);
        input(prefix+"p1/1","Height",size.y,shape.inherited);
    } else {
        if (marker && !shape.points.empty()) pair(prefix+"p0/","Offset",shape.points[0],shape.inherited);
        if (specialised() && !marker && !shape.malformed) {
            for (std::size_t i=0;i<shape.points.size();++i)
                pair(prefix+"p"+std::to_string(i)+"/","Point "+std::to_string(i+1),shape.points[i]);
        }
        if (node->index>=0 && std::size_t(node->index)<shape.points.size()) {
            auto p=shape.points[std::size_t(node->index)];
            auto id=prefix+"p"+std::to_string(node->index)+"/";
            input(id+"0","X",p.x);
            input(id+"1","Y",p.y);
        }
        if (!shape.malformed && marker && shape.points.empty()) {
            form.input(prefix+"p0/0","Offset X","",true);
            form.input(prefix+"p0/1","Offset Y","",true);
            if (shape.inherited) { grid.DisableProperty(text(prefix+"p0/0")); grid.DisableProperty(text(prefix+"p0/1")); }
        }
    }
    return [this,key,shape,area,marker,prefix,name=e->id,readers=std::move(form.readers)]
           (const std::string& property,const wxVariant& raw) mutable {
        if (readOnly_ || shape.inherited || !readers.contains(property)) return;
        if (property=="depth") {
            auto depth=readers.at(property)(raw);
            if (!depth.is_discarded()) publish(Composition(owner_,doc_,selection_).apply(owner_,Operation::Update,{},{{"depth",depth}}),false);
            return;
        }
        const auto id=property.substr(prefix.size());
        auto value=readers.at(property)(raw);
        if (value.is_discarded()) { warn(this,"Enter a finite number."); return; }
        if (id=="id") {
            if (wxMessageBox("Rename this area? Check script references.","Room",wxYES_NO|wxNO_DEFAULT,this)!=wxYES) return;
            publish(RoomEdit(doc_,selection_).renameArea(owner_,key,valueOf(value)));
            return;
        }
        if (id=="direction") shape.direction=valueOf(value);
        else if (value.is_null() && marker) shape.points.clear();
        else {
            if (!value.is_number() || std::abs(value.get<double>())>1048576) { warn(this,"Enter a valid coordinate."); return; }
            if (shape.points.empty()) shape.points.push_back({});
            const auto i=std::size_t(std::stoul(id.substr(1)));
            auto& p=shape.points.at(i);
            auto& axis=id.back()=='0' ? p.x : p.y;
            const auto old=axis;
            axis=value.get<float>();
            if (shape.rectangle) {
                auto& end=id.back()=='0' ? shape.points[1].x : shape.points[1].y;
                if (!i) end+=axis-old;
                else end+=id.back()=='0' ? shape.points[0].x : shape.points[0].y;
            }
        }
        if (auto problem=shape.defect(scene_.size); !problem.empty()) {
            tools_.mode=RoomTools::Mode::Shape;
            tools_.owner=key;
            tools_.shape=shape;
            tools_.info="Invalid geometry. "+problem+"  Esc cancels.";
            ++generation_;
            refresh();
            return;
        }
        RoomEdit edit(doc_,selection_);
        const auto target=nodeKey();
        if (area) {
            auto result=edit.area(owner_,key,shape,name);
            publish(result,false);
            if (result) revealNode(target);
        } else if (specialised()) saveDefinition(saveLocalShape(shape));
        else applySetting(edit.geometry(owner_,key,shape.kind,&shape),target);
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
    for (const auto& c : commands(group,false)) c.append(target);
    if (specialised()) return;
    auto node=nodes_.find(group);
    if (node && node->key!=node->owner && group==nodeKey()) {
        const bool enabled=canModifyEntries() && !tools_.creating && !tools_.dragging;
        if (node->renameable()) item("Rename...",enabled,[this]{editNode(true);});
        if (node->deletable() && node->kind!=NodeKind::Point) {
            const bool minimum=node->kind==NodeKind::ScalePoint && nodes_.points.at(mapNode).size()<=2;
            item("Delete",enabled && !minimum,[this]{editNode(false);});
        }
        return;
    }
    if (scene_.find(group) && group==primary()) {
        const bool enabled = canModifyEntries();
        if (selected().size()==1) item("Rename Element...",enabled,[this] { perform(Action::Rename); });
        const bool areas=std::ranges::any_of(selected(),[this](const auto& pointer) {
            auto* element=scene_.find(pointer);
            return element && (element->collection==walks || element->collection==regions);
        });
        if (!areas || (selected().size()==1 && node && !node->malformed))
            item("Duplicate Elements",enabled,[this] { perform(Action::Duplicate); });
        if (!areas)
            item("Copy Elements",writable,[this] { perform(Action::Copy); });
        item("Delete Elements...",enabled,[this] { perform(Action::Delete); });
    }
    if (clipboard && !clipboard->entries.empty() && (group.empty() ||
        std::ranges::all_of(clipboard->entries,[&](const auto& entry) { return entry.collection == group; })))
        item("Paste Elements",writable,[this] { perform(Action::Paste); });
}

bool VisualPanel::drop(const std::string& path, wxPoint screen, std::uint64_t revision)
{
    if (specialised()) return false;
    auto client = canvas_->ScreenToClient(screen);
    if (!canvas_->IsShownOnScreen() || !canvas_->GetClientRect().Contains(client)) return false;
    auto cursor = canvasPoint(*canvas_,client);
    if (tools_.cameraView || tools_.mode!=RoomTools::Mode::Artwork) return false;
    if (!cursor || readOnly_ || failed_ || revision != owner_.revision() || !owner_.index().contains(path)) {
        warn(this,"Drop unavailable. Refresh the project and try again in an editable scene.");
        return true;
    }
    auto position = view_.document(*cursor);
    if (settings_.snap != wxGetKeyState(WXK_SHIFT)) position = Viewport::snap(position,settings_.spacing);
    const auto kind = owner_.index().at(path).kind;
    if (kind==Kind::Actor && isInterface()) { warn(this,"Actors belong to rooms."); return true; }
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
        auto type = chooseOne(this,"Place as",{"Scenery layer","Object"});
        if (type && revision != owner_.revision()) warn(this,"Project changed. Retry the drop.");
        else if (type) addElement(*type == "Object" ? "/objects" : "/layers",
                                                            kind == Kind::Image ? Form::Sprite : Form::Animated,source,position);
    } else warn(this,"Drop an image, animation, referenced spritesheet or actor.");
    return true;
}
} // namespace kit
