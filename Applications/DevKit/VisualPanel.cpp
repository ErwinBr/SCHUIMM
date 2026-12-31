// Read the room APIs before Windows headers define the interface macro.
#include "Editor/Preview.h"
#include "VisualPanel.h"
#include <wx/numdlg.h>
#include <wx/modalhook.h>
#include <wx/sizer.h>
#include <wx/textdlg.h>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace kit {
using namespace schuimm;
using namespace schuimm::editor;
using namespace schuimm::editor::visual;

namespace {
template<class Base>
class CompactToggle final : public Base {
public:
    CompactToggle(wxWindow* parent, const auto& label)
        : Base(parent,wxID_ANY,label,wxDefaultPosition,wxDefaultSize,wxBU_EXACTFIT)
    {
#ifdef __WXGTK3__
        // wxGTK only applies its exact-fit padding rule to ordinary buttons.
        this->GTKApplyCssStyle("* { padding:0 }");
        this->InvalidateBestSize();
#endif
    }
};
}

void VisualPanel::controls()
{
    auto* bar = firstRow_ = new wxBoxSizer(wxHORIZONTAL);
    auto add = [&](wxWindow* control) { bar->Add(control,0,wxALIGN_CENTER_VERTICAL | wxRIGHT | wxBOTTOM,FromDIP(gap/2)); };
    auto button = [&](const char* title, const char* help, std::function<void()> action) {
        auto* b = compactButton(this,text(title),text(help));
        b->Bind(wxEVT_BUTTON,[this,action](wxCommandEvent&) {
            if (drag_!=Tool::Idle || tools_.dragging) cancel();
            action();
            refresh();
        });
        add(b);
        return b;
    };
    auto* row = new wxBoxSizer(wxHORIZONTAL);
    bar->Add(row,0,wxALIGN_CENTER_VERTICAL);
    bar->AddSpacer(FromDIP(gap));
    auto* fitButton = button("Fit","Fit scene bounds",[this] {
        fit_=true;
        view_.fit(scene_.size,dip(16));
        if (specialised() && !subject_.cursor && !subject_.speaking && !scene_.elements.empty() &&
            classify(doc_->path)!=Kind::Game) {
            auto corners=scene_.elements.front().corners();
            auto span=corners[2]-corners[0];
            view_.fit({std::abs(span.x),std::abs(span.y)},dip(32));
            view_.center=(corners[0]+corners[2])*.5f;
            fit_=false;
        }
    });
    // Match the native push button metrics, including the current theme and DPI.
    auto matchButton = [fitButton](wxToggleButton* control, bool bitmap) {
#ifdef __APPLE__
        // wxWidgets resets the bezel when it installs a new bitmap.
        matchButtonBezel(*control,*fitButton);
#endif
        const int height = fitButton->GetBestSize().y;
        const int width = bitmap ? std::max(height,control->FromDIP(30)) : wxDefaultCoord;
        control->SetMinSize({width,height});
    };
    auto addToggle = [this,matchButton](wxSizer* parent, wxToggleButton* control, bool bitmap) {
        control->Bind(wxEVT_DPI_CHANGED,[control,matchButton,bitmap](wxDPIChangedEvent& e) {
            e.Skip();
            control->CallAfter([control,matchButton,bitmap] {
                matchButton(control,bitmap);
                control->GetParent()->Layout();
            });
        });
        parent->Add(control,0,wxALIGN_CENTER_VERTICAL | wxRIGHT | wxBOTTOM,FromDIP(gap/2));
    };
    constexpr const char* labels[]{"Move","Marquee","Pan","Scale","Rotate"};
    static constexpr const char* paths[]{
        "M12 2V22 M2 12H22 M8 6L12 2L16 6 M8 18L12 22L16 18 M6 8L2 12L6 16 M18 8L22 12L18 16",
        "M3 8V4H7 M11 4H13 M17 4H21V8 M21 11V13 M21 16V20H17 M13 20H11 M7 20H3V16 M3 13V11",
        "M6 13V6Q8 3 10 6V12V4Q12 1 14 4V12V6Q16 3 18 6V13V9Q22 6 22 11V16L18 22H9L2 13Q1 9 6 13Z",
        "M3 14H10V21H3Z M12 12L21 3 M14 3H21V10 M3 10V3H9 M14 21H21V15",
        "M5 8A9 9 0 1 1 4 16 M4 2V9H11 M11 12H13"};
    auto toolButton = [&](wxSizer* parent,const char* label,const char* path) {
        auto* control = new CompactToggle<wxBitmapToggleButton>(this,wxNullBitmap);
        control->SetName(label);
        control->SetToolTip(label);
        onAppearance(*control,[control,path,matchButton] {
            auto stroke = utf8(wxSystemSettings::GetColour(wxSYS_COLOUR_BTNTEXT).GetAsString(wxC2S_HTML_SYNTAX));
            auto svg = std::string(R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24"><path fill="none" stroke=")") +
                stroke + R"(" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round" d=")" + path + R"("/></svg>)";
            constexpr int toolIcon = 16;
            control->SetBitmap(wxBitmapBundle::FromSVG(svg.c_str(),wxSize(toolIcon,toolIcon)));
            matchButton(control,true);
        });
        addToggle(parent,control,true);
        return control;
    };
    for (auto i : {0u,3u,4u,1u,2u}) {
        if (specialised() && i!=0 && i!=2) continue;
        if (i==1) row->AddSpacer(FromDIP(gap));
        auto* control=buttons_[i]=toolButton(row,labels[i],paths[i]);
        control->Bind(wxEVT_TOGGLEBUTTON,[this,i](wxCommandEvent&) {
            cancel();
            switchMode(RoomTools::Mode::Artwork);
            movingScene_=testingPick_=false;
            activeTool_ = static_cast<Tool>(i);
            refresh();
            canvas_->SetFocus();
        });
    }
    button("100%","One artwork pixel per rendering pixel",[this] { fit_ = false; view_.zoom = 1; });
    for (auto factor : {.8f,1.25f})
        button(factor < 1 ? "-" : "+",factor < 1 ? "Zoom out" : "Zoom in",[this,factor] {
            fit_ = false;
            view_.magnify(factor,view_.extent*.5f);
        });
    auto toggle = [&](const char* label, bool& state) {
        auto* control = new CompactToggle<wxToggleButton>(this,text(label));
        onAppearance(*control,[control,matchButton] { matchButton(control,false); });
        control->SetValue(state);
        control->Bind(wxEVT_TOGGLEBUTTON,[this,control,&state](wxCommandEvent&) {
            if (tools_.dragging || drag_!=Tool::Idle) cancel();
            state = control->GetValue();
            if (&state==&tools_.cameraView && state) switchMode(RoomTools::Mode::Artwork);
            refresh();
        });
        addToggle(bar,control,false);
        return control;
    };
    bar->AddSpacer(FromDIP(gap));
    grid_ = toggle("Grid",settings_.grid);
    snap_ = toggle("Snap",settings_.snap);
    snap_->SetToolTip("Hold Shift to invert snapping during a move");

    button("Spacing...","Set grid and snap spacing",[this] {
        auto n = wxGetNumberFromUser("Grid and snap spacing in document pixels","Pixels","Grid",settings_.spacing,1,4096,this);
        if (n > 0) settings_.spacing = static_cast<int>(n);
    });
    bar->AddSpacer(FromDIP(gap));
    if (specialised()) button("Definition","Return to resource settings",[this]{revealNode({});});
    else if (!isInterface()) toggle("Camera view",tools_.cameraView);
    else button("Interface","Select the interface and its preview controls",[this]{revealNode({});});
    // Extremely narrow editor panes still need keyboard access to every control.
    auto overflow=[](wxMenu& popup,wxWindow* control) {
        auto* check=dynamic_cast<wxToggleButton*>(control);
        auto label=control->GetLabel();
        if (label.empty()) label=control->GetName();
        auto* item=check ? popup.AppendCheckItem(wxID_ANY,label) : popup.Append(wxID_ANY,label);
        if (check) item->Check(check->GetValue());
        item->Enable(control->IsEnabled());
        popup.Bind(wxEVT_MENU,[check,control](wxCommandEvent&) {
            wxCommandEvent click(check ? wxEVT_TOGGLEBUTTON : wxEVT_BUTTON,control->GetId());
            if (check) check->SetValue(!check->GetValue());
            click.SetEventObject(control);
            control->GetEventHandler()->ProcessEvent(click);
        },item->GetId());
    };
    moreView_=compactButton(this,"...","More view controls");
    moreView_->Bind(wxEVT_BUTTON,[this,overflow](wxCommandEvent&) {
        wxMenu popup;
        for (auto* item : firstRow_->GetChildren())
            if (item->IsWindow() && !item->IsShown()) overflow(popup,item->GetWindow());
        if (popup.GetMenuItemCount()) moreView_->PopupMenu(&popup);
    });
    add(moreView_);
    GetSizer()->Add(bar,0,wxEXPAND);
    bar = secondRow_ = new wxBoxSizer(wxHORIZONTAL);
    overlayButton_ = toggle("Overlays",overlays_);
    auto show=[&](const char* title,const char* path,bool& state) {
        auto* control=toolButton(bar,title,path);
        visibility_.emplace_back(control,&state);
        control->Bind(wxEVT_TOGGLEBUTTON,[this,control,&state](wxCommandEvent&) {
            state=control->GetValue();
            refresh();
        });
    };
    if (!specialised() && !isInterface()) show("Show Walkable Areas","M9 5A3 4 0 1 1 3 5A3 4 0 1 1 9 5 M4 12H8 M21 13A3 4 0 1 1 15 13A3 4 0 1 1 21 13 M16 20H20",tools_.showWalk);
    if (!specialised() && !isInterface()) show("Show Regions","M3 4L18 2L22 15L11 22L2 16Z M6 16L16 6 M11 18L18 11",tools_.showRegions);
    if (!specialised() || classify(doc_->path)==Kind::Actor) show("Show Hit Areas","M20 12A8 8 0 1 1 4 12A8 8 0 1 1 20 12 M2 12H8 M16 12H22 M12 2V8 M12 16V22",tools_.showHits);
    if (!specialised() && !isInterface()) show("Show Depth Lines","M2 16H6V20H2Z M6 16L11 6 M10 3H14V7H10Z M14 7L19 13 M18 13H22V17H18Z",tools_.showDepth);
    if (!specialised() && !isInterface()) show("Show Interaction Points","M12 22Q-3 5 12 2Q27 5 12 22Z M15 9A3 3 0 1 1 9 9A3 3 0 1 1 15 9",tools_.approaches);
    if (classify(doc_->path)!=Kind::Game) show("Show Speech Points","M3 4H21V16H12L6 21V16H3Z M7 9H17",tools_.speeches);
    if (!specialised() && !isInterface()) show("Show Camera Bounds","M2 6H15V18H2Z M15 10L22 6V18L15 14",tools_.bounds);
    if (!specialised() && !isInterface()) show("Show Scale Map","M2 20H22L22 3Z M15 20V10 M9 20V15",tools_.showScale);
    if (!specialised() && !isInterface()) show("Show Light Map","M17 12A5 5 0 1 1 7 12A5 5 0 1 1 17 12 M12 1V4 M12 20V23 M1 12H4 M20 12H23 M4 4L6 6 M18 18L20 20 M4 20L6 18 M18 6L20 4",tools_.showLight);
    bar->AddSpacer(FromDIP(gap));
    actions_=new wxBoxSizer(wxHORIZONTAL);
    bar->Add(actions_,1,wxEXPAND);
    more_=compactButton(this,"...","More actions for this selection");
    more_->Bind(wxEVT_BUTTON,[this,overflow](wxCommandEvent&) {
        wxMenu popup;
        for (auto& item : visibility_) if (!item.first->IsShown()) overflow(popup,item.first);
        if (nodeKey()=="/environment" && tools_.mode==RoomTools::Mode::Artwork)
            for (auto& item : effects_) if (!item.first->IsShown()) overflow(popup,item.first);
        if (popup.GetMenuItemCount() && visible_<current_.size()) popup.AppendSeparator();
        for (auto i=visible_;i<current_.size();++i) current_[i].append(popup);
        if (popup.GetMenuItemCount()) { more_->PopupMenu(&popup); refresh(); }
    });
    add(more_);
    // The effect switches are native independent toggles in the Environment context.
    for (auto [title,state] : {std::pair{"Perspective Effect",&tools_.perspective},
                               std::pair{"Lighting Effect",&tools_.lighting}}) {
        auto* effect=new CompactToggle<wxToggleButton>(this,text(title));
        onAppearance(*effect,[effect,matchButton]{matchButton(effect,false);});
        effect->SetToolTip(title);
        effect->Bind(wxEVT_TOGGLEBUTTON,[this,state,effect](wxCommandEvent&) {
            *state=effect->GetValue();
            ++generation_;
            refresh();
            picked_();
        });
        actions_->Add(effect,0,wxALIGN_CENTER_VERTICAL|wxLEFT,FromDIP(gap/2));
        effect->Hide();
        effects_.emplace_back(effect,state);
    }
    GetSizer()->Add(bar,0,wxEXPAND);
    Bind(wxEVT_SIZE,[this](wxSizeEvent& event) { event.Skip(); fitActions(); });
}

void VisualPanel::playback()
{
    playing_=!playing_;
    lastFrame_=std::chrono::steady_clock::now();
    refresh();
}

void VisualPanel::fitActions()
{
    if (!more_ || !actions_ || GetClientSize().x<=0) return;
    const auto padding=FromDIP(gap/2);
    const int reserve=more_->GetBestSize().x+padding;
    int available=GetClientSize().x;
    bool clipped=false;
    for (auto* item : firstRow_->GetChildren()) {
        if (item->GetWindow()==moreView_) break;
        if (!item->IsWindow()) { available-=item->CalcMin().x; continue; }
        const int width=item->GetWindow()->GetEffectiveMinSize().x+padding;
        clipped|=available<width+reserve;
        item->Show(!clipped);
        available-=width;
    }
    moreView_->Show(clipped);
    firstRow_->Layout();
    available=GetClientSize().x-overlayButton_->GetEffectiveMinSize().x-padding-FromDIP(gap);
    clipped=false;
    for (auto [control,state] : visibility_) {
        const int width=control->GetEffectiveMinSize().x+padding;
        clipped|=available<width+reserve;
        control->Show(!clipped);
        if (!clipped) available-=width;
    }
    for (auto [control,state] : effects_) {
        const int width=control->GetBestSize().x+padding;
        const bool show=nodeKey()=="/environment" && tools_.mode==RoomTools::Mode::Artwork &&
            available>=width+reserve;
        control->Show(show);
        if (show) available-=width;
    }
    visible_=0;
    for (std::size_t i=0;i<slots_.size();++i) {
        auto* b=slots_[i];
        const int space=i && i<current_.size() && current_[i-1].section!=current_[i].section ? FromDIP(gap) : padding;
        actions_->GetItem(b)->SetBorder(space);
        const int width=b->GetBestSize().x+space;
        const bool fits=i<current_.size() && available>=width+(i+1<current_.size() ? reserve : 0);
        b->Show(fits);
        available-=width;
        if (fits) ++visible_;
        else available=0;
    }
    more_->Show(clipped || visible_<current_.size() ||
        (nodeKey()=="/environment" && tools_.mode==RoomTools::Mode::Artwork && !effects_.back().first->IsShown()));
    // Relayout only the two tool rows. A synthetic canvas resize invalidates pointer mapping.
    secondRow_->Layout();
}

void VisualPanel::updateActions()
{
    for (auto [control,state] : effects_) control->SetValue(*state);
    auto next=commands(nodeKey(),true);
    std::erase_if(next,[](const Command& c) { return !c.toolbar; });
    const bool relayout=!std::ranges::equal(current_,next,{},&Command::label,&Command::label);
    current_=std::move(next);
    for (std::size_t i=0;i<current_.size();++i) {
        auto& c=current_[i];
        if (i==slots_.size()) {
            auto* b=compactButton(this,c.label,c.label);
            slots_.push_back(b);
            actions_->Add(b,0,wxALIGN_CENTER_VERTICAL|wxLEFT);
            b->Bind(wxEVT_BUTTON,[this,i](wxCommandEvent&) {
                if (i>=current_.size() || !current_[i].enabled) return;
                auto invoke=current_[i].run;
                invoke();
                refresh();
            });
        }
        auto* b=slots_[i];
        if (b->GetLabel()!=c.label) { b->SetName(c.label); b->SetLabel(c.label); b->InvalidateBestSize(); }
        const bool changed=b->Enable(c.enabled);
        if (relayout || changed) b->SetToolTip(c.enabled ? c.label : wxString(
            readOnly_ ? "Document is read-only" : tools_.cameraView ? "Leave Camera view first" :
            selection_.locked.contains(primary()) ? "Unlock the element first" :
            selection_.hidden.contains(primary()) ? "Show the element in Project Explorer first" :
            c.label=="Finish" ? "Add more points to finish" : "Unavailable for this selection"));
    }
    if (relayout) fitActions();
}

std::string VisualPanel::primary() const
{
    return selection_.selected.empty() ? folder_ : *selection_.selected.begin();
}

wxString VisualPanel::properties() const
{
    wxString out;
    for (const auto& key : selection_.selected) {
        const auto* e = scene_.find(key);
        if (!e) continue;
        if (!out.empty()) out += "\n\n";
        out += text(e->id + "\n" + doc_->path + "\n" + key);
        if (e->capabilities.any()) {
            const auto& p = e->placement;
            if (!e->artwork.empty()) out += text("\nSprite    " + e->artwork);
            if (e->form == Form::Marker) out += "\nNo artwork";
            if (e->form == Form::Animated) out += "\nAnimated artwork";
            if (e->form == Form::Actor) out += "\nActor placement";
            if (e->form == Form::Text) out += "\nText";
            out += wxString::Format("\nPosition    %g, %g",double(p.position.x),double(p.position.y));
            if (e->capabilities.scale) out += wxString::Format("\nManual scale    %g, %g\nRotation    %g deg",
                double(p.scale.x),double(p.scale.y),double(p.rotation));
            if (e->capabilities.pivot) out += wxString::Format("\nPivot    %g, %g",double(p.pivot.x),double(p.pivot.y));
            out += e->depth ? wxString::Format("\nDepth    %g",double(*e->depth)) : wxString("\nDepth    Automatic");
            if (p.flipX) out += "\nFlipped horizontally";
            if (p.flipY) out += "\nFlipped vertically";
            if (!e->visible) out += "\nHidden in game";
            if (selection_.hidden.contains(key)) out += "\nHidden in editor";
            if (selection_.locked.contains(key)) out += "\nLocked in editor";
        }
        if (!e->note.empty()) out += "\n" + text(e->note);
        if (out.size() > 4096) { out += "\n..."; break; }
    }
    return out;
}

int VisualPanel::flag(const std::string& key, bool lock) const
{
    const auto& flags = lock ? selection_.locked : selection_.hidden;
    if (key!=walks && key.find('/',1) != std::string::npos) return flags.contains(key) ? 1 : 0;
    bool on = false, off = false;
    for (const auto& e : scene_.elements) if (!e.contextual() && e.collection == key) {
        if (flags.contains(e.pointer)) on = true;
        else off = true;
    }
    return on ? (off ? 2 : 1) : (off ? 0 : -1);
}

void VisualPanel::toggleFlag(const std::string& key, bool lock)
{
    cancel();
    auto& flags = lock ? selection_.locked : selection_.hidden;
    const bool clear = flag(key,lock) == 1;
    for (const auto& e : scene_.elements) if (!e.contextual() && (e.collection == key || e.pointer == key)) {
        if (clear) flags.erase(e.pointer);
        else flags.insert(e.pointer);
    }
    refresh();
}

void VisualPanel::refresh()
{
    if (!canvas_) return;
    if (failed_) status_->SetLabelText(text("Design unavailable. " + failure_));
    grid_->SetValue(settings_.grid);
    snap_->SetValue(settings_.snap);
    overlayButton_->SetValue(overlays_);
    const auto& keys = selection_.selected;
    bool locked = false, hidden = false;
    std::size_t editable = 0;
    for (const auto& item : scene_.elements) {
        if (!keys.contains(item.pointer)) continue;
        if (item.capabilities.any()) ++editable;
        locked |= selection_.locked.contains(item.pointer);
        hidden |= selection_.hidden.contains(item.pointer);
    }
    const bool supported = editable && editable == keys.size();
    const bool enabled = nodeKey()==primary() && !tools_.cameraView && tools_.mode==RoomTools::Mode::Artwork && supported && !locked && !readOnly_ && !failed_;
    const auto shared = selection_.common(scene_);
    for (auto [control,state] : visibility_) {
        control->SetValue(*state);
        const bool available=(state!=&tools_.showScale || tools_.env.scale.has_value()) &&
            (state!=&tools_.showLight || !previewMap().empty());
        control->Enable(overlays_ && available);
        auto hint=control->GetName();
        if (!overlays_) hint+=" (enable Overlays first)";
        else if (!available) hint+=" (select a map in Environment)";
        if (control->GetToolTipText()!=hint) control->SetToolTip(hint);
    }
    updateActions();
    const bool single = enabled && keys.size()==1 && !hidden;
    if (buttons_[3]) buttons_[3]->Enable(single && shared.scale);
    if (buttons_[4]) buttons_[4]->Enable(single && shared.rotate);
    if (!buttons_[static_cast<std::size_t>(activeTool_)]->IsEnabled()) activeTool_ = Tool::Move;
    for (std::size_t i = 0; i < buttons_.size(); ++i) if (buttons_[i]) buttons_[i]->SetValue(!tools_.cameraView && tools_.mode==RoomTools::Mode::Artwork && i == static_cast<std::size_t>(activeTool_));
    canvas_->Refresh(false);
}

std::string VisualPanel::nodeKey() const
{
    if (specialised()) return subject_.node;
    const auto owner=primary();
    const auto& t=tools_;
    if (t.mode==RoomTools::Mode::Shape && !t.creating && t.owner==owner) {
        auto member=memberName(t.shape.kind);
        auto key=member.empty() ? owner : owner+"/"+member;
        if (nodes_.lookup.contains(key)) {
            if (t.vertex>=0 && !t.shape.rectangle && nodes_.points.contains(key) &&
                std::size_t(t.vertex)<nodes_.points.at(key).size()) return pointKey(key,std::size_t(t.vertex));
            return key;
        }
    }
    if (!detail_.empty() && selected().size()==1) {
        auto node=nodes_.find(detail_);
        if (node && node->owner==owner) return detail_;
    }
    return owner;
}

std::string VisualPanel::previewMap() const
{
    if (auto n=nodes_.find(nodeKey()); n && n->kind==NodeKind::Light) return n->label;
    return tools_.previewLight.value_or(tools_.env.light);
}

void VisualPanel::revealNode(const std::string& key)
{
    select(key);
    picked_();
}

void VisualPanel::select(const std::string& target, bool toggle)
{
    movingScene_=testingPick_=false;
    if (specialised()) {
        cancel();
        tools_.mode=RoomTools::Mode::Artwork;
        tools_.info.clear();
        const bool media=classify(doc_->path)==Kind::Game;
        if (media && (subject_.node!=target || !subject_.raw.empty())) {
            subject_={};
            subject_.node=target;
            declarationID_.clear();
            audio_.reset();
            inputs_.clear();
            synced_=~owner_.revision();
            sync(readOnly_);
        }
        subject_.node=target;
        ++generation_;
        refresh();
        return;
    }
    const auto node=nodes_.find(target);
    const auto key=node ? node->owner : target;
    detail_=key==target ? "" : target;
    if (!detail_.empty()) toggle=false;
    cancel();
    tools_.info.clear();
    folder_.clear();
    for (const auto& section : roomCollections()) if (section.pointer==key) folder_=key;
    if (!toggle || !folder_.empty()) selection_.selected.clear();
    tools_.mode=RoomTools::Mode::Artwork;
    tools_.follow.reset();
    tools_.vertex=-1;
    if (key=="/environment") selection_.selected={key};
    else selection_.selected.erase("/environment");
    if (const auto* e=scene_.find(key); e && !e->contextual() && !selection_.selected.erase(key)) selection_.selected.insert(key);
    if (node && node->shape && node->index>=0 && !tools_.cameraView) {
        if (const auto* e=scene_.find(key);e && e->features) {
            tools_.owner=key;
            tools_.mode=RoomTools::Mode::Shape;
            tools_.shape=*node->shape==ShapeKind::Depth ? e->features->depth : e->features->hit;
            tools_.vertex=node->index;
        }
    }
    ++generation_;
    refresh();
}
void VisualPanel::cancel()
{
    if (hotspotDrag_ && !scene_.elements.empty()) {
        auto& e=scene_.elements.front();
        e.placement.position=e.placement.position+room::scaledBy(originalPivot_-e.placement.pivot,e.placement.scale);
        e.placement.pivot=originalPivot_;
    }
    hotspotDrag_=false;
    if (drag_==Tool::SceneMove && !scene_.planes.empty()) {
        scene_.planes.front().origin=sceneStart_;
        scene_.projectInterfaces();
    }
    if (tools_.dragging) {
        tools_.shape=tools_.original;
        if (tools_.mode==RoomTools::Mode::Camera) tools_.camera.setPosition(tools_.cameraStart);
        tools_.dragging=false;
    }
    if (tools_.creating) {
        tools_.info.clear();
        tools_.creating=false;
        tools_.mode=RoomTools::Mode::Artwork;
    }
    drag_ = Tool::Idle;
    resizing_.reset();
    pivotHot_ = false;
    if (canvas_) canvas_->SetCursor(wxNullCursor);
    gesture_.cancel();
    if (canvas_ && canvas_->HasCapture()) canvas_->ReleaseMouse();
    if (canvas_) canvas_->Refresh(false);
}
void VisualPanel::interrupt()
{
    const bool drawing=tools_.creating && !tools_.dragging;
    if (drawing) tools_.creating=false;
    cancel();
    tools_.creating=drawing;
}
void VisualPanel::finish()
{
    if (readOnly_ || failed_) { cancel(); return; }
    auto result = gesture_.commit(owner_);
    cancel();
    if (!result) {
        wxMessageBox(text(result.error().message),"Design",wxICON_WARNING | wxOK,this);
        return;
    }
    owner_.validate();
    sync(false);
    changed_();
    picked_();
}
void VisualPanel::flip(bool horizontal)
{
    if (nodeKey()!=primary() || readOnly_ || failed_ || !selection_.common(scene_).flip || !gesture_.begin(doc_,scene_,selection_)) return;
    for (auto& [key,p] : gesture_.preview) {
        if (horizontal) p.flipX = !p.flipX;
        else p.flipY = !p.flipY;
    }
    finish();
}

void VisualPanel::edit()
{
    cancel();
    Gesture edit;
    if (!canEdit() || readOnly_ || failed_ || !edit.begin(doc_,scene_,selection_)) return;
    wxDialog dialog(this,wxID_ANY,"Transform selection");
    auto* layout = new wxBoxSizer(wxVERTICAL);
    auto* grid = new wxFlexGridSizer(2,FromDIP(gap),FromDIP(margin));
    grid->AddGrowableCol(1);
    struct Input { wxTextCtrl* field; std::function<float&(Placement&)> get; };
    std::vector<Input> inputs;
    auto add = [&](const char* label, std::function<float&(Placement&)> get) {
        const auto value = get(edit.preview.begin()->second);
        bool same = true;
        for (auto& [key,p] : edit.preview) if (get(p) != value) same = false;
        auto* field = numericField(&dialog,same ? wxString::FromCDouble(double(value)) : wxString{});
        if (!same) field->SetHint("Mixed");
        property(grid,field,label);
        inputs.push_back({field,get});
    };
    if (edit.capabilities().move) add("Position X",[](Placement& p)->float& {return p.position.x;});
    if (edit.capabilities().move) add("Position Y",[](Placement& p)->float& {return p.position.y;});
    if (edit.capabilities().scale) add("Scale X",[](Placement& p)->float& {return p.scale.x;});
    if (edit.capabilities().scale) add("Scale Y",[](Placement& p)->float& {return p.scale.y;});
    if (edit.capabilities().rotate) add("Rotation (degrees)",[](Placement& p)->float& {return p.rotation;});
    if (edit.capabilities().pivot) add("Pivot X",[](Placement& p)->float& {return p.pivot.x;});
    if (edit.capabilities().pivot) add("Pivot Y",[](Placement& p)->float& {return p.pivot.y;});
    layout->Add(grid,0,wxALL | wxEXPAND,FromDIP(margin));
    layout->Add(dialog.CreateSeparatedButtonSizer(wxOK | wxCANCEL),0,wxEXPAND | wxALL,FromDIP(gap));
    dialog.SetSizerAndFit(layout);
    while (dialog.ShowModal()==wxID_OK) {
        edit.preview = edit.initial();
        bool valid = true;
        for (auto& input : inputs) {
            if (input.field->IsEmpty()) continue;
            double n = 0;
            if (!input.field->GetValue().ToCDouble(&n) || !std::isfinite(n) || std::abs(n)>1048576) {
                valid = false;
                break;
            }
            for (auto& [key,p] : edit.preview) input.get(p) = static_cast<float>(n);
        }
        if (!valid) { wxMessageBox("Enter finite numbers within the coordinate limits.","Transform",wxOK,this); continue; }
        gesture_ = std::move(edit);
        finish();
        return;
    }
}

void VisualPanel::bindInput()
{
    if (failed_) return;
    canvas_->Bind(wxEVT_CONTEXT_MENU,[this](wxContextMenuEvent& event) {
        interrupt();
        if (!specialised() && !tools_.cameraView && tools_.mode==RoomTools::Mode::Artwork && event.GetPosition() != wxDefaultPosition) {
            if (auto p = canvasPoint(*canvas_,canvas_->ScreenToClient(event.GetPosition()))) {
                folder_.clear();
                detail_.clear();
                auto state = selection_;
                state.pick(scene_,view_.document(*p),false,false);
                if (state.selected.empty() || !selection_.selected.contains(*state.selected.begin())) {
                    selection_.selected = state.selected;
                    refresh();
                    picked_();
                }
            }
        }
        wxMenu popup;
        if (drawing()) for (const auto& c : commands({},true)) c.append(popup);
        else menu(popup,nodeKey());
        PopupMenu(&popup);
    });
    canvas_->Bind(wxEVT_LEAVE_WINDOW,[this](wxMouseEvent& event) {
        if (drag_ == Tool::Idle) { pivotHot_ = false; canvas_->SetCursor(wxNullCursor); canvas_->Refresh(false); }
        event.Skip();
    });
    canvas_->Bind(wxEVT_LEFT_DCLICK,&VisualPanel::down,this);
    canvas_->Bind(wxEVT_LEFT_DOWN,&VisualPanel::down,this);
    canvas_->Bind(wxEVT_MIDDLE_DOWN,&VisualPanel::down,this);
    canvas_->Bind(wxEVT_MOTION,&VisualPanel::motion,this);
    canvas_->Bind(wxEVT_LEFT_UP,&VisualPanel::up,this);
    canvas_->Bind(wxEVT_MIDDLE_UP,&VisualPanel::up,this);
    canvas_->Bind(wxEVT_KEY_DOWN,&VisualPanel::key,this);
    canvas_->Bind(wxEVT_KILL_FOCUS,[this](wxFocusEvent& e) {
        if (!tools_.creating || tools_.dragging) cancel();
        e.Skip();
    });
    canvas_->Bind(wxEVT_MOUSE_CAPTURE_LOST,[this](wxMouseCaptureLostEvent&) { cancel(); refresh(); });
    canvas_->Bind(wxEVT_MOUSEWHEEL,[this](wxMouseEvent& e) {
        if (drag_ != Tool::Idle || tools_.dragging || tools_.cameraView) return;
        const auto cursor = canvasPoint(*canvas_,e.GetPosition());
        if (!cursor) return;
        // macOS sends many small events per swipe, some of them without movement.
        if (!e.GetWheelRotation() || e.GetWheelDelta()<=0) return;
        const float steps = float(e.GetWheelRotation())/float(e.GetWheelDelta());
        const bool horizontal = e.GetWheelAxis()==wxMOUSE_WHEEL_HORIZONTAL;
        bool touch = false;
#ifdef __WXOSX__
        touch = preciseScrolling() && !e.CmdDown();
#endif
        fit_ = false;
        if (horizontal || touch) {
            const float distance = steps*dip(touch ? 10 : 40);
            view_.pan(horizontal ? Vec2{-distance,0} : Vec2{0,distance});
        } else view_.magnify(std::pow(1.15f,steps),*cursor);
        refresh();
    });
    canvas_->Bind(wxEVT_MAGNIFY,[this](wxMouseEvent& e) {
        if (drag_ != Tool::Idle || tools_.dragging || tools_.cameraView) return;
        const auto cursor = canvasPoint(*canvas_,e.GetPosition());
        if (!cursor) return;
        fit_ = false;
        view_.magnify(std::max(.1f,1+e.GetMagnification()),*cursor);
        refresh();
    });
}

void VisualPanel::down(wxMouseEvent& event)
{
    if (failed_ || drag_ != Tool::Idle || tools_.dragging || scene_.revision != sourceRevision(doc_->text) ||
        view_.extent == Vec2{}) return;
    canvas_->SetFocus();
    const auto cursor = canvasPoint(*canvas_,event.GetPosition());
    if (!cursor) return;
    origin_ = *cursor;
    pointer_ = start_ = view_.document(origin_);
    if (tools_.cameraView) return;
    if (!event.MiddleDown() && testingPick_) {
        tools_.info=pickAt(start_);
        refresh();
        return;
    }
    if (!event.MiddleDown() && movingScene_ && !scene_.planes.empty() && !readOnly_) {
        sceneStart_=scene_.origin();
        drag_=Tool::SceneMove;
        canvas_->CaptureMouse();
        return;
    }
    if (!event.MiddleDown() && geometryDown(event)) return;
    if (specialised()) {
        if (!event.MiddleDown() && activeTool_!=Tool::Pan && !subject_.cursor && !readOnly_ &&
            !scene_.elements.empty() && scene_.elements.front().form==Form::Sprite &&
            subject_.raw.empty() && (classify(doc_->path)==Kind::Item || subject_.node.starts_with("/cursors/"))) {
            auto& e=scene_.elements.front();
            if (!e.placeholder && length(start_-e.placement.position)*double(view_.zoom)<=double(dip(10))) {
                originalPivot_=e.placement.pivot;
                hotspotDrag_=true;
                drag_=Tool::Pivot;
                canvas_->CaptureMouse();
                return;
            }
        }
        drag_=Tool::Pan;
        canvas_->CaptureMouse();
        return;
    }
    additive_ = event.CmdDown();
    drag_ = event.MiddleDown() ? Tool::Pan : activeTool_;
    if (nodeKey()!=primary() && drag_!=Tool::Pan && drag_!=Tool::Marquee) {
        // A click can pick artwork, but must never drag a child’s owner.
        drag_=Tool::Idle;
        folder_.clear();
        detail_.clear();
        selection_.selected.erase("/environment");
        selection_.pick(scene_,start_,additive_,event.AltDown());
        refresh();
        picked_();
        return;
    }
    resizing_.reset();
    if ((drag_ == Tool::Move || drag_ == Tool::Scale) && !additive_ && !event.AltDown()) {
        hover(event.GetPosition());
        if (pivotHot_) drag_ = Tool::Pivot;
        else if (resizing_) drag_ = Tool::Scale;
    }
    if (drag_ == Tool::Move) {
        bool onSelection = false;
        for (const auto& e : scene_.elements) {
            if (!selection_.selected.contains(e.pointer) || !e.visible || selection_.locked.contains(e.pointer) ||
                selection_.hidden.contains(e.pointer)) continue;
            onSelection |= e.contains(start_);
        }
        if (drag_ == Tool::Move && (!onSelection || additive_ || event.AltDown())) {
            folder_.clear();
            detail_.clear();
            selection_.selected.erase("/environment");
            selection_.pick(scene_,start_,additive_,event.AltDown());
            picked_();
            refresh();
            if (additive_ || event.AltDown()) { drag_ = Tool::Idle; return; }
            if (selection_.selected.empty()) drag_ = Tool::Marquee;
        }
    }
    if (drag_ != Tool::Pan && drag_ != Tool::Marquee &&
        (readOnly_ || !gesture_.begin(doc_,scene_,selection_))) { drag_ = Tool::Idle; return; }
    const auto& allowed = gesture_.capabilities();
    if ((drag_ == Tool::Move && !allowed.move) || (drag_ == Tool::Scale && !allowed.scale) ||
        (drag_ == Tool::Rotate && !allowed.rotate) || (drag_ == Tool::Pivot && !allowed.pivot)) {
        cancel();
        return;
    }
    canvas_->CaptureMouse();
}
void VisualPanel::motion(wxMouseEvent& event)
{
    if (tools_.cameraView) return;
    if (specialised() && drag_==Tool::Idle && tools_.mode==RoomTools::Mode::Artwork) {
        if (auto c=canvasPoint(*canvas_,event.GetPosition())) inspectPixel(view_.document(*c));
        return;
    }
    if (drag_ == Tool::Idle && geometryMotion(event)) return;
    if (drag_ == Tool::Idle) { hover(event.GetPosition()); return; }
    const auto cursor = canvasPoint(*canvas_,event.GetPosition());
    if (!cursor) { cancel(); return; }
    const auto screen = *cursor;
    pointer_ = view_.document(screen);
    if (hotspotDrag_) {
        auto& e=scene_.elements.front();
        const auto scale=e.placement.scale;
        auto p=e.placement.pivot+Vec2{(pointer_.x-e.placement.position.x)/scale.x,(pointer_.y-e.placement.position.y)/scale.y};
        if (classify(doc_->path)==Kind::Game) p={std::round(p.x),std::round(p.y)};
        if (p.x>=0 && p.y>=0 && p.x<e.size.x && p.y<e.size.y) {
            e.placement.position+=room::scaledBy(p-e.placement.pivot,scale);
            e.placement.pivot=p;
        }
    } else if (drag_ == Tool::Pan) {
        fit_ = false;
        view_.pan(screen-origin_);
        origin_ = screen;
    } else if (drag_==Tool::SceneMove) {
        auto position=sceneStart_+(pointer_-start_);
        if (settings_.snap!=event.ShiftDown() && pointer_!=start_) position=Viewport::snap(position,settings_.spacing);
        scene_.planes.front().origin=position;
        scene_.projectInterfaces();
    } else if (drag_ == Tool::Move) {
        const int spacing = settings_.snap != event.ShiftDown() ? settings_.spacing : 0;
        gesture_.move(pointer_-start_,pointer_ == start_ ? 0 : spacing);
    } else if (drag_ != Tool::Marquee && !gesture_.initial().empty()) {
        const auto& initial = gesture_.initial().begin()->second;
        auto& p = gesture_.preview.begin()->second;
        const auto shift=scene_.find(gesture_.initial().begin()->first)->projection.apply({});
        const auto a = start_-initial.position-shift, b = pointer_-initial.position-shift;
        auto visible=initial;
        visible.scale=visible.scale*scene_.find(gesture_.initial().begin()->first)->perspective;
        const auto inverse = visible.transform().inverse();
        if (!inverse) return;
        if (drag_ == Tool::Rotate) {
            if (length(a)>0 && length(b)>0)
                p.rotation = initial.rotation + (std::atan2(b.y,b.x)-std::atan2(a.y,a.x))*180.f/std::numbers::pi_v<float>;
        } else if (drag_ == Tool::Pivot) {
            p.pivot = initial.pivot + inverse->applyVector(pointer_-start_);
            p.position = initial.position + (pointer_-start_);
        } else if (drag_ == Tool::Scale) {
            const Vec2 fixed = resizing_ ? resizing_->fixed-shift : initial.position;
            const auto u = inverse->applyVector((resizing_ ? resizing_->point : start_) - shift - fixed);
            const auto delta = inverse->applyVector(pointer_-start_);
            const bool x = !resizing_ || resizing_->x, y = !resizing_ || resizing_->y;
            p = initial;
            if (event.ShiftDown() || (resizing_ && x && y)) {
                const auto axis = Vec2{x ? u.x : 0, y ? u.y : 0};
                const double squared = dot(axis,axis);
                if (squared > 0) {
                    const auto factor = std::clamp(1.f+float(dot(axis,delta)/squared),
                        .001f/std::min(initial.scale.x,initial.scale.y),1000.f/std::max(initial.scale.x,initial.scale.y));
                    p.scale = initial.scale * factor;
                }
            } else {
                if (x && std::abs(u.x) > .001f) p.scale.x = std::clamp(initial.scale.x*(1+delta.x/u.x),.001f,1000.f);
                if (y && std::abs(u.y) > .001f) p.scale.y = std::clamp(initial.scale.y*(1+delta.y/u.y),.001f,1000.f);
            }
            if (resizing_) {
                p.position = initial.position;
                visible.scale=p.scale*scene_.find(gesture_.initial().begin()->first)->perspective;
                p.position += fixed - visible.transform().apply(inverse->apply(fixed));
            }
        }
    }
    canvas_->Refresh(false);
}
void VisualPanel::up(wxMouseEvent& event)
{
    if (tools_.dragging) { geometryUp(event); return; }
    if (drag_ == Tool::Idle) return;
    motion(event);
    if (drag_ == Tool::Idle) return;
    if (hotspotDrag_) {
        auto value=scene_.elements.front().placement.pivot;
        cancel();
        if (value!=originalPivot_) hotspot(value);
        return;
    }
    if (drag_==Tool::SceneMove) {
        const auto position=scene_.origin();
        cancel();
        movingScene_=false;
        tools_.info.clear();
        if (position!=sceneStart_) applySetting(RoomEdit(doc_,selection_).interfaceProperty(owner_,"position",{position.x,position.y}));
        refresh();
        return;
    }
    // A selected background may cover every other sprite. A stationary
    // click still picks the frontmost item. A drag moves the prior selection.
    if (drag_ == Tool::Move && pointer_ == start_) {
        selection_.pick(scene_,pointer_,false,false);
        picked_();
        refresh();
    }
    if (drag_ == Tool::Marquee) {
        folder_.clear();
        detail_.clear();
        selection_.selected.erase("/environment");
        selection_.marquee(scene_,start_,pointer_,additive_);
        picked_();
        refresh();
    }
    if (drag_ == Tool::Pan || drag_ == Tool::Marquee || pointer_ == start_) interrupt();
    else finish();
    hover(event.GetPosition());
}
void VisualPanel::key(wxKeyEvent& event)
{
    if (event.GetKeyCode()==WXK_ESCAPE && (movingScene_ || testingPick_)) {
        cancel(); revealNode({}); return;
    }
    if (tools_.cameraView) { event.Skip(); return; }
    if (!tools_.creating && !tools_.dragging && nodeKey()!=primary() &&
        treeKey(event.GetKeyCode(),event.CmdDown())) return;
    if (geometryKey(event)) return;
    if (specialised()) {
        if (event.GetKeyCode()==WXK_ESCAPE) { cancel(); switchMode(RoomTools::Mode::Artwork); }
        else event.Skip();
        return;
    }
    const auto k = event.GetKeyCode();
    if (k == WXK_ESCAPE) {
        if (drag_ == Tool::Idle) { select({}); picked_(); }
        else cancel();
        return;
    }
    if (drag_ == Tool::Idle) {
        if (k == WXK_DELETE || k == WXK_BACK) { perform(Action::Delete); return; }
        if (k == WXK_F2) { perform(Action::Rename); return; }
        if (event.CmdDown() && k == 'D') { perform(Action::Duplicate); return; }
        if (event.CmdDown() && k == 'C') { perform(Action::Copy); return; }
        if (event.CmdDown() && k == 'V') { perform(Action::Paste); return; }
    }
    if (event.CmdDown() || event.AltDown() || drag_ != Tool::Idle) { event.Skip(); return; }
    if (k == WXK_RETURN) { edit(); return; }
    Vec2 step{};
    if (k == WXK_LEFT) step.x = -1;
    else if (k == WXK_RIGHT) step.x = 1;
    else if (k == WXK_UP) step.y = -1;
    else if (k == WXK_DOWN) step.y = 1;
    else { event.Skip(); return; }
    if (nodeKey()!=primary() || readOnly_ || !selection_.common(scene_).move || !gesture_.begin(doc_,scene_,selection_)) return;
    gesture_.move(step * (settings_.snap != event.ShiftDown() ? float(settings_.spacing) : 1.f));
    finish();
}
} // namespace kit

bool kit::VisualPanel::smoke(int& stage)
{
    auto failure = [&](int line) {
        std::fprintf(stderr,"Design interaction failed at line %d, %s, %s\n",line,utf8(status_->GetLabel()).c_str(),primary().c_str());
        return false;
    };
    if (failed_) return failure(__LINE__);
    verifyCanvasFrame(*canvas_);
    if (stage == 3) {
        if (replaced_) ++stage;
        return true;
    }
    if (!verified_) return true;
    if (stage == 1) {
        if (primary() != "/objects/0" || !canEdit()) return failure(__LINE__);
        auto* fitButton = FindWindowByLabel("Fit",this);
        if (!fitButton) return failure(__LINE__);
        const int height = fitButton->GetEffectiveMinSize().y;
        for (auto* control : buttons_)
            if (control->GetSize().y != height || control->GetSize().x != buttons_[0]->GetSize().x)
                return failure(__LINE__);
        for (auto* control : {grid_,snap_,overlayButton_}) {
            if (control->IsShown()) {
                if (control->GetSize().y!=height) return failure(__LINE__);
            } else if (control==overlayButton_ || !moreView_->IsShown() ||
                       control->GetEffectiveMinSize().y!=height) return failure(__LINE__);
        }
        if (visible_<current_.size() && !more_->IsShown()) return failure(__LINE__);
        for (auto* control : {buttons_[1],buttons_[2],buttons_[0]}) {
            wxCommandEvent click(wxEVT_TOGGLEBUTTON,control->GetId());
            click.SetEventObject(control);
            control->GetEventHandler()->ProcessEvent(click);
            for (auto* other : buttons_)
                if (other->GetValue() != (control == other))
                    return failure(__LINE__);
        }
        const auto toolBefore = activeTool_;
        const std::array toggles{grid_,snap_,overlayButton_};
        std::array expected{settings_.grid,settings_.snap,overlays_};
        // Visit all eight combinations and restore the original settings.
        for (auto index : {0u,1u,0u,2u,0u,1u,0u,2u}) {
            auto* control = toggles[index];
            expected[index] = !expected[index];
            control->SetValue(expected[index]);
            wxCommandEvent click(wxEVT_TOGGLEBUTTON,control->GetId());
            click.SetEventObject(control);
            click.SetInt(expected[index]);
            control->GetEventHandler()->ProcessEvent(click);
            if (std::array{settings_.grid,settings_.snap,overlays_} != expected || activeTool_ != toolBefore ||
                std::array{grid_->GetValue(),snap_->GetValue(),overlayButton_->GetValue()} != expected)
                return failure(__LINE__);
        }
        auto action=[this](const wxString& title) {
            auto found=std::ranges::find(current_,title,&Command::label);
            if (found==current_.end() || !found->enabled) {
                std::fprintf(stderr,"Unavailable action %s. Available actions:",utf8(title).c_str());
                for (const auto& option : current_)
                    std::fprintf(stderr," %s%s",utf8(option.label).c_str(),option.enabled ? "" : " (disabled)");
                std::fprintf(stderr,"\n");
                return false;
            }
            auto* button=slots_.at(std::size_t(found-current_.begin()));
            wxCommandEvent click(wxEVT_BUTTON,button->GetId());
            click.SetEventObject(button);
            button->GetEventHandler()->ProcessEvent(click);
            return true;
        };
        if (!RoomEdit(doc_,selection_).light(owner_,"","day","Design.png",true)) return failure(__LINE__);
        sync(false);
        revealNode(lightingNode);
        if (current_.size()!=1 || current_.front().label!="Add Light Map...") return failure(__LINE__);
        const auto beforePreview=doc_->text;
        const auto dayNode=std::string(lightingNode)+"/day";
        revealNode(dayNode);
        if (previewMap()!="day" || tools_.previewLight || current_.size()!=2) return failure(__LINE__);
        revealNode(cameraNode);
        if (!previewMap().empty()) return failure(__LINE__);
        revealNode(dayNode);
        if (!action("Preview Map")) return failure(__LINE__);
        revealNode(cameraNode);
        if (previewMap()!="day" || doc_->text!=beforePreview || !owner_.undo()) return failure(__LINE__);
        sync(false);
        if (!previewMap().empty() || doc_->modified()) return failure(__LINE__);
        revealNode(perspectiveNode);
        if (!action("New Linear Scale Map") || nodeKey()!=mapNode || !doc_->modified()) return failure(__LINE__);
        revealNode(pointKey(mapNode,0));
        auto sourceMap=doc_->text;
        if (!treeKey(WXK_DELETE,false) || sourceMap!=doc_->text || !owner_.undo()) return failure(__LINE__);
        sync(false);
        revealNode(walks);
        if (primary()!=walks || !selected().empty() || current_.size()!=2 ||
            !action("Test Navigation") || !action("Strict") || !tools_.nearest ||
            !action("Nearest Reachable") || !action("Done") || !action("Draw Walkable Area") ||
            !tools_.creating || !action("Cancel") || primary()!=walks || doc_->modified()) return failure(__LINE__);
        select("/objects/0");
        if (visibility_.size()!=9 || buttons_[3]->GetPosition().x>=buttons_[1]->GetPosition().x ||
            buttons_[4]->GetPosition().x>=buttons_[1]->GetPosition().x) return failure(__LINE__);
        // Exercise a non-contiguous set of tools without adding a new room editor.
        for (auto& item : scene_.elements) if (item.pointer == primary()) {
            const auto saved = item.capabilities;
            item.capabilities = {.move=true,.rotate=true};
            refresh();
            if (std::ranges::any_of(current_,[](const auto& c){return c.label.StartsWith("Flip") && c.enabled;}) || buttons_[3]->IsEnabled() || !buttons_[4]->IsEnabled()) return failure(__LINE__);
            select("/layers/0",true);
            if (!canEdit() || std::ranges::any_of(current_,[](const auto& c){return c.label.StartsWith("Flip") && c.enabled;}) || buttons_[4]->IsEnabled()) return failure(__LINE__);
            item.capabilities = {};
            select("/objects/0");
            if (canEdit() || !canModifyEntries()) return failure(__LINE__);
            toggleFlag(primary(),true);
            if (canModifyEntries()) return failure(__LINE__);
            toggleFlag(primary(),true);
            item.capabilities = saved;
            select("/objects/0");
            break;
        }
        auto event = [&](wxEventType type, Vec2 p) {
            const auto v = view_.view().apply(p);
            const auto scale = canvas_->GetContentScaleFactor();
            wxMouseEvent e(type);
            e.SetPosition({wxRound(double(v.x)/scale),wxRound(double(v.y)/scale)});
            return e;
        };
        // Geometry uses the same framebuffer mapping as artwork. Exercise
        // cancellation and a complete local rectangle drag at two zooms.
        {
            const auto view=view_;
            const bool snap=settings_.snap;
            settings_.snap=false;
            const auto source=doc_->text;
            if (!action("Add Depth Line")) return failure(__LINE__);
            for (auto point : {Vec2{40,40},Vec2{46,44},Vec2{50,42}}) {
                auto press=event(wxEVT_LEFT_DOWN,point);
                down(press);
            }
            if (!action("Undo Last Point") || !action("Finish") || !doc_->modified() ||
                !doc_->text.contains("depth_line") || nodeKey()!="/objects/0/depth_line" || !action("Done"))
                return failure(__LINE__);
            const std::string line="/objects/0/depth_line";
            select(line);
            if (!action("Edit on Canvas")) return failure(__LINE__);
            revealNode(pointKey(line,0));
            if (!action("Insert Point") || tools_.shape.points.size()!=3 || nodeKey()!=pointKey(line,1)) return failure(__LINE__);
            if (!treeKey(WXK_DELETE,false) || tools_.shape.points.size()!=2) return failure(__LINE__);
            if (!treeKey(WXK_DELETE,false) || tools_.shape.points.size()!=2 || !action("Done")) return failure(__LINE__);
            select(line);
            wxMenu child;
            menu(child,line);
            if (child.FindItem("Delete")==wxNOT_FOUND || child.FindItem("Delete Elements...")!=wxNOT_FOUND)
                return failure(__LINE__);
            applySetting(RoomEdit(doc_,selection_).geometry(owner_,primary(),ShapeKind::Depth,nullptr),primary());
            if (doc_->text.contains("depth_line")) return failure(__LINE__);
            for (int i=0;i<4;++i) if (!owner_.undo()) return failure(__LINE__);
            sync(false);
            select("/objects/0");
            picked_();
            if (doc_->text!=source) return failure(__LINE__);
            for (float factor : {1.f,1.3f}) {
                view_.zoom=view.zoom*factor;
                beginShape(ShapeKind::Hit,true,true);
                auto a=event(wxEVT_LEFT_DOWN,{40,40});
                auto b=event(wxEVT_MOTION,{50,52});
                auto c=event(wxEVT_LEFT_UP,{50,52});
                down(a);
                motion(b);
                if (doc_->text!=source || !tools_.dragging) return failure(__LINE__);
                cancel();
                up(c);
                if (doc_->text!=source) return failure(__LINE__);
                beginShape(ShapeKind::Hit,true,true);
                down(a);
                motion(b);
                up(c);
                auto* e=scene_.find("/objects/0");
                if (!e || !e->features || e->features->hit.points.size()!=2 ||
                    length(e->features->hit.points[0]-Vec2{2,2})>1 ||
                    length(e->features->hit.points[1]-Vec2{12,14})>1 || !owner_.undo()) return failure(__LINE__);
                sync(false);
                select("/objects/0");
                picked_();
                if (doc_->text!=source) return failure(__LINE__);
            }
            // An unfinished drawing survives every interruption. Undo removes its points.
            beginShape(ShapeKind::Walk,false,true);
            for (auto point : {Vec2{20,20},Vec2{60,20},Vec2{60,60}}) {
                auto press=event(wxEVT_LEFT_DOWN,point);
                down(press);
            }
            auto grab=event(wxEVT_MIDDLE_DOWN,{20,20}), letGo=event(wxEVT_MIDDLE_UP,{30,30});
            down(grab);
            up(letGo);
            view_=view;
            interrupt();
            sync(true);
            sync(false);
            wxSizeEvent size(canvas_->GetClientSize(),canvas_->GetId());
            size.SetEventObject(canvas_);
            canvas_->GetEventHandler()->ProcessEvent(size);
            verifyCanvasFrame(*canvas_);
            if (!drawing() || tools_.shape.points.size()!=3) return failure(__LINE__);
            undoPoint();
            if (!drawing() || tools_.shape.points.size()!=2 || doc_->text!=source) return failure(__LINE__);
            tools_.shape.points={{20,20},{60,20},{60,60}};
            struct Names final : wxModalDialogHook {
                std::vector<wxString> replies;
                std::vector<wxString> offered;
                int Enter(wxDialog* dialog) override
                {
                    auto* entry=dynamic_cast<wxTextEntryDialog*>(dialog);
                    if (!entry) return wxID_OK;
                    offered.push_back(entry->GetValue());
                    if (replies.empty()) return wxID_CANCEL;
                    entry->SetValue(replies.front());
                    replies.erase(replies.begin());
                    return wxID_OK;
                }
            } names;
            names.Register();
            names.replies={"main floor"};
            saveShape();
            if (names.offered.size()!=2 || names.offered.front()!="walk_area_1" || !drawing() ||
                tools_.shape.points.size()!=3 || doc_->text!=source) return failure(__LINE__);
            names.replies={"main floor","main_floor"};
            saveShape();
            names.Unregister();
            if (drawing() || !doc_->text.contains("main_floor")) return failure(__LINE__);
            // Dragging from between grid lines keeps an aligned area on the grid.
            {
                const auto spacing=settings_.spacing;
                settings_.spacing=10;
                settings_.snap=true;
                auto a=event(wxEVT_LEFT_DOWN,{53,33}), b=event(wxEVT_MOTION,{65,51}), c=event(wxEVT_LEFT_UP,{65,51});
                down(a);
                if (!tools_.dragging || tools_.vertex>=0) return failure(__LINE__);
                motion(b);
                up(c);
                settings_.spacing=spacing;
                settings_.snap=false;
                const auto* area=scene_.find(primary());
                if (!area || !area->features || length(area->features->hit.points.front()-Vec2{30,40})>.001)
                    return failure(__LINE__);
            }
            if (!owner_.undo() || !owner_.undo() || doc_->text!=source) return failure(__LINE__);
            sync(false);
            select("/objects/0");
            picked_();
            settings_.snap=snap;
            view_=view;
            auto* camera=dynamic_cast<wxToggleButton*>(FindWindowByLabel("Camera view",this));
            if (!camera) return failure(__LINE__);
            for (bool on : {true,false}) {
                camera->SetValue(on);
                wxCommandEvent click(wxEVT_TOGGLEBUTTON,camera->GetId());
                click.SetEventObject(camera);
                camera->GetEventHandler()->ProcessEvent(click);
                verifyCanvasFrame(*canvas_);
                if (tools_.cameraView!=on || view_.center!=view.center || view_.zoom!=view.zoom ||
                    primary()!="/objects/0" || doc_->text!=source) return failure(__LINE__);
            }
        }
        // The allocating wx window can already be larger than its X drawable.
        const CanvasMapping split{{400,300},{600,300},{100,100},2,false};
        if (split.project({100,75}) != Vec2{0,25} || split.project({300,225}) != Vec2{100,75})
            return failure(__LINE__);
        // Exercise the real drop mapping and transaction with modal answers.
        struct DropAnswers final : wxModalDialogHook {
            int answer = wxID_CANCEL;
            int Enter(wxDialog* dialog) override
            {
                if (dialog->GetTitle() == "Scene composition" || dialog->GetTitle() == "New scenery layer") return answer;
                return wxID_CANCEL;
            }
        };
        {
            DropAnswers answers;
            answers.Register();
            auto initialView = view_;
            bool snapping = settings_.snap;
            settings_.snap = false;
            for (float factor : {1.f,1.5f}) {
                view_ = initialView;
                view_.magnify(factor,view_.extent*.5f);
                view_.pan({8,12});
                const auto point = canvas_->ClientToScreen(event(wxEVT_LEFT_DOWN,{60,40}).GetPosition());
                answers.answer = wxID_CANCEL;
                if (!drop("Design.png",point,owner_.revision()) || doc_->modified()) return failure(__LINE__);
                answers.answer = wxID_OK;
                if (!drop("Design.png",point,owner_.revision()) || !doc_->modified()) return failure(__LINE__);
                const auto* layer = scene_.find("/layers/1");
                if (!layer || layer->pointer != primary() || length(layer->placement.position-Vec2{60,40}) > 2)
                    return failure(__LINE__);
                toggleFlag("/layers/1",false);
                if (flag("/layers",false) != 2) return failure(__LINE__);
                toggleFlag("/layers",false);
                if (flag("/layers",false) != 1) return failure(__LINE__);
                toggleFlag("/layers",false);
                if (flag("/layers",false) != 0) return failure(__LINE__);
                perform(Action::Copy);
                perform(Action::Paste);
                if (primary() != "/layers/2" || !owner_.undo() || !owner_.undo() || doc_->modified()) return failure(__LINE__);
                sync(false);
            }
            settings_.snap = snapping;
            view_ = initialView;
            select("/objects/0");
            picked_();
        }
        auto start = event(wxEVT_LEFT_DOWN,{46,46});
        auto shift = event(wxEVT_MOTION,{54,54});
        auto interrupted = [&](wxEvent& change) {
            down(start);
            motion(shift);
            if (gesture_.preview == gesture_.initial()) return false;
            change.SetEventObject(canvas_);
            canvas_->GetEventHandler()->ProcessEvent(change);
            auto stop = event(wxEVT_LEFT_UP,{54,54});
            up(stop);
            if (canvas_->HasCapture() || !gesture_.preview.empty() || doc_->modified() ||
                canvasPoint(*canvas_,start.GetPosition())) return false;
            verifyCanvasFrame(*canvas_);
            return true;
        };
        wxSizeEvent resize(canvas_->GetClientSize(),canvas_->GetId());
        wxDPIChangedEvent dpi({96,96},{144,144});
        if (!interrupted(resize) || !interrupted(dpi)) return failure(__LINE__);
        auto pan = event(wxEVT_MIDDLE_DOWN,{20,20});
        auto end = event(wxEVT_MIDDLE_UP,{30,30});
        const auto center = view_.center;
        down(pan);
        up(end);
        if (center == view_.center || doc_->modified()) return failure(__LINE__);
        view_.fit(scene_.size,dip(16));
        const auto zoom = view_.zoom;
        auto wheel = event(wxEVT_MOUSEWHEEL,{46,46});
        wheel.m_wheelDelta = 120;
        canvas_->GetEventHandler()->ProcessEvent(wheel);
        if (view_.zoom != zoom) return failure(__LINE__);
        wheel.m_wheelRotation = 12;
        for (int i=0;i<10;++i) canvas_->GetEventHandler()->ProcessEvent(wheel);
        if (std::abs(view_.zoom/zoom-1.15f)>.001f || doc_->modified()) return failure(__LINE__);
        wheel.m_wheelAxis = wxMOUSE_WHEEL_HORIZONTAL;
        const auto panned = view_;
        canvas_->GetEventHandler()->ProcessEvent(wheel);
        if (view_.zoom != panned.zoom || view_.center.x <= panned.center.x || view_.center.y != panned.center.y)
            return failure(__LINE__);
        view_.fit(scene_.size,dip(16));
        auto press = event(wxEVT_LEFT_DOWN,{46,46});
        auto move = event(wxEVT_MOTION,{54,54});
        auto release = event(wxEVT_LEFT_UP,{54,54});
        down(press);
        motion(move);
        if (gesture_.preview == gesture_.initial() || doc_->modified()) return failure(__LINE__);
        wxKeyEvent escape(wxEVT_KEY_DOWN);
        escape.m_keyCode = WXK_ESCAPE;
        key(escape);
        if (doc_->modified() || canvas_->HasCapture() || !gesture_.preview.empty()) return failure(__LINE__);
        wxMenu leaf, folder;
        menu(leaf,primary());
        menu(folder,"/layers");
        if (leaf.FindItem("Place Actor...") != wxNOT_FOUND || leaf.FindItem("New Sprite Object...") != wxNOT_FOUND ||
            folder.FindItem("New Sprite Layer...") == wxNOT_FOUND || folder.FindItem("Place Actor...") != wxNOT_FOUND)
            return failure(__LINE__);
        for (bool lock : {false,true}) {
            toggleFlag("/objects",lock);
            if (flag("/objects/0",lock) != 1 || (lock && canEdit())) return failure(__LINE__);
            toggleFlag("/objects/0",lock);
            if (flag("/objects",lock) != 0 || !canEdit() || doc_->modified()) return failure(__LINE__);
        }
        for (auto handle : {Vec2{54,54},Vec2{54,46},Vec2{46,54}}) for (bool proportional : {false,true}) {
            auto hit = event(wxEVT_LEFT_DOWN,handle);
            down(hit);
            if (drag_ != Tool::Scale || !resizing_) return failure(__LINE__);
            auto drag = event(wxEVT_MOTION,handle+Vec2{8,4});
            drag.SetShiftDown(proportional);
            motion(drag);
            const auto& p = gesture_.preview.begin()->second;
            const bool both = proportional || handle == Vec2{54,54};
            if (both ? (p.scale.x <= 1 || p.scale.x != p.scale.y) :
                ((p.scale.x > 1) != (handle.x == 54) || (p.scale.y > 1) != (handle.y == 54)))
                return failure(__LINE__);
            const auto fixed = resizing_->fixed;
            if (length(p.transform().apply(fixed-Vec2{38,38})-fixed) > .001) return failure(__LINE__);
            cancel();
        }
        for (auto tool : {Tool::Scale, Tool::Rotate, Tool::Pivot}) {
            activeTool_ = tool == Tool::Pivot ? Tool::Move : tool;
            auto hit = event(wxEVT_LEFT_DOWN,tool == Tool::Pivot ? Vec2{38,38} : Vec2{46,46});
            down(hit);
            if (drag_ != tool || (tool == Tool::Pivot && !pivotHot_)) return failure(__LINE__);
            auto drag = event(wxEVT_MOTION,{50,42});
            motion(drag);
            if (tool == Tool::Pivot && length(gesture_.preview.begin()->second.transform().apply({})-Vec2{38,38}) > .001)
                return failure(__LINE__);
            if (gesture_.preview == gesture_.initial() || doc_->modified()) return failure(__LINE__);
            cancel();
        }
        activeTool_ = Tool::Move;
        select("/layers/0",true);
        picked_();
        down(press);
        const auto spacing = settings_.spacing;
        settings_.spacing = 8;
        release.SetShiftDown(!settings_.snap);
        up(release);
        settings_.spacing = spacing;
        if (!doc_->modified() || selected().size()!=2) return failure(__LINE__);
        const auto a = scene_.find("/layers/0"), b = scene_.find("/objects/0");
        if (!a || !b || a->placement.position != Vec2{16,16} ||
            b->placement.position != Vec2{46,46}) return failure(__LINE__);
    }
    ++stage;
    return true;
}

namespace kit {
std::vector<VisualPanel::Handle> VisualPanel::handles(const Element& e) const
{
    std::vector<Handle> result;
    if (!overlays_ || selected().size() != 1 || !e.capabilities.scale || !canEdit() || !e.visible ||
        selection_.hidden.contains(e.pointer)) return result;
    auto q = e.corners();
    for (unsigned i = 0; i < 4; ++i) {
        auto midpoint = [&](unsigned j) { return (q[j%4]+q[(j+1)%4])*.5f; };
        auto corner = q[i];
        // Leave the pivot independently accessible when it occupies a handle.
        auto add = [&](Vec2 point, Vec2 fixed, bool x, bool y) {
            const auto direction = point-fixed;
            const float distance = static_cast<float>(length(direction));
            if (distance < .00001f) return;
            if (e.capabilities.pivot && length(point-e.projection.apply(e.placement.position))*double(view_.zoom) < double(dip(12)))
                point += direction * (dip(14)/(view_.zoom*distance));
            result.push_back({point,fixed,x,y});
        };
        add(corner,q[(i+2)%4],true,true);
        add(midpoint(i),midpoint(i+2),i%2 == 1,i%2 == 0);
    }
    return result;
}

void VisualPanel::hover(wxPoint point)
{
    const bool previous = pivotHot_;
    pivotHot_ = false;
    resizing_.reset();
    wxStockCursor cursor = wxCURSOR_ARROW;
    const auto* e = scene_.find(primary());
    if (e && overlays_ && selected().size() == 1 && canEdit() && e->visible &&
        !selection_.hidden.contains(e->pointer) && (activeTool_ == Tool::Move || activeTool_ == Tool::Scale)) {
        if (auto screen = canvasPoint(*canvas_,point)) {
            const auto camera = view_.view();
            pivotHot_ = e->capabilities.pivot && length(camera.apply(e->projection.apply(e->placement.position))-*screen) <= double(dip(6));
            if (pivotHot_) cursor = wxCURSOR_CROSS;
            else {
                double nearest = double(dip(6));
                for (auto h : handles(*e)) {
                    const double distance = length(camera.apply(h.point)-*screen);
                    if (distance > nearest) continue;
                    nearest = distance;
                    resizing_ = h;
                    const auto d = h.point-h.fixed;
                    const int direction = int(std::round(std::atan2(d.y,d.x)*4/std::numbers::pi_v<float>));
                    constexpr wxStockCursor cursors[]{wxCURSOR_SIZEWE,wxCURSOR_SIZENWSE,wxCURSOR_SIZENS,wxCURSOR_SIZENESW};
                    cursor = cursors[(direction+4)%4];
                }
            }
        }
    }
    canvas_->SetCursor(wxCursor(cursor));
    if (previous != pivotHot_) canvas_->Refresh(false);
}
} // namespace kit
