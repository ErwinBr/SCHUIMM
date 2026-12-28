// Read the room APIs before Windows headers define the interface macro.
#include "Editor/Preview.h"
#include "VisualPanel.h"
#include <wx/numdlg.h>
#include <wx/modalhook.h>
#include <wx/wrapsizer.h>
#include <algorithm>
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
    auto* bar = new wxWrapSizer(wxHORIZONTAL);
    auto add = [&](wxWindow* control) { bar->Add(control,0,wxALIGN_CENTER_VERTICAL | wxRIGHT | wxBOTTOM,FromDIP(gap/2)); };
    auto button = [&](const char* title, const char* help, std::function<void()> action) {
        auto* b = compactButton(this,text(title),text(help));
        b->Bind(wxEVT_BUTTON,[this,action](wxCommandEvent&) { cancel(); action(); refresh(); });
        add(b);
        return b;
    };
    auto* row = new wxBoxSizer(wxHORIZONTAL);
    bar->Add(row,0,wxALIGN_CENTER_VERTICAL);
    auto* fitButton = button("Fit","Fit all room bounds",[this] { fit_ = true; view_.fit(scene_.size,dip(16)); });
    // Match the native push button metrics, including the current theme and DPI.
    auto matchButton = [fitButton](wxToggleButton* control, bool bitmap) {
#ifdef __APPLE__
        // wxWidgets resets the bezel when it installs a new bitmap.
        matchButtonBezel(*control,*fitButton);
#endif
        const int height = fitButton->GetBestSize().y;
        const int width = bitmap ? std::max(height,control->FromDIP(34)) : wxDefaultCoord;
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
    for (std::size_t i = 0; i < buttons_.size(); ++i) {
        auto* control = new CompactToggle<wxBitmapToggleButton>(this,wxNullBitmap);
        buttons_[i] = control;
        control->SetName(labels[i]);
        control->SetToolTip(labels[i]);
        onAppearance(*control,[control,i,matchButton] {
            auto stroke = utf8(wxSystemSettings::GetColour(wxSYS_COLOUR_BTNTEXT).GetAsString(wxC2S_HTML_SYNTAX));
            auto svg = std::string(R"(<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24"><path fill="none" stroke=")") +
                stroke + R"(" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round" d=")" + paths[i] + R"("/></svg>)";
            constexpr int toolIcon = 16;
            control->SetBitmap(wxBitmapBundle::FromSVG(svg.c_str(),wxSize(toolIcon,toolIcon)));
            matchButton(control,true);
        });
        control->Bind(wxEVT_TOGGLEBUTTON,[this,i](wxCommandEvent&) {
            cancel();
            activeTool_ = static_cast<Tool>(i);
            refresh();
            canvas_->SetFocus();
        });
        addToggle(row,control,true);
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
            cancel();
            state = control->GetValue();
            refresh();
        });
        addToggle(bar,control,false);
        return control;
    };
    grid_ = toggle("Grid",settings_.grid);
    snap_ = toggle("Snap",settings_.snap);
    snap_->SetToolTip("Hold Shift to invert snapping during a move");
    overlayButton_ = toggle("Overlays",overlays_);
    button("Spacing...","Set grid and snap spacing",[this] {
        auto n = wxGetNumberFromUser("Grid and snap spacing in document pixels","Pixels","Grid",settings_.spacing,1,4096,this);
        if (n > 0) settings_.spacing = static_cast<int>(n);
    });
    GetSizer()->Add(bar,0,wxEXPAND);
    bar = new wxWrapSizer(wxHORIZONTAL);
    button("Elements...","Create or manage room elements",[this] {
        wxMenu popup;
        menu(popup);
        PopupMenu(&popup);
    });
    flipX_ = button("Flip X","Mirror horizontally about the pivot",[this] { flip(true); });
    flipY_ = button("Flip Y","Mirror vertically about the pivot",[this] { flip(false); });
    play_ = button("Play","Play or pause appearance previews",[this] {
        playing_ = !playing_;
        lastFrame_ = std::chrono::steady_clock::now();
        play_->SetLabel(playing_ ? "Pause" : "Play");
    });
    button("Restart","Return to authored animations and facings",[this] {
        for (auto& e : scene_.elements) (void)restart(e);
        lastFrame_ = std::chrono::steady_clock::now();
    });
    button("Preview...","Choose a temporary animation or facing",[this] { previewOptions(); });
    GetSizer()->Add(bar,0,wxEXPAND);
}

std::string VisualPanel::primary() const
{
    return selection_.selected.empty() ? "" : *selection_.selected.begin();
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
    if (key.find('/',1) != std::string::npos) return flags.contains(key) ? 1 : 0;
    bool on = false, off = false;
    for (const auto& e : scene_.elements) if (e.collection == key) {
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
    for (const auto& e : scene_.elements) if (e.collection == key || e.pointer == key) {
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
    const bool enabled = supported && !locked && !readOnly_ && !failed_;
    const auto shared = selection_.common(scene_);
    play_->Enable(std::ranges::any_of(scene_.elements,[](const auto& e) { return e.appearance && e.appearance->player; }));
    flipX_->Enable(enabled && shared.flip);
    flipY_->Enable(enabled && shared.flip);
    const bool single = enabled && keys.size()==1 && !hidden;
    buttons_[3]->Enable(single && shared.scale);
    buttons_[4]->Enable(single && shared.rotate);
    if (!buttons_[static_cast<std::size_t>(activeTool_)]->IsEnabled()) activeTool_ = Tool::Move;
    for (std::size_t i = 0; i < buttons_.size(); ++i) buttons_[i]->SetValue(i == static_cast<std::size_t>(activeTool_));
    canvas_->Refresh(false);
}

void VisualPanel::select(const std::string& key, bool toggle)
{
    cancel();
    if (!toggle) selection_.selected.clear();
    if (scene_.find(key) && !selection_.selected.erase(key)) selection_.selected.insert(key);
    refresh();
}
void VisualPanel::cancel()
{
    drag_ = Tool::Idle;
    resizing_.reset();
    pivotHot_ = false;
    if (canvas_) canvas_->SetCursor(wxNullCursor);
    gesture_.cancel();
    if (canvas_ && canvas_->HasCapture()) canvas_->ReleaseMouse();
    if (canvas_) canvas_->Refresh(false);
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
    if (readOnly_ || failed_ || !selection_.common(scene_).flip || !gesture_.begin(doc_,scene_,selection_)) return;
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
        cancel();
        if (event.GetPosition() != wxDefaultPosition) {
            if (auto p = canvasPoint(*canvas_,canvas_->ScreenToClient(event.GetPosition()))) {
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
        menu(popup,primary());
        PopupMenu(&popup);
    });
    canvas_->Bind(wxEVT_LEAVE_WINDOW,[this](wxMouseEvent& event) {
        if (drag_ == Tool::Idle) { pivotHot_ = false; canvas_->SetCursor(wxNullCursor); canvas_->Refresh(false); }
        event.Skip();
    });
    canvas_->Bind(wxEVT_LEFT_DOWN,&VisualPanel::down,this);
    canvas_->Bind(wxEVT_MIDDLE_DOWN,&VisualPanel::down,this);
    canvas_->Bind(wxEVT_MOTION,&VisualPanel::motion,this);
    canvas_->Bind(wxEVT_LEFT_UP,&VisualPanel::up,this);
    canvas_->Bind(wxEVT_MIDDLE_UP,&VisualPanel::up,this);
    canvas_->Bind(wxEVT_KEY_DOWN,&VisualPanel::key,this);
    canvas_->Bind(wxEVT_KILL_FOCUS,[this](wxFocusEvent& e) { cancel(); e.Skip(); });
    canvas_->Bind(wxEVT_MOUSE_CAPTURE_LOST,[this](wxMouseCaptureLostEvent&) { drag_ = Tool::Idle; gesture_.cancel(); refresh(); });
    canvas_->Bind(wxEVT_MOUSEWHEEL,[this](wxMouseEvent& e) {
        if (drag_ != Tool::Idle) return;
        const auto cursor = canvasPoint(*canvas_,e.GetPosition());
        if (!cursor) return;
        fit_ = false;
        view_.magnify(e.GetWheelRotation() > 0 ? 1.15f : 1/1.15f,*cursor);
        refresh();
    });
}

void VisualPanel::down(wxMouseEvent& event)
{
    if (failed_ || drag_ != Tool::Idle || scene_.revision != sourceRevision(doc_->text) ||
        view_.extent == Vec2{}) return;
    canvas_->SetFocus();
    const auto cursor = canvasPoint(*canvas_,event.GetPosition());
    if (!cursor) return;
    origin_ = *cursor;
    pointer_ = start_ = view_.document(origin_);
    additive_ = event.CmdDown();
    drag_ = event.MiddleDown() ? Tool::Pan : activeTool_;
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
    if (drag_ == Tool::Idle) { hover(event.GetPosition()); return; }
    const auto cursor = canvasPoint(*canvas_,event.GetPosition());
    if (!cursor) { cancel(); return; }
    const auto screen = *cursor;
    pointer_ = view_.document(screen);
    if (drag_ == Tool::Pan) {
        fit_ = false;
        view_.pan(screen-origin_);
        origin_ = screen;
    } else if (drag_ == Tool::Move) {
        const int spacing = settings_.snap != event.ShiftDown() ? settings_.spacing : 0;
        gesture_.move(pointer_-start_,pointer_ == start_ ? 0 : spacing);
    } else if (drag_ != Tool::Marquee && !gesture_.initial().empty()) {
        const auto& initial = gesture_.initial().begin()->second;
        auto& p = gesture_.preview.begin()->second;
        const auto a = start_-initial.position, b = pointer_-initial.position;
        const auto inverse = initial.transform().inverse();
        if (!inverse) return;
        if (drag_ == Tool::Rotate) {
            if (length(a)>0 && length(b)>0)
                p.rotation = initial.rotation + (std::atan2(b.y,b.x)-std::atan2(a.y,a.x))*180.f/std::numbers::pi_v<float>;
        } else if (drag_ == Tool::Pivot) {
            p.pivot = initial.pivot + inverse->applyVector(pointer_-start_);
            p.position = initial.position + (pointer_-start_);
        } else if (drag_ == Tool::Scale) {
            const Vec2 fixed = resizing_ ? resizing_->fixed : initial.position;
            const auto u = inverse->applyVector((resizing_ ? resizing_->point : start_) - fixed);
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
                p.position += fixed - p.transform().apply(inverse->apply(fixed));
            }
        }
    }
    canvas_->Refresh(false);
}
void VisualPanel::up(wxMouseEvent& event)
{
    if (drag_ == Tool::Idle) return;
    motion(event);
    if (drag_ == Tool::Idle) return;
    // A selected background may cover every other sprite. A stationary
    // click still picks the frontmost item. A drag moves the prior selection.
    if (drag_ == Tool::Move && pointer_ == start_) {
        selection_.pick(scene_,pointer_,false,false);
        picked_();
        refresh();
    }
    if (drag_ == Tool::Marquee) {
        selection_.marquee(scene_,start_,pointer_,additive_);
        picked_();
        refresh();
    }
    if (drag_ == Tool::Pan || drag_ == Tool::Marquee || pointer_ == start_) cancel();
    else finish();
    hover(event.GetPosition());
}
void VisualPanel::key(wxKeyEvent& event)
{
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
    if (readOnly_ || !selection_.common(scene_).move || !gesture_.begin(doc_,scene_,selection_)) return;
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
        const int height = fitButton->GetSize().y;
        for (auto* control : buttons_)
            if (control->GetSize().y != height || control->GetSize().x != buttons_[0]->GetSize().x)
                return failure(__LINE__);
        for (auto* control : {grid_,snap_,overlayButton_})
            if (control->GetSize().y != height) return failure(__LINE__);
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
        // Exercise a non-contiguous set of tools without adding a new room editor.
        for (auto& item : scene_.elements) if (item.pointer == primary()) {
            const auto saved = item.capabilities;
            item.capabilities = {.move=true,.rotate=true};
            refresh();
            if (flipX_->IsEnabled() || flipY_->IsEnabled() || buttons_[3]->IsEnabled() || !buttons_[4]->IsEnabled()) return failure(__LINE__);
            select("/layers/0",true);
            if (!canEdit() || flipX_->IsEnabled() || buttons_[4]->IsEnabled()) return failure(__LINE__);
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
        // The allocating wx window can already be larger than its X drawable.
        const CanvasMapping split{{400,300},{600,300},{100,100},2,false};
        if (split.project({100,75}) != Vec2{0,25} || split.project({300,225}) != Vec2{100,75})
            return failure(__LINE__);
        // Exercise the real drop mapping and transaction with modal answers.
        struct DropAnswers final : wxModalDialogHook {
            int answer = wxID_CANCEL;
            int Enter(wxDialog* dialog) override
            {
                if (dialog->GetTitle() == "Room composition" || dialog->GetTitle() == "New scenery layer") return answer;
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
        wheel.m_wheelRotation = 120;
        canvas_->GetEventHandler()->ProcessEvent(wheel);
        if (view_.zoom <= zoom || doc_->modified()) return failure(__LINE__);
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
            if (e.capabilities.pivot && length(point-e.placement.position)*double(view_.zoom) < double(dip(12)))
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
            pivotHot_ = e->capabilities.pivot && length(camera.apply(e->placement.position)-*screen) <= double(dip(6));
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
