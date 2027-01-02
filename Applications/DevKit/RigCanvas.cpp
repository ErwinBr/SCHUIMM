// The canvas of the rig editor: drawing, view controls and selection with the pointer.
#include "Artwork.h"
#include "RigPanel.h"

namespace kit {
namespace {
constexpr float marginPixels=24, markPixels=4, grabPixels=7;
// A diamond, so that it is no resize handle. Solid when selected: the two colours can be the same.
void nodeMark(Renderer2D& r, Vec2 at, float half, Color c, bool solid)
{
    auto diamond=[&](float size,Color fill) { line(r,at-Vec2{size,size}*.5f,at+Vec2{size,size}*.5f,size*std::sqrt(2.f),fill); };
    diamond(half*1.6f,ink(Role::Canvas));
    diamond(half*1.2f,c);
    if (!solid) diamond(half*.6f,ink(Role::Canvas));
}
} // namespace

RigPanel::RigPanel(wxWindow* parent, Session& owner, std::shared_ptr<Document> doc,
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
    canvas_->SetName("Rig canvas");
    GetSizer()->Add(canvas_,1,wxEXPAND);
    GetSizer()->Add(status_,0,wxALL | wxEXPAND,FromDIP(gap));
    bindInput();
    Bind(wxEVT_TIMER,[this](wxTimerEvent&) {
        if (suspended_) return;
        if (!canvas_->IsShownOnScreen()) { suspend(); return; }
        if (art_->ready()) canvas_->Refresh(false);
    },poll_.GetId());
    Bind(wxEVT_SHOW,&RigPanel::onShow,this);
    sync(false);
}
RigPanel::~RigPanel()
{
    // As in VisualPanel: a hide message can arrive after the members are gone.
    Unbind(wxEVT_SHOW,&RigPanel::onShow,this);
    poll_.Stop();
    *art_->stop=true;
    if (canvas_->HasCapture()) canvas_->ReleaseMouse();
    delete canvas_;
}
void RigPanel::onShow(wxShowEvent& event)
{
    if (event.IsShown()) resume();
    else suspend();
    event.Skip();
}
void RigPanel::resume()
{
    suspended_=false;
    refresh();
}
void RigPanel::suspend()
{
    suspended_=true;
    cancel();
    poll_.Stop();
    suspendCanvas(*canvas_);
}
void RigPanel::cancel()
{
    drag_=Drag::None;
    if (canvas_ && canvas_->HasCapture()) canvas_->ReleaseMouse();
    if (canvas_) canvas_->Refresh(false);
}

void RigPanel::controls()
{
    bar_=new wxBoxSizer(wxHORIZONTAL);
    auto place=[this](wxWindow* control) { bar_->Add(control,0,wxALIGN_CENTER_VERTICAL | wxRIGHT | wxBOTTOM,FromDIP(gap/2)); };
    auto button=[&](const char* title,const char* help,std::function<void()> action) {
        auto* b=compactButton(this,title,help);
        b->Bind(wxEVT_BUTTON,[this,action](wxCommandEvent&) { cancel(); action(); refresh(); });
        return b;
    };
    auto* fitButton=button("Fit","Fit the whole rig",[this] { fit_=true; fitView(); });
    static constexpr const char* names[]{"Select","Pan"};
    static constexpr const char* icons[]{"M5 3L19 11L12 13L9 20Z",
        "M6 13V6Q8 3 10 6V12V4Q12 1 14 4V12V6Q16 3 18 6V13V9Q22 6 22 11V16L18 22H9L2 13Q1 9 6 13Z"};
    for (std::size_t i=0;i<tools_.size();++i) {
        tools_[i]=iconToggle(this,names[i],icons[i],*fitButton);
        tools_[i]->Bind(wxEVT_TOGGLEBUTTON,[this,i](wxCommandEvent&) {
            cancel();
            tool_=Tool(i);
            refresh();
            canvas_->SetFocus();
        });
        place(tools_[i]);
    }
    bar_->AddSpacer(FromDIP(gap));
    place(fitButton);
    place(button("100%","One artwork pixel per rendering pixel",[this] { fit_=false; camera_.zoom=1; }));
    for (auto factor : {.8f,1.25f})
        place(button(factor<1 ? "-" : "+",factor<1 ? "Zoom out" : "Zoom in",[this,factor] {
            fit_=false;
            camera_.magnify(factor,camera_.extent*.5f);
        }));
    bar_->AddSpacer(FromDIP(gap));
    auto toggle=[&](const char* label,const char* help,bool& state) {
        auto* control=textToggle(this,label,*fitButton);
        control->SetToolTip(help);
        control->Bind(wxEVT_TOGGLEBUTTON,[this,control,&state](wxCommandEvent&) { cancel(); state=control->GetValue(); refresh(); });
        place(control);
        return control;
    };
    originButton_=toggle("Origin","Show the point that stands on the position of the actor",origin_);
    nodesButton_=toggle("Nodes","Show the point where every node is attached, with a line to its parent. Click a point to select the node.",nodes_);
    moreView_=compactButton(this,"...","More view controls");
    moreView_->Bind(wxEVT_BUTTON,[this](wxCommandEvent&) {
        wxMenu popup;
        for (auto* item : bar_->GetChildren())
            if (item->IsWindow() && !item->IsShown()) overflowItem(popup,item->GetWindow());
        if (popup.GetMenuItemCount()) moreView_->PopupMenu(&popup);
    });
    place(moreView_);
    GetSizer()->Add(bar_,0,wxEXPAND);
    actions_=std::make_unique<ActionRow>(this,[this] { refresh(); });
    GetSizer()->Add(actions_->sizer(),0,wxEXPAND | wxBOTTOM,FromDIP(gap/2));
    Bind(wxEVT_SIZE,[this](wxSizeEvent& event) { event.Skip(); layoutRows(); });
}
void RigPanel::layoutRows()
{
    const int width=GetClientSize().x;
    if (!actions_ || width<=0) return;
    fitRow(*this,*bar_,*moreView_);
    actions_->fit(width);
    actions_->sizer()->Layout();
}

// --- View -----------------------------------------------------------------------------------
float RigPanel::dip(float value) const
{
    return value*static_cast<float>(canvas_->FromDIP(100))/100.f*static_cast<float>(canvas_->GetContentScaleFactor());
}
void RigPanel::fitView()
{
    if (!canvas_ || camera_.extent==Vec2{}) return;
    constexpr float least=32; // Around a few nodes in one place.
    const auto area=scene_.bounds();
    camera_.fit({std::max(area.width,least),std::max(area.height,least)},dip(marginPixels));
    camera_.center={area.x+area.width*.5f,area.y+area.height*.5f};
}
RigScene::Filter RigPanel::filter() const
{
    RigScene::Filter out;
    out.skipped=hidden_;
    out.skipped.insert(locked_.begin(),locked_.end());
    out.origins=nodes_;
    out.reach=dip(grabPixels)/camera_.zoom;
    out.solid=[this](const animation::SpriteDefinition& sprite,Vec2 p) {
        // Until its image is here, all of it counts.
        const auto asset=art_->assets.find(sprite.image.string());
        return asset==art_->assets.end() || !asset->second.alpha ||
            asset->second.alpha->covers(sprite.source.x+int(std::floor(p.x)),sprite.source.y+int(std::floor(p.y)));
    };
    return out;
}
Status RigPanel::draw(Renderer2D& r)
{
    r.clear(ink(Role::Canvas));
    if (suspended_ || !doc_->model.supported || shown_!=sourceRevision(doc_->text)) return {};
    // The artwork cache keeps its limits and revisions for a scene of images.
    Scene wanted;
    Keys images;
    for (const auto& part : scene_.parts()) if (!hidden_.contains(part.node))
        if (const auto name=part.sprite->image.string(); images.insert(name).second) {
            auto& element=wanted.elements.emplace_back();
            element.pointer=element.artwork=name;
        }
    bool changed=art_->reserve(wanted,{},owner_.index());
    changed|=art_->prepare(r,owner_,{});
    if (changed) CallAfter([this] { changed_(); showStatus(); });
    if (art_->job.valid()) { if (!poll_.IsRunning()) poll_.Start(30); }
    else poll_.Stop();

    checkerboard(r,{0,0,camera_.extent.x,camera_.extent.y},camera_.extent,dip(14));
    const auto camera=camera_.view();
    drawn_=0;
    for (const auto& part : scene_.parts()) {
        const auto asset=art_->assets.find(part.sprite->image.string());
        if (hidden_.contains(part.node) || asset==art_->assets.end() || !asset->second.texture) continue;
        const auto& area=part.sprite->source;
        Sprite image;
        image.texture=asset->second.texture.get();
        image.source=RectF{float(area.x),float(area.y),float(area.width),float(area.height)};
        image.destination={0,0,float(area.width),float(area.height)};
        image.transform=camera*part.transform;
        image.tint={part.tint[0],part.tint[1],part.tint[2],part.opacity};
        r.drawSprite(image);
        ++drawn_;
    }
    if (origin_) pivotMarker(r,camera.apply({}),dip(14),dip(1.5f),false); // Also visible around the mark of a root.

    const auto picked=chosen();
    auto role=[&](const RigNodeView& node) {
        return locked_.contains(node.index) ? Role::Disabled : picked.contains(node.index) ? Role::Selection : Role::Focus;
    };
    auto at=[&](int node) -> std::optional<Vec2> {
        const auto place=hidden_.contains(node) ? std::nullopt : scene_.origin(node);
        return place ? std::optional(camera.apply(*place)) : std::nullopt;
    };
    if (nodes_) for (const auto& node : view_.nodes) if (node.above)
        if (const auto from=at(*node.above),to=at(node.index); from && to) {
            line(r,*from,*to,dip(3),ink(Role::Canvas,.7f));
            line(r,*from,*to,dip(1),ink(role(node)));
        }
    for (int i : picked) if (const auto quad=scene_.outline(i); quad && !hidden_.contains(i)) {
        auto corners=*quad;
        for (auto& p : corners) p=camera.apply(p);
        outline(r,corners,dip(3),ink(Role::Canvas));
        outline(r,corners,dip(1.5f),ink(role(view_.nodes[std::size_t(i)])));
    }
    // The selected ones come last, so that another node in the same place does not cover them.
    for (const bool chosenOnes : {false,true}) for (const auto& node : view_.nodes)
        if (picked.contains(node.index)==chosenOnes && (nodes_ || chosenOnes))
            if (const auto place=at(node.index)) nodeMark(r,*place,dip(chosenOnes ? markPixels+1 : markPixels),ink(role(node)),chosenOnes);
    if (drag_==Drag::Marquee) {
        const auto a=camera.apply(start_),b=camera.apply(pointer_);
        outline(r,{a,Vec2{b.x,a.y},b,Vec2{a.x,b.y}},dip(1),ink(Role::Selection));
    }
    return {};
}
wxString RigPanel::artworkNote(const RigNodeView& node) const
{
    if (!node.drawing || failed_) return {};
    const auto image=node.drawing->image.string();
    if (art_->blockedImages.contains(image)) return "    The image exceeds the 256 MiB preview budget.";
    const auto asset=art_->assets.find(image);
    return asset==art_->assets.end() || asset->second.error.empty() ? wxString() : "    "+text(asset->second.error);
}
void RigPanel::artworkProblems(const std::function<void(const std::string&)>& add) const
{
    for (const auto& image : art_->blockedImages) add(image+" exceeds the 256 MiB preview texture budget.");
    for (const auto& [image,asset] : art_->assets) if (!asset.error.empty()) add(image+": "+asset.error);
}

// --- Input ----------------------------------------------------------------------------------
void RigPanel::bindInput()
{
    Bind(wxEVT_CONTEXT_MENU,[this](wxContextMenuEvent&) {
        cancel();
        wxMenu popup;
        menu(popup);
        PopupMenu(&popup);
        refresh();
    });
    canvas_->Bind(wxEVT_LEFT_DOWN,&RigPanel::down,this);
    canvas_->Bind(wxEVT_MIDDLE_DOWN,&RigPanel::down,this);
    canvas_->Bind(wxEVT_MOTION,&RigPanel::motion,this);
    for (const auto& type : {wxEVT_LEFT_UP,wxEVT_MIDDLE_UP}) canvas_->Bind(type,[this](wxMouseEvent& e) { motion(e); up(); });
    canvas_->Bind(wxEVT_KEY_DOWN,&RigPanel::key,this);
    canvas_->Bind(wxEVT_KILL_FOCUS,[this](wxFocusEvent& e) { cancel(); e.Skip(); });
    canvas_->Bind(wxEVT_MOUSE_CAPTURE_LOST,[this](wxMouseCaptureLostEvent&) { cancel(); });
    canvas_->Bind(wxEVT_MOUSEWHEEL,[this](wxMouseEvent& e) {
        const auto cursor=canvasPoint(*canvas_,e.GetPosition());
        if (drag_!=Drag::None || !cursor || !wheelNavigation(e,camera_,*cursor,dip(1))) return;
        fit_=false;
        refresh();
    });
    canvas_->Bind(wxEVT_MAGNIFY,[this](wxMouseEvent& e) {
        const auto cursor=canvasPoint(*canvas_,e.GetPosition());
        if (drag_!=Drag::None || !cursor) return;
        fit_=false;
        camera_.magnify(std::max(.1f,1+e.GetMagnification()),*cursor);
        refresh();
    });
}
void RigPanel::down(wxMouseEvent& event)
{
    canvas_->SetFocus();
    const auto cursor=canvasPoint(*canvas_,event.GetPosition());
    if (failed_ || drag_!=Drag::None || !cursor || shown_!=sourceRevision(doc_->text)) return;
    grabbed_=*cursor;
    start_=pointer_=camera_.document(*cursor);
    if (event.MiddleDown() || tool_==Tool::Pan) drag_=Drag::Pan;
    else {
        additive_=event.CmdDown();
        const auto hits=scene_.pick(start_,filter());
        if (!hits.empty()) {
            std::size_t n=0;
            // What lies behind the selected one.
            if (event.AltDown()) for (std::size_t i=0;i<hits.size();++i)
                if (selected_.contains(visual::nodeKey(hits[i]))) { n=(i+1)%hits.size(); break; }
            const auto key=visual::nodeKey(hits[n]);
            // Only nodes are selected together.
            Keys next=additive_ && !chosen().empty() ? selected_ : Keys{};
            if (!next.erase(key)) next.insert(key);
            choose(std::move(next),key);
            return;
        }
        drag_=Drag::Marquee;
    }
    canvas_->CaptureMouse();
}
void RigPanel::motion(wxMouseEvent& event)
{
    canvas_->SetCursor(wxCursor(tool_==Tool::Pan ? wxCURSOR_HAND : wxCURSOR_ARROW));
    if (drag_==Drag::None) return;
    const auto cursor=canvasPoint(*canvas_,event.GetPosition());
    if (!cursor) { cancel(); return; }
    if (drag_==Drag::Pan) {
        if (*cursor==grabbed_) return;
        fit_=false;
        camera_.pan(*cursor-grabbed_);
        grabbed_=*cursor;
    } else pointer_=camera_.document(*cursor);
    canvas_->Refresh(false);
}
void RigPanel::up()
{
    const auto drag=drag_;
    cancel();
    if (drag!=Drag::Marquee) return;
    Keys next=additive_ && !chosen().empty() ? selected_ : Keys{};
    if (pointer_!=start_) for (int i : scene_.within(start_,pointer_,filter())) next.insert(visual::nodeKey(i));
    if (next!=selected_ && !(additive_ && next.empty())) choose(std::move(next),primary_);
}
void RigPanel::key(wxKeyEvent& event)
{
    if (event.GetKeyCode()==WXK_ESCAPE) {
        if (drag_!=Drag::None) cancel();
        else choose({});
    } else if (drag_!=Drag::None || !treeKey(event.GetKeyCode(),event.CmdDown())) event.Skip();
}
} // namespace kit
