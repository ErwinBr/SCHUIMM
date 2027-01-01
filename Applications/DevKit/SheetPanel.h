#pragma once
#include "Canvas.h"
#include "DesignView.h"
#include "Editor/Sheets.h"
#include "Editor/Visual.h"
#include "ToolRow.h"
#include <array>
#include <map>
#include <optional>
#include <wx/timer.h>

namespace kit {
struct Artwork;
// The design view of a spritesheet: one texture page at a time, or a single sprite with its pivot.
// Every authored change is one SheetEdit. Pages, zoom, hover and drags never touch the document.
class SheetPanel final : public DesignView {
public:
    using Document = schuimm::editor::Document;
    using Session = schuimm::editor::Session;
    using Vec2 = schuimm::Vec2;
    using RectI = schuimm::RectI;
    using Keys = visual::Keys;
    SheetPanel(wxWindow* parent, Session& owner, std::shared_ptr<Document> doc,
               std::function<void()> changed, std::function<void()> picked);
    ~SheetPanel() override;
    void sync(bool readOnly) override;
    void suspend() override;
    void resume() override;
    void cancel() override;
    void select(const std::string& key, bool toggle = false) override;
    const Keys& selected() const override { return selected_; }
    std::string primary() const override { return selected_.empty() ? "" : *selected_.begin(); }
    std::string nodeKey() const override;
    bool treeKey(int key, bool command) override;
    bool navigateGeometry(const std::string& pointer) override;
    ChangeField inspect(wxPropertyGrid& grid) override;
    std::uint64_t revision() const override { return generation_; }
    wxString properties() const override;
    bool canModifyEntries() const override { return !readOnly_ && !failed_ && sheet_.readable; }
    bool describesResource() const override { return true; }
    bool ownsFocus() const override { return wxWindow::FindFocus() == canvas_; }
    void menu(wxMenu& target, std::string group = {}) override;
    bool drop(const std::string& path, wxPoint screen, std::uint64_t revision) override;
    std::vector<schuimm::editor::Problem> diagnostics() const override;
    bool unavailable() const override { return failed_; }
    // Native smoke test: real pointer events on the drawn canvas.
    bool smoke(int& stage);
    bool selectCells(int grid);
    // Milliseconds of the last overlay that was drawn since the selection changed, or -1.
    long overlayTime() const { return overlayTime_; }
private:
    enum class Tool { Select, Create, Pan };
    static constexpr const char* unavailableHint = "Unavailable for this selection";
    enum class Drag { None, Pan, Marquee, Create, Move, Resize, Pivot, Grid, CellSize, CellCount };
    struct Handle { Vec2 point; Drag drag; int x = 0, y = 0; };

    void controls();
    void refresh();
    Commands commands();
    void bindInput();
    void down(wxMouseEvent& event);
    void motion(wxMouseEvent& event);
    void up(wxMouseEvent& event);
    void key(wxKeyEvent& event);
    void hover(wxPoint point);
    void dragTo(Vec2 point, bool fine);
    void finish();
    void layoutRows();
    void showStatus();
    void showPage(const std::string& name);
    void choose(Keys keys); // Selects, shows the page and tells the desk.
    void follow();          // Shows the page of the selection.
    void fitView();
    Keys reconciled(const visual::Sheet& next) const;

    // The entry shown on its own, if that view is on and possible.
    std::optional<visual::SheetSprite> subject() const;
    Vec2 pageSize() const;
    std::vector<std::string> pick(Vec2 point) const; // Front to back.
    std::vector<Handle> handles() const;
    // The entry or grid whose pivot is shown for dragging, and the pivot in canvas coordinates.
    std::optional<std::pair<std::string,Vec2>> pivotTarget() const;
    float dip(float value) const;
    schuimm::Status draw(schuimm::Renderer2D& r);
    void drawEntries(schuimm::Renderer2D& r);
    std::optional<RectI> bounds(const visual::SheetSprite& sprite) const; // During a drag, its result.
    // The selected cells and sprites. Read once per selection and document revision.
    const std::vector<visual::SheetSprite>& chosen() const;
    void setSelection(Keys keys);
    // A pivot as it is written. Only a malformed one differs from the sprite's resolved pivot.
    std::array<visual::SheetPart,2> pivotParts(const visual::SheetSprite& sprite) const;
    Keys pivotKeys() const;                          // What pivot commands apply to.
    wxString describe(const std::string& key) const;

    using Change = std::function<schuimm::Status(visual::SheetEdit&)>;
    bool apply(const Change& change, std::optional<Keys> next = {});
    void change(const std::string& key, const std::string& name, const schuimm::json::Json& value);
    void onShow(wxShowEvent& event);
    void addPage(std::string image = {});
    // What the dialogs lead to. The smoke test calls these directly.
    bool createPage(const std::string& name, const std::string& image);
    bool replaceImage(const std::string& page, const std::string& image);
    bool rename(const std::string& key, const std::string& next);
    bool createGrid(const visual::GridPatch& shape, Vec2 pivot);
    void moveToPage(const std::string& key);
    void resetPivots();
    void renameEntry();
    void duplicateSprite();
    void removeEntries(const Keys& keys);
    void addGrid();
    void nameCells(int grid);
    void nudge(Vec2 step);
    void warn(const std::string& message);
    void createSprite(RectI source);

    std::shared_ptr<Artwork> art_;
    Session& owner_;
    std::shared_ptr<Document> doc_;
    std::function<void()> changed_, picked_;
    visual::Sheet sheet_;
    visual::RoomTree tree_;
    Keys selected_; // Changed by setSelection only.
    mutable std::optional<std::vector<visual::SheetSprite>> chosen_;
    std::string page_, hovered_;
    std::map<std::string,std::uint64_t> inputs_;
    std::uint64_t shown_ = 0, synced_ = 0, generation_ = 0;
    visual::Viewport view_;
    bool fit_ = true, isolated_ = false, overlays_ = true, readOnly_ = false, failed_ = false, suspended_ = false;
    std::string failure_;

    Tool tool_ = Tool::Select;
    Drag drag_ = Drag::None;
    std::uint64_t dragged_ = 0; // The document revision the drag started on.
    std::optional<Handle> hot_;
    Handle grip_{};
    bool pivotHot_ = false, additive_ = false;
    Vec2 start_{}, pointer_{}, origin_{};
    // The result of the current drag, drawn in place of the authored values.
    std::map<std::string,RectI> rects_;
    std::optional<Vec2> pivot_;
    std::optional<visual::SheetGrid> grid_;

    wxWindow* canvas_ = nullptr;
    wxStaticText* status_ = nullptr;
    wxBoxSizer *bar_ = nullptr, *second_ = nullptr;
    wxChoice* choice_ = nullptr; // The active page.
    wxButton* moreView_ = nullptr;
    std::array<wxToggleButton*,3> tools_{};
    wxToggleButton *overlayButton_ = nullptr, *isolateButton_ = nullptr;
    std::unique_ptr<ActionRow> actions_;
    wxTimer poll_{this};
    long overlayTime_ = -1; // For the smoke test.
    std::string drawn_; // The last image that reached the canvas. For the smoke test.
};
} // namespace kit
