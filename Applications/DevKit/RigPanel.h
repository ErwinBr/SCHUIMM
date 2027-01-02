#pragma once
#include "Canvas.h"
#include "DesignView.h"
#include "Editor/Preferences.h"
#include "Editor/Rigs.h"
#include "ToolRow.h"
#include <map>
#include <array>
#include <optional>
#include <wx/timer.h>

namespace kit {
struct Artwork;
struct Inspector;
// The design view of a rig: its rest pose on a canvas, as the game shows it. Its nodes are rows of Project
// Explorer and are edited in Properties. Every authored change is one RigEdit. The view never touches the
// document. What is hidden or locked belongs to this view only. RigCanvas.cpp has the canvas.
class RigPanel final : public DesignView {
public:
    using Document = schuimm::editor::Document;
    using Session = schuimm::editor::Session;
    using Keys = visual::Keys;
    RigPanel(wxWindow* parent, Session& owner, std::shared_ptr<Document> doc,
             schuimm::editor::VisualPreferences& settings, std::function<void()> changed, std::function<void()> picked);
    ~RigPanel() override;
    void sync(bool readOnly) override;
    void suspend() override;
    void resume() override;
    void cancel() override;
    void select(const std::string& key, bool toggle = false) override;
    const Keys& selected() const override { return selected_; }
    std::string primary() const override { return primary_; }
    std::string nodeKey() const override { return primary_; }
    bool treeKey(int key, bool command) override;
    bool navigateGeometry(const std::string& pointer) override;
    ChangeField inspect(wxPropertyGrid& grid) override;
    std::uint64_t revision() const override { return generation_; }
    wxString properties() const override;
    // Also without a canvas: the nodes stay in Project Explorer.
    bool canModifyEntries() const override { return editable() && !visual::markOf(locked_,chosen()); }
    int flag(const std::string& key, bool lock) const override;
    void toggleFlag(const std::string& key, bool lock) override;
    bool describesResource() const override { return true; }
    bool ownsFocus() const override;
    bool selectAll() override;
    void menu(wxMenu& target, std::string group = {}) override;
    bool drop(const std::string& path, wxPoint screen, std::uint64_t revision) override;
    bool carries(const std::string& key) const override { return canModifyEntries() && view_.node(key); }
    void carry(const std::string& key, const std::string& target) override;
    std::vector<schuimm::editor::Problem> diagnostics() const override;
    bool unavailable() const override { return failed_; }
    // Native smoke test.
    Commands commands(); // For the selection.
    bool smoke(int& stage);
    bool smokeCanvas(int& stage);
    bool smokeGestures();
    bool smokeStructure();
private:
    using Indices = visual::Indices;
    using Json = schuimm::json::Json;
    using Vec2 = schuimm::Vec2;
    struct Selection { Keys keys; std::string primary; };
    enum class Tool { Move, Scale, Rotate, Pan };
    enum class Drag { None, Pan, Marquee, Edit };
    using Motion = visual::RigGesture::Kind;
    bool editable() const { return !readOnly_ && view_.readable; } // Whatever is selected.
    Indices flagged(const std::string& key) const; // The nodes that the eye and lock of a row are about.

    void controls();
    void bindInput();
    void onShow(wxShowEvent& event);
    void layoutRows();
    float dip(float value) const;
    void fitView();
    schuimm::Status draw(schuimm::Renderer2D& r);
    visual::RigScene::Filter filter() const; // What the pointer can reach.
    void down(wxMouseEvent& event);
    void motion(wxMouseEvent& event);
    void up();
    void key(wxKeyEvent& event);
    void hover(Vec2 cursor);
    std::vector<visual::RigHandle> handles() const; // That can be dragged now.
    void begin(Motion kind, const visual::RigHandle& handle = {});
    void nudge(Vec2 by);
    wxString artworkNote(const visual::RigNodeView& node) const;
    void artworkProblems(const std::function<void(const std::string&)>& add) const;
    void refresh();
    void showStatus();
    wxString describe(const std::string& key) const;
    const visual::ArtworkAlias* alias(const std::string& key) const;
    Indices chosen() const;                      // The selected nodes.
    const visual::RigNodeView* single() const;   // The only selected node.
    const visual::Sheet* sheetOf(const visual::RigNodeView& node) const;
    void choose(Keys keys, std::string primary = {}); // Selects and tells the desk.
    void chooseNodes(const Indices& nodes);
    Selection followed(const visual::RoomTree& next) const;

    using Change = std::function<schuimm::Status(visual::RigEdit&)>;
    bool apply(const Change& change); // The selection follows.
    bool place(const std::function<schuimm::Result<Indices>(visual::RigEdit&)>& change); // Selects the nodes that it returns.
    visual::RigEdit begin() const { return {owner_,doc_,sheets_}; }
    void addNode(std::optional<int> parent);
    std::optional<visual::Artwork2D> askArtwork(const std::string& start, const wxString& title) const;
    void addWithArtwork(std::optional<int> parent);
    void addAt(std::optional<int> parent, const visual::Artwork2D& artwork, std::optional<Vec2> point);
    void dropArtwork(const std::string& path, Vec2 point);
    void attachTo();
    void attach(const Indices& nodes, std::optional<int> parent);
    void arrange(bool forward);
    void renameEntry();
    bool rename(const std::string& key, const std::string& next);
    void duplicate(bool branches);
    void removeEntry();
    void removeNodes();
    void chooseSprite();
    void openSprite();
    void addSheet(const std::string& sheet = {});
    void replaceSheet();
    using Fixed = std::function<void(const char*,const wxString&,const wxString&)>;
    void inspectNodes(Inspector& form, const Fixed& fixed, const Indices& picked) const;
    void inspectArtwork(Inspector& form, const Fixed& fixed, const visual::RigNodeView& node, const Json& entry) const;
    void change(const std::string& key, const std::string& name, const Json& value);
    bool changeNodes(const std::string& name, const Json& value);
    bool changeArtwork(const visual::RigNodeView& node, const std::string& name, const Json& value);
    void warn(const std::string& message);

    std::shared_ptr<Artwork> art_;
    Session& owner_;
    std::shared_ptr<Document> doc_;
    std::function<void()> changed_, picked_;
    std::shared_ptr<visual::SheetStore> sheets_;
    visual::RigView view_;
    visual::RigScene scene_;
    visual::RoomTree tree_;
    Keys selected_;
    std::string primary_; // The one that was selected last.
    std::map<std::uint64_t,Selection> past_; // By the text that it was made in, so that undo brings it back.
    Indices hidden_, locked_; // Nodes, in this view only.
    std::map<std::string,std::uint64_t> inputs_;
    std::uint64_t shown_ = 0, synced_ = 0, generation_ = 0;
    bool readOnly_ = false, applying_ = false;

    visual::Viewport camera_;
    bool fit_ = true, origin_ = true, nodes_ = true, failed_ = false, suspended_ = false;
    std::string failure_;
    Tool tool_ = Tool::Move;
    Drag drag_ = Drag::None;
    bool additive_ = false;
    Vec2 grabbed_{}, start_{}, pointer_{}; // On the canvas, and in the rig.
    std::optional<visual::RigGesture> gesture_; // Shown by the scene, and written when the button goes up.
    std::string refusal_, notice_;  // Why there is none, and what the status line says about it.
    bool moved_ = false;            // A click is no drag.
    std::optional<visual::RigHandle> hot_;
    schuimm::editor::VisualPreferences& settings_;
    std::size_t drawn_ = 0;                // Parts that reached the canvas. For the smoke test.

    wxWindow* canvas_ = nullptr;
    wxStaticText* status_ = nullptr;
    wxBoxSizer* bar_ = nullptr;
    wxButton* moreView_ = nullptr;
    std::array<wxBitmapToggleButton*,4> tools_{};
    wxToggleButton *originButton_ = nullptr, *nodesButton_ = nullptr, *gridButton_ = nullptr, *snapButton_ = nullptr;
    wxTimer poll_{this};
    std::unique_ptr<ActionRow> actions_;
};
} // namespace kit
