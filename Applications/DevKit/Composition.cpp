// Read the room APIs before Windows headers define the interface macro.
#include "Editor/Composition.h"
#include "VisualPanel.h"
#include "Properties.h"
#include "Room/Facing.h"
#include <algorithm>
#include <wx/choicdlg.h>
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

// Store only changed values. Blank optional overrides revert to inheritance.
class FormDialog final : public wxDialog {
    wxScrolledWindow* body;
    wxFlexGridSizer* grid;
    std::vector<std::function<bool(Json&)>> fields;
public:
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
        if (!multiline) box->SetHint(mixed ? "Mixed" : key == "depth" ? "Automatic" : "Default");
        property(grid,box,label);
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
        box->Append("Default");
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

void textFields(FormDialog& dialog, const Json& value, const PreviewResources& resources)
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
void mergeText(Json& value, Json& changes)
{
    for (auto key : {"font","value","color","outline_color","outline_width","horizontal_alignment",
                     "vertical_alignment","max_width","line_spacing"}) if (changes.contains(key)) {
        if (changes.at(key).is_null()) value.erase(key);
        else value[key] = changes.at(key);
        changes.erase(key);
    }
}
} // namespace

void VisualPanel::publish(Result<Keys> result)
{
    if (!result) { warn(this,result.error().message); return; }
    owner_.validate();
    sync(false);
    selection_.selected = std::move(*result);
    tool_->SetSelection(0);
    refresh();
    changed_();
    picked_();
    canvas_->SetFocus();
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
        dialog.choice("facing","Facing",directions());
        dialog.choice("animation","Initial animation",names(field(data(owner_,source),"animations")));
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
    const auto key = primary();
    auto* entry = scene_.find(key);
    if (!entry || !entry->appearance || !entry->appearance->player) { warn(this,"Select an animated object, layer or actor."); return; }
    FormDialog dialog(this,"Preview only");
    dialog.choice("animation","Animation",{entry->appearance->animations.begin(),entry->appearance->animations.end()});
    if (entry->form == Form::Actor) dialog.choice("facing","Facing",directions());
    auto revision = scene_.revision;
    auto choices = dialog.ask();
    if (!choices || revision != scene_.revision) return;
    for (auto& e : scene_.elements) if (e.pointer == key) {
        auto result = restart(e,choices->value("animation",""),choices->value("facing",""));
        if (!result) warn(this,result.error().message);
    }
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
    if (!properties_->IsEnabled()) return;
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
    FormDialog dialog(this,"Room element properties");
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
    common("depth","Depth (blank for auto)",true);
    dialog.choice("reset","Depth override",{"Remove for all"});
    common("opacity","Opacity (0-1)",true);
    common("tint","Tint (#RRGGBB)");
    common("zoom_factor","Zoom factor",true);
    common("light_map_enabled","Light map",false,true);
    if (none("/objects")) common("visible","Visible",false,true);
    if (none("/layers")) common("interactive","Interactive",false,true);
    if (all("/layers")) common("blocks_picking","Block picking",false,true);
    if (none("/actors")) {
        common("pauseable","Pauseable",false,true);
        common("perspective_scale","Perspective scale",false,true);
    }
    if (entries.size() == 1) {
        if (none("/layers")) common("name","Name");
        auto parallax = field(first,"parallax");
        if (!parallax.is_array() || parallax.size() != 2) parallax = Json::array({1,1});
        dialog.input("px","Parallax X",valueOf(parallax[0]),true);
        dialog.input("py","Parallax Y",valueOf(parallax[1]),true);
        if (first.contains("sprite")) dialog.choice("sprite","Image",owner_.choices(Kind::Image),valueOf(first.at("sprite")));
        if (all("/actors")) {
            auto actor = valueOf(field(first,"actor"));
            dialog.choice("actor","Actor",owner_.choices(Kind::Actor),actor);
            dialog.choice("animation","Initial animation",names(field(data(owner_,actor),"animations")),valueOf(field(first,"animation")));
            dialog.choice("facing","Facing",directions(),valueOf(field(first,"facing")));
            common("walk_speed","Walk speed",true);
        }
        if (first.contains("text")) textFields(dialog,first.at("text"),PreviewResources(owner_));
        if (first.contains("animation_resources")) {
            for (auto& name : names(first.at("animation_resources")))
                dialog.choice("resource/"+name,text("Animation / " + name),owner_.choices(Kind::Animation),
                              valueOf(first.at("animation_resources").at(name)));
            dialog.choice("default_animation","Initial animation",names(field(first,"animations")),valueOf(field(first,"default_animation")));
        }
    }
    auto edits = dialog.ask();
    if (!edits || edits->empty() || readOnly_) return;
    if (edits->erase("reset")) (*edits)["depth"] = nullptr;
    if (edits->contains("px") || edits->contains("py")) {
        auto pair = field(first,"parallax");
        if (!pair.is_array() || pair.size() != 2) pair = Json::array({1,1});
        if (edits->contains("px")) pair[0] = edits->at("px");
        if (edits->contains("py")) pair[1] = edits->at("py");
        edits->erase("px");
        edits->erase("py");
        (*edits)["parallax"] = pair;
    }
    if (entries.size() == 1 && first.contains("text")) {
        auto value = first.at("text");
        if (!value.is_object()) { warn(this,"Repair the text definition in Properties first."); return; }
        mergeText(value,*edits);
        (*edits)["text"] = value;
    }
    if (entries.size() == 1 && first.contains("animation_resources")) {
        auto resources = first.at("animation_resources");
        auto mappings = field(first,"animations");
        for (auto& name : names(resources)) if (edits->contains("resource/"+name)) {
            resources[name] = edits->at("resource/"+name);
            edits->erase("resource/"+name);
            auto clips = names(field(data(owner_,valueOf(resources[name])),"clips"));
            for (auto& logical : names(mappings)) if (field(mappings[logical],"resource") == name) {
                auto selectedClip = chooseOne(this,text("Clip for " + logical),clips);
                if (!selectedClip) return;
                mappings[logical]["clip"] = *selectedClip;
            }
        }
        (*edits)["animation_resources"] = resources;
        (*edits)["animations"] = mappings;
    }
    if (!readOnly_) publish(transaction.apply(owner_,Operation::Update,{},*edits));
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
    if (!selected().empty()) {
        const bool enabled = properties_->IsEnabled();
        item("Appearance...",enabled,[this] { perform(Action::Properties); });
        item("Rename Element...",enabled && selected().size() == 1,[this] { perform(Action::Rename); });
        item("Duplicate Elements",enabled,[this] { perform(Action::Duplicate); });
        item("Copy Elements",writable,[this] { perform(Action::Copy); });
        item("Delete Elements...",enabled,[this] { perform(Action::Delete); });
    }
    item("Paste Elements",writable && clipboard && !clipboard->entries.empty(),[this] { perform(Action::Paste); });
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
