#pragma once
#include "Canvas.h"
#include <chrono>
#include "Design.h"
#include "Editor/Visual.h"
#include "Editor/Preferences.h"

namespace kit {
struct RoomClipboard;
std::shared_ptr<RoomClipboard> makeRoomClipboard();
// The controller supplies an authored projection. The canvas owns navigation,
// input, transient transforms and overlays, never an independent document.
class VisualPanel final : public wxPanel {
public:
    using Scene = schuimm::editor::visual::Scene;
    using Document = schuimm::editor::Document;
    using Session = schuimm::editor::Session;
    using Vec2 = schuimm::Vec2;
    using Adapter = std::function<Scene(const Session&, const std::string&)>;
    VisualPanel(wxWindow* parent, Session& owner, std::shared_ptr<Document> doc,
                schuimm::editor::VisualPreferences& settings, Adapter read,
                std::function<void()> changed, std::function<void()> picked);
    ~VisualPanel() override;
    void sync(bool readOnly);
    void cancel();
    void suspend();
    void select(const std::string& key, bool toggle = false);
    std::string primary() const;
    const auto& selected() const { return selection_.selected; }
    wxString properties() const;
    bool canEdit() const { return edit_->IsEnabled(); }
    void edit();
    bool ownsFocus() const { return wxWindow::FindFocus() == canvas_; }
    void transfer(bool paste) { perform(paste ? Action::Paste : Action::Copy); }
    std::shared_ptr<RoomClipboard> clipboard;
    void menu(wxMenu& target, std::string group = {});
    bool drop(const std::string& path, wxPoint screen, std::uint64_t revision);
    void addElement(std::string group, schuimm::editor::visual::Form form,
                    std::string source = {}, std::optional<Vec2> point = {});
    std::vector<schuimm::editor::Problem> diagnostics() const;
    bool appearanceReady(bool rig);
    bool smoke(int& stage);
    bool unavailable() const { return failed_; }
private:
    struct Artwork;
    std::shared_ptr<Artwork> art_;
    Session& owner_;
    std::shared_ptr<Document> doc_;
    schuimm::editor::VisualPreferences& settings_;
    Adapter read_;
    std::function<void()> changed_, picked_;
    Scene scene_;
    schuimm::editor::visual::Selection selection_;
    schuimm::editor::visual::Viewport view_;
    schuimm::editor::visual::Gesture gesture_;
    enum class Tool { Move, Marquee, Pan, Scale, Rotate, Pivot, Idle };
    std::vector<Tool> tools_{Tool::Move, Tool::Marquee, Tool::Pan};
    Tool drag_ = Tool::Idle;
    Vec2 start_{}, pointer_{}, origin_{};
    bool fit_ = true, additive_ = false, readOnly_ = false, failed_ = false, verified_ = false, replaced_ = false;
    bool overlays_ = true;
    std::string failure_;
    std::map<std::string,std::uint64_t> inputs_;
    std::uint64_t synced_ = 0;
    wxWindow* canvas_ = nullptr;
    wxChoice* tool_ = nullptr;
    wxCheckBox *grid_ = nullptr, *snap_ = nullptr;
    wxStaticText* status_ = nullptr;
    wxButton *hide_ = nullptr, *lock_ = nullptr, *edit_ = nullptr, *flipX_ = nullptr, *flipY_ = nullptr;
    enum class Action { Properties, Rename, Duplicate, Delete, Copy, Paste };
    void perform(Action action);
    void publish(schuimm::Result<schuimm::editor::visual::Keys> result);
    void previewOptions();
    wxButton *properties_ = nullptr, *play_ = nullptr;
    bool playing_ = false;
    std::chrono::steady_clock::time_point lastFrame_;
    wxTimer poll_{this};
    float dip(float value) const;
    void onShow(wxShowEvent& event);
    void controls();
    void refresh();
    void down(wxMouseEvent&);
    void motion(wxMouseEvent&);
    void up(wxMouseEvent&);
    void key(wxKeyEvent&);
    void flip(bool horizontal);
    void finish();
    schuimm::Status draw(schuimm::Renderer2D&);
    void bindInput();
};
} // namespace kit
