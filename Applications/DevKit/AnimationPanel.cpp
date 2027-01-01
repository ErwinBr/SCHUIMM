#include "Artwork.h"
#include "AnimationPanel.h"
#include "AnimationDialogs.h"
#include "Fields.h"
#include "Properties.h"
#include "ReferenceDialogs.h"
#include <wx/choice.h>

namespace kit {
namespace {
constexpr float marginPixels = 24;
std::string seconds(std::uint64_t frames, int fps)
{
    return utf8(wxString::Format("%.3f s",double(frames)/double(fps)));
}
std::string counted(std::size_t n, const char* one, const char* many) { return std::to_string(n)+" "+(n==1 ? one : many); }
wxString lengthOf(const ClipView& clip)
{
    return text(counted(clip.length,"timeline frame","timeline frames")+(clip.fps ? ", "+seconds(clip.length,*clip.fps) : ""));
}
} // namespace

AnimationPanel::AnimationPanel(wxWindow* parent, Session& owner, std::shared_ptr<Document> doc,
                               std::function<void()> changed, std::function<void()> picked)
    : DesignView(parent), art_(std::make_shared<Artwork>()), owner_(owner), doc_(std::move(doc)),
      changed_(std::move(changed)), picked_(std::move(picked)), sheets_(std::make_shared<SheetStore>())
{
    SetSizer(new wxBoxSizer(wxVERTICAL));
    controls();
    status_=new wxStaticText(this,wxID_ANY,"",wxDefaultPosition,wxDefaultSize,wxST_ELLIPSIZE_END);
    CanvasOptions options;
    options.mappingChanged=[this](const std::optional<CanvasMapping>& mapping) {
        cancel();
        if (!mapping) return;
        camera_.extent={float(mapping->target.width),float(mapping->target.height)};
        if (fit_) fitView();
    };
    options.releaseArtwork=[art=art_] { art->release(); };
    options.report=[this](bool ok, const std::string& message) {
        if (ok) return;
        *art_->stop=true;
        poll_.Stop();
        failed_=true;
        failure_=message;
        cancel();
        if (canvas_) { refresh(); changed_(); }
    };
    canvas_=createCanvas(this,[this](Renderer2D& r) { return draw(r); },options);
    canvas_->SetName("Animation canvas");
    GetSizer()->Add(canvas_,1,wxEXPAND);
    GetSizer()->Add(status_,0,wxALL | wxEXPAND,FromDIP(gap));
    bindInput();
    Bind(wxEVT_TIMER,[this](wxTimerEvent&) {
        if (suspended_) return;
        if (!canvas_->IsShownOnScreen()) { suspend(); return; }
        if (art_->ready()) canvas_->Refresh(false);
    },poll_.GetId());
    Bind(wxEVT_SHOW,&AnimationPanel::onShow,this);
    sync(false);
}
AnimationPanel::~AnimationPanel()
{
    // As in VisualPanel: a hide message can arrive after the members are gone.
    Unbind(wxEVT_SHOW,&AnimationPanel::onShow,this);
    poll_.Stop();
    *art_->stop=true;
    if (canvas_->HasCapture()) canvas_->ReleaseMouse();
    delete canvas_;
}
void AnimationPanel::onShow(wxShowEvent& event)
{
    if (event.IsShown()) resume();
    else suspend();
    event.Skip();
}
void AnimationPanel::resume()
{
    suspended_=false;
    refresh();
}
void AnimationPanel::suspend()
{
    suspended_=true;
    cancel();
    poll_.Stop();
    suspendCanvas(*canvas_);
}
void AnimationPanel::cancel()
{
    panning_=false;
    if (canvas_ && canvas_->HasCapture()) canvas_->ReleaseMouse();
}

void AnimationPanel::controls()
{
    bar_=new wxBoxSizer(wxHORIZONTAL);
    auto place=[this](wxSizer* row,wxWindow* control) {
        row->Add(control,0,wxALIGN_CENTER_VERTICAL | wxRIGHT | wxBOTTOM,FromDIP(gap/2));
    };
    auto button=[&](const char* title,const char* help,std::function<void()> action) {
        auto* b=compactButton(this,title,help);
        b->Bind(wxEVT_BUTTON,[this,action](wxCommandEvent&) { cancel(); action(); refresh(); });
        place(bar_,b);
        return b;
    };
    auto* reference=button("Fit","Fit every drawing of the clip",[this] { fit_=true; fitView(); });
    button("100%","One artwork pixel per rendering pixel",[this] { fit_=false; camera_.zoom=1; });
    for (auto factor : {.8f,1.25f})
        button(factor<1 ? "-" : "+",factor<1 ? "Zoom out" : "Zoom in",[this,factor] {
            fit_=false;
            camera_.magnify(factor,camera_.extent*.5f);
        });
    bar_->AddSpacer(FromDIP(gap));
    originButton_=textToggle(this,"Origin",*reference);
    originButton_->SetToolTip("Show the point on which every drawing places its pivot");
    originButton_->Bind(wxEVT_TOGGLEBUTTON,[this](wxCommandEvent&) { origin_=originButton_->GetValue(); refresh(); });
    place(bar_,originButton_);
    moreView_=compactButton(this,"...","More view controls");
    moreView_->Bind(wxEVT_BUTTON,[this](wxCommandEvent&) {
        wxMenu popup;
        for (auto* item : bar_->GetChildren())
            if (item->IsWindow() && !item->IsShown()) overflowItem(popup,item->GetWindow());
        if (popup.GetMenuItemCount()) moreView_->PopupMenu(&popup);
    });
    place(bar_,moreView_);
    GetSizer()->Add(bar_,0,wxEXPAND);

    second_=new wxBoxSizer(wxHORIZONTAL);
    choice_=new wxChoice(this,wxID_ANY);
    choice_->SetName("Clip");
    choice_->SetToolTip("The clip shown below");
    choice_->SetMinSize(FromDIP(wxSize(130,-1)));
    choice_->Bind(wxEVT_CHOICE,[this](wxCommandEvent&) {
        const auto index=choice_->GetSelection();
        if (index>=0 && std::size_t(index)<view_.clips.size()) choose({view_.clips[std::size_t(index)].key});
    });
    place(second_,choice_);
    actions_=std::make_unique<ActionRow>(this,[this] { refresh(); });
    second_->Add(actions_->sizer(),1,wxEXPAND | wxBOTTOM,FromDIP(gap/2));
    GetSizer()->Add(second_,0,wxEXPAND);
    Bind(wxEVT_SIZE,[this](wxSizeEvent& event) { event.Skip(); layoutRows(); });
}
void AnimationPanel::layoutRows()
{
    const int width=GetClientSize().x;
    if (!actions_ || width<=0) return;
    fitRow(*this,*bar_,*moreView_);
    actions_->fit(width-choice_->GetEffectiveMinSize().x-FromDIP(gap/2));
    second_->Layout();
}

// --- Selection ------------------------------------------------------------------------------
const AnimationAlias* AnimationPanel::alias(const std::string& key) const
{
    const auto it=std::ranges::find(view_.aliases,key,&AnimationAlias::key);
    return it==view_.aliases.end() ? nullptr : &*it;
}
std::string AnimationPanel::nodeKey() const
{
    // Frames and events have no explorer rows of their own.
    const auto key=primary();
    const auto* owner=view_.owner(key);
    return owner ? owner->key : key;
}
void AnimationPanel::follow()
{
    const auto before=clip_;
    if (const auto* owner=view_.owner(primary())) clip_=owner->name;
    else if (!view_.clip(clip_)) clip_=view_.clips.empty() ? "" : view_.clips.front().name;
    if (clip_!=before) { fit_=true; fitView(); }
}
void AnimationPanel::select(const std::string& key, bool)
{
    cancel();
    selected_=tree_.find(key) ? Keys{key} : Keys{};
    follow();
    refresh();
}
void AnimationPanel::choose(Keys keys)
{
    selected_=std::move(keys);
    follow();
    refresh();
    picked_();
}
bool AnimationPanel::navigateGeometry(const std::string& pointer)
{
    std::string best;
    for (const auto& row : tree_.rows)
        if ((pointer==row.key || pointer.starts_with(row.key+"/")) && row.key.size()>best.size()) best=row.key;
    if (best.empty()) return false;
    choose({best});
    return true;
}
// Names change under edits, undo and external changes. A selection follows its name, or the only
// entry that is new when its own is the only one that is gone.
Keys AnimationPanel::reconciled(const Animation& next) const
{
    auto follow=[](const auto& before,const auto& after,const std::string& key) -> std::string {
        const auto old=std::ranges::find_if(before,[&](const auto& e) { return e.key==key; });
        if (old==before.end()) return {};
        auto missing=[](const auto& from,const auto& in) {
            std::vector<std::string> out;
            for (const auto& e : from) if (!std::ranges::any_of(in,[&](const auto& o) { return o.name==e.name; })) out.push_back(e.key);
            return out;
        };
        const auto gone=missing(before,after);
        if (!std::ranges::contains(gone,key)) return key;
        const auto fresh=missing(after,before);
        return gone.size()==1 && fresh.size()==1 ? fresh.front() : std::string{};
    };
    Keys out;
    for (const auto& key : selected_) {
        if (key==animationAliases) { if (!next.aliases.empty()) out.insert(key); continue; }
        for (const auto& now : {follow(view_.clips,next.clips,key),follow(view_.aliases,next.aliases,key)})
            if (!now.empty()) out.insert(now);
    }
    return out;
}
void AnimationPanel::sync(bool readOnly)
{
    readOnly_=readOnly || doc_->missing || doc_->conflict || !doc_->model.supported;
    const auto revision=sourceRevision(doc_->text);
    if (revision!=shown_ || readOnly_) cancel();
    if (revision!=shown_ || synced_!=owner_.revision()) {
        auto inputs=previewInputs(owner_,doc_->path);
        synced_=owner_.revision();
        if (revision!=shown_ || inputs!=inputs_) {
            inputs_=std::move(inputs);
            auto next=readAnimation(owner_,doc_->path,*sheets_);
            selected_=reconciled(next);
            // A clip that was renamed stays on the canvas, also while something else is selected.
            if (!next.clip(clip_) && next.clips.size()==view_.clips.size())
                for (const auto& entry : next.clips) if (!view_.clip(entry.name)) { clip_=entry.name; break; }
            view_=std::move(next);
            tree_=animationTree(view_);
            shown_=revision;
            follow();
            if (fit_) fitView();
            ++generation_;
        }
    }
    refresh();
}

// --- View -----------------------------------------------------------------------------------
float AnimationPanel::dip(float value) const
{
    return value*static_cast<float>(canvas_->FromDIP(100))/100.f*static_cast<float>(canvas_->GetContentScaleFactor());
}
const Exposure* AnimationPanel::shown() const
{
    const auto* current=clip();
    return current ? current->at(0) : nullptr;
}
// Every drawing of the clip fits, so that the view does not move from one to the next.
void AnimationPanel::fitView()
{
    if (!canvas_ || camera_.extent==Vec2{}) return;
    Vec2 low{},high{};
    bool any=false;
    if (const auto* current=clip()) for (const auto& exposure : current->exposures) if (const auto& drawing=exposure.drawing) {
        const Vec2 a{-drawing->pivot.x,-drawing->pivot.y};
        const Vec2 b=a+Vec2{float(drawing->source.width),float(drawing->source.height)};
        low={std::min(low.x,a.x),std::min(low.y,a.y)};
        high={std::max(high.x,b.x),std::max(high.y,b.y)};
        any=true;
    }
    if (!any) { low={-32,-32}; high={32,32}; }
    camera_.fit(high-low,dip(marginPixels));
    camera_.center=(low+high)*.5f;
}
Status AnimationPanel::draw(Renderer2D& r)
{
    r.clear(ink(Role::Canvas));
    if (suspended_ || !doc_->model.supported || shown_!=sourceRevision(doc_->text)) return {};
    const auto* exposure=shown();
    const auto* drawing=exposure && exposure->drawing ? &*exposure->drawing : nullptr;
    // The artwork cache keeps its limits and revisions for a scene of images.
    Scene scene;
    if (drawing) {
        auto& element=scene.elements.emplace_back();
        element.pointer=exposure->key;
        element.artwork=drawing->image.string();
    }
    bool changed=art_->reserve(scene,{},owner_.index());
    changed|=art_->prepare(r,owner_,{});
    if (changed) CallAfter([this] { changed_(); showStatus(); });
    if (art_->job.valid()) { if (!poll_.IsRunning()) poll_.Start(30); }
    else poll_.Stop();

    checkerboard(r,{0,0,camera_.extent.x,camera_.extent.y},camera_.extent,dip(14));
    const auto camera=camera_.view();
    if (drawing) {
        const auto name=drawing->image.string();
        const auto asset=art_->assets.find(name);
        if (asset!=art_->assets.end() && asset->second.texture) {
            const auto& s=drawing->source;
            Sprite image;
            image.texture=asset->second.texture.get();
            image.source=RectF{float(s.x),float(s.y),float(s.width),float(s.height)};
            image.destination={-drawing->pivot.x,-drawing->pivot.y,float(s.width),float(s.height)};
            image.transform=camera;
            r.drawSprite(image);
            drawn_=name;
        }
    }
    if (origin_ && clip()) pivotMarker(r,camera.apply({}),dip(8),dip(1.5f),false);
    return {};
}
wxString AnimationPanel::describe(const std::string& key) const
{
    auto problem=[](const std::string& defect) { return defect.empty() ? wxString() : "    "+text(defect); };
    if (key==animationAliases) return "The spritesheets that the clips of this animation use.";
    if (const auto* entry=alias(key))
        return text(entry->name+"    "+entry->path+"    Used by "+counted(entry->uses,"exposure","exposures"))+problem(entry->defect);
    const auto* entry=view_.owner(key);
    if (!entry) return {};
    auto out=text(entry->name);
    if (entry->fps) out+=wxString::Format("    %d FPS",*entry->fps);
    if (entry->loop) out+=*entry->loop ? ", loops" : ", plays once";
    if (entry->exposures.empty()) return out+"    No exposures yet"+problem(entry->defect);
    return out+"    "+text(counted(entry->exposures.size(),"exposure","exposures"))+", "+lengthOf(*entry)+problem(entry->defect);
}
void AnimationPanel::showStatus()
{
    if (!status_) return;
    const auto* current=clip();
    const auto* exposure=shown();
    wxString out;
    if (failed_) out=text("Design unavailable. "+failure_);
    else if (!view_.readable) out="Repair this animation in JSON.";
    else if (!selected_.empty()) out=describe(primary());
    else if (!current) out="Add a clip to start.";
    else out=describe(current->key);
    if (!failed_ && exposure) {
        if (!exposure->drawing) out+="    "+text(exposure->defect.empty() ? "The drawing of "+exposure->title()+" is unavailable." : exposure->defect);
        else if (const auto image=exposure->drawing->image.string(); art_->blockedImages.contains(image))
            out+="    The image exceeds the 256 MiB preview budget.";
        else if (const auto asset=art_->assets.find(image); asset!=art_->assets.end() && !asset->second.error.empty())
            out+="    "+text(asset->second.error);
    }
    if (status_->GetLabelText()!=out) status_->SetLabelText(out);
}
wxString AnimationPanel::properties() const
{
    const auto info=describe(nodeKey());
    return info.empty() ? text(doc_->path) : info;
}
void AnimationPanel::refresh()
{
    if (!canvas_ || !status_) return;
    originButton_->SetValue(origin_);
    wxArrayString names;
    int active=wxNOT_FOUND;
    for (const auto& entry : view_.clips) {
        if (entry.name==clip_) active=int(names.size());
        names.Add(text(entry.name));
    }
    if (choice_->GetStrings()!=names) choice_->Set(names);
    choice_->SetSelection(active);
    choice_->Enable(!names.empty());
    if (actions_->show(commands(),[this](const Command&) {
            return wxString(readOnly_ ? "Document is read-only" : "Unavailable for this selection");
        })) layoutRows();
    showStatus();
    canvas_->Refresh(false);
}
std::vector<Problem> AnimationPanel::diagnostics() const
{
    std::vector<Problem> out;
    auto add=[&](const std::string& message,const std::string& pointer,Severity severity) {
        Problem p{doc_->path,"Design: "+message,pointer};
        p.severity=severity;
        p.revision=shown_;
        out.push_back(std::move(p));
    };
    if (failed_) add(failure_,{},Severity::Warning);
    for (const auto& issue : view_.issues) add(issue.message,issue.key,Severity::Error);
    for (const auto& image : art_->blockedImages) add(image+" exceeds the 256 MiB preview texture budget.",{},Severity::Warning);
    for (const auto& [image,asset] : art_->assets) if (!asset.error.empty()) add(image+": "+asset.error,{},Severity::Warning);
    return out;
}

// --- Input ----------------------------------------------------------------------------------
void AnimationPanel::bindInput()
{
    if (failed_) return;
    canvas_->Bind(wxEVT_CONTEXT_MENU,[this](wxContextMenuEvent&) {
        cancel();
        wxMenu popup;
        menu(popup);
        PopupMenu(&popup);
        refresh();
    });
    canvas_->Bind(wxEVT_LEFT_DOWN,&AnimationPanel::down,this);
    canvas_->Bind(wxEVT_MIDDLE_DOWN,&AnimationPanel::down,this);
    canvas_->Bind(wxEVT_MOTION,&AnimationPanel::motion,this);
    for (const auto& type : {wxEVT_LEFT_UP,wxEVT_MIDDLE_UP}) canvas_->Bind(type,[this](wxMouseEvent&) { cancel(); });
    canvas_->Bind(wxEVT_KEY_DOWN,&AnimationPanel::key,this);
    canvas_->Bind(wxEVT_KILL_FOCUS,[this](wxFocusEvent& e) { cancel(); e.Skip(); });
    canvas_->Bind(wxEVT_MOUSE_CAPTURE_LOST,[this](wxMouseCaptureLostEvent&) { cancel(); });
    canvas_->Bind(wxEVT_MOUSEWHEEL,[this](wxMouseEvent& e) {
        const auto cursor=canvasPoint(*canvas_,e.GetPosition());
        if (panning_ || !cursor || !wheelNavigation(e,camera_,*cursor,dip(1))) return;
        fit_=false;
        refresh();
    });
    canvas_->Bind(wxEVT_MAGNIFY,[this](wxMouseEvent& e) {
        const auto cursor=canvasPoint(*canvas_,e.GetPosition());
        if (panning_ || !cursor) return;
        fit_=false;
        camera_.magnify(std::max(.1f,1+e.GetMagnification()),*cursor);
        refresh();
    });
}
void AnimationPanel::down(wxMouseEvent& event)
{
    canvas_->SetFocus();
    const auto cursor=canvasPoint(*canvas_,event.GetPosition());
    if (failed_ || panning_ || !cursor) return;
    grabbed_=*cursor;
    panning_=true;
    canvas_->CaptureMouse();
}
void AnimationPanel::motion(wxMouseEvent& event)
{
    if (!panning_) return;
    const auto cursor=canvasPoint(*canvas_,event.GetPosition());
    if (!cursor) { cancel(); return; }
    if (*cursor==grabbed_) return;
    fit_=false;
    camera_.pan(*cursor-grabbed_);
    grabbed_=*cursor;
    canvas_->Refresh(false);
}
bool AnimationPanel::treeKey(int key, bool command)
{
    if (selected_.empty()) return false;
    const bool writable=canModifyEntries();
    if (key==WXK_DELETE || key==WXK_BACK) { if (writable) removeEntry(); return true; }
    if (key==WXK_F2) { if (writable) renameEntry(); return true; }
    if (command && key=='D') { if (writable) duplicateClip(); return true; }
    return false;
}
void AnimationPanel::key(wxKeyEvent& event)
{
    const auto k=event.GetKeyCode();
    if (k==WXK_ESCAPE) {
        if (panning_) cancel();
        else choose({});
        return;
    }
    if (!treeKey(k,event.CmdDown())) event.Skip();
}

// --- Commands -------------------------------------------------------------------------------
void AnimationPanel::warn(const std::string& message)
{
    wxMessageBox(text(message),clipWords.title,wxOK | wxICON_WARNING,this);
}
bool AnimationPanel::apply(const Change& change, std::optional<Keys> next)
{
    if (!canModifyEntries()) return false;
    AnimationEdit edit(owner_,doc_,sheets_);
    if (auto done=change(edit); !done) { warn(done.error().message); return false; }
    NameResolution how;
    const auto lost=edit.removed();
    std::vector<std::string> remaining;
    // An unfinished clip cannot take the place of one that the game plays.
    if (!lost.empty()) for (const auto& entry : view_.clips)
        if (!std::ranges::binary_search(lost,entry.name) && !entry.exposures.empty()) remaining.push_back(entry.name);
    if (!settleReferences(this,clipWords,lost,edit.affected(owner_),std::move(remaining),how)) { refresh(); return false; }
    if (auto done=edit.commit(owner_,how); !done) { warn(done.error().message); refresh(); return false; }
    owner_.validate();
    sync(readOnly_);
    if (next) {
        std::erase_if(*next,[&](const auto& key) { return !tree_.find(key); });
        selected_=std::move(*next);
        follow();
        refresh();
    }
    ++generation_;
    changed_();
    picked_();
    return true;
}
void AnimationPanel::addClip()
{
    if (!canModifyEntries()) return;
    if (const auto wanted=askClip(this,view_))
        apply([&](AnimationEdit& edit) { return edit.addClip(wanted->name,wanted->fps,wanted->loop); },Keys{clipKey(wanted->name)});
}
void AnimationPanel::renameEntry()
{
    const auto key=primary();
    const auto* entry=alias(key);
    const auto* owner=view_.owner(key);
    if (!entry && !owner) return;
    const auto old=entry ? entry->name : owner->name;
    const auto next=utf8(wxGetTextFromUser(entry ? "Spritesheet name in this animation" : "Clip name",
                                           entry ? "Rename Spritesheet" : "Rename Clip",text(old),this));
    if (!next.empty() && next!=old) rename(key,next);
}
bool AnimationPanel::rename(const std::string& key, const std::string& next)
{
    if (const auto* entry=alias(key))
        return apply([name=entry->name,next](AnimationEdit& edit) { return edit.renameAlias(name,next); },
                     Keys{std::string(animationAliases)+"/"+next});
    const auto* owner=view_.owner(key);
    return owner && apply([name=owner->name,next](AnimationEdit& edit) { return edit.renameClip(name,next); },Keys{clipKey(next)});
}
void AnimationPanel::duplicateClip()
{
    const auto* owner=view_.owner(primary());
    if (!owner) return;
    const auto name=owner->name,next=freeName(name,[&](const auto& n) { return view_.clip(n)!=nullptr; });
    apply([&](AnimationEdit& edit) { return edit.duplicateClip(name,next); },Keys{clipKey(next)});
}
void AnimationPanel::removeEntry()
{
    const auto key=primary();
    if (const auto* entry=alias(key)) {
        const auto name=entry->name;
        std::string replacement;
        if (entry->uses) {
            const auto chosen=askReplacement(this,view_,*entry);
            if (!chosen) return;
            replacement=*chosen;
        }
        apply([&](AnimationEdit& edit) { return edit.removeAlias(name,replacement); },Keys{std::string(animationAliases)});
    } else if (const auto* owner=view_.owner(key))
        apply([name=owner->name](AnimationEdit& edit) { return edit.removeClip(name); },Keys{});
}
void AnimationPanel::addSheet(std::string sheet)
{
    if (!canModifyEntries()) return;
    if (sheet.empty()) {
        const auto choices=owner_.choices(Kind::Sheet);
        if (choices.empty()) { warn("This project has no spritesheets yet. Create one with New Resource first."); return; }
        const auto picked=pickResource(this,choices,"Add Spritesheet");
        if (!picked) return;
        sheet=*picked;
    }
    const auto used=std::ranges::find(view_.aliases,sheet,&AnimationAlias::path);
    if (used!=view_.aliases.end() && wxMessageBox("This animation already uses this spritesheet as "+text(used->name)+
            ". Add it again under another name?",clipWords.title,wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION,this)!=wxYES) {
        choose({used->key});
        return;
    }
    const auto name=freeAlias(view_,sheet);
    apply([&](AnimationEdit& edit) { return edit.addAlias(name,sheet); },Keys{std::string(animationAliases)+"/"+name});
}
void AnimationPanel::replaceSheet()
{
    const auto* entry=alias(primary());
    if (!entry) return;
    const auto name=entry->name;
    if (const auto sheet=pickResource(this,owner_.choices(Kind::Sheet),"Use Another Spritesheet"))
        apply([&](AnimationEdit& edit) { return edit.setAlias(name,*sheet); });
}
Commands AnimationPanel::commands()
{
    Commands out;
    const bool writable=canModifyEntries();
    auto add=[&](const wxString& label,const wxString& section,std::function<void()> run) {
        out.push_back({label,std::move(run),writable,section});
    };
    const auto key=primary();
    const auto* sheet=alias(key);
    const auto* owner=view_.owner(key);
    add("Add Clip...","add",[this] { addClip(); });
    add("Add Spritesheet...","add",[this] { addSheet(); });
    if (owner || sheet) add("Rename...","entry",[this] { renameEntry(); });
    if (owner) {
        add("Duplicate","entry",[this] { duplicateClip(); });
        add("Remove Clip...","entry",[this] { removeEntry(); });
    }
    if (sheet) {
        out.push_back({"Open Spritesheet",[this,path=sheet->path] { if (openAsset) openAsset(path); },
                       owner_.index().contains(sheet->path),"entry"});
        add("Use Another...","entry",[this] { replaceSheet(); });
        add("Remove...","entry",[this] { removeEntry(); });
    }
    return out;
}
void AnimationPanel::menu(wxMenu& target, std::string)
{
    wxString section;
    for (const auto& command : commands()) {
        if (!section.empty() && section!=command.section) target.AppendSeparator();
        section=command.section;
        command.append(target);
    }
}
bool AnimationPanel::drop(const std::string& path, wxPoint screen, std::uint64_t revision)
{
    const auto client=canvas_->ScreenToClient(screen);
    if (!canvas_->IsShownOnScreen() || !canvas_->GetClientRect().Contains(client)) return false;
    if (classify(path)!=Kind::Sheet) warn("Drop a spritesheet to add it to this animation.");
    else if (!canModifyEntries() || revision!=owner_.revision()) warn("Drop unavailable. Refresh the project and try again.");
    else addSheet(path);
    return true;
}

// --- Properties -----------------------------------------------------------------------------
DesignView::ChangeField AnimationPanel::inspect(wxPropertyGrid& grid)
{
    Inspector form{grid,{},{}};
    auto fixed=[&](const char* key,const wxString& label,const wxString& value) {
        grid.SetPropertyReadOnly(grid.Append(new wxStringProperty(label,key,value)));
    };
    auto problem=[&](const std::string& message) { if (!message.empty()) fixed("problem","Problem",text(message)); };
    const auto key=primary();
    if (key==animationAliases) return {};
    if (selected_.empty()) {
        form.heading("Animation");
        fixed("clips","Clips",wxString::Format("%zu",view_.clips.size()));
        fixed("spritesheets","Spritesheets",wxString::Format("%zu",view_.aliases.size()));
        if (!view_.incomplete.empty()) fixed("incomplete","Unfinished",text(view_.incomplete));
        if (!view_.issues.empty()) problem(view_.issues.front().message);
        return [](const std::string&,const wxVariant&) {};
    }
    if (const auto* entry=alias(key)) {
        form.heading("Spritesheet");
        form.input("name","Name",entry->name);
        form.choice("sheet","Resource",owner_.choices(Kind::Sheet),entry->path);
        fixed("uses","Used by",text(counted(entry->uses,"exposure","exposures")));
        problem(entry->defect);
    } else if (const auto* owner=view_.owner(key)) {
        // A value that is missing or wrong is shown as it is written.
        const auto* fps=view_.part(owner->key+"/fps");
        const auto* loop=view_.part(owner->key+"/loop");
        form.defaults["fps"]="Missing";
        form.defaults["loop"]="Choose...";
        form.heading("Clip");
        form.input("name","Name",owner->name);
        form.input("fps","Frames per second",fps ? fps->text : owner->fps ? std::to_string(*owner->fps) : "",true);
        form.choice("loop","Loop in the game",{"true","false"},loop ? loop->text : owner->loop ? (*owner->loop ? "true" : "false") : "",
                    false,true,{"Yes","No"});
        problem(owner->defect);
        form.heading("Length");
        fixed("exposures","Exposures",wxString::Format("%zu",owner->exposures.size()));
        fixed("length","Length",lengthOf(*owner));
        fixed("events","Events",wxString::Format("%zu",owner->events.size()));
    } else return {};
    return [this,readers=std::move(form.readers),key](const std::string& name,const wxVariant& value) {
        if (const auto reader=readers.find(name); reader!=readers.end()) change(key,name,reader->second(value));
    };
}
void AnimationPanel::change(const std::string& key, const std::string& name, const Json& value)
{
    const auto word=value.is_string() ? value.get<std::string>() : std::string{};
    const auto* owner=view_.owner(key);
    const auto* entry=alias(key);
    if (name=="name") {
        if (word.empty()) warn("Enter a name.");
        else rename(key,word);
    } else if (name=="sheet" && entry) {
        if (!word.empty()) apply([&,target=entry->name](AnimationEdit& edit) { return edit.setAlias(target,word); });
    } else if (name=="fps" && owner) {
        const double n=value.is_number() ? value.get<double>() : 0;
        if (n!=std::floor(n) || n<animation::minClipFps || n>animation::maxClipFps) {
            warn("Enter a whole number from "+std::to_string(animation::minClipFps)+" to "+std::to_string(animation::maxClipFps)+".");
            return;
        }
        apply([&,target=owner->name](AnimationEdit& edit) { return edit.setFps(target,int(n)); });
    } else if (name=="loop" && owner && value.is_boolean())
        apply([&,target=owner->name](AnimationEdit& edit) { return edit.setLoop(target,value.get<bool>()); });
}
} // namespace kit
