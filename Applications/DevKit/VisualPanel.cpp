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
    button("Elements...","Create or manage room elements",[this] {
        wxMenu popup;
        menu(popup);
        PopupMenu(&popup);
    });
    properties_ = button("Appearance...","Edit placement and appearance properties",[this] { perform(Action::Properties); });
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
        if (item.capabilities.any()) ++editable;
        locked |= selection_.locked.contains(item.pointer);
        hidden |= selection_.hidden.contains(item.pointer);
    }
    const bool supported = editable && editable == keys.size();
    const bool enabled = supported && !locked && !readOnly_ && !failed_;
    const auto shared = selection_.common(scene_);
    properties_->Enable(enabled);
    play_->Enable(std::ranges::any_of(scene_.elements,[](const auto& e) { return e.appearance && e.appearance->player; }));
    edit_->Enable(enabled && shared.numeric());
    flipX_->Enable(enabled && shared.flip);
    flipY_->Enable(enabled && shared.flip);
    hide_->Enable(supported);
    lock_->Enable(supported);
    auto all = [&](const Keys& flags) {
        return !keys.empty() && std::ranges::all_of(keys,[&](const auto& key){return flags.contains(key);});
    };
    hide_->SetLabel(all(selection_.hidden) ? "Show here" : "Hide here");
    lock_->SetLabel(all(selection_.locked) ? "Unlock here" : "Lock here");
    // With no shared movement the default tool still allows picking.
    const wxString defaultTool = !keys.empty() && (!enabled || !shared.move) ? "Select" : "Move";
    const bool single = enabled && keys.size()==1 && !hidden;
    std::vector<Tool> available{Tool::Move,Tool::Marquee,Tool::Pan};
    if (single && shared.scale) available.push_back(Tool::Scale);
    if (single && shared.rotate) available.push_back(Tool::Rotate);
    if (single && shared.pivot) available.push_back(Tool::Pivot);
    if (tools_ != available) {
        const auto previous = tools_.at(static_cast<std::size_t>(tool_->GetSelection()));
        tools_ = std::move(available);
        tool_->Clear();
        constexpr const char* labels[]{"Move","Marquee","Pan","Scale","Rotate","Pivot"};
        for (auto tool : tools_) tool_->Append(labels[static_cast<int>(tool)]);
        const auto it = std::ranges::find(tools_,previous);
        tool_->SetSelection(it == tools_.end() ? 0 : static_cast<int>(it-tools_.begin()));
    }
    if (tool_->GetString(0) != defaultTool) tool_->SetString(0,defaultTool);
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
    if (!selection_.common(scene_).flip || !gesture_.begin(doc_,scene_,selection_)) return;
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
        menu(popup);
        PopupMenu(&popup);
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
    drag_ = event.MiddleDown() ? Tool::Pan : tools_.at(static_cast<std::size_t>(tool_->GetSelection()));
    if (drag_ == Tool::Move) {
        bool onSelection = false;
        for (const auto& e : scene_.elements) {
            if (!selection_.selected.contains(e.pointer) || !e.visible || selection_.locked.contains(e.pointer) ||
                selection_.hidden.contains(e.pointer)) continue;
            if (e.capabilities.scale && selection_.selected.size()==1 && overlays_ && !additive_ && !event.AltDown())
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
    if (drag_ == Tool::Idle) return;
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
        // Exercise a non-contiguous set of tools without adding a new room editor.
        for (auto& item : scene_.elements) if (item.pointer == primary()) {
            const auto saved = item.capabilities;
            item.capabilities = {.move=true,.rotate=true};
            refresh();
            if (flipX_->IsEnabled() || flipY_->IsEnabled() || tools_.size() != 4 ||
                tools_.back() != Tool::Rotate) return failure(__LINE__);
            select("/layers/0",true);
            if (!canEdit() || flipX_->IsEnabled() || tools_.size() != 3) return failure(__LINE__);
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
        for (auto tool : {Tool::Scale, Tool::Rotate, Tool::Pivot}) {
            tool_->SetSelection(static_cast<int>(tool));
            down(press);
            auto drag = event(wxEVT_MOTION,{50,42});
            motion(drag);
            if (gesture_.preview == gesture_.initial() || doc_->modified()) return failure(__LINE__);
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
