#pragma once
#include "DesignView.h"
#include "RoomTools.h"
#include "Editor/Definitions.h"
#include "RecordingPreview.h"
#include "Editor/InterfacePreview.h"
#include "Canvas.h"
#include <chrono>
#include "Design.h"
#include "ToolRow.h"
#include "Editor/Visual.h"
#include "Editor/Preferences.h"

#include <wx/tglbtn.h>
class wxPropertyGrid;
namespace kit {
struct Artwork;
std::shared_ptr<RoomClipboard> makeRoomClipboard();
// The controller supplies an authored projection. The canvas owns navigation,
// input, transient transforms and overlays, never an independent document.
class VisualPanel final : public DesignView {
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
    void sync(bool readOnly) override;
    void cancel() override;
    void interrupt() override;
    bool drawing() const override { return tools_.creating; }
    void undoPoint() override;
    void suspend() override;
    void resume() override;
    bool resumeSmoke(const std::function<void()>& activate);
    void select(const std::string& key, bool toggle = false) override;
    std::string primary() const override;
    std::string nodeKey() const override;
    bool treeKey(int key,bool command) override;
    const visual::Keys& selected() const override { return selection_.selected; }
    wxString properties() const override;
    bool canModifyEntries() const override;
    bool navigateGeometry(const std::string& pointer) override;
    bool specialised() const override { return visual::definition(schuimm::editor::classify(doc_->path)); }
    void inspectMedia(const std::string&) override;
    bool canEdit() const override { return !specialised() && nodeKey()==primary() && !tools_.cameraView && tools_.mode==RoomTools::Mode::Artwork && !readOnly_ && !failed_ && selection_.common(scene_).numeric(); }
    int flag(const std::string& key, bool lock) const override;
    void toggleFlag(const std::string& key, bool lock) override;
    ChangeField inspect(wxPropertyGrid& grid) override;
    std::uint64_t revision() const override { return generation_; }
    void edit() override;
    bool ownsFocus() const override { return wxWindow::FindFocus() == canvas_; }
    void transfer(bool paste) override { if (!specialised()) perform(paste ? Action::Paste : Action::Copy); }
    void menu(wxMenu& target, std::string group = {}) override;
    bool drop(const std::string& path, wxPoint screen, std::uint64_t revision) override;
    void addElement(std::string group, schuimm::editor::visual::Form form,
                    std::string source = {}, std::optional<Vec2> point = {});
    std::vector<schuimm::editor::Problem> diagnostics() const override;
    bool appearanceReady(bool rig);
    bool interfaceSmoke(bool setup);
    bool mediaReady(int stage);
    bool smoke(int& stage);
    bool unavailable() const override { return failed_; }
private:
    std::string declarationID_;
    RoomTools tools_;
    visual::RoomTree nodes_;
    std::string detail_;
    std::string previewMap() const;
    void revealNode(const std::string&);
    void editNode(bool rename);
    void changeScalePoint(bool remove);
    void manageLight(bool remove);

    void resetRoom();
    void setScale(const visual::RoomEdit&,const schuimm::json::Json&);
    Commands commands(const std::string& group, bool toolbar);
    void environmentCommands(Commands&,bool toolbar);
    void pointCommands(Commands&,const visual::Shape&,const wxString& section);
    void updateActions();
    void fitActions();
    wxBoxSizer* firstRow_ = nullptr;
    wxButton* moreView_ = nullptr;
    wxBoxSizer* secondRow_ = nullptr;
    std::unique_ptr<ActionRow> actions_;
    visual::DefinitionView subject_;
    std::unique_ptr<RecordingPreview> audio_;
    std::string audioFile_,pixelInfo_;
    std::uint64_t audioStamp_=0;
    Vec2 originalPivot_{};
    bool hotspotDrag_=false;
    void definitionCommands(Commands&);
    void audioSync();
    void inspectPixel(Vec2);
    void hotspot(Vec2);
    void saveDefinition(schuimm::Status);
    schuimm::Status saveLocalShape(const visual::Shape&);
    ChangeField definitionFields(wxPropertyGrid&);
    bool isInterface() const { return schuimm::editor::classify(doc_->path)==schuimm::editor::Kind::Interface; }
    visual::InterfacePreview context_;
    void interfaceCommands(Commands&,const std::string&);
    void reloadContext();
    ChangeField interfaceFields(wxPropertyGrid&);
    Vec2 sceneStart_{};
    bool movingScene_=false,testingPick_=false;
    std::string pickAt(Vec2) const;
    std::vector<std::pair<wxToggleButton*,bool*>> visibility_,effects_;
    std::string folder_;
    bool showingOverlays() const { return overlays_ || tools_.mode!=RoomTools::Mode::Artwork; }
    void beginShape(visual::ShapeKind,bool rectangle,bool create);
    void saveShape();
    void switchMode(RoomTools::Mode);
    bool geometryDown(wxMouseEvent&);
    bool geometryMotion(wxMouseEvent&);
    bool geometryKey(wxKeyEvent&);
    void geometryUp(wxMouseEvent&);
    void drawTools(schuimm::Renderer2D&,const Scene&,const schuimm::Transform2D&);
    void applySetting(schuimm::Status,std::string target={});
    ChangeField geometryFields(wxPropertyGrid&,const visual::Shape* shape=nullptr);
    ChangeField environmentFields(wxPropertyGrid&,const visual::RoomNode&);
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
    enum class Tool { Move, Marquee, Pan, Scale, Rotate, Pivot, SceneMove, Idle };
    Tool activeTool_ = Tool::Move;
    std::array<wxBitmapToggleButton*,5> buttons_{};
    struct Handle { Vec2 point, fixed; bool x, y; };
    std::vector<Handle> handles(const schuimm::editor::visual::Element& e) const;
    std::optional<Handle> resizing_;
    bool pivotHot_ = false;
    void hover(wxPoint point);
    Tool drag_ = Tool::Idle;
    Vec2 start_{}, pointer_{}, origin_{};
    bool fit_ = true, additive_ = false, readOnly_ = false, failed_ = false, verified_ = false, replaced_ = false;
    bool overlays_ = true;
    std::string failure_;
    std::map<std::string,std::uint64_t> inputs_;
    std::uint64_t synced_ = 0;
    wxWindow* canvas_ = nullptr;
    wxToggleButton *grid_ = nullptr, *snap_ = nullptr, *overlayButton_ = nullptr;
    wxStaticText* status_ = nullptr;

    enum class Action { Rename, Duplicate, Delete, Copy, Paste };
    void perform(Action action);
    void roomAction(Action action);
    std::uint64_t generation_ = 0;
    void publishDeletion(schuimm::Result<schuimm::editor::visual::Keys> result);
    void publish(schuimm::Result<schuimm::editor::visual::Keys> result, bool focus = true);
    void previewOptions();
    void playback();
    bool playing_ = false, suspended_ = false;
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
