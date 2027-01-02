#pragma once
#include "DocumentPage.h"
#include "Editor/Animations.h"
#include "Editor/Build.h"
#include "Editor/Rigs.h"
#include <wx/fswatcher.h>
#include <wx/notebook.h>
#include <wx/srchctrl.h>
#include <wx/splitter.h>
#include <set>

namespace kit {
#ifdef __APPLE__
void activatePlaytest(int pid);
bool playtestIsFrontmost(int pid);
#endif

class ResourceDesk final : public wxPanel {
public:
    ResourceDesk(wxWindow* parent, wxNotebook* book, schuimm::editor::Preferences& prefs);
    ~ResourceDesk() override;
    static void menus(wxMenuBar* bar, wxMenu* file);
    enum BuildCommand { BuildGame = wxID_HIGHEST + 200, Rebuild, CancelBuild, RunGame, StopGame,
                        ReleaseSettings, ExportGame, OpenExport, Clean, OpenData, FollowOutput, ClearOutput };
    void connect(wxTextCtrl* inspector, wxTextCtrl* problems, wxTextCtrl* output);
    bool available(int id) const;
    bool compositionSmoke(int& stage);
    bool designSmoke(int& stage, bool failure, bool& done);
    bool sheetSmoke(int& stage, bool& done);
    bool animationSmoke(int& stage, bool& done);
    bool rigSmoke(int& stage, bool& done);
    bool buildSmoke(int& stage, bool actor, bool compileOnly, bool& done);
    bool command(int id);
    bool release();
    void attach(std::unique_ptr<schuimm::editor::Session> session);
    void activated();
    void applySplit();
    bool smoke();
    bool scriptSmoke();
    bool inspectDemo();
private:
    using Session = schuimm::editor::Session;
    using Status = schuimm::Status;
    bool report(Status result);
    void update();
    void updateTree();
    void inspect();
    bool roomChild() const;
    void visualSelection();
    void markSelection();
    std::weak_ptr<schuimm::editor::Document> visualOwner_;
    std::map<std::string,std::uint64_t> roomRevisions_;
    std::map<std::string,visual::RoomTree> roomTrees_;
    visual::SheetStore sheets_;
    std::shared_ptr<visual::ExposureClipboard> exposures_;
    void select(const std::string& path, const std::string& pointer = {});
    std::string selection() const;
    std::string destination() const;
    DocumentPage* active() const;
    DocumentPage* show(const std::string& name);
    void label(DocumentPage* page);
    bool closePages(bool all, bool except = false, bool simulateCancel = false);
    bool save(DocumentPage* page);
    bool saveAffected(const std::string& path, bool includeUsers);
    void recover();
    void resolve();
    void relocate(std::string from = {});
    void watch();
    void timer(wxTimerEvent&);
    bool resourceAvailable(int id) const;
    void updateResourceMenu(wxUpdateUIEvent& event);
    void contextMenu(wxMenu& menu) const;
    void operation(int id);
    void importFiles(const wxArrayString& files);
    void moveFile(const std::string& from, const std::string& to);
    void showProblem();
    bool jumpTo(const schuimm::editor::Problem& target);
    std::vector<schuimm::editor::Problem> displayed_;
    bool resourcePending_ = false;
    schuimm::editor::Preferences& prefs_;
    wxNotebook* book_;
    void findFiles();
    void related();
    wxPropertyGrid* fields_ = nullptr;
    DesignView::ChangeField commitField_;
    std::weak_ptr<schuimm::editor::Document> inspected_;
    schuimm::editor::visual::Keys inspectedKeys_;
    std::string inspectedNode_;
    std::uint64_t inspectedRevision_ = 0;
    bool changingField_ = false, writable_ = false;
    void showFields(DesignView* visual);
    wxTextCtrl *inspector_ = nullptr, *problems_ = nullptr;
    using Kind = schuimm::editor::Kind;
    struct Target {
        std::string path, property;
        Kind group = Kind::Other;
        auto operator<=>(const Target&) const = default;
    };
    void expandPoints(const Target&);
    struct Row;
    wxPanel* flags_ = nullptr;
    void flagRows(wxDC* dc, wxPoint point = {}, bool click = false);
    std::set<Target> marked_;
    struct Explorer {
        wxSearchCtrl* filter = nullptr;
        wxTreeCtrl* tree = nullptr;
        std::map<Target, wxTreeItemId> rows;
        std::set<Target> expanded;
        bool initial = true;
    };
    wxSplitterWindow* split_ = nullptr;
    Explorer project_, files_;
    Explorer* source_ = &project_;
    Target selected_;
    std::map<Target, std::string> media_;
    std::map<std::string, Target> declarations_;
    void createExplorers();
    void treeSelection(wxTreeEvent& event);
    wxWindow* createSection(Explorer& side);
    void rebuild(Explorer& side);
    void choose(Explorer& side, wxTreeItemId item);
    void highlight(Explorer& side, bool reveal);
    Target counterpart(const Explorer& side) const;
    void revealIn(Explorer& side);
    bool inProject(const std::string& path) const; // Has a row in Project Explorer.
    bool inFiles() const { return source_ == &files_; }
    bool fileKey(int key); // F2 and Delete on the row of a whole file, in either tree.
    void revealEdits();
    void openEntry();
    void openAsset(const std::string&);
    void behaviour(const std::string&);
    void newDeclaration(Kind group, const std::string& file = {});
    Kind dropGroup(const std::string& file) const;
    void dropResource(const std::string& file, Kind group);
    bool declarationSmoke();
    wxTimer timer_;
    std::unique_ptr<Session> session_;
    std::unique_ptr<schuimm::editor::Build> build_;
    wxTextCtrl* output_ = nullptr;
#ifdef __APPLE__
    int activationChecks_ = 0;
#endif
    bool follow_ = true;
    int pulse_ = 0;
    void flushOutput();
    void exportDialog(bool settings);
    void buildCommand(int id);
    bool stopBeforeClosing();
    std::unique_ptr<wxFileSystemWatcher> watcher_;
    std::vector<schuimm::editor::Relocation> hints_;
    std::vector<std::string> watched_;
    std::string dragged_, draggedRow_; // A resource, and the part of it when that is what moves.
    std::uint64_t dragRevision_ = 0;
    std::shared_ptr<RoomClipboard> roomClipboard_;
    std::vector<std::string> dirty_;
    bool verifyPending_ = false;
    int idle_ = 0, pending_ = 0, ticks_ = 0;
    bool updating_ = false, busy_ = false;
};
} // namespace kit
