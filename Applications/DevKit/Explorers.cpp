#include "ResourceDesk.h"
#include "Editor/Animations.h"
#include "Platform/FileSystem/Path.h"

#include <wx/artprov.h>
#include <wx/dnd.h>
#include <wx/dcbuffer.h>
#include <wx/imaglist.h>
#ifdef __WXGTK3__
#include <glib-object.h>
#endif
#include <algorithm>
#include <array>
#include <utility>

namespace kit {
using namespace schuimm;
using namespace schuimm::editor;
namespace {
constexpr std::array categories{Kind::Game, Kind::Room, Kind::Actor, Kind::Item, Kind::Interface, Kind::Script,
    Kind::Sheet, Kind::Animation, Kind::Rig, Kind::Clip, Kind::Font, Kind::Audio, Kind::Image};

std::string heading(Kind kind)
{
    return kind == Kind::Image ? "Cursors" : category(kind);
}

std::string logicalName(const std::string& file, Kind kind, const Analysis& model)
{
    if (!model.id.empty()) return model.id;
    auto leaf = path::fileName(file);
    if (kind < Kind::Script && leaf.size() > suffix(kind).size()) leaf.resize(leaf.size() - suffix(kind).size());
    return leaf;
}

struct Drop final : wxFileDropTarget {
    std::function<bool(const wxArrayString&)> import;
    bool OnDropFiles(wxCoord, wxCoord, const wxArrayString& names) override { return import(names); }
};

constexpr int flagsWidth = 46;

// A single-selection wxGenericTreeCtrl selects its root during idle processing
// whenever it has no selection. An unmatched row in the other explorer must
// leave this tree empty. Still allow explicit mouse and keyboard root selection.
class ExplorerTree final : public wxTreeCtrl {
public:
    using wxTreeCtrl::wxTreeCtrl;

    // Leave room to scroll the end of long names clear of the fixed columns.
#ifdef __WXMSW__
    // The native tree sizes its horizontal range from the item labels.
    wxString displayLabel(const wxString& label) const
    {
        if (!HasFlag(wxTR_HIDE_ROOT)) return label;
        const int space = std::max(1,GetTextExtent(" ").x);
        return label + wxString(' ',static_cast<std::size_t>((FromDIP(flagsWidth)+space-1)/space));
    }

    wxString GetItemText(const wxTreeItemId& item) const override
    {
        auto label = wxTreeCtrl::GetItemText(item);
        if (HasFlag(wxTR_HIDE_ROOT)) label.Trim();
        return label;
    }

    void SetItemText(const wxTreeItemId& item, const wxString& label) override
    {
        wxTreeCtrl::SetItemText(item,displayLabel(label));
    }
#else
    void SetScrollbars(int dx, int dy, int nx, int ny, int x = 0, int y = 0, bool quiet = false) override
    {
        if (dx > 0 && HasFlag(wxTR_HIDE_ROOT)) nx += (FromDIP(flagsWidth)+dx-1)/dx;
        wxTreeCtrl::SetScrollbars(dx,dy,nx,ny,x,y,quiet);
    }
#endif

    void OnInternalIdle() override
    {
        idle_ = true;
        wxTreeCtrl::OnInternalIdle();
        idle_ = false;
    }

    void SelectItem(const wxTreeItemId& item, bool select = true) override
    {
        if (idle_ && select && item == GetRootItem()) return;
        wxTreeCtrl::SelectItem(item, select);
    }

private:
    bool idle_ = false;
};

wxImageList* images(wxWindow& owner)
{
    const int unit = owner.FromDIP(16);
    auto* list = new wxImageList(unit, unit, true);
    for (const auto& art : {wxART_FOLDER, wxART_NORMAL_FILE})
        list->Add(wxArtProvider::GetBitmap(art, wxART_OTHER, wxSize(unit, unit)));
    return list;
}

std::string describeEntry(const Session& session, const std::string& name, const Entry& entry, bool declaration)
{
    std::string result = "Game definition";
    if (declaration) result = "Declared in game";
    else if (entry.registered) result = "Registered";
    else if (name != session.project().game) result = entry.reachable ? "Referenced dependency" : "Unused";
    const auto doc = session.documents().find(name);
    const auto severity = session.severity(name);
    if (severity == Severity::Error || (doc != session.documents().end() && (doc->second->missing || doc->second->conflict)))
        result += " · Error";
    else if (severity == Severity::Warning) result += " · Warning";
    if (doc != session.documents().end() && doc->second->modified()) result += " · Unsaved";
    return result;
}
} // namespace

struct ResourceDesk::Row final : wxTreeItemData {
    Target target;
    std::string tip;
    Row(Target key, std::string tooltip) : target(std::move(key)), tip(std::move(tooltip)) {}
};

void ResourceDesk::applySplit()
{
    const int height = split_->GetClientSize().y - split_->GetSashSize();
    split_->SetSashGravity(prefs_.explorerPercent / 100.0);
    if (height > 0) split_->SetSashPosition(height * prefs_.explorerPercent / 100);
}

void ResourceDesk::createExplorers()
{
    split_ = new wxSplitterWindow(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxSP_LIVE_UPDATE | wxSP_3DSASH);
    split_->SetMinimumPaneSize(FromDIP(90));
    auto* top = createSection(project_);
    auto* bottom = createSection(files_);
    split_->SplitHorizontally(top, bottom);
    split_->Bind(wxEVT_SPLITTER_SASH_POS_CHANGED, [this](wxSplitterEvent& event) {
        const int height = split_->GetClientSize().y - split_->GetSashSize();
        if (height > 0) {
            prefs_.explorerPercent = std::clamp((100 * event.GetSashPosition() + height / 2) / height, 1, 99);
            split_->SetSashGravity(prefs_.explorerPercent / 100.0);
        }
        event.Skip();
    });
    split_->Bind(wxEVT_SPLITTER_DOUBLECLICKED, [this](wxSplitterEvent& event) {
        event.Veto();
        prefs_.explorerPercent = 50;
        applySplit();
    });
    auto* layout = new wxBoxSizer(wxVERTICAL);
    layout->Add(split_, 1, wxEXPAND);
    SetSizer(layout);
    auto* drop = new Drop;
    drop->import = [this](const wxArrayString& paths) {
        if (!session_ || busy_ || build_->locked()) return false;
        choose(files_, files_.tree->GetSelection());
        importFiles(paths);
        return true;
    };
    files_.tree->SetDropTarget(drop);
    auto markCategory = [this](bool show) {
        if (!session_ || dragged_.empty()) return;
        const auto group = dropGroup(dragged_);
        const auto it = project_.rows.find({{}, {}, group});
        if (group == Kind::Other || it == project_.rows.end()) return;
        if (show) project_.tree->EnsureVisible(it->second);
        project_.tree->SetItemDropHighlight(it->second, show);
    };
    files_.tree->Bind(wxEVT_MOUSE_CAPTURE_LOST, [markCategory](wxMouseCaptureLostEvent& e) {
        markCategory(false);
        e.Skip();
    });
    project_.tree->Bind(wxEVT_TREE_BEGIN_DRAG,[this](wxTreeEvent& e) {
        dragged_.clear();
        draggedRow_.clear();
        if (!session_ || busy_ || build_->locked() || !e.GetItem().IsOk()) return;
        auto* row = static_cast<Row*>(project_.tree->GetItemData(e.GetItem()));
        if (!row || row->target.path.empty()) return;
        if (!row->target.property.empty()) {
            auto* page = active();
            if (!page || !page->designing() || page->doc->path != row->target.path ||
                roomRevisions_[row->target.path] != sourceRevision(page->doc->text) || !page->visual->carries(row->target.property)) return;
            draggedRow_ = row->target.property;
        }
        dragged_ = row->target.path;
        dragRevision_ = session_->revision();
        e.Allow();
    });
    project_.tree->Bind(wxEVT_TREE_END_DRAG,[this](wxTreeEvent& e) {
        auto file = std::exchange(dragged_,{});
        const auto part = std::exchange(draggedRow_,{});
        auto* page = active();
        if (!part.empty()) {
            auto* row = e.GetItem().IsOk() ? static_cast<Row*>(project_.tree->GetItemData(e.GetItem())) : nullptr;
            if (!session_ || busy_ || build_->locked() || !page || !page->designing() || page->doc->path != file ||
                !row || row->target.path != file || row->target.property.empty() || dragRevision_ != session_->revision()) return;
            page->visual->carry(part,std::string(row->target.property)); // The rows are made again.
            return;
        }
        if (session_ && !busy_ && !build_->locked() && !file.empty() && page && page->designing())
            page->visual->drop(file,project_.tree->ClientToScreen(e.GetPoint()),dragRevision_);
    });
    files_.tree->Bind(wxEVT_TREE_BEGIN_DRAG, [this, markCategory](wxTreeEvent& e) {
        dragged_.clear();
        if (!session_ || busy_ || build_->locked() || !e.GetItem().IsOk()) return;
        auto* item = static_cast<Row*>(files_.tree->GetItemData(e.GetItem()));
        if (item && !within(session_->project().game, item->target.path)) {
            dragged_ = item->target.path;
            dragRevision_ = session_->revision();
            markCategory(true);
            e.Allow();
        }
    });
    files_.tree->Bind(wxEVT_TREE_END_DRAG, [this, markCategory](wxTreeEvent& e) {
        markCategory(false);
        const auto file = std::exchange(dragged_, {});
        if (!session_ || busy_ || build_->locked() || !session_->index().contains(file)) return;
        if (auto* page = active(); page && page->designing() &&
            page->visual->drop(file,files_.tree->ClientToScreen(e.GetPoint()),dragRevision_)) return;
        // The source tree captures the mouse. Outside it GetItem() is invalid,
        // but the release point is still in the source tree's client coordinates.
        const auto point = project_.tree->ScreenToClient(files_.tree->ClientToScreen(e.GetPoint()));
        if (project_.tree->GetClientRect().Contains(point)) {
            const auto item = project_.tree->HitTest(point);
            if (!item.IsOk()) return;
            auto* row = static_cast<Row*>(project_.tree->GetItemData(item));
            if (row && row->target.group != Kind::Other) dropResource(file, row->target.group);
            return;
        }
        if (!files_.tree->GetClientRect().Contains(e.GetPoint()) || !e.GetItem().IsOk()) return;
        auto* item = static_cast<Row*>(files_.tree->GetItemData(e.GetItem()));
        if (item && session_->index().at(item->target.path).kind != Kind::Folder) return;
        const auto dest = (item ? item->target.path + "/" : "") + path::fileName(file);
        if (dest != file && !within(dest, file)) moveFile(file, dest);
    });
    updateTree();
}

ResourceDesk::Kind ResourceDesk::dropGroup(const std::string& file) const
{
    const auto it = session_->index().find(file);
    if (it == session_->index().end()) return Kind::Other;
    const auto kind = it->second.kind;
    if (kind == Kind::Animation) return Kind::Image; // Cursors
    if (kind == Kind::Image || kind == Kind::Font || kind == Kind::Audio) return kind;
    if (!it->second.registered && !registration(kind).empty()) return kind;
    return Kind::Other;
}

ResourceDesk::~ResourceDesk()
{
    // Removing all native tree items during MSW teardown can notify a
    // selection change after the sibling document notebook is gone.
    for (auto* side : {&project_, &files_})
        side->tree->Unbind(wxEVT_TREE_SEL_CHANGED,&ResourceDesk::treeSelection,this);
}

void ResourceDesk::treeSelection(wxTreeEvent& event)
{
    if (!updating_) choose(event.GetEventObject() == project_.tree ? project_ : files_, event.GetItem());
}

void ResourceDesk::flagRows(wxDC* dc, wxPoint point, bool click)
{
    auto* tree = project_.tree;
    if (updating_ || !session_ || !tree->GetRootItem().IsOk()) return;
    const auto size = flags_->GetClientSize();
    const int column = size.x / 2;
    const int r = FromDIP(6);
    const auto ink = flags_->GetForegroundColour();
    const auto origin = flags_->ScreenToClient(tree->ClientToScreen(wxPoint(0,0)));
    for (auto item = tree->GetFirstVisibleItem(); item.IsOk(); item = tree->GetNextVisible(item)) {
        wxRect rect;
        if (!tree->GetBoundingRect(item,rect,true)) continue;
        rect.Offset(origin);
        if (rect.y >= size.y) break;
        if (!dc && (point.y < rect.y || point.y >= rect.y+rect.height)) continue;
        auto* row = static_cast<Row*>(tree->GetItemData(item));
        if (!row) continue;
        const auto& key = row->target.property;
        const auto group = key.starts_with(visual::walks) ? visual::walks : key.substr(0,key.find('/',1));
        if (group != "/layers" && group != "/actors" && group != "/objects" &&
            group != visual::regions && group != visual::walks && group != visual::rigNodes) continue;
        if (key == group && !tree->ItemHasChildren(item)) continue;
        if (key!=group && key.find('/',group.size()+1)!=std::string::npos) continue;
        DesignView* visual = nullptr;
        for (std::size_t i = 0; i < book_->GetPageCount(); ++i) {
            auto* page = dynamic_cast<DocumentPage*>(book_->GetPage(i));
            if (page && page->doc->path == row->target.path) { visual = page->visual; break; }
        }
        const int y = rect.y+rect.height/2;
        for (bool lock : {false,true}) {
            const int state = visual ? visual->flag(key,lock) : 0;
            if (state < 0) continue;
            if (!dc) {
                if ((point.x >= column) != lock) continue;
                if (click) {
                    const auto target = row->target;
                    if (busy_ || build_->locked()) return;
                    auto* page = show(target.path);
                    if (!page || !page->visual || roomRevisions_[target.path] != sourceRevision(page->doc->text)) return;
                    page->design();
                    page->visual->toggleFlag(target.property,lock);
                    flags_->Refresh(false);
                    inspect();
                } else {
                    flags_->SetCursor(wxCURSOR_HAND);
                    const wxString hint = lock ? (state == 1 ? "Unlock in editor" : "Lock in editor")
                                               : (state == 1 ? "Show in editor" : "Hide in editor");
                    if (flags_->GetToolTipText() != hint) flags_->SetToolTip(hint);
                }
                return;
            }
            const int x = column/2 + (lock ? column : 0);
            dc->SetPen(wxPen(ink,FromDIP(1)));
            dc->SetBrush(*wxTRANSPARENT_BRUSH);
            if (lock) {
                const int shackle = state == 0 ? x+r : x;
                dc->DrawRoundedRectangle(shackle-r/2,y-r,r,r+2,r/3);
                dc->SetBrush(wxBrush(state == 1 ? ink : flags_->GetBackgroundColour()));
                dc->DrawRectangle(x-r+1,y-1,2*r-1,r+2);
                if (state == 1) {
                    dc->SetPen(wxPen(flags_->GetBackgroundColour(),FromDIP(2)));
                    dc->DrawLine(x,y+1,x,y+r-1);
                }
            } else {
                dc->DrawEllipse(x-r-1,y-r*2/3,2*r+2,4*r/3);
                if (state == 1) dc->DrawLine(x-r,y+r,x+r,y-r);
                if (state == 0) {
                    dc->SetBrush(wxBrush(ink));
                    dc->DrawCircle(x,y,r/3);
                }
            }
            if (state == 2) dc->DrawLine(x-r/2,y+2,x+r/2+1,y+2);
        }
    }
    if (!dc) { flags_->SetCursor(wxCURSOR_ARROW); flags_->UnsetToolTip(); }
}

wxWindow* ResourceDesk::createSection(Explorer& side)
{
    const bool physical = &side == &files_;
    auto* panel = new wxPanel(split_);
    auto* layout = new wxBoxSizer(wxVERTICAL);
    const wxString title = physical ? "File Explorer" : "Project Explorer";
    auto* label = new wxStaticText(panel, wxID_ANY, title);
    label->SetFont(font(*panel, Style::Heading));
    layout->Add(label, 0, wxLEFT | wxTOP | wxRIGHT, FromDIP(gap));
    side.filter = new wxSearchCtrl(panel, wxID_ANY);
    side.filter->SetName(physical ? "Filter files" : "Filter resources");
    side.filter->SetDescriptiveText(physical ? "Filter files…" : "Filter resources…");
    layout->Add(side.filter, 0, wxEXPAND | wxALL, FromDIP(gap));
    auto* tree = new ExplorerTree(panel, wxID_ANY, wxDefaultPosition, wxDefaultSize,
        wxTR_DEFAULT_STYLE | wxTR_SINGLE | (physical ? 0 : wxTR_HIDE_ROOT | wxCLIP_SIBLINGS));
    side.tree = tree;
    tree->SetName(title);
    onAppearance(*tree, [tree] { tree->AssignImageList(images(*tree)); });
    layout->Add(tree,1,wxEXPAND);
    if (!physical) {
#ifdef __WXGTK3__
        // Keep the native scrollbar in its own space beside the lock column.
        g_object_set(tree->GetHandle(),"overlay-scrolling",FALSE,nullptr);
#endif
        flags_ = new wxPanel(panel,wxID_ANY,wxDefaultPosition,wxSize(0,0),wxBORDER_NONE);
        flags_->SetBackgroundStyle(wxBG_STYLE_PAINT);
        flags_->SetName("Element visibility and locking");
        flags_->Raise();
        // Pin the icons to the client edge, leaving both native scrollbars exposed.
        // Scrollbars can appear or disappear on expansion without a panel resize.
        auto align = [tree,rail=flags_,panel] {
            auto size = tree->GetClientSize();
            const int width = std::min(tree->FromDIP(flagsWidth),size.x);
            auto origin = panel->ScreenToClient(tree->ClientToScreen(wxPoint(size.x-width,0)));
            wxRect bounds(origin,wxSize(width,size.y));
            if (rail->GetRect() != bounds) rail->SetSize(bounds);
        };
        tree->Bind(wxEVT_SIZE,[align](wxSizeEvent& e) { e.Skip(); align(); });
        tree->Bind(wxEVT_PAINT,[this,align](wxPaintEvent& e) {
            align();
            flags_->Refresh(false);
            e.Skip();
        });
        onAppearance(*flags_,[tree,rail=flags_] {
            rail->SetBackgroundColour(tree->GetBackgroundColour());
            rail->SetForegroundColour(tree->GetForegroundColour());
        });
        flags_->Bind(wxEVT_MOUSEWHEEL,[tree](wxMouseEvent& e) {
            wxMouseEvent wheel(e);
            wheel.SetEventObject(tree);
            tree->GetEventHandler()->ProcessEvent(wheel);
        });
        flags_->Bind(wxEVT_PAINT,[this](wxPaintEvent&) {
            wxAutoBufferedPaintDC dc(flags_);
            dc.SetBackground(wxBrush(flags_->GetBackgroundColour()));
            dc.Clear();
            flagRows(&dc);
        });
        flags_->Bind(wxEVT_MOTION,[this](wxMouseEvent& e) { flagRows(nullptr,e.GetPosition()); });
        flags_->Bind(wxEVT_LEFT_DOWN,[this](wxMouseEvent& e) { flagRows(nullptr,e.GetPosition(),true); });
    }
    panel->SetSizer(layout);
    side.filter->Bind(wxEVT_TEXT, [this, &side](wxCommandEvent&) {
        rebuild(side);
        inspect();
    });
    tree->Bind(wxEVT_TREE_SEL_CHANGED,&ResourceDesk::treeSelection,this);
    tree->Bind(wxEVT_LEFT_DOWN, [this, &side](wxMouseEvent& e) {
        // Clicking an already synchronised row may not generate a selection event.
        const auto item = side.tree->HitTest(e.GetPosition());
        auto* row = item.IsOk() ? static_cast<Row*>(side.tree->GetItemData(item)) : nullptr;
        auto* current = active();
        if (row && &side == &project_ && e.CmdDown() && current && current->designing() &&
            current->doc->path == row->target.path && !row->target.property.empty() &&
            roomRevisions_[row->target.path] == sourceRevision(current->doc->text)) {
            current->visual->select(row->target.property,true);
            visualSelection();
            return;
        }
        if (item.IsOk() && item == side.tree->GetSelection()) choose(side, item);
        e.Skip();
    });
    tree->Bind(wxEVT_TREE_ITEM_ACTIVATED, [this, &side](wxTreeEvent& e) {
        if (!session_ || !e.GetItem().IsOk()) return;
        choose(side, e.GetItem());
        if (selection().empty() || session_->index().at(selection()).kind == Kind::Folder)
            side.tree->Toggle(e.GetItem());
        else openEntry();
    });
    tree->Bind(wxEVT_TREE_ITEM_MENU, [this, &side](wxTreeEvent& e) {
        if (!session_ || busy_ || build_->locked()) return;
        const auto item = e.GetItem();
        auto* row = item.IsOk() ? static_cast<Row*>(side.tree->GetItemData(item)) : nullptr;
        auto* page = active();
        if (!row || !page || !page->designing() || page->doc->path != row->target.path ||
            !page->visual->selected().contains(row->target.property)) {
            if (item.IsOk()) side.tree->SelectItem(item);
            else side.tree->Unselect();
            choose(side, item);
        }
        wxMenu menu;
        contextMenu(menu);
        const auto kind = classify(selected_.path);
        if (&side == &project_ && (visual::visualDocument(kind) || kind==Kind::Sheet || kind==Kind::Animation || kind==Kind::Rig)) {
            menu.AppendSeparator();
            if (selected_.property.empty()) {
                auto* command = menu.Append(wxID_ANY,kind==Kind::Sheet ? "Spritesheet Actions..." : kind==Kind::Animation ? "Animation Actions..." :
                    kind==Kind::Rig ? "Rig Actions..." :
                    kind==Kind::Interface ? "Interface Actions..." : "Add Room Element...");
                menu.Bind(wxEVT_MENU,[this,name=selected_.path](wxCommandEvent&) {
                    if (auto* current = show(name); current && current->visual) {
                        current->design();
                        wxMenu actions;
                        current->visual->menu(actions);
                        PopupMenu(&actions);
                    }
                },command->GetId());
            } else if (active() && active()->designing() && visualOwner_.lock() == active()->doc)
                active()->visual->menu(menu,selected_.property);
        }
        if (&side==&project_ && active() && active()->designing() && active()->visual->specialised() &&
            active()->doc->path==selected_.path && active()->visual->nodeKey()==selected_.property)
            active()->visual->menu(menu,selected_.property);
        PopupMenu(&menu);
    });
    tree->Bind(wxEVT_MOTION, [tree](wxMouseEvent& e) {
        const auto item = tree->HitTest(e.GetPosition());
        auto* row = item.IsOk() ? static_cast<Row*>(tree->GetItemData(item)) : nullptr;
        const auto tip = row ? text(row->tip) : wxString{};
        if (tree->GetToolTipText() != tip) tree->SetToolTip(tip);
        e.Skip();
    });
    auto expansion = [this, &side](wxTreeEvent& e) {
        if (updating_ || !side.filter->IsEmpty()) return;
        auto* row = static_cast<Row*>(side.tree->GetItemData(e.GetItem()));
        if (!row) return;
        if (e.GetEventType() == wxEVT_TREE_ITEM_EXPANDED) side.expanded.insert(row->target);
        else side.expanded.erase(row->target);
    };
    if (&side==&project_) {
        tree->Bind(wxEVT_TREE_ITEM_EXPANDING,[this](wxTreeEvent& e) {
            if (auto* row=static_cast<Row*>(project_.tree->GetItemData(e.GetItem()))) expandPoints(row->target);
            e.Skip();
        });
    }
    tree->Bind(wxEVT_CHAR_HOOK,[this,&side](wxKeyEvent& e) {
        auto* page=active();
        if (&side==&project_ && roomChild() && page && page->designing() && visualOwner_.lock()==page->doc &&
            !busy_ && !build_->locked() && roomRevisions_[selected_.path]==sourceRevision(page->doc->text) &&
            page->visual->nodeKey()==selected_.property && page->visual->treeKey(e.GetKeyCode(),e.CmdDown())) return;
        if (source_==&side && !e.HasAnyModifiers() && fileKey(e.GetKeyCode())) return;
        e.Skip();
    });
    tree->Bind(wxEVT_TREE_ITEM_EXPANDED, expansion);
    tree->Bind(wxEVT_TREE_ITEM_COLLAPSED, expansion);
    return panel;
}

std::string ResourceDesk::selection() const
{
    return source_->rows.contains(selected_) ? selected_.path : std::string{};
}

ResourceDesk::Target ResourceDesk::counterpart(const Explorer& side) const
{
    if (&side == source_) return selected_;
    if (selected_.path.empty()) return {};
    if (&side == &files_) {
        auto it = media_.find(selected_);
        return {it == media_.end() ? selected_.path : it->second, {}};
    }
    const auto it = declarations_.find(selected_.path);
    return it == declarations_.end() ? selected_ : it->second;
}

void ResourceDesk::expandPoints(const Target& parent)
{
    auto found=roomTrees_.find(parent.path);
    if (found==roomTrees_.end() || !found->second.points.contains(parent.property) ||
        !project_.rows.contains(parent)) return;
    auto* tree=project_.tree;
    const auto item=project_.rows.at(parent);
    if (tree->GetChildrenCount(item,false)) return;
    const auto& points=found->second.points.at(parent.property);
    for (std::size_t i=0;i<points.size();++i) {
        const Target child{parent.path,visual::pointKey(parent.property,i)};
        auto label=text("Point "+std::to_string(i+1));
#ifdef __WXMSW__
        label=static_cast<ExplorerTree*>(tree)->displayLabel(label);
#endif
        auto tip=utf8(wxString::Format(parent.property==visual::mapNode ? "Y %g, scale %g" : "X %g, Y %g",
                                      double(points[i].x),double(points[i].y)));
        project_.rows.emplace(child,tree->AppendItem(item,label,1,-1,new Row(child,tip)));
    }
}

void ResourceDesk::highlight(Explorer& side, bool reveal)
{
    if (&side==&project_ && roomChild() && roomTrees_.contains(selected_.path)) {
        const auto& nodes=roomTrees_.at(selected_.path);
        auto node=nodes.find(selected_.property);
        if (node && node->index>=0) expandPoints({selected_.path,node->parent});
        while (reveal && node) {
            side.expanded.insert({selected_.path,node->parent});
            node=nodes.find(node->parent);
        }
    }
    const auto it = side.rows.find(counterpart(side));
    const auto current = side.tree->GetSelection();
    const bool wasUpdating = updating_;
    updating_ = true;
    if (it == side.rows.end()) {
        if (current.IsOk()) side.tree->Unselect();
    } else {
        if (it->second != current) side.tree->SelectItem(it->second);
        if (reveal) side.tree->EnsureVisible(it->second);
    }
    updating_ = wasUpdating;
}

bool ResourceDesk::inProject(const std::string& path) const
{
    const auto it=session_->index().find(path);
    if (it==session_->index().end() || it->second.kind>Kind::Script) return false;
    const auto kind=it->second.kind;
    // Spritesheets, animations and rigs are made before anything uses them, so they are always listed. A
    // new actor or item is listed while it is open.
    return it->second.reachable || kind==Kind::Sheet || kind==Kind::Animation || kind==Kind::Rig ||
        ((kind==Kind::Actor || kind==Kind::Item) && session_->documents().contains(path));
}
bool ResourceDesk::roomChild() const
{
    const auto kind=classify(selected_.path);
    return !selected_.property.empty() && kind!=Kind::Game && visual::hasChildren(kind);
}

void ResourceDesk::markSelection()
{
    for (const auto& key : marked_)
        if (auto i = project_.rows.find(key); i != project_.rows.end()) project_.tree->SetItemBold(i->second,false);
    marked_.clear();
    auto* page = active();
    if (!page || !page->visual || visualOwner_.lock() != page->doc) return;
    for (const auto& pointer : page->visual->selected()) {
        const Target key{page->doc->path,pointer};
        if (auto i = project_.rows.find(key); i != project_.rows.end()) {
            project_.tree->SetItemBold(i->second);
            marked_.insert(key);
        }
    }
}

void ResourceDesk::visualSelection()
{
    auto* page = active();
    if (!session_ || !page || !page->visual) return;
    visualOwner_ = page->doc;
    source_ = &project_;
    selected_ = {page->doc->path,page->visual->nodeKey()};
    if (classify(selected_.path)!=Kind::Game && roomRevisions_[selected_.path] != sourceRevision(page->doc->text)) updateTree();
    highlight(project_,true);
    highlight(files_,true);
    markSelection();
    inspect();
}

void ResourceDesk::choose(Explorer& side, wxTreeItemId item)
{
    auto* row = item.IsOk() ? static_cast<Row*>(side.tree->GetItemData(item)) : nullptr;
    source_ = &side;
    selected_ = row ? row->target : Target{};
    visualOwner_.reset();
    if (auto* page = active(); page && page->designing() && page->doc->path == selected_.path &&
        (selected_.property.empty() || classify(selected_.path)==Kind::Game)) page->visual->select(selected_.property);
    if (roomChild() && session_ && !busy_ && !updating_) {
        const auto key = selected_;
        if (roomRevisions_[key.path] != sourceRevision(session_->source(key.path))) {
            selected_.property.clear();
            return;
        }
        updating_ = true;
        auto* page = show(key.path);
        updating_ = false;
        if (page && page->visual && roomRevisions_[key.path] == sourceRevision(page->doc->text)) {
            page->design();
            visualOwner_ = page->doc;
            page->visual->select(key.property);
        } else selected_.property.clear();
    }
    markSelection();
    if (inFiles() && item.IsOk() && item == side.tree->GetRootItem()) selected_.group = Kind::Folder;
    highlight(inFiles() ? project_ : files_, true);
    inspect();
}

void ResourceDesk::revealIn(Explorer& side)
{
    auto target = counterpart(side);
    if (!side.rows.contains(target)) {
        side.filter->ChangeValue("");
        rebuild(side);
    }
    if (!side.rows.contains(target)) return;
    visualOwner_.reset();
    source_ = &side;
    selected_ = target;
    highlight(side, true);
    side.tree->SetFocus();
    inspect();
}

void ResourceDesk::select(const std::string& name, const std::string& pointer)
{
    source_ = inProject(name) ? &project_ : &files_;
    visualOwner_.reset();
    selected_ = {name, pointer};
    updateTree();
    revealIn(*source_);
}

void ResourceDesk::updateTree()
{
    if (auto doc = visualOwner_.lock(); session_ && doc && active() && active()->doc == doc && active()->visual) {
        const auto old = selected_.path;
        selected_.path = doc->path;
        if (old != doc->path) {
            std::vector<Target> renamed;
            for (const auto& key : project_.expanded) if (key.path == old) renamed.push_back(key);
            for (auto key : renamed) {
                project_.expanded.erase(key);
                key.path = doc->path;
                project_.expanded.insert(key);
            }
        }
        selected_.property = active()->visual->nodeKey();
    } else if (roomChild()) selected_.property.clear();
    media_.clear();
    declarations_.clear();
    if (session_ && session_->index().contains(session_->project().game)) {
        const auto& game = session_->project().game;
        const auto& model = session_->model(game);
        for (const auto& [pointer, id] : model.declarations) {
            const auto prefix = pointer.substr(0, pointer.rfind('/') + 1);
            for (const auto& ref : model.references) {
                if (!ref.pointer.starts_with(prefix) || !session_->index().contains(ref.target)) continue;
                Target target{game, pointer};
                media_.emplace(target, ref.target);
                // Prefer a resource's own row over a cursor referring to that animation.
                if (session_->index().at(ref.target).kind > Kind::Script)
                    declarations_.try_emplace(ref.target, target);
                break;
            }
        }
    }
    if (session_ && !inFiles() && selected_.property.empty() && !selected_.path.empty()) {
        if (session_->index().contains(selected_.path) && !inProject(selected_.path)) source_ = &files_;
    }
    rebuild(project_);
    rebuild(files_);
    inspect();
}

void ResourceDesk::rebuild(Explorer& side)
{
    const bool physical = &side == &files_;
    auto* tree = side.tree;
    const auto filter = side.filter->GetValue().Lower();
    updating_ = true;
    tree->Freeze();
    const auto first = tree->GetRootItem().IsOk() ? tree->GetFirstVisibleItem() : wxTreeItemId{};
    auto* row = first.IsOk() ? static_cast<Row*>(tree->GetItemData(first)) : nullptr;
    const auto anchor = row ? row->target : Target{};
    decltype(roomTrees_) previousTrees;
    decltype(roomRevisions_) previousRevisions;
    if (!physical) {
        marked_.clear();
        previousRevisions.swap(roomRevisions_);
        previousTrees.swap(roomTrees_);
    }
    side.rows.clear();
    tree->DeleteAllItems();
    const auto root = tree->AddRoot(session_ ? "Assets" : "No project", 0);
    auto add = [&](wxTreeItemId parent, const Target& key, const std::string& label, int image, const std::string& tip) {
        auto caption = text(label);
#ifdef __WXMSW__
        caption = static_cast<ExplorerTree*>(tree)->displayLabel(caption);
#endif
        auto item = tree->AppendItem(parent, caption, image, -1, new Row(key, tip));
        side.rows.emplace(key, item);
        return item;
    };
    auto group = [&](Kind kind) {
        const Target key{{}, {}, kind};
        auto it = side.rows.find(key);
        if (it != side.rows.end()) return it->second;
        if (side.initial) side.expanded.insert(key);
        return add(root, key, heading(kind), 0, heading(kind));
    };
    if (session_ && !physical && filter.empty()) for (auto kind : categories) group(kind);
    // Materialise only the ancestors of matching files during filtering.
    std::set<std::string> parents;
    if (session_ && physical && !filter.empty()) {
        for (const auto& [name, entry] : session_->index()) {
            if (!text(name).Lower().Contains(filter)) continue;
            for (auto dir = path::parent(name); dir != "." && parents.insert(dir).second; dir = path::parent(dir)) {}
        }
    }
    if (session_) for (const auto& [name, entry] : session_->index()) {
        const auto& model = session_->model(name);
        if (!physical && name == session_->project().game) {
            for (const auto& [pointer, id] : model.declarations) {
                if (!text(id).Lower().Contains(filter)) continue;
                const auto kind = pointer.starts_with("/fonts/") ? Kind::Font :
                                  pointer.starts_with("/audio/") ? Kind::Audio : Kind::Image;
                const Target key{name, pointer};
                const auto file = media_.contains(key) ? media_.at(key) : name;
                add(group(kind), key, id, 1, id + "\n" + file);
            }
        }
        const auto kind = entry.kind;
        if (!physical && !inProject(name)) continue;
        const auto label = physical ? path::fileName(name) : logicalName(name, kind, model);
        if (physical && kind != Kind::Folder && (label == ".DS_Store" || label == "Thumbs.db" || label == "desktop.ini"))
            continue;
        if (!physical && kind!=Kind::Game && visual::hasChildren(kind)) {
            roomRevisions_[name] = sourceRevision(session_->source(name));
            const bool match = filter.empty() || text(label + " " + name).Lower().Contains(filter);
            wxTreeItemId resource;
            auto ensureRoom = [&] {
                if (!resource.IsOk()) resource = add(group(kind),{name,{}},label,1,name);
            };
            if (match) ensureRoom();
            if (!model.supported) {
                if (match) tree->SetItemText(resource,text(label + " (repair in JSON)"));
                continue;
            }
            auto& nodes=roomTrees_[name];
            // The state of these rows also depends on images and spritesheets.
            if (kind==Kind::Sheet) nodes=visual::sheetTree(visual::readSheet(*session_,name));
            else if (kind==Kind::Animation) nodes=visual::animationTree(visual::readAnimation(*session_,name,sheets_));
            else if (kind==Kind::Rig) {
                nodes=visual::rigTree(visual::readRig(*session_,name,sheets_));
                // Nodes are numbered, so an open branch follows its name when others come or go.
                if (const auto before=previousTrees.find(name); before!=previousTrees.end() && previousRevisions.at(name)!=roomRevisions_.at(name)) {
                    const auto places=visual::followRig(before->second,nodes);
                    std::set<Target> open;
                    for (const auto& target : side.expanded) {
                        if (target.path!=name || !before->second.lookup.contains(target.property)) open.insert(target);
                        else if (const auto now=places.find(target.property); now!=places.end()) open.insert({name,now->second});
                    }
                    side.expanded=std::move(open);
                }
            } else if (previousTrees.contains(name) && previousRevisions.at(name)==roomRevisions_.at(name))
                nodes=std::move(previousTrees.at(name));
            else if (visual::definition(kind)) nodes=visual::definitionTree(visual::roomSource(session_->source(name)),kind);
            else nodes=visual::roomTree(visual::roomSource(session_->source(name)),kind==Kind::Interface);
            std::set<std::string> visible;
            if (!match) {
                std::set<std::string> matches;
                for (const auto& node : nodes.rows) {
                    if (!matches.contains(node.parent) && !text(node.label).Lower().Contains(filter)) continue;
                    matches.insert(node.key);
                    for (auto key=node.key;!key.empty() && visible.insert(key).second;)
                        key=nodes.rows.at(nodes.lookup.at(key)).parent;
                }
            }
            for (const auto& node : nodes.rows) {
                if (!match && !visible.contains(node.key)) continue;
                ensureRoom();
                auto parent=node.parent.empty() ? resource : side.rows.at({name,node.parent});
                const Target target{name,node.key};
                const auto item=add(parent,target,node.label+(node.note.empty() ? "" : "  "+node.note)+(!node.malformed ? "" : kind==Kind::Sheet || kind==Kind::Animation || kind==Kind::Rig ? " (needs repair)" : " (invalid coordinates)"),node.kind==visual::NodeKind::Collection ? 0 : 1,
                                    name+" / "+node.label);
                if (nodes.points.contains(node.key) && !nodes.points.at(node.key).empty()) {
                    tree->SetItemHasChildren(item);
                    if (side.expanded.contains(target)) expandPoints(target);
                }
            }
            continue;
        }
        if (!filter.empty() && !parents.contains(name) && !text(physical ? name : label + " " + name).Lower().Contains(filter))
            continue;
        auto parent = root;
        if (physical) {
            auto it = side.rows.find({path::parent(name), {}});
            if (it != side.rows.end()) parent = it->second;
        } else parent = group(kind);
        if (kind == Kind::Folder) {
            add(parent, {name, {}}, label, 0, name);
            continue;
        }
        add(parent, {name, {}}, label, 1, (model.id.empty() ? "" : model.id + "\n") + name);
    }
    if (physical) {
        side.rows.emplace(Target{{}, {}, Kind::Folder}, root);
        tree->Expand(root);
    }
    for (const auto& [key, item] : side.rows)
        if (tree->ItemHasChildren(item) && (side.expanded.contains(key) ||
            (!filter.empty() && tree->GetChildrenCount(item,false)))) tree->Expand(item);
    if (session_) side.initial = false;
    highlight(side, false);
    if (!physical) markSelection();
    if (auto it = side.rows.find(anchor); it != side.rows.end()) tree->ScrollTo(it->second);
    tree->Thaw();
    updating_ = false;
}

void ResourceDesk::inspect()
{
    if (!inspector_ || !session_) return;
    auto* current = active();
    showFields(current && current->designing() && (current->visual->specialised() || (current->visual->describesResource() && selected_.property.empty()) || (roomChild() && visualOwner_.lock()==current->doc) ||
               (classify(selected_.path)==Kind::Interface && selected_.property.empty())) &&
               current->doc->path == selected_.path ? current->visual : nullptr);
    const auto name = selection();
    if (roomChild()) {
        auto* page = active();
        auto info = page && page->doc->path == selected_.path && page->visual ? page->visual->properties() : wxString{};
        if (info.empty()) info = text(selected_.path + "\n" + selected_.property);
        inspector_->ChangeValue(info);
        return;
    }
    if (!session_->index().contains(name)) {
        inspector_->ChangeValue(selected_.group == Kind::Other ? text(session_->project().assetRoot()) : text(heading(selected_.group)));
        return;
    }
    const auto& entry = session_->index().at(name);
    if (entry.kind == Kind::Folder) {
        inspector_->ChangeValue(text("Folder\n" + name));
        return;
    }
    const auto& model = session_->model(name);
    const bool declaration = !selected_.property.empty();
    std::string type = category(entry.kind);
    std::string id = model.id;
    std::string file = name;
    if (declaration) {
        type = selected_.property.starts_with("/fonts/") ? "Font" :
               selected_.property.starts_with("/audio/") ? "Audio" : "Cursor";
        for (const auto& [pointer, label] : model.declarations) if (pointer == selected_.property) id = label;
        if (media_.contains(selected_)) file = media_.at(selected_);
    }
    auto value = "Type    " + type + (id.empty() ? "" : "\nID    " + id) + "\nFile    " + file;
    if (declaration) value += "\nDeclared in    " + name + " " + selected_.property;
    const auto& asset = session_->index().at(file);
    value += "\nStatus    " + describeEntry(*session_, name, entry, declaration) +
             "\nSize    " + std::to_string(asset.size) + " bytes";
    if (!asset.details.empty()) value += "\n" + asset.details;
    value += "\n\nUsed by";
    for (const auto& user : session_->dependents(file)) value += "\n• " + user;
    value += "\n\nReferences";
    for (const auto& ref : model.references)
        if (!declaration || ref.pointer.starts_with(selected_.property.substr(0, selected_.property.rfind('/') + 1)))
            value += "\n" + ref.pointer + " → " + ref.target;
    inspector_->ChangeValue(text(value));
}
} // namespace kit
