#include "VisualPanel.h"
#include <wx/numdlg.h>
#include <wx/wrapsizer.h>
#include <algorithm>
#include <numbers>

namespace kit {
using namespace schuimm;
using namespace schuimm::editor;
using namespace schuimm::editor::visual;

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
    tool_ = new wxChoice(this,wxID_ANY);
    tool_->SetName("Design tool");
    for (auto title : {"Move","Marquee","Pan"}) tool_->Append(title);
    tool_->SetSelection(0);
    tool_->Bind(wxEVT_CHOICE,[this](wxCommandEvent&) { cancel(); canvas_->SetFocus(); });
    add(tool_);
    button("Fit","Fit all room bounds",[this] { fit_ = true; view_.fit(scene_.size,dip(16)); });
    button("100%","One artwork pixel per rendering pixel",[this] { fit_ = false; view_.zoom = 1; });
    for (auto factor : {.8f,1.25f})
        button(factor < 1 ? "-" : "+",factor < 1 ? "Zoom out" : "Zoom in",[this,factor] {
            fit_ = false;
            view_.magnify(factor,view_.extent*.5f);
        });
    grid_ = new wxCheckBox(this,wxID_ANY,"Grid");
    grid_->Bind(wxEVT_CHECKBOX,[this](wxCommandEvent&) { settings_.grid = grid_->GetValue(); refresh(); });
    add(grid_);
    snap_ = new wxCheckBox(this,wxID_ANY,"Snap");
    snap_->SetToolTip("Hold Shift to invert snapping during a move");
    snap_->Bind(wxEVT_CHECKBOX,[this](wxCommandEvent&) { settings_.snap = snap_->GetValue(); });
    add(snap_);
    button("Spacing...","Set grid and snap spacing",[this] {
        auto n = wxGetNumberFromUser("Grid and snap spacing in document pixels","Pixels","Grid",settings_.spacing,1,4096,this);
        if (n > 0) settings_.spacing = static_cast<int>(n);
    });
    button("Overlays","Toggle selection outlines and handles",[this] { overlays_ = !overlays_; });
    GetSizer()->Add(bar,0,wxEXPAND);
    bar = new wxWrapSizer(wxHORIZONTAL);
    edit_ = button("Transform...","Edit shared transform properties",[this] { edit(); });
    flipX_ = button("Flip X","Mirror horizontally about the pivot",[this] { flip(true); });
    flipY_ = button("Flip Y","Mirror vertically about the pivot",[this] { flip(false); });
    auto toggle = [this](Keys& flags) {
        const auto& keys = selection_.selected;
        const bool remove = std::ranges::all_of(keys,[&](const auto& k) { return flags.contains(k); });
        for (const auto& k : keys) {
            if (remove) flags.erase(k);
            else flags.insert(k);
        }
        picked_();
    };
    hide_ = button("Hide here","Toggle editor visibility only",[this,toggle] { toggle(selection_.hidden); });
    lock_ = button("Lock here","Prevent edits in Design only",[this,toggle] { toggle(selection_.locked); });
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
        if (e->editable) {
            const auto& p = e->placement;
            out += text("\nSprite    " + e->artwork);
            out += wxString::Format("\nPosition    %g, %g\nScale    %g, %g\nRotation    %g deg\nPivot    %g, %g",
                double(p.position.x),double(p.position.y),double(p.scale.x),double(p.scale.y),double(p.rotation),
                double(p.pivot.x),double(p.pivot.y));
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

void VisualPanel::refresh()
{
    if (!canvas_) return;
    if (failed_) status_->SetLabelText(text("Design unavailable. " + failure_));
    grid_->SetValue(settings_.grid);
    snap_->SetValue(settings_.snap);
    const auto& keys = selection_.selected;
    bool locked = false, hidden = false;
    std::size_t editable = 0;
    for (const auto& item : scene_.elements) {
        if (!keys.contains(item.pointer)) continue;
        if (item.editable) ++editable;
        locked |= selection_.locked.contains(item.pointer);
        hidden |= selection_.hidden.contains(item.pointer);
    }
    const bool supported = editable && editable == keys.size();
    const bool enabled = supported && !locked && !readOnly_ && !failed_;
    for (auto* b : {edit_,flipX_,flipY_}) b->Enable(enabled);
    hide_->Enable(supported);
    lock_->Enable(supported);
    auto all = [&](const Keys& flags) {
        return !keys.empty() && std::ranges::all_of(keys,[&](const auto& key){return flags.contains(key);});
    };
    hide_->SetLabel(all(selection_.hidden) ? "Show here" : "Hide here");
    lock_->SetLabel(all(selection_.locked) ? "Unlock here" : "Lock here");
    const bool single = enabled && keys.size()==1 && !hidden;
    if (single && tool_->GetCount()==3) {
        for (auto label : {"Scale","Rotate","Pivot"}) tool_->Append(label);
    } else if (!single && tool_->GetCount()>3) {
        if (tool_->GetSelection() >= 3) tool_->SetSelection(0);
        while (tool_->GetCount()>3) tool_->Delete(3);
    }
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
    if (!gesture_.begin(doc_,scene_,selection_)) return;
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
    if (readOnly_ || failed_ || !edit.begin(doc_,scene_,selection_)) return;
    wxDialog dialog(this,wxID_ANY,"Transform selection");
    auto* layout = new wxBoxSizer(wxVERTICAL);
    auto* grid = new wxFlexGridSizer(2,FromDIP(gap),FromDIP(margin));
    grid->AddGrowableCol(1);
    struct Input { wxTextCtrl* field; std::function<float&(Placement&)> get; };
    std::vector<Input> inputs;
    auto add = [&](const char* label, std::function<float&(Placement&)> get) {
        const auto value = get(edit.original.begin()->second);
        bool same = true;
        for (auto& [key,p] : edit.original) if (get(p) != value) same = false;
        auto* field = numericField(&dialog,same ? wxString::FromCDouble(double(value)) : wxString{});
        if (!same) field->SetHint("Mixed");
        property(grid,field,label);
        inputs.push_back({field,get});
    };
    add("Position X",[](Placement& p)->float& {return p.position.x;});
    add("Position Y",[](Placement& p)->float& {return p.position.y;});
    add("Scale X",[](Placement& p)->float& {return p.scale.x;});
    add("Scale Y",[](Placement& p)->float& {return p.scale.y;});
    add("Rotation (degrees)",[](Placement& p)->float& {return p.rotation;});
    add("Pivot X",[](Placement& p)->float& {return p.pivot.x;});
    add("Pivot Y",[](Placement& p)->float& {return p.pivot.y;});
    layout->Add(grid,0,wxALL | wxEXPAND,FromDIP(margin));
    layout->Add(dialog.CreateSeparatedButtonSizer(wxOK | wxCANCEL),0,wxEXPAND | wxALL,FromDIP(gap));
    dialog.SetSizerAndFit(layout);
    while (dialog.ShowModal()==wxID_OK) {
        edit.preview = edit.original;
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
        fit_ = false;
        view_.magnify(e.GetWheelRotation() > 0 ? 1.15f : 1/1.15f,client(e.GetPosition()));
        refresh();
    });
}

void VisualPanel::down(wxMouseEvent& event)
{
    if (failed_ || drag_ != Tool::Idle || scene_.revision != sourceRevision(doc_->text) ||
        view_.extent == Vec2{}) return;
    canvas_->SetFocus();
    origin_ = client(event.GetPosition());
    pointer_ = start_ = view_.document(origin_);
    additive_ = event.CmdDown();
    drag_ = event.MiddleDown() ? Tool::Pan : static_cast<Tool>(tool_->GetSelection());
    if (drag_ == Tool::Move) {
        bool onSelection = false;
        for (const auto& e : scene_.elements) {
            if (!selection_.selected.contains(e.pointer) || !e.visible || !selection_.movable(e) ||
                selection_.hidden.contains(e.pointer)) continue;
            if (selection_.selected.size()==1 && overlays_ && !additive_ && !event.AltDown())
                for (auto v : e.corners()) if (length(view_.view().apply(v)-origin_) <= double(dip(6)) &&
                    length(v-e.placement.position)*double(view_.zoom)>double(dip(8))) drag_ = Tool::Scale;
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
    canvas_->CaptureMouse();
}
void VisualPanel::motion(wxMouseEvent& event)
{
    if (drag_ == Tool::Idle) return;
    const auto screen = client(event.GetPosition());
    pointer_ = view_.document(screen);
    if (drag_ == Tool::Pan) {
        fit_ = false;
        view_.pan(screen-origin_);
        origin_ = screen;
    } else if (drag_ == Tool::Move) {
        const int spacing = settings_.snap != event.ShiftDown() ? settings_.spacing : 0;
        gesture_.move(pointer_-start_,pointer_ == start_ ? 0 : spacing);
    } else if (drag_ != Tool::Marquee && !gesture_.original.empty()) {
        const auto& initial = gesture_.original.begin()->second;
        auto& p = gesture_.preview.begin()->second;
        const auto a = start_-initial.position, b = pointer_-initial.position;
        const auto inverse = initial.transform().inverse();
        if (!inverse) return;
        if (drag_ == Tool::Rotate) {
            if (length(a)>0 && length(b)>0)
                p.rotation = initial.rotation + (std::atan2(b.y,b.x)-std::atan2(a.y,a.x))*180.f/std::numbers::pi_v<float>;
        } else if (drag_ == Tool::Pivot) {
            p.pivot = initial.pivot + inverse->applyVector(pointer_-start_);
        } else if (drag_ == Tool::Scale) {
            const auto u = inverse->applyVector(a), v = inverse->applyVector(b);
            auto axis = [](float from, float to, float scale) {
                return std::abs(from) < .001f ? scale : std::clamp(scale*to/from,.001f,1000.f);
            };
            p.scale = {axis(u.x,v.x,initial.scale.x),axis(u.y,v.y,initial.scale.y)};
        }
    }
    canvas_->Refresh(false);
}
void VisualPanel::up(wxMouseEvent& event)
{
    if (drag_ == Tool::Idle) return;
    motion(event);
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
}
void VisualPanel::key(wxKeyEvent& event)
{
    const auto k = event.GetKeyCode();
    if (k == WXK_ESCAPE) {
        if (drag_ == Tool::Idle) { select({}); picked_(); }
        else cancel();
        return;
    }
    if (event.CmdDown() || event.AltDown() || drag_ != Tool::Idle) { event.Skip(); return; }
    if (k == WXK_RETURN) { edit(); return; }
    Vec2 step{};
    if (k == WXK_LEFT) step.x = -1;
    else if (k == WXK_RIGHT) step.x = 1;
    else if (k == WXK_UP) step.y = -1;
    else if (k == WXK_DOWN) step.y = 1;
    else { event.Skip(); return; }
    if (readOnly_ || !gesture_.begin(doc_,scene_,selection_)) return;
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
        auto event = [&](wxEventType type, Vec2 p) {
            const auto v = view_.view().apply(p);
            const auto scale = canvas_->GetContentScaleFactor();
            wxMouseEvent e(type);
            e.SetPosition({wxRound(double(v.x)/scale),wxRound(double(v.y)/scale)});
            return e;
        };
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
        if (gesture_.preview == gesture_.original || doc_->modified()) return failure(__LINE__);
        wxKeyEvent escape(wxEVT_KEY_DOWN);
        escape.m_keyCode = WXK_ESCAPE;
        key(escape);
        if (doc_->modified() || canvas_->HasCapture() || !gesture_.preview.empty()) return failure(__LINE__);
        for (auto tool : {Tool::Scale, Tool::Rotate, Tool::Pivot}) {
            tool_->SetSelection(static_cast<int>(tool));
            down(press);
            auto drag = event(wxEVT_MOTION,{50,42});
            motion(drag);
            if (gesture_.preview == gesture_.original || doc_->modified()) return failure(__LINE__);
            cancel();
        }
        tool_->SetSelection(0);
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
