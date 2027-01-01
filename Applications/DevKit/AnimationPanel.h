#pragma once
#include "Canvas.h"
#include "DesignView.h"
#include "Editor/Animations.h"
#include "Editor/Playback.h"
#include "ExposureLane.h"
#include "ToolRow.h"
#include <chrono>
#include <map>
#include <optional>
#include <wx/splitter.h>
#include <wx/timer.h>

namespace kit {
struct Artwork;
struct Inspector;
// The design view of a sprite animation: one clip at a time, drawn with its pivots on a fixed
// origin above its exposures. An image of its own can be shown instead, to edit its rectangle and
// pivot. Every authored change is one AnimationEdit. The view never touches the document.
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
    bool ownsFocus() const override { return wxWindow::FindFocus() == canvas_ || wxWindow::FindFocus() == lane_; }
    void transfer(bool paste) override;
    bool selectAll() override;
    void menu(wxMenu& target, std::string group = {}) override;
    bool drop(const std::string& path, wxPoint screen, std::uint64_t revision) override;
    std::vector<schuimm::editor::Problem> diagnostics() const override;
    bool unavailable() const override { return failed_; }
    // Native smoke test: real events on the drawn canvas.
    Commands commands(); // For the selection.
    bool smoke(int& stage);
    bool smokeExposures();
    bool smokeTimeline();
    bool smokePlayback();
    bool smokeEvents();
private:
    using Indices = visual::Indices;
    enum class Drag { None, Pan, Move, Resize, Pivot };
    struct Handle { Vec2 point; int x = 0, y = 0; };
    void controls();
    void layoutRows();
    void refresh();
    void showStatus();
    void showLane();
    void flash();
    void bindInput();
    void down(wxMouseEvent& event);
    void motion(wxMouseEvent& event);
    void up();
    void key(wxKeyEvent& event);
    void editImage(bool on);
    void hover(wxPoint point);
    void onShow(wxShowEvent& event);
    float dip(float value) const;

    const visual::ClipView* clip() const { return view_.clip(clip_); } // The one on the canvas.
    const visual::AnimationAlias* alias(const std::string& key) const;
    void choose(Keys keys); // Selects, shows the clip and tells the desk.
    void follow();          // Shows the clip of the selection.
    void showSelection();   // And brings the playhead to a selected exposure.
    void seek(std::uint64_t to); // Pauses the preview.
    std::uint64_t frame() const { return playback_.frame(); } // The timeline frame on the canvas.
    visual::PreviewPlayback::Timing timing() const;
    void playbackChanged(); // By the designer.
    void pause();
    void advance(double seconds); // While playing.
    void onionMenu();
    bool known(const std::string& key) const { return tree_.find(key) || view_.exposure(key) || view_.event(key); }
    Indices chosen() const; // The selected exposures of the shown clip.
    Keys keysOf(const Indices& exposures) const;
    Indices marked() const; // The selected events of the shown clip.
    Keys eventKeys(const Indices& events) const;
    const visual::Exposure* single() const; // The only selected exposure.
    // The exposure whose own image is shown for editing, if that view is on and possible.
    const visual::Exposure* edited() const;
    schuimm::Extent2D imageSize(const std::string& image) const;
    schuimm::RectI crop(const visual::Exposure& exposure) const; // During a drag, its result.
    std::vector<Handle> handles() const;
    Keys reconciled(const visual::Animation& next) const;
    const visual::Exposure* shown() const; // The drawing on the canvas.
    void fitView();
    schuimm::Status draw(schuimm::Renderer2D& r);
    wxString describe(const std::string& key) const;

    using Change = std::function<schuimm::Status(visual::AnimationEdit&)>;
    // `next` is read after the change was made.
    bool apply(const Change& change, const std::optional<Keys>& next = {});
    // An operation on the selected clip that returns where its exposures are afterwards.
    bool arrange(const std::function<schuimm::Result<Indices>(visual::AnimationEdit&,const std::string&)>& change,
                 bool events = false); // Whether those are events instead.
    int insertion() const; // Behind the selection, or the end of the clip.
    void addArtwork(const std::string& start = {}, int at = -1);
    bool insert(const std::vector<visual::Artwork2D>& artwork, int at, int hold);
    void replaceArtwork();
    void removeExposures();
    void setHold(const Indices& exposures, int hold);
    void moveBy(int step);
    void nudge(Vec2 step);
    void openSprite();
    void addEvent(std::uint64_t frame);
    void renameEvents();
    void duplicateEvents();
    void removeEvents();
    void orderEvent(int step);
    void nudgeEvents(int by);
    bool eventKey(const wxKeyEvent& event); // For selected events.
    using Fixed = std::function<void(const char*,const wxString&,const wxString&)>;
    void inspectExposures(Inspector& form, const Fixed& fixed, const Indices& picked) const;
    void inspectEvents(Inspector& form, const Fixed& fixed, const Indices& picked) const;
    bool changeEvents(const std::string& name, const schuimm::json::Json& value);
    bool changeExposures(const std::string& name, const schuimm::json::Json& value);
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
    bool fit_ = true, origin_ = true, editing_ = false, readOnly_ = false, follow_ = false, failed_ = false, suspended_ = false;
    std::string failure_;
    std::string framed_;      // The image that the view was fitted to, while one is edited.
    visual::PreviewPlayback playback_;
    wxTimer clock_{this};     // Runs while the preview plays.
    std::chrono::steady_clock::time_point ticked_;
    visual::OnionSettings onion_;
    std::size_t skins_ = 0;   // Drawn last. For the smoke test.
    bool onionCut_ = false;   // Some do not fit the texture budget.

    Drag drag_ = Drag::None;
    Vec2 grabbed_{}, start_{};
    Handle grip_{};
    std::optional<Handle> hot_;
    bool pivotHot_ = false;
    // The result of the current drag, drawn in place of the authored values.
    std::optional<schuimm::RectI> crop_;
    std::optional<Vec2> pivot_;

    wxWindow* canvas_ = nullptr;
    wxSplitterWindow* split_ = nullptr;
    TimelineBar* timelineBar_ = nullptr;
    ExposureLane* lane_ = nullptr;
    wxStaticText* status_ = nullptr;
    wxBoxSizer *bar_ = nullptr, *second_ = nullptr;
    wxChoice* choice_ = nullptr; // The clip on the canvas.
    wxButton* moreView_ = nullptr;
    wxToggleButton *originButton_ = nullptr, *editButton_ = nullptr, *onionButton_ = nullptr, *followButton_ = nullptr;
    std::unique_ptr<ActionRow> actions_;
    wxTimer poll_{this};
    std::string drawn_; // The last image that reached the canvas. For the smoke test.
};
} // namespace kit
