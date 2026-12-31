#pragma once
#include "RoomTools.h"
#include "Editor/Definitions.h"
#include "RecordingPreview.h"
#include "Editor/InterfacePreview.h"
#include "Canvas.h"
#include <chrono>
#include "Design.h"
#include "Editor/Visual.h"
#include "Editor/Preferences.h"

#include <wx/tglbtn.h>
class wxPropertyGrid;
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
    // Stop a pointer gesture without discarding a shape being drawn.
    void interrupt();
    bool drawing() const { return tools_.creating; }
    void undoPoint();
    void suspend();
    void resume();
    bool resumeSmoke(const std::function<void()>& activate);
    void select(const std::string& key, bool toggle = false);
    std::string primary() const;
    std::string nodeKey() const;
    bool treeKey(int key,bool command);
    const auto& selected() const { return selection_.selected; }
    wxString properties() const;
    bool canModifyEntries() const;
    bool navigateGeometry(const std::string& pointer);
    bool specialised() const { return visual::definition(schuimm::editor::classify(doc_->path)); }
    void inspectMedia(const std::string&);
    std::function<void(const std::string&)> openAsset;
    std::function<void(const std::string&)> behaviour;
    bool canEdit() const { return !specialised() && nodeKey()==primary() && !tools_.cameraView && tools_.mode==RoomTools::Mode::Artwork && !readOnly_ && !failed_ && selection_.common(scene_).numeric(); }
    int flag(const std::string& key, bool lock) const;
    void toggleFlag(const std::string& key, bool lock);
    using ChangeField = std::function<void(const std::string&,const wxVariant&)>;
    ChangeField inspect(wxPropertyGrid& grid);
    auto revision() const { return generation_; }
    void edit();
    bool ownsFocus() const { return wxWindow::FindFocus() == canvas_; }
    void transfer(bool paste) { if (!specialised()) perform(paste ? Action::Paste : Action::Copy); }
    std::shared_ptr<RoomClipboard> clipboard;
    void menu(wxMenu& target, std::string group = {});
    bool drop(const std::string& path, wxPoint screen, std::uint64_t revision);
    void addElement(std::string group, schuimm::editor::visual::Form form,
                    std::string source = {}, std::optional<Vec2> point = {});
    std::vector<schuimm::editor::Problem> diagnostics() const;
    bool appearanceReady(bool rig);
    bool interfaceSmoke(bool setup);
    bool mediaReady(int stage);
    bool smoke(int& stage);
    bool unavailable() const { return failed_; }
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
    struct Command {
        wxString label;
        std::function<void()> run;
        bool enabled;
        wxString section;
        bool toolbar;
        void append(wxMenu&) const;
    };
    using Commands = std::vector<Command>;
    Commands commands(const std::string& group, bool toolbar);
    void environmentCommands(Commands&,bool toolbar);
    void pointCommands(Commands&,const visual::Shape&,const wxString& section);
    void updateActions();
    void fitActions();
    wxBoxSizer* firstRow_ = nullptr;
    wxButton* moreView_ = nullptr;
    wxBoxSizer* secondRow_ = nullptr;
    wxBoxSizer* actions_ = nullptr;
    wxButton* more_ = nullptr;
    std::vector<wxButton*> slots_;
    Commands current_;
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
    std::size_t visible_ = 0;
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
