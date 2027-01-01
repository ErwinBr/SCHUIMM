#pragma once
#include "Canvas.h"
#include "DesignView.h"
#include "Editor/Animations.h"
#include "ToolRow.h"
#include <map>
#include <optional>
#include <wx/timer.h>

namespace kit {
struct Artwork;
// The design view of a sprite animation: one clip at a time, drawn with its pivots on a fixed
// origin. Every authored change is one AnimationEdit. The view never touches the document.
class AnimationPanel final : public DesignView {
public:
    using Document = schuimm::editor::Document;
    using Session = schuimm::editor::Session;
    using Vec2 = schuimm::Vec2;
    using Keys = visual::Keys;
    AnimationPanel(wxWindow* parent, Session& owner, std::shared_ptr<Document> doc,
                   std::function<void()> changed, std::function<void()> picked);
    ~AnimationPanel() override;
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
    bool canModifyEntries() const override { return !readOnly_ && !failed_ && view_.readable; }
    bool describesResource() const override { return true; }
    bool ownsFocus() const override { return wxWindow::FindFocus() == canvas_; }
    void menu(wxMenu& target, std::string group = {}) override;
    bool drop(const std::string& path, wxPoint screen, std::uint64_t revision) override;
    std::vector<schuimm::editor::Problem> diagnostics() const override;
    bool unavailable() const override { return failed_; }
    // Native smoke test: real events on the drawn canvas.
    bool smoke(int& stage);
private:
    void controls();
    void layoutRows();
    void refresh();
    void showStatus();
    Commands commands();
    void bindInput();
    void down(wxMouseEvent& event);
    void motion(wxMouseEvent& event);
    void key(wxKeyEvent& event);
    void onShow(wxShowEvent& event);
    float dip(float value) const;

    const visual::ClipView* clip() const { return view_.clip(clip_); } // The one on the canvas.
    const visual::AnimationAlias* alias(const std::string& key) const;
    void choose(Keys keys); // Selects, shows the clip and tells the desk.
    void follow();          // Shows the clip of the selection.
    Keys reconciled(const visual::Animation& next) const;
    const visual::Exposure* shown() const; // The drawing on the canvas.
    void fitView();
    schuimm::Status draw(schuimm::Renderer2D& r);
    wxString describe(const std::string& key) const;

    using Change = std::function<schuimm::Status(visual::AnimationEdit&)>;
    bool apply(const Change& change, std::optional<Keys> next = {});
    void change(const std::string& key, const std::string& name, const schuimm::json::Json& value);
    void addClip();
    void renameEntry();
    bool rename(const std::string& key, const std::string& next);
    void duplicateClip();
    void removeEntry();
    void addSheet(std::string sheet = {});
    void replaceSheet();
    void warn(const std::string& message);

    std::shared_ptr<Artwork> art_;
    Session& owner_;
    std::shared_ptr<Document> doc_;
    std::function<void()> changed_, picked_;
    std::shared_ptr<visual::SheetStore> sheets_;
    visual::Animation view_;
    visual::RoomTree tree_;
    Keys selected_;
    std::string clip_;
    std::map<std::string,std::uint64_t> inputs_;
    std::uint64_t shown_ = 0, synced_ = 0, generation_ = 0;
    visual::Viewport camera_;
    bool fit_ = true, origin_ = true, readOnly_ = false, failed_ = false, suspended_ = false, panning_ = false;
    std::string failure_;
    Vec2 grabbed_{};

    wxWindow* canvas_ = nullptr;
    wxStaticText* status_ = nullptr;
    wxBoxSizer *bar_ = nullptr, *second_ = nullptr;
    wxChoice* choice_ = nullptr; // The clip on the canvas.
    wxButton* moreView_ = nullptr;
    wxToggleButton* originButton_ = nullptr;
    std::unique_ptr<ActionRow> actions_;
    wxTimer poll_{this};
    std::string drawn_; // The last image that reached the canvas. For the smoke test.
};
} // namespace kit
