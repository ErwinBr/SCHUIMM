#include "Artwork.h"
#include "SheetPanel.h"
#include "Fields.h"
#include "Properties.h"
#include "SheetDialogs.h"
#include "Animation/SpriteSheet.h"
#include <cmath>
#include <wx/stopwatch.h>
#include <wx/choice.h>

namespace kit {
namespace {
constexpr float marginPixels = 24, handlePixels = 4, grabPixels = 7;
bool contains(const RectI& r, Vec2 p)
{
    return p.x>=float(r.x) && p.y>=float(r.y) && p.x<float(r.x+r.width) && p.y<float(r.y+r.height);
}
bool overlaps(const RectI& r, Vec2 a, Vec2 b)
{
    return float(r.x)<b.x && float(r.y)<b.y && float(r.x+r.width)>a.x && float(r.y+r.height)>a.y;
}
Vec2 corner(const RectI& r) { return {float(r.x),float(r.y)}; }
std::string number(float value) { return utf8(wxString::Format("%g",double(value))); }
int nearest(float value) { return int(std::lround(std::clamp(value,-1e6f,1e6f))); }
// The cell under a point of the page, or -1.
int cellAt(const SheetGrid& g, Vec2 p)
{
    if (!g.placed || !contains(g.extent(),p)) return -1;
    const int column=int(p.x-float(g.origin[0]))/(g.cell[0]+g.spacing[0]);
    const int row=int(p.y-float(g.origin[1]))/(g.cell[1]+g.spacing[1]);
    const int index=row*g.columns+column;
    return column<g.columns && row<g.rows && contains(g.cellRect(index),p) ? index : -1;
}
} // namespace

SheetPanel::SheetPanel(wxWindow* parent, Session& owner, std::shared_ptr<Document> doc,
                       std::function<void()> changed, std::function<void()> picked)
    : DesignView(parent), art_(std::make_shared<Artwork>()), owner_(owner), doc_(std::move(doc)),
      changed_(std::move(changed)), picked_(std::move(picked))
{
    auto* layout=new wxBoxSizer(wxVERTICAL);
    SetSizer(layout);
    controls();
    status_=new wxStaticText(this,wxID_ANY,"",wxDefaultPosition,wxDefaultSize,wxST_ELLIPSIZE_END);
    CanvasOptions options;
    options.mappingChanged=[this](const std::optional<CanvasMapping>& mapping) {
        if (drag_!=Drag::None) cancel();
        if (!mapping) return;
        view_.extent={float(mapping->target.width),float(mapping->target.height)};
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
    canvas_->SetName("Spritesheet canvas");
    layout->Add(canvas_,1,wxEXPAND);
    layout->Add(status_,0,wxALL | wxEXPAND,FromDIP(gap));
    bindInput();
    Bind(wxEVT_TIMER,[this](wxTimerEvent&) {
        if (suspended_) return;
        if (!canvas_->IsShownOnScreen()) { suspend(); return; }
        if (art_->ready()) canvas_->Refresh(false);
    },poll_.GetId());
    Bind(wxEVT_SHOW,&SheetPanel::onShow,this);
    sync(false);
}
SheetPanel::~SheetPanel()
{
    // As in VisualPanel: a hide message can arrive after the members are gone.
    Unbind(wxEVT_SHOW,&SheetPanel::onShow,this);
    poll_.Stop();
    *art_->stop=true;
    if (canvas_->HasCapture()) canvas_->ReleaseMouse();
    delete canvas_;
}
void SheetPanel::onShow(wxShowEvent& event)
{
    if (event.IsShown()) resume();
    else suspend();
    event.Skip();
}
void SheetPanel::resume()
{
    suspended_=false;
    refresh();
}
void SheetPanel::suspend()
{
    suspended_=true;
    cancel();
    poll_.Stop();
    suspendCanvas(*canvas_);
}
void SheetPanel::cancel()
{
    drag_=Drag::None;
    rects_.clear();
    pivot_.reset();
    grid_.reset();
    if (canvas_ && canvas_->HasCapture()) canvas_->ReleaseMouse();
    if (canvas_) canvas_->Refresh(false);
}

void SheetPanel::controls()
{
    bar_=new wxBoxSizer(wxHORIZONTAL);
    auto place=[this](wxSizer* row,wxWindow* control) {
        row->Add(control,0,wxALIGN_CENTER_VERTICAL | wxRIGHT | wxBOTTOM,FromDIP(gap/2));
    };
    auto button=[&](const char* title,const char* help,std::function<void()> action) {
        auto* b=compactButton(this,text(title),text(help));
        b->Bind(wxEVT_BUTTON,[this,action](wxCommandEvent&) { cancel(); action(); refresh(); });
        return b;
    };
    auto* fitButton=button("Fit","Fit the page, or the sprite shown on its own",[this] { fit_=true; fitView(); });
    static constexpr const char* names[]{"Select and Edit","Draw Sprite","Pan"};
    static constexpr const char* icons[]{
        "M5 3L19 11L12 13L9 20Z",
        "M3 8V4H7 M11 4H13 M17 4H21V8 M3 11V13 M3 16V20H7 M17 14V22 M13 18H21",
        "M6 13V6Q8 3 10 6V12V4Q12 1 14 4V12V6Q16 3 18 6V13V9Q22 6 22 11V16L18 22H9L2 13Q1 9 6 13Z"};
    for (std::size_t i=0;i<tools_.size();++i) {
        tools_[i]=iconToggle(this,names[i],icons[i],*fitButton);
        tools_[i]->Bind(wxEVT_TOGGLEBUTTON,[this,i](wxCommandEvent&) {
            cancel();
            tool_=Tool(i);
            if (tool_==Tool::Create && isolated_) { isolated_=false; fitView(); }
            refresh();
            canvas_->SetFocus();
        });
        place(bar_,tools_[i]);
    }
    bar_->AddSpacer(FromDIP(gap));
    place(bar_,fitButton);
    place(bar_,button("100%","One artwork pixel per rendering pixel",[this] { fit_=false; view_.zoom=1; }));
    for (auto factor : {.8f,1.25f})
        place(bar_,button(factor<1 ? "-" : "+",factor<1 ? "Zoom out" : "Zoom in",[this,factor] {
            fit_=false;
            view_.magnify(factor,view_.extent*.5f);
        }));
    bar_->AddSpacer(FromDIP(gap));
    auto toggle=[&](const char* label,const char* help,bool& state,bool refit) {
        auto* control=textToggle(this,text(label),*fitButton);
        control->SetToolTip(help);
        control->Bind(wxEVT_TOGGLEBUTTON,[this,control,&state,refit](wxCommandEvent&) {
            cancel();
            state=control->GetValue();
            if (refit) { fit_=true; fitView(); }
            refresh();
        });
        place(bar_,control);
        return control;
    };
    overlayButton_=toggle("Overlays","Show grids, sprites and pivots",overlays_,false);
    isolateButton_=toggle("Isolate","Show only the selected sprite, with its pivot",isolated_,true);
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
    choice_->SetName("Texture page");
    choice_->SetToolTip("The texture page shown below");
    choice_->SetMinSize(FromDIP(wxSize(130,-1)));
    choice_->Bind(wxEVT_CHOICE,[this](wxCommandEvent&) {
        const auto index=choice_->GetSelection();
        if (index>=0 && std::size_t(index)<sheet_.pages.size()) choose({sheet_.pages[std::size_t(index)].key});
    });
    place(second_,choice_);
    actions_=std::make_unique<ActionRow>(this,[this] { refresh(); });
    second_->Add(actions_->sizer(),1,wxEXPAND | wxBOTTOM,FromDIP(gap/2));
    GetSizer()->Add(second_,0,wxEXPAND);
    Bind(wxEVT_SIZE,[this](wxSizeEvent& event) { event.Skip(); layoutRows(); });
}
void SheetPanel::layoutRows()
{
    const int width=GetClientSize().x;
    if (!actions_ || width<=0) return;
    fitRow(*this,*bar_,*moreView_);
    actions_->fit(width-choice_->GetEffectiveMinSize().x-FromDIP(gap/2));
    second_->Layout();
}

// --- Selection and pages --------------------------------------------------------------------
std::string SheetPanel::nodeKey() const
{
    const auto key=primary();
    // An unused cell has no explorer row of its own.
    if (cellIndex(key)>=0 && !sheet_.sprite(key)) if (const auto* grid=sheet_.grid(key)) return grid->key;
    return key;
}
void SheetPanel::follow()
{
    const auto key=primary();
    std::string page;
    if (const auto* grid=sheet_.grid(key)) page=grid->page;
    else if (const auto* sprite=sheet_.sprite(key)) page=sprite->page;
    else for (const auto& p : sheet_.pages) if (p.key==key) page=p.name;
    if (key.empty() || key==sheetOrphans) page=page_;
    showPage(page);
}
void SheetPanel::showPage(const std::string& name)
{
    const auto before=page_;
    page_=sheet_.page(name) || (!name.empty() && !selected_.empty()) ? name : sheet_.pages.empty() ? "" : sheet_.pages.front().name;
    if (isolated_ || page_!=before) { fit_=true; fitView(); }
}
void SheetPanel::select(const std::string& key, bool toggle)
{
    cancel();
    const bool known=key==sheetOrphans || tree_.find(key) || sheet_.entry(key);
    if (!known) { if (!toggle) setSelection({}); }
    else if (!toggle) setSelection({key});
    else {
        // Only cells and sprites can be selected together.
        auto next=selected_;
        std::erase_if(next,[&](const auto& k) { return !sheet_.entry(k); });
        if (!sheet_.entry(key)) next={key};
        else if (!next.erase(key)) next.insert(key);
        setSelection(std::move(next));
    }
    follow();
    refresh();
}
void SheetPanel::choose(Keys keys)
{
    setSelection(std::move(keys));
    follow();
    refresh();
    picked_();
}
bool SheetPanel::selectCells(int grid)
{
    if (grid<0 || std::size_t(grid)>=sheet_.grids.size()) return false;
    Keys all;
    for (int i=0;i<int(sheet_.grids[std::size_t(grid)].names.size());++i) all.insert(cellKey(grid,i));
    choose(std::move(all));
    return true;
}
bool SheetPanel::navigateGeometry(const std::string& pointer)
{
    std::string best;
    for (const auto& row : tree_.rows)
        if ((pointer==row.key || pointer.starts_with(row.key+"/")) && row.key.size()>best.size()) best=row.key;
    // Individual pivots belong to the cell of that name.
    if (const auto* grid=sheet_.grid(best); grid && best==grid->key && pointer.starts_with(best+"/pivots/"))
        for (const auto& sprite : sheet_.sprites)
            if (sprite.grid==grid->index && pointer==best+"/pivots/"+sprite.name) best=sprite.key;
    if (best.empty()) return false;
    choose({best});
    return true;
}
void SheetPanel::setSelection(Keys keys)
{
    selected_=std::move(keys);
    chosen_.reset();
    overlayTime_=-1;
}
const std::vector<SheetSprite>& SheetPanel::chosen() const
{
    if (!chosen_) {
        chosen_.emplace();
        for (const auto& key : selected_) if (auto entry=sheet_.entry(key)) chosen_->push_back(std::move(*entry));
    }
    return *chosen_;
}
std::array<SheetPart,2> SheetPanel::pivotParts(const SheetSprite& sprite) const
{
    std::array<SheetPart,2> out{SheetPart{SheetPart::Valid,number(sprite.pivot.x)},SheetPart{SheetPart::Valid,number(sprite.pivot.y)}};
    if (sheet_.malformed.empty()) return out;
    const auto pointer=sprite.grid<0 ? sprite.key+"/pivot" : sheet_.grids.at(std::size_t(sprite.grid)).key+
        (sprite.ownPivot ? "/pivots/"+pointerToken(sprite.name) : "/pivot");
    for (std::size_t i=0;i<2;++i) if (const auto* part=sheet_.part(pointer,i)) out[i]=*part;
    return out;
}
Keys SheetPanel::pivotKeys() const
{
    Keys out;
    for (const auto& entry : chosen()) if (!entry.name.empty()) out.insert(entry.key);
    if (out.empty() && selected_.size()==1) if (const auto* grid=sheet_.grid(primary()); grid && grid->key==primary()) out={grid->key};
    return out;
}
// Array indexes and names both change under edits, undo and external changes. A selection
// follows its name first, then its place.
Keys SheetPanel::reconciled(const Sheet& next) const
{
    // The only entry with a name that is new.
    auto fresh=[](const auto& after,const auto& existed) {
        std::string only;
        int count=0;
        for (const auto& entry : after) if (!existed(entry.name)) { only=entry.key; ++count; }
        return count==1 ? only : std::string{};
    };
    std::map<int,const SheetGrid*> counterparts;
    auto match=[&](const SheetGrid& old) -> const SheetGrid* {
        const std::set<std::string_view> names(old.names.begin(),old.names.end());
        auto shares=[&](const SheetGrid& g) {
            return std::ranges::any_of(g.names,[&](const auto& name) { return !name.empty() && names.contains(name); });
        };
        const auto same=std::size_t(old.index)<next.grids.size() ? &next.grids[std::size_t(old.index)] : nullptr;
        if (same && shares(*same)) return same;
        for (const auto& g : next.grids) if (shares(g)) return &g;
        return same && next.grids.size()==sheet_.grids.size() ? same : nullptr;
    };
    auto counterpart=[&](const SheetGrid& old) {
        const auto [it,added]=counterparts.try_emplace(old.index,nullptr);
        if (added) it->second=match(old);
        return it->second;
    };
    Keys out;
    for (const auto& key : selected_) {
        if (key==sheetOrphans) continue;
        if (const auto entry=sheet_.entry(key)) {
            if (!entry->name.empty()) if (const auto* found=next.named(entry->name)) { out.insert(found->key); continue; }
            if (entry->grid<0) {
                if (selected_.size()==1) if (const auto renamed=fresh(next.sprites,[&](const auto& n) { return sheet_.named(n); }); !renamed.empty())
                    out.insert(renamed);
                continue;
            }
            const auto& old=sheet_.grids[std::size_t(entry->grid)];
            const auto* grid=counterpart(old);
            const int column=entry->cell%old.columns,row=entry->cell/old.columns;
            if (grid && column<grid->columns && row<grid->rows) out.insert(cellKey(grid->index,row*grid->columns+column));
            else if (grid && selected_.size()==1) out.insert(grid->key);
        } else if (const auto* old=sheet_.grid(key)) {
            if (const auto* grid=counterpart(*old)) out.insert(grid->key);
        } else for (const auto& page : sheet_.pages) if (page.key==key) {
            if (next.page(page.name)) out.insert(key);
            else if (const auto renamed=fresh(next.pages,[&](const auto& n) { return sheet_.page(n); }); !renamed.empty()) out.insert(renamed);
        }
    }
    return out;
}
void SheetPanel::sync(bool readOnly)
{
    readOnly_=readOnly || doc_->missing || doc_->conflict || !doc_->model.supported;
    const auto revision=sourceRevision(doc_->text);
    if (revision!=shown_ || readOnly_) cancel();
    if (revision!=shown_ || synced_!=owner_.revision()) {
        auto inputs=previewInputs(owner_,doc_->path);
        synced_=owner_.revision();
        if (revision!=shown_ || inputs!=inputs_) {
            inputs_=std::move(inputs);
            cancel();
            auto next=readSheet(owner_,doc_->path);
            auto keys=reconciled(next);
            // A page that was renamed keeps its place on screen.
            if (!next.page(page_) && sheet_.pages.size()==next.pages.size())
                for (const auto& page : next.pages) if (!sheet_.page(page.name)) { page_=page.name; break; }
            const auto before=pageSize();
            sheet_=std::move(next);
            setSelection(std::move(keys));
            tree_=sheetTree(sheet_);
            shown_=revision;
            hovered_.clear();
            hot_.reset();
            pivotHot_=false;
            follow();
            if (pageSize()!=before) { fit_=true; fitView(); }
            ++generation_;
        }
    }
    refresh();
}

// --- View -----------------------------------------------------------------------------------
float SheetPanel::dip(float value) const
{
    return value*static_cast<float>(canvas_->FromDIP(100))/100.f*static_cast<float>(canvas_->GetContentScaleFactor());
}
Vec2 SheetPanel::pageSize() const
{
    const auto* page=sheet_.page(page_);
    return page ? Vec2{float(page->size.width),float(page->size.height)} : Vec2{};
}
std::optional<SheetSprite> SheetPanel::subject() const
{
    if (!isolated_ || selected_.size()!=1) return {};
    auto entry=sheet_.entry(primary());
    return entry && entry->source && sheet_.page(entry->page) ? entry : std::nullopt;
}
void SheetPanel::fitView()
{
    if (!canvas_ || view_.extent==Vec2{}) return;
    if (const auto one=subject()) {
        // The pivot may lie outside the sprite.
        const Vec2 a=corner(*one->source),b=a+Vec2{float(one->source->width),float(one->source->height)},p=a+one->pivot;
        const Vec2 low{std::min(a.x,p.x),std::min(a.y,p.y)},high{std::max(b.x,p.x),std::max(b.y,p.y)};
        view_.fit(high-low,dip(marginPixels));
        view_.center=(low+high)*.5f;
        return;
    }
    view_.fit(pageSize(),dip(marginPixels));
}
std::optional<RectI> SheetPanel::bounds(const SheetSprite& sprite) const
{
    if (auto it=rects_.find(sprite.key); it!=rects_.end()) return it->second;
    return sprite.source;
}
std::vector<std::string> SheetPanel::pick(Vec2 point) const
{
    std::vector<std::string> out;
    if (const auto one=subject()) return contains(*one->source,point) ? std::vector{one->key} : out;
    for (auto it=sheet_.sprites.rbegin();it!=sheet_.sprites.rend();++it)
        if (it->grid<0 && it->page==page_ && it->source && contains(*it->source,point)) out.push_back(it->key);
    for (auto it=sheet_.grids.rbegin();it!=sheet_.grids.rend();++it)
        if (it->page==page_) if (const int cell=cellAt(*it,point); cell>=0) out.push_back(cellKey(it->index,cell));
    return out;
}
std::vector<SheetPanel::Handle> SheetPanel::handles() const
{
    std::vector<Handle> out;
    if (selected_.size()!=1 || !overlays_ || subject() || !canModifyEntries() || tool_!=Tool::Select) return out;
    if (const auto entry=sheet_.entry(primary())) {
        const auto r=bounds(*entry);
        if (entry->grid>=0 || !r || entry->page!=page_) return out;
        for (int y=-1;y<=1;++y) for (int x=-1;x<=1;++x) if (x || y)
            out.push_back({{float(r->x)+float(r->width)*float(x+1)*.5f,float(r->y)+float(r->height)*float(y+1)*.5f},Drag::Resize,x,y});
    } else if (const auto* selected=sheet_.grid(primary()); selected && selected->placed && selected->page==page_) {
        const auto& g=grid_ ? *grid_ : *selected;
        const auto all=g.extent(),first=g.cellRect(0);
        // Outside the last cell, so that both handles of a single cell can be reached.
        const float away=dip(10)/view_.zoom;
        out.push_back({{float(all.x+all.width)+away,float(all.y+all.height)+away},Drag::CellCount,1,1});
        out.push_back({{float(first.x+first.width),float(first.y+first.height)},Drag::CellSize,1,1});
    }
    return out;
}
std::optional<std::pair<std::string,Vec2>> SheetPanel::pivotTarget() const
{
    if (selected_.size()!=1 || !overlays_) return {};
    if (const auto entry=sheet_.entry(primary())) {
        const auto r=bounds(*entry);
        if (!r || entry->name.empty() || entry->page!=page_) return {};
        return std::pair{entry->key,corner(*r)+pivot_.value_or(entry->pivot)};
    }
    if (const auto* grid=sheet_.grid(primary()); grid && grid->placed && grid->page==page_) {
        const auto& g=grid_ ? *grid_ : *grid;
        return std::pair{grid->key,corner(g.cellRect(0))+pivot_.value_or(g.pivot)};
    }
    return {};
}

Status SheetPanel::draw(Renderer2D& r)
{
    r.clear(ink(Role::Canvas));
    if (suspended_ || !doc_->model.supported || shown_!=sourceRevision(doc_->text)) return {};
    const auto* page=sheet_.page(page_);
    // The page is a scene of one image, so the artwork cache keeps its limits and revisions.
    Scene scene;
    if (page && !page->size.isEmpty()) {
        auto& element=scene.elements.emplace_back();
        element.pointer=page->key;
        element.artwork=page->image;
    }
    bool changed=art_->reserve(scene,{},owner_.index());
    changed|=art_->prepare(r,owner_,{});
    if (changed) CallAfter([this] { changed_(); showStatus(); });
    if (art_->job.valid()) { if (!poll_.IsRunning()) poll_.Start(30); }
    else poll_.Stop();
    if (!page || page->size.isEmpty()) return {};

    const auto camera=view_.view();
    const auto one=subject();
    // Nothing outside the image is drawn, also when a sprite is defined there.
    RectI part{0,0,page->size.width,page->size.height};
    if (one) {
        const auto& s=*one->source;
        const int right=std::min(part.width,s.x+s.width),bottom=std::min(part.height,s.y+s.height);
        part={std::min(s.x,part.width),std::min(s.y,part.height),0,0};
        part.width=std::max(0,right-part.x);
        part.height=std::max(0,bottom-part.y);
    }
    const RectF area{float(part.x),float(part.y),float(part.width),float(part.height)};
    const auto a=camera.apply({area.x,area.y}),b=camera.apply({area.x+area.width,area.y+area.height});
    r.fillRect({a.x,a.y,b.x-a.x,b.y-a.y},ink(Role::Grid,.36f));
    checkerboard(r,{a.x,a.y,b.x-a.x,b.y-a.y},view_.extent,dip(14));
    const auto asset=art_->assets.find(page->image);
    if (asset!=art_->assets.end() && asset->second.texture && part.width && part.height) {
        Sprite image;
        image.texture=asset->second.texture.get();
        image.destination=area;
        image.source=area;
        image.transform=camera;
        r.drawSprite(image);
        drawn_=page->image;
    }
    wxStopWatch watch;
    if (overlays_) drawEntries(r);
    overlayTime_=watch.Time();
    return {};
}
void SheetPanel::drawEntries(Renderer2D& r)
{
    const auto camera=view_.view();
    const float zoom=view_.zoom;
    auto corners=[&](const RectI& rect) {
        const auto a=camera.apply(corner(rect));
        const auto b=camera.apply(corner(rect)+Vec2{float(rect.width),float(rect.height)});
        return std::array{a,Vec2{b.x,a.y},b,Vec2{a.x,b.y}};
    };
    auto visible=[&](const std::array<Vec2,4>& q) {
        return q[2].x>=0 && q[2].y>=0 && q[0].x<=view_.extent.x && q[0].y<=view_.extent.y;
    };
    auto frame=[&](const RectI& rect,Color c,float width=1) { if (auto q=corners(rect); visible(q)) outline(r,q,dip(width),c); };
    auto highlight=[&](const RectI& rect) {
        const auto q=corners(rect);
        if (!visible(q)) return;
        outline(r,q,dip(3),ink(Role::Canvas));
        outline(r,q,dip(1.5f),ink(Role::Selection));
    };
    auto fill=[&](const RectI& rect,Color c) { const auto q=corners(rect); if (visible(q)) r.fillRect({q[0].x,q[0].y,q[2].x-q[0].x,q[2].y-q[0].y},c); };

    // The part of the page that is on screen.
    const Vec2 low=view_.document({}),high=view_.document(view_.extent);
    if (const auto one=subject()) frame(*one->source,ink(Role::Focus,.8f));
    else {
        for (const auto& authored : sheet_.grids) {
            if (authored.page!=page_ || !authored.placed) continue;
            const bool edited=grid_ && grid_->index==authored.index;
            const auto& g=edited ? *grid_ : authored;
            // Cells of a few pixels would only cover the artwork.
            const bool cells=float(std::min(g.cell[0],g.cell[1]))*zoom>=dip(4);
            const auto range=g.cellsWithin(low,high);
            if (cells) for (int row=range.row;row<range.rowEnd;++row) for (int column=range.column;column<range.columnEnd;++column) {
                const bool named=column<authored.columns && row<authored.rows && !authored.names[std::size_t(row*authored.columns+column)].empty();
                frame(g.cellRect(row*g.columns+column),named ? ink(Role::Focus,.75f) : ink(Role::Disabled,.45f));
            }
            frame(g.extent(),ink(authored.defect.empty() ? Role::Focus : Role::Error),cells ? 1.f : 1.5f);
        }
        for (const auto& sprite : sheet_.sprites) if (sprite.page==page_) if (const auto rect=bounds(sprite)) {
            if (!sprite.defect.empty()) frame(*rect,ink(Role::Error),1.5f);
            else if (sprite.grid<0) frame(*rect,ink(Role::Warning));
        }
        if (drag_==Drag::None && !hovered_.empty()) if (const auto entry=sheet_.entry(hovered_); entry && entry->source)
            fill(*entry->source,ink(Role::Selection,.16f));
        for (const auto& entry : chosen()) if (entry.page==page_) if (const auto rect=bounds(entry)) highlight(*rect);
        if (chosen().empty()) if (const auto* grid=sheet_.grid(primary()); grid && grid->placed && grid->page==page_)
            highlight(grid_ ? grid_->extent() : grid->extent());
        if (drag_==Drag::Create) if (auto it=rects_.find(""); it!=rects_.end()) highlight(it->second);
    }
    for (const auto& h : handles()) {
        const auto p=camera.apply(h.point);
        const float s=dip(handlePixels);
        r.fillRect({p.x-s-dip(1),p.y-s-dip(1),s*2+dip(2),s*2+dip(2)},ink(Role::Canvas));
        r.fillRect({p.x-s,p.y-s,s*2,s*2},ink(h.drag==Drag::CellCount ? Role::Success : Role::Selection));
    }
    auto marker=[&](Vec2 at,bool own,bool hot) {
        const auto p=camera.apply(at);
        if (const float edge=dip(10); p.x<-edge || p.y<-edge || p.x>view_.extent.x+edge || p.y>view_.extent.y+edge) return;
        pivotMarker(r,p,dip(8),dip(1.5f),hot);
        // An individual pivot has a frame around it.
        const float s=dip(5);
        if (own) outline(r,{p+Vec2{-s,-s},p+Vec2{s,-s},p+Vec2{s,s},p+Vec2{-s,s}},dip(1),Color{1,.08f,.08f,1});
    };
    if (const auto target=pivotTarget()) {
        const auto* sprite=sheet_.sprite(target->first);
        marker(target->second,sprite && sprite->grid>=0 && (sprite->ownPivot || pivot_),pivotHot_ || drag_==Drag::Pivot);
    } else for (const auto& entry : chosen())
        if (!entry.name.empty() && entry.page==page_) if (const auto rect=bounds(entry)) marker(corner(*rect)+entry.pivot,entry.ownPivot,false);
    if (drag_==Drag::Marquee) {
        const auto a=camera.apply(start_),b=camera.apply(pointer_);
        outline(r,{a,Vec2{b.x,a.y},b,Vec2{a.x,b.y}},dip(1),ink(Role::Selection));
    }
}

wxString SheetPanel::describe(const std::string& key) const
{
    if (key==sheetOrphans) return "Grids and sprites whose page does not exist. Select one and choose its page in Properties.";
    if (const auto entry=sheet_.entry(key)) {
        wxString out=entry->name.empty() ? wxString("Unused cell") : text(entry->name);
        if (const auto r=bounds(*entry)) out+=wxString::Format("    %d, %d    %d x %d",r->x,r->y,r->width,r->height);
        if (!entry->name.empty())
            out+=text("    Pivot "+number(entry->pivot.x)+", "+number(entry->pivot.y))+
                (entry->grid<0 ? "" : entry->ownPivot ? " (own)" : " (grid)");
        return entry->defect.empty() ? out : out+"    "+text(entry->defect);
    }
    if (const auto* g=sheet_.grid(key)) {
        auto out=text(g->title());
        if (g->placed) out+=wxString::Format("    %d x %d cells of %d x %d",g->columns,g->rows,g->cell[0],g->cell[1]);
        return g->defect.empty() ? out : out+"    "+text(g->defect);
    }
    for (const auto& page : sheet_.pages) if (page.key==key) {
        auto out=text(page.name+"    "+page.image);
        if (!page.size.isEmpty()) out+=wxString::Format("    %d x %d",page.size.width,page.size.height);
        return page.defect.empty() ? out : out+"    "+text(page.defect);
    }
    return {};
}
void SheetPanel::showStatus()
{
    if (!status_) return;
    wxString out;
    if (failed_) out=text("Design unavailable. "+failure_);
    else if (!sheet_.readable) out="Repair this spritesheet in JSON.";
    else if (drag_==Drag::Pivot && pivot_) out=text("Pivot "+number(pivot_->x)+", "+number(pivot_->y));
    else if (grid_) out=wxString::Format("%d, %d    %d x %d cells of %d x %d",grid_->origin[0],grid_->origin[1],
                                         grid_->columns,grid_->rows,grid_->cell[0],grid_->cell[1]);
    else if (!rects_.empty()) {
        const auto& r=rects_.begin()->second;
        out=wxString::Format("%d, %d    %d x %d",r.x,r.y,r.width,r.height);
    } else if (sheet_.pages.empty()) out="Add a texture page to start.";
    else {
        const auto* page=sheet_.page(page_);
        const auto asset=page ? art_->assets.find(page->image) : art_->assets.end();
        if (!page) out=text("The page '"+page_+"' does not exist. Choose another page in Properties.");
        else if (page->size.isEmpty()) out="Missing or unreadable image: "+text(page->image)+". Use Replace Image or restore the file.";
        else if (art_->blockedImages.contains(page->image)) out="The image exceeds the 256 MiB preview budget. Sprites can still be edited.";
        else if (asset!=art_->assets.end() && !asset->second.error.empty()) out=text(asset->second.error);
        else if (!hovered_.empty()) out=describe(hovered_);
        else if (selected_.size()>1) out=wxString::Format("%zu selected",selected_.size());
        else if (!selected_.empty()) out=describe(primary());
        else out=sheet_.incomplete.empty() ? describe(page->key) : text(sheet_.incomplete);
    }
    if (status_->GetLabelText()!=out) status_->SetLabelText(out);
}
wxString SheetPanel::properties() const
{
    const auto info=describe(nodeKey());
    return info.empty() ? text(doc_->path) : info;
}
void SheetPanel::refresh()
{
    if (!canvas_ || !status_) return;
    for (std::size_t i=0;i<tools_.size();++i) tools_[i]->SetValue(i==std::size_t(tool_));
    tools_[std::size_t(Tool::Create)]->Enable(canModifyEntries() && pageSize()!=Vec2{});
    overlayButton_->SetValue(overlays_);
    isolateButton_->SetValue(isolated_);
    wxArrayString pages;
    int active=wxNOT_FOUND;
    for (const auto& page : sheet_.pages) {
        if (page.name==page_) active=int(pages.size());
        pages.Add(text(page.name));
    }
    if (choice_->GetStrings()!=pages) choice_->Set(pages);
    choice_->SetSelection(active);
    choice_->Enable(!pages.empty());
    if (actions_->show(commands(),[this](const Command&) {
            return wxString(readOnly_ ? "Document is read-only" : unavailableHint);
        })) layoutRows();
    showStatus();
    canvas_->Refresh(false);
}
std::vector<Problem> SheetPanel::diagnostics() const
{
    std::vector<Problem> out;
    auto add=[&](const std::string& message,const std::string& pointer,Severity severity) {
        Problem p{doc_->path,"Design: "+message,pointer};
        p.severity=severity;
        p.revision=shown_;
        out.push_back(std::move(p));
    };
    if (failed_) add(failure_,{},Severity::Warning);
    for (const auto& issue : sheet_.issues) add(issue.message,issue.key,Severity::Error);
    for (const auto& page : sheet_.pages) {
        if (art_->blockedImages.contains(page.image))
            add(page.image+" exceeds the 256 MiB preview texture budget.",page.key,Severity::Warning);
        if (auto asset=art_->assets.find(page.image); asset!=art_->assets.end() && !asset->second.error.empty())
            add(page.image+": "+asset->second.error,page.key,Severity::Warning);
    }
    return out;
}

// --- Input ----------------------------------------------------------------------------------
void SheetPanel::bindInput()
{
    if (failed_) return;
    canvas_->Bind(wxEVT_CONTEXT_MENU,[this](wxContextMenuEvent& event) {
        cancel();
        if (event.GetPosition()!=wxDefaultPosition)
            if (auto p=canvasPoint(*canvas_,canvas_->ScreenToClient(event.GetPosition()))) {
                const auto found=pick(view_.document(*p));
                const auto* grid=sheet_.grid(primary());
                const bool inside=grid && grid->key==primary() && !found.empty() && sheet_.grid(found.front())==grid;
                if (!inside && (found.empty() || !selected_.contains(found.front())))
                    choose(found.empty() ? Keys{} : Keys{found.front()});
            }
        wxMenu popup;
        menu(popup);
        PopupMenu(&popup);
        refresh();
    });
    canvas_->Bind(wxEVT_LEAVE_WINDOW,[this](wxMouseEvent& event) {
        if (drag_==Drag::None) {
            hovered_.clear();
            hot_.reset();
            pivotHot_=false;
            canvas_->SetCursor(wxNullCursor);
            showStatus();
            canvas_->Refresh(false);
        }
        event.Skip();
    });
    canvas_->Bind(wxEVT_LEFT_DOWN,&SheetPanel::down,this);
    canvas_->Bind(wxEVT_LEFT_DCLICK,&SheetPanel::down,this);
    canvas_->Bind(wxEVT_MIDDLE_DOWN,&SheetPanel::down,this);
    canvas_->Bind(wxEVT_MOTION,&SheetPanel::motion,this);
    canvas_->Bind(wxEVT_LEFT_UP,&SheetPanel::up,this);
    canvas_->Bind(wxEVT_MIDDLE_UP,&SheetPanel::up,this);
    canvas_->Bind(wxEVT_KEY_DOWN,&SheetPanel::key,this);
    canvas_->Bind(wxEVT_KILL_FOCUS,[this](wxFocusEvent& e) { cancel(); e.Skip(); });
    canvas_->Bind(wxEVT_MOUSE_CAPTURE_LOST,[this](wxMouseCaptureLostEvent&) { cancel(); refresh(); });
    canvas_->Bind(wxEVT_MOUSEWHEEL,[this](wxMouseEvent& e) {
        const auto cursor=canvasPoint(*canvas_,e.GetPosition());
        if (drag_!=Drag::None || !cursor || !wheelNavigation(e,view_,*cursor,dip(1))) return;
        fit_=false;
        refresh();
    });
    canvas_->Bind(wxEVT_MAGNIFY,[this](wxMouseEvent& e) {
        const auto cursor=canvasPoint(*canvas_,e.GetPosition());
        if (drag_!=Drag::None || !cursor) return;
        fit_=false;
        view_.magnify(std::max(.1f,1+e.GetMagnification()),*cursor);
        refresh();
    });
}
void SheetPanel::hover(wxPoint point)
{
    const auto before=std::tuple{hovered_,pivotHot_};
    hovered_.clear();
    hot_.reset();
    pivotHot_=false;
    wxStockCursor cursor=tool_==Tool::Pan ? wxCURSOR_HAND : tool_==Tool::Create ? wxCURSOR_CROSS : wxCURSOR_ARROW;
    if (const auto screen=canvasPoint(*canvas_,point)) {
        const auto camera=view_.view();
        const auto at=view_.document(*screen);
        if (tool_==Tool::Select) {
            if (const auto target=pivotTarget(); target && canModifyEntries())
                pivotHot_=length(camera.apply(target->second)-*screen)<=double(dip(grabPixels));
            // A pivot in a corner would hide the handle there. The pivot wins within its marker.
            if (!pivotHot_) {
                double best=double(dip(grabPixels));
                for (const auto& h : handles())
                    if (const double d=length(camera.apply(h.point)-*screen); d<=best) { best=d; hot_=h; }
            }
            if (pivotHot_) cursor=wxCURSOR_CROSS;
            else if (hot_) cursor=!hot_->y ? wxCURSOR_SIZEWE : !hot_->x ? wxCURSOR_SIZENS :
                hot_->x==hot_->y ? wxCURSOR_SIZENWSE : wxCURSOR_SIZENESW;
        }
        if (!pivotHot_ && !hot_ && tool_!=Tool::Pan) if (const auto found=pick(at); !found.empty()) hovered_=found.front();
    }
    canvas_->SetCursor(wxCursor(cursor));
    if (before!=std::tuple{hovered_,pivotHot_}) { showStatus(); canvas_->Refresh(false); }
}
void SheetPanel::down(wxMouseEvent& event)
{
    if (failed_ || drag_!=Drag::None || shown_!=sourceRevision(doc_->text) || view_.extent==Vec2{}) return;
    canvas_->SetFocus();
    const auto cursor=canvasPoint(*canvas_,event.GetPosition());
    if (!cursor) return;
    origin_=*cursor;
    pointer_=start_=view_.document(origin_);
    additive_=event.CmdDown();
    auto begin=[this](Drag drag) {
        drag_=drag;
        dragged_=shown_;
        canvas_->CaptureMouse();
    };
    if (event.MiddleDown() || tool_==Tool::Pan) { begin(Drag::Pan); return; }
    if (tool_==Tool::Create) {
        if (canModifyEntries() && pageSize()!=Vec2{}) begin(Drag::Create);
        return;
    }
    if (!additive_ && !event.AltDown()) {
        hover(event.GetPosition());
        if (pivotHot_) { begin(Drag::Pivot); return; }
        if (hot_) { grip_=*hot_; begin(hot_->drag); return; }
    }
    const auto found=pick(start_);
    const auto front=found.empty() ? std::string{} : found.front();
    if (event.AltDown() && found.size()>1) {
        // Alt cycles through overlapping sprites, as in rooms.
        auto it=std::ranges::find(found,primary());
        choose({it==found.end() || std::next(it)==found.end() ? found.front() : *std::next(it)});
        return;
    }
    if (additive_ && !front.empty()) {
        select(front,true);
        picked_();
        return;
    }
    // A selected grid moves as a whole. A click without movement picks the cell instead.
    const auto* grid=sheet_.grid(primary());
    if (grid && grid->key==primary() && grid->placed && grid->page==page_ && contains(grid->extent(),start_) && canModifyEntries()) {
        begin(Drag::Grid);
        return;
    }
    const auto* sprite=sheet_.sprite(front);
    const bool manual=sprite && sprite->grid<0;
    if (!front.empty() && !selected_.contains(front)) choose({front});
    begin(manual && canModifyEntries() && !subject() ? Drag::Move : Drag::Marquee);
}
void SheetPanel::motion(wxMouseEvent& event)
{
    if (drag_==Drag::None) { hover(event.GetPosition()); return; }
    const auto cursor=canvasPoint(*canvas_,event.GetPosition());
    if (!cursor || dragged_!=sourceRevision(doc_->text)) { cancel(); return; }
    if (drag_==Drag::Pan) {
        fit_=false;
        view_.pan(*cursor-origin_);
        origin_=*cursor;
    } else {
        pointer_=view_.document(*cursor);
        dragTo(pointer_,event.ShiftDown());
    }
    showStatus();
    canvas_->Refresh(false);
}
void SheetPanel::dragTo(Vec2 point, bool fine)
{
    const auto size=pageSize();
    const int width=int(size.x),height=int(size.y);
    const int dx=nearest(point.x-start_.x),dy=nearest(point.y-start_.y);
    if (drag_==Drag::Create) {
        // Every touched pixel belongs to the new sprite.
        const int left=std::clamp(int(std::floor(std::min(start_.x,point.x))),0,width);
        const int top=std::clamp(int(std::floor(std::min(start_.y,point.y))),0,height);
        const int right=std::clamp(int(std::ceil(std::max(start_.x,point.x))),0,width);
        const int bottom=std::clamp(int(std::ceil(std::max(start_.y,point.y))),0,height);
        rects_.clear();
        if (point!=start_ && right>left && bottom>top) rects_[""]={left,top,right-left,bottom-top};
    } else if (drag_==Drag::Move) {
        // The selection moves as one and stops at the edges of the page.
        rects_.clear();
        int lowX=dx,lowY=dy;
        std::vector<SheetSprite> moving;
        for (const auto& entry : chosen()) if (entry.grid<0 && entry.source && entry.page==page_) moving.push_back(entry);
        for (const auto& entry : moving) {
            const auto& r=*entry.source;
            lowX=std::max(std::min(lowX,width-r.x-r.width),-r.x);
            lowY=std::max(std::min(lowY,height-r.y-r.height),-r.y);
        }
        for (const auto& entry : moving) {
            auto r=*entry.source;
            r.x+=lowX;
            r.y+=lowY;
            rects_[entry.key]=r;
        }
    } else if (drag_==Drag::Resize) {
        const auto entry=sheet_.entry(primary());
        if (!entry || !entry->source) return;
        int left=entry->source->x,top=entry->source->y,right=left+entry->source->width,bottom=top+entry->source->height;
        if (grip_.x<0) left=std::clamp(left+dx,0,right-1);
        if (grip_.x>0) right=std::max(std::min(right+dx,width),left+1);
        if (grip_.y<0) top=std::clamp(top+dy,0,bottom-1);
        if (grip_.y>0) bottom=std::max(std::min(bottom+dy,height),top+1);
        rects_[entry->key]={left,top,right-left,bottom-top};
    } else if (drag_==Drag::Pivot) {
        // Whole pixel edges. Shift allows the middle of a pixel.
        const auto* grid=sheet_.grid(primary());
        const auto* sprite=sheet_.sprite(primary());
        const auto old=sprite ? sprite->pivot : grid ? grid->pivot : Vec2{};
        const float steps=fine ? 2.f : 1.f;
        const auto moved=old+(point-start_);
        pivot_=point==start_ ? old : Vec2{std::round(moved.x*steps)/steps,std::round(moved.y*steps)/steps};
    } else if (const auto* grid=sheet_.grid(primary()); grid && (drag_==Drag::Grid || drag_==Drag::CellSize || drag_==Drag::CellCount)) {
        auto next=*grid;
        const auto all=grid->extent();
        const std::array<int,2> page{width,height},span{all.width,all.height},delta{dx,dy},count{grid->columns,grid->rows};
        const std::array<float,2> at{point.x,point.y};
        std::array<int,2> cells=count;
        for (std::size_t i=0;i<2;++i) {
            if (drag_==Drag::Grid) next.origin[i]=std::clamp(grid->origin[i]+delta[i],0,std::max(0,page[i]-span[i]));
            else if (drag_==Drag::CellSize) {
                const int room=(page[i]-grid->origin[i]-(count[i]-1)*grid->spacing[i])/count[i];
                next.cell[i]=std::clamp(grid->cell[i]+delta[i],1,std::max(1,room));
            } else {
                const int most=fittingCells({width,height},grid->origin,grid->cell,grid->spacing)[i];
                const float pitch=float(grid->cell[i]+grid->spacing[i]);
                cells[i]=std::clamp(nearest((at[i]-float(grid->origin[i])-dip(10)/view_.zoom)/pitch),1,std::max(1,most));
            }
        }
        cells[1]=std::min(cells[1],std::max(1,int(animation::maxSpritesPerSheet)/cells[0]));
        next.columns=cells[0];
        next.rows=cells[1];
        grid_=std::move(next);
    }
}
void SheetPanel::up(wxMouseEvent& event)
{
    if (drag_==Drag::None) return;
    motion(event);
    if (drag_!=Drag::None) finish();
    hover(event.GetPosition());
}
void SheetPanel::finish()
{
    const auto drag=drag_;
    const auto rects=rects_;
    const auto pivot=pivot_;
    const auto grid=grid_;
    const auto key=primary();
    const bool still=pointer_==start_;
    cancel();
    if (drag==Drag::Pan) return;
    if (drag==Drag::Marquee || (still && drag==Drag::Grid)) {
        Keys keys=additive_ ? selected_ : Keys{};
        if (still) {
            if (const auto found=pick(pointer_); !found.empty()) keys.insert(found.front());
        } else {
            const Vec2 a{std::min(start_.x,pointer_.x),std::min(start_.y,pointer_.y)},b{std::max(start_.x,pointer_.x),std::max(start_.y,pointer_.y)};
            for (const auto& g : sheet_.grids) if (g.placed && g.page==page_) {
                const auto range=g.cellsWithin(a,b);
                for (int row=range.row;row<range.rowEnd;++row) for (int column=range.column;column<range.columnEnd;++column) {
                    const int i=row*g.columns+column;
                    if (overlaps(g.cellRect(i),a,b)) keys.insert(cellKey(g.index,i));
                }
            }
            for (const auto& s : sheet_.sprites)
                if (s.grid<0 && s.page==page_ && s.source && overlaps(*s.source,a,b)) keys.insert(s.key);
        }
        std::erase_if(keys,[&](const auto& k) { return !sheet_.entry(k); });
        choose(std::move(keys));
        return;
    }
    if (still) {
        // A click on overlapping sprites picks the front one, also within a selection.
        if (drag==Drag::Move) if (const auto found=pick(pointer_); !found.empty()) choose({found.front()});
        refresh();
        return;
    }
    if (drag==Drag::Create) { if (!rects.empty()) createSprite(rects.begin()->second); }
    else if (drag==Drag::Move || drag==Drag::Resize) {
        const bool moved=std::ranges::any_of(rects,[&](const auto& entry) {
            const auto* sprite=sheet_.sprite(entry.first);
            return !sprite || !sprite->source || *sprite->source!=entry.second;
        });
        if (moved) apply([&](SheetEdit& edit)->Status {
            for (const auto& [k,rect] : rects) if (auto done=edit.setSource(k,rect); !done) return done;
            return {};
        });
    } else if (drag==Drag::Pivot && pivot) {
        const auto* sprite=sheet_.sprite(key);
        const auto* owner=sheet_.grid(key);
        if (*pivot!=(sprite ? sprite->pivot : owner ? owner->pivot : Vec2{}))
            apply([&](SheetEdit& edit) { return edit.setPivot({key},pivot->x,pivot->y); });
    } else if (grid) {
        GridPatch patch;
        const auto& old=sheet_.grids.at(std::size_t(grid->index));
        if (grid->origin!=old.origin) patch.origin=grid->origin;
        if (grid->cell!=old.cell) patch.cell=grid->cell;
        if (grid->columns!=old.columns) patch.columns=grid->columns;
        if (grid->rows!=old.rows) patch.rows=grid->rows;
        if (patch.origin || patch.cell || patch.columns || patch.rows)
            apply([&](SheetEdit& edit)->Status {
                auto lost=edit.setGrid(old.index,patch);
                return lost ? Status{} : std::unexpected(lost.error());
            });
    }
    refresh();
}
void SheetPanel::nudge(Vec2 step)
{
    if (!canModifyEntries()) return;
    const auto keys=pivotKeys();
    if (isolated_) {
        if (keys.size()!=1) return;
        const auto* sprite=sheet_.sprite(*keys.begin());
        if (sprite) apply([&,at=sprite->pivot+step](SheetEdit& edit) { return edit.setPivot(keys,at.x,at.y); });
        return;
    }
    if (const auto* grid=sheet_.grid(primary()); grid && grid->key==primary() && grid->placed) {
        GridPatch patch;
        patch.origin=std::array{std::max(0,grid->origin[0]+int(step.x)),std::max(0,grid->origin[1]+int(step.y))};
        if (*patch.origin!=grid->origin) apply([&](SheetEdit& edit)->Status {
            auto lost=edit.setGrid(grid->index,patch);
            return lost ? Status{} : std::unexpected(lost.error());
        });
        return;
    }
    // Reuse the clamping of a drag.
    start_={};
    drag_=Drag::Move;
    dragTo(step,false);
    drag_=Drag::None;
    const auto rects=std::exchange(rects_,{});
    if (std::ranges::any_of(rects,[&](const auto& entry) { return *sheet_.sprite(entry.first)->source!=entry.second; }))
        apply([&](SheetEdit& edit)->Status {
            for (const auto& [k,rect] : rects) if (auto done=edit.setSource(k,rect); !done) return done;
            return {};
        });
}
bool SheetPanel::treeKey(int key, bool command)
{
    if (drag_!=Drag::None || selected_.empty()) return false;
    if (key==WXK_DELETE || key==WXK_BACK) { if (canModifyEntries()) removeEntries(selected_); return true; }
    if (key==WXK_F2) { if (canModifyEntries()) renameEntry(); return true; }
    if (command && key=='D') { if (canModifyEntries()) duplicateSprite(); return true; }
    return false;
}
void SheetPanel::key(wxKeyEvent& event)
{
    const auto k=event.GetKeyCode();
    if (k==WXK_ESCAPE) {
        if (drag_!=Drag::None) { cancel(); showStatus(); return; }
        if (tool_!=Tool::Select) { tool_=Tool::Select; refresh(); return; }
        // From a cell to its grid, then to the whole sheet.
        const auto* grid=sheet_.grid(primary());
        choose(grid && grid->key!=primary() ? Keys{grid->key} : Keys{});
        return;
    }
    if (drag_!=Drag::None) { event.Skip(); return; }
    if (treeKey(k,event.CmdDown())) return;
    if (event.CmdDown() || event.AltDown()) { event.Skip(); return; }
    const float by=event.ShiftDown() ? 10.f : 1.f;
    if (k==WXK_LEFT) nudge({-by,0});
    else if (k==WXK_RIGHT) nudge({by,0});
    else if (k==WXK_UP) nudge({0,-by});
    else if (k==WXK_DOWN) nudge({0,by});
    else event.Skip();
}

// --- Commands -------------------------------------------------------------------------------
void SheetPanel::warn(const std::string& message)
{
    wxMessageBox(text(message),"Spritesheet",wxOK | wxICON_WARNING,this);
}
bool SheetPanel::apply(const Change& change, std::optional<Keys> next)
{
    if (!canModifyEntries()) return false;
    SheetEdit edit(owner_,doc_);
    if (auto done=change(edit); !done) { warn(done.error().message); return false; }
    SheetResolution how;
    const auto lost=edit.removed();
    const auto uses=edit.affected(owner_);
    if (!lost.empty()) {
        std::vector<std::string> remaining;
        for (const auto& sprite : sheet_.sprites)
            if (!sprite.name.empty() && !std::ranges::binary_search(lost,sprite.name)) remaining.push_back(sprite.name);
        if (!resolveRemoval(this,lost,uses,std::move(remaining),how)) { refresh(); return false; }
    } else if (!uses.scripts.empty() && !confirmScripts(this,uses)) { refresh(); return false; }
    if (!uses.unreadable.empty() && uses.conflicts.empty()) {
        wxString files;
        for (const auto& entry : uses.unreadable) files+="\n"+text(entry.path)+(entry.pointer.empty() ? wxString() : "   "+text(entry.pointer));
        if (wxMessageBox("These resources may use this spritesheet, but contain errors that hide which sprites they use:"+files+
                "\n\nContinue without checking them? They are not changed.","Spritesheet",wxYES_NO | wxNO_DEFAULT | wxICON_WARNING,this)!=wxYES) return false;
        how.ignoreUnreadable=true;
    }
    if (auto done=edit.commit(owner_,how); !done) { warn(done.error().message); refresh(); return false; }
    owner_.validate();
    sync(readOnly_);
    if (next) {
        std::erase_if(*next,[&](const auto& key) { return !tree_.find(key) && !sheet_.entry(key); });
        setSelection(std::move(*next));
        follow();
        refresh();
    }
    ++generation_;
    changed_();
    picked_();
    return true;
}
void SheetPanel::addPage(std::string image)
{
    if (!canModifyEntries()) return;
    if (image.empty()) {
        const auto images=owner_.choices(Kind::Image);
        if (images.empty()) { warn("This project has no images yet. Import a PNG in File Explorer first."); return; }
        const auto chosenImage=pickResource(this,images,"Add Texture Page");
        if (!chosenImage) return;
        image=*chosenImage;
    }
    auto name=pageNameFor(image);
    for (int i=2;sheet_.page(name);++i) name=pageNameFor(image)+"_"+std::to_string(i);
    const auto answer=utf8(wxGetTextFromUser("Page name","Add Texture Page",text(name),this));
    if (!answer.empty()) createPage(answer,image);
}
bool SheetPanel::createPage(const std::string& name, const std::string& image)
{
    return apply([&](SheetEdit& edit) { return edit.addPage(name,image); },Keys{std::string(sheetPages)+"/"+name});
}
void SheetPanel::renameEntry()
{
    const auto key=primary();
    const auto entry=sheet_.entry(key);
    const auto* page=sheet_.page(page_);
    const bool isPage=page && page->key==key;
    if (selected_.size()!=1 || (!entry && !isPage)) return;
    const auto old=entry ? entry->name : page->name;
    const auto next=utf8(wxGetTextFromUser(isPage ? "Page name" : "Sprite name",isPage ? "Rename Page" : "Rename Sprite",text(old),this));
    if (!next.empty() && next!=old) rename(key,next);
}
bool SheetPanel::rename(const std::string& key, const std::string& next)
{
    const auto entry=sheet_.entry(key);
    if (!entry) {
        for (const auto& page : sheet_.pages) if (page.key==key)
            return apply([&](SheetEdit& edit) { return edit.renamePage(page.name,next); },Keys{std::string(sheetPages)+"/"+next});
        return false;
    }
    const auto target=entry->grid<0 ? std::string(sheetSprites)+"/"+next : key;
    return apply([&](SheetEdit& edit) {
        return entry->name.empty() ? edit.nameCells(entry->grid,{{entry->cell,next}}) : edit.renameSprite(key,next);
    },Keys{target});
}
void SheetPanel::duplicateSprite()
{
    const auto* sprite=sheet_.sprite(primary());
    if (!sprite || selected_.size()!=1 || sprite->grid>=0) return;
    const auto name=freeSpriteName(sheet_,sprite->name);
    apply([&](SheetEdit& edit) { return edit.duplicateSprite(sprite->name,name); },Keys{std::string(sheetSprites)+"/"+name});
}
void SheetPanel::createSprite(RectI source)
{
    const auto name=freeSpriteName(sheet_,"sprite");
    apply([&](SheetEdit& edit) { return edit.addSprite(name,page_,source,{}); },Keys{std::string(sheetSprites)+"/"+name});
}
void SheetPanel::removeEntries(const Keys& keys)
{
    auto wanted=keys;
    // An unused cell holds nothing that can be removed.
    std::erase_if(wanted,[&](const auto& key) {
        const auto entry=sheet_.entry(key);
        return key==sheetOrphans || (entry && entry->name.empty());
    });
    if (wanted.empty()) return;
    // Cells stay selected as unused cells. Anything else gives way to its page.
    const bool cells=std::ranges::all_of(wanted,[](const auto& key) { return cellIndex(key)>=0; });
    Keys next=cells ? keys : Keys{};
    if (!cells) if (const auto* page=sheet_.page(page_); page && !wanted.contains(page->key)) next={page->key};
    apply([&](SheetEdit& edit) { return edit.remove(wanted); },next);
}
void SheetPanel::addGrid()
{
    const auto* page=sheet_.page(page_);
    if (!canModifyEntries() || !page) return;
    GridPatch initial;
    if (const auto* grid=sheet_.grid(primary()); grid && grid->placed) initial.cell=grid->cell;
    const auto wanted=askGrid(this,page->size,initial);
    if (!wanted) return;
    const auto& cell=*wanted->shape.cell;
    createGrid(wanted->shape,{float(cell[0])*wanted->pivotFraction.x,float(cell[1])*wanted->pivotFraction.y});
}
bool SheetPanel::createGrid(const GridPatch& shape, Vec2 pivot)
{
    return apply([&](SheetEdit& edit)->Status {
        auto key=edit.addGrid(page_,shape,pivot);
        return key ? Status{} : std::unexpected(key.error());
    },Keys{std::string(sheetGrids)+"/"+std::to_string(sheet_.grids.size())});
}
void SheetPanel::nameCells(int index)
{
    if (!canModifyEntries() || index<0 || std::size_t(index)>=sheet_.grids.size()) return;
    const auto& grid=sheet_.grids[std::size_t(index)];
    std::set<int> cells;
    for (const auto& key : selected_) if (cellIndex(key)>=0 && sheet_.grid(key)==&grid) cells.insert(cellIndex(key));
    if (cells.empty()) for (int i=0;i<int(grid.names.size());++i) cells.insert(i);
    if (const auto names=askNames(this,sheet_,index,cells))
        apply([&](SheetEdit& edit) { return edit.nameCells(index,*names); });
}
Commands SheetPanel::commands()
{
    Commands out;
    const bool writable=canModifyEntries();
    const auto& entries=chosen();
    const auto key=primary();
    const auto* active=sheet_.page(page_);
    const SheetPage* page=nullptr;
    for (const auto& p : sheet_.pages) if (p.key==key) page=&p;
    const auto* grid=sheet_.grid(key);
    auto add=[&](const wxString& label,const wxString& section,std::function<void()> run,bool enabled=true) {
        out.push_back({label,std::move(run),enabled && writable,section});
    };
    // A command reads the selection when it runs.
    auto presets=[&](bool enabled) {
        for (const auto& [label,fraction] : {std::pair{"Pivot Top Left",Vec2{0,0}},std::pair{"Pivot Centre",Vec2{.5f,.5f}},
                                             std::pair{"Pivot Bottom Centre",Vec2{.5f,1}}})
            add(label,"pivot",[this,at=fraction] { apply([&](SheetEdit& edit) { return edit.presetPivot(pivotKeys(),at); }); },enabled);
    };
    if (!entries.empty()) {
        const bool single=entries.size()==1;
        const bool cells=std::ranges::all_of(entries,[](const auto& e) { return e.grid>=0; });
        const bool named=std::ranges::any_of(entries,[](const auto& e) { return !e.name.empty(); });
        const bool oneGrid=cells && std::ranges::all_of(entries,[&](const auto& e) { return e.grid==entries.front().grid; });
        if (single) add(entries.front().name.empty() ? "Name..." : "Rename...","entry",[this] { renameEntry(); });
        if (oneGrid && !single) add("Name Cells...","entry",[this,index=entries.front().grid] { nameCells(index); });
        if (single && !cells) {
            add("Duplicate","entry",[this] { duplicateSprite(); });
            add("Move to Page...","entry",[this,k=key] { moveToPage(k); },sheet_.pages.size()>1);
        }
        add(cells ? "Mark Unused" : "Remove...","entry",[this] { removeEntries(selected_); },named);
        presets(named);
        const bool own=std::ranges::any_of(entries,[](const auto& e) { return e.ownPivot; });
        if (own) add("Reset Pivot","pivot",[this] { resetPivots(); });
        if (oneGrid) out.push_back({"Select Grid",[this,k=grid->key] { choose({k}); },true,"view"});
        return out;
    }
    if (grid) {
        add("Name Cells...","entry",[this,index=grid->index] { nameCells(index); },grid->placed);
        add("Move to Page...","entry",[this,k=key] { moveToPage(k); },sheet_.pages.size()>1);
        add("Remove Grid...","entry",[this,k=key] { removeEntries({k}); });
        presets(true);
        if (!grid->strayPivots.empty())
            add("Remove Stray Pivots","pivot",[this,index=grid->index] { apply([&](SheetEdit& edit) { return edit.dropStrayPivots(index); }); });
        out.push_back({"Select Cells",[this,index=grid->index] { selectCells(index); },grid->placed,"view"});
        return out;
    }
    add("Add Page...","page",[this] { addPage(); });
    add("Add Grid...","page",[this] { addGrid(); },active && !active->size.isEmpty());
    if (page) {
        add("Rename...","entry",[this] { renameEntry(); });
        add("Replace Image...","entry",[this,name=page->name] {
            if (const auto image=pickResource(this,owner_.choices(Kind::Image),"Replace Image")) replaceImage(name,*image);
        });
        out.push_back({"Open Image",[this,image=page->image] { if (openAsset) openAsset(image); },owner_.index().contains(page->image),"entry"});
        add("Remove Page...","entry",[this,k=key] { removeEntries({k}); });
    }
    return out;
}
bool SheetPanel::replaceImage(const std::string& page, const std::string& image)
{
    // Sprites that do not fit the new image are kept and reported, so they can be repaired.
    return apply([&](SheetEdit& edit) { return edit.setImage(page,image); });
}
void SheetPanel::resetPivots()
{
    Keys cells;
    for (const auto& entry : chosen()) if (entry.ownPivot) cells.insert(entry.key);
    if (!cells.empty()) apply([&](SheetEdit& edit) { return edit.resetPivot(cells); });
}
void SheetPanel::moveToPage(const std::string& key)
{
    std::string from;
    if (const auto* grid=sheet_.grid(key)) from=grid->page;
    else if (const auto* sprite=sheet_.sprite(key)) from=sprite->page;
    wxArrayString names;
    for (const auto& page : sheet_.pages) if (page.name!=from) names.Add(text(page.name));
    const auto name=utf8(wxGetSingleChoice("Page","Move to Page",names,this));
    if (!name.empty()) apply([&](SheetEdit& edit) { return edit.setPage(key,name); });
}
void SheetPanel::menu(wxMenu& target, std::string)
{
    wxString section;
    for (const auto& command : commands()) {
        if (!section.empty() && section!=command.section) target.AppendSeparator();
        section=command.section;
        command.append(target);
    }
}
bool SheetPanel::drop(const std::string& path, wxPoint screen, std::uint64_t revision)
{
    const auto client=canvas_->ScreenToClient(screen);
    if (!canvas_->IsShownOnScreen() || !canvas_->GetClientRect().Contains(client)) return false;
    if (!canModifyEntries() || revision!=owner_.revision() || classify(path)!=Kind::Image)
        warn(classify(path)==Kind::Image ? "Drop unavailable. Refresh the project and try again." : "Drop a PNG image to add it as a texture page.");
    else addPage(path);
    return true;
}

// --- Properties -----------------------------------------------------------------------------
DesignView::ChangeField SheetPanel::inspect(wxPropertyGrid& grid)
{
    Inspector form{grid,{},{}};
    auto fixed=[&](const char* key,const wxString& label,const wxString& value) {
        grid.SetPropertyReadOnly(grid.Append(new wxStringProperty(label,key,value)));
    };
    auto problem=[&](const std::string& message) { if (!message.empty()) fixed("problem","Problem",text(message)); };
    auto pages=[&] {
        Options out;
        for (const auto& page : sheet_.pages) out.push_back(page.name);
        return out;
    };
    // A value that is missing or wrong is shown as it is written, next to the values that are fine.
    auto field=[&](const char* name,const wxString& label,const SheetPart& part,bool mixed=false) {
        form.defaults[name]="Missing";
        form.input(name,label,mixed ? "" : part.text,true,mixed);
    };
    auto written=[&](const std::string& pointer,std::size_t i,const std::string& value) {
        const auto* part=sheet_.part(pointer,i);
        return part ? *part : SheetPart{SheetPart::Valid,value};
    };
    auto presets=[&] {
        form.defaults["preset"]="Choose...";
        form.choice("preset","Pivot preset",{"Top left","Centre","Bottom centre"});
    };
    const auto& entries=chosen();
    const auto key=primary();
    if (key==sheetOrphans) return {};
    if (selected_.empty()) {
        form.heading("Spritesheet");
        std::size_t cells=std::size_t(std::ranges::count_if(sheet_.sprites,[](const auto& s) { return s.grid>=0; }));
        fixed("pages","Pages",wxString::Format("%zu",sheet_.pages.size()));
        fixed("grids","Grids",wxString::Format("%zu, with %zu named cells",sheet_.grids.size(),cells));
        fixed("sprites","Manual sprites",wxString::Format("%zu",sheet_.sprites.size()-cells));
        if (!sheet_.incomplete.empty()) fixed("incomplete","Unfinished",text(sheet_.incomplete));
        if (!sheet_.issues.empty()) problem(sheet_.issues.front().message);
        // Nothing to change here, but the read-only fields still belong to this view.
        return [](const std::string&,const wxVariant&) {};
    }
    if (!entries.empty()) {
        const auto& first=entries.front();
        const bool single=entries.size()==1;
        const bool cells=std::ranges::all_of(entries,[](const auto& e) { return e.grid>=0; });
        const bool named=std::ranges::any_of(entries,[](const auto& e) { return !e.name.empty(); });
        form.heading(single ? wxString(first.grid>=0 ? "Grid sprite" : "Sprite") : wxString::Format("%zu sprites",entries.size()));
        if (single) {
            form.defaults["name"]="Unused cell";
            form.input("name","Name",first.name);
            if (first.grid<0) form.choice("page","Page",pages(),first.page);
            else fixed("grid","Grid",text(sheet_.grids.at(std::size_t(first.grid)).title()));
            problem(first.defect);
            form.heading("Source rectangle");
            const auto r=first.source.value_or(RectI{});
            std::size_t i=0;
            for (const auto& [name,label,value] : {std::tuple{"x","X",r.x},std::tuple{"y","Y",r.y},std::tuple{"w","Width",r.width},std::tuple{"h","Height",r.height}}) {
                if (first.grid<0) field(name,label,written(first.key+"/source",i++,std::to_string(value)));
                else fixed(name,label,first.source ? wxString::Format("%d",value) : wxString("Repair the grid"));
            }
        }
        if (named) {
            form.heading("Pivot");
            const SheetSprite* shared=nullptr;
            std::array<SheetPart,2> parts;
            bool mixedX=false,mixedY=false,anyOwn=false,anyShared=false;
            for (const auto& e : entries) if (!e.name.empty()) {
                if (!shared) { shared=&e; parts=pivotParts(e); }
                else if (sheet_.malformed.empty()) { mixedX|=shared->pivot.x!=e.pivot.x; mixedY|=shared->pivot.y!=e.pivot.y; }
                else { const auto other=pivotParts(e); mixedX|=parts[0]!=other[0]; mixedY|=parts[1]!=other[1]; }
                (e.ownPivot ? anyOwn : anyShared)=true;
            }
            if (cells) form.choice("source","Used pivot",{"Grid default","Individual"},anyOwn && anyShared ? "" : anyOwn ? "Individual" : "Grid default",anyOwn && anyShared);
            field("px","Pivot X",parts[0],mixedX);
            field("py","Pivot Y",parts[1],mixedY);
            presets();
        }
    } else if (const auto* g=sheet_.grid(key)) {
        form.heading("Grid");
        form.choice("page","Page",pages(),g->page);
        const auto used=std::ranges::count_if(g->names,[](const auto& n) { return !n.empty(); });
        fixed("used","Named cells",wxString::Format("%d of %zu",int(used),g->names.size()));
        problem(g->defect);
        form.heading("Cells");
        using Cell=std::tuple<const char*,const char*,const char*,std::size_t,int>;
        for (const auto& [name,label,value,i,n] : {Cell{"ox","Origin X","/origin",0,g->origin[0]},Cell{"oy","Origin Y","/origin",1,g->origin[1]},
                Cell{"cw","Cell width","/cell_size",0,g->cell[0]},Cell{"ch","Cell height","/cell_size",1,g->cell[1]},
                Cell{"columns","Columns","/columns",0,g->columns},Cell{"rows","Rows","/rows",0,g->rows},
                Cell{"sx","Spacing X","/spacing",0,g->spacing[0]},Cell{"sy","Spacing Y","/spacing",1,g->spacing[1]}})
            field(name,label,written(g->key+value,i,std::to_string(n)));
        form.heading("Default pivot");
        field("px","Pivot X",written(g->key+"/pivot",0,number(g->pivot.x)));
        field("py","Pivot Y",written(g->key+"/pivot",1,number(g->pivot.y)));
        presets();
    } else for (const auto& page : sheet_.pages) if (page.key==key) {
        form.heading("Texture page");
        form.input("name","Name",page.name);
        form.choice("image","Image",owner_.choices(Kind::Image),page.image);
        fixed("size","Dimensions",page.size.isEmpty() ? wxString("Unavailable") : wxString::Format("%d x %d",page.size.width,page.size.height));
        problem(page.defect);
    }
    return [this,readers=std::move(form.readers),key](const std::string& name,const wxVariant& value) {
        const auto reader=readers.find(name);
        if (reader==readers.end()) return;
        change(key,name,reader->second(value));
    };
}
void SheetPanel::change(const std::string& key, const std::string& name, const Json& value)
{
    if (value.is_discarded()) { warn("Enter a finite number."); return; }
    const auto word=value.is_string() ? value.get<std::string>() : std::string{};
    const auto entry=sheet_.entry(key);
    if (name=="name") {
        if (entry && value.is_null() && entry->grid>=0) removeEntries({key});
        else if (!word.empty()) rename(key,word);
        else warn("Enter a name.");
    } else if (name=="page") {
        if (!word.empty()) apply([&](SheetEdit& edit) { return edit.setPage(key,word); });
    } else if (name=="image") {
        for (const auto& page : sheet_.pages) if (page.key==key && !word.empty()) { replaceImage(page.name,word); break; }
    } else if (name=="preset") {
        const Vec2 at=word=="Centre" ? Vec2{.5f,.5f} : word=="Bottom centre" ? Vec2{.5f,1} : Vec2{};
        if (!word.empty()) apply([&](SheetEdit& edit) { return edit.presetPivot(pivotKeys(),at); });
    } else if (name=="source") {
        if (word=="Individual") apply([&](SheetEdit& edit)->Status {
            for (const auto& e : chosen()) if (!e.name.empty() && !e.ownPivot) {
                if (sheet_.part(sheet_.grids.at(std::size_t(e.grid)).key+"/pivot",0))
                    return schuimm::makeError(schuimm::ErrorCode::InvalidArgument,"Repair the grid's default pivot first.");
                if (auto done=edit.setPivot({e.key},e.pivot.x,e.pivot.y); !done) return done;
            }
            return {};
        });
        else resetPivots();
    } else if (name=="px" || name=="py") {
        const float number=value.is_null() ? 0.f : float(value.get<double>());
        apply([&](SheetEdit& edit) {
            return name=="px" ? edit.setPivot(pivotKeys(),number,{}) : edit.setPivot(pivotKeys(),{},number);
        });
    } else {
        const double n=value.is_number() ? value.get<double>() : -1;
        if (n<0 || n>Image::maxDimension || n!=std::floor(n)) { warn("Enter a whole number of pixels."); return; }
        const int whole=int(n);
        if (name=="columns" || name=="rows") {
            const auto* grid=sheet_.grid(key);
            if (!grid) return;
            GridPatch patch;
            (name=="columns" ? patch.columns : patch.rows)=whole;
            apply([&](SheetEdit& edit)->Status {
                auto lost=edit.setGrid(grid->index,patch);
                return lost ? Status{} : std::unexpected(lost.error());
            });
            return;
        }
        // Only the edited value changes. The values next to it may still need their own repair.
        static const std::map<std::string,std::pair<const char*,std::size_t>> places{{"x",{"source",0}},{"y",{"source",1}},
            {"w",{"source",2}},{"h",{"source",3}},{"ox",{"origin",0}},{"oy",{"origin",1}},{"cw",{"cell_size",0}},{"ch",{"cell_size",1}},
            {"sx",{"spacing",0}},{"sy",{"spacing",1}}};
        if (const auto at=places.find(name); at!=places.end())
            apply([&](SheetEdit& edit) { return edit.setComponent(key,at->second.first,at->second.second,whole); });
    }
}
} // namespace kit
