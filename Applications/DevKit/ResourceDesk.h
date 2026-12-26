#pragma once
#include "DocumentPage.h"
#include "Editor/Build.h"
#include <wx/fswatcher.h>
#include <wx/notebook.h>
#include <wx/srchctrl.h>

namespace kit {
#ifdef __APPLE__
void activatePlaytest(int pid);
bool playtestIsFrontmost(int pid);
#endif

class ResourceDesk final : public wxPanel {
public:
    ResourceDesk(wxWindow* parent, wxNotebook* book, schuimm::editor::Preferences& prefs);
    static void menus(wxMenuBar* bar, wxMenu* file);
    enum BuildCommand { BuildGame = wxID_HIGHEST + 200, Rebuild, CancelBuild, RunGame, StopGame,
                        ReleaseSettings, ExportGame, OpenExport, Clean, OpenData, FollowOutput, ClearOutput };
    void connect(wxTextCtrl* inspector, wxTextCtrl* problems, wxTextCtrl* output);
    bool available(int id) const;
    bool buildSmoke(int& stage, bool actor, bool compileOnly, bool& done);
    bool command(int id);
    bool release();
    void attach(std::unique_ptr<schuimm::editor::Session> session);
    void activated();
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
    wxTextCtrl *inspector_ = nullptr, *problems_ = nullptr;
    wxChoice* view_;
    wxSearchCtrl* search_;
    wxTreeCtrl* tree_;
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
    std::string dragged_, selected_;
    std::vector<std::string> dirty_;
    bool verifyPending_ = false;
    int idle_ = 0, pending_ = 0, ticks_ = 0;
    bool updating_ = false, busy_ = false;
};
} // namespace kit
