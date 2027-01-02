#include "Canvas.h"
#include "ResourceDesk.h"
#include "Design.h"
#include "Dialogs.h"
#include "Editor/Preferences.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"

#include <wx/aui/aui.h>
#include <wx/artprov.h>
#include <wx/display.h>
#include <wx/notebook.h>
#include <wx/stdpaths.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <clocale>
#include <cmath>
#include <cstdio>

namespace kit {
using namespace schuimm;

namespace {
enum Command {
    Associate = wxID_HIGHEST + 1, ResetLayout, Gallery, Preview, CloseProject, Panel, Recent = Panel + 4
};
constexpr std::array names{"Project Explorer", "Properties", "Output", "Problems"};

std::string configFile()
{
    auto base = fs::userDataDirectory();
    if (!base) return {};
    auto dir = path::join(*base, "org.schuimm.devkit");
    if (!editor::ensureDataDirectory(dir)) return {};
    return path::join(dir, "Preferences.json");
}

wxRect usable(wxRect requested)
{
    int monitor = wxDisplay::GetFromPoint(requested.GetTopLeft());
    if (monitor == wxNOT_FOUND) monitor = 0;
    const auto area = wxDisplay(static_cast<unsigned>(monitor)).GetClientArea();
    requested.width = std::min(requested.width, area.width);
    requested.height = std::min(requested.height, area.height);
    requested.x = std::clamp(requested.x, area.x, area.x + area.width - requested.width);
    requested.y = std::clamp(requested.y, area.y, area.y + area.height - requested.height);
    return requested;
}

class Frame final : public wxFrame {
public:
    Frame(editor::Preferences prefs, std::string file, wxString mode, int& exitCode)
        : wxFrame(nullptr, wxID_ANY, "SCHUIMM DevKit"), prefs_(std::move(prefs)), file_(std::move(file)),
          mode_(std::move(mode)), exitCode_(exitCode), manager_(this), timer_(this)
    {
        // Install native toolbars before restoring outer bounds. Cocoa expands a
        // frame when attaching a toolbar, which would otherwise accumulate on launch.
        menus();
        CreateStatusBar();
        SetMinSize(FromDIP(wxSize(650, 440)));
        SetSize(usable(wxRect(wxPoint(prefs_.x, prefs_.y), FromDIP(wxSize(prefs_.width, prefs_.height)))));
        if (!prefs_.placed) Centre();
        book_ = new wxNotebook(this, wxID_ANY);
        manager_.AddPane(book_, wxAuiPaneInfo().Name("Documents").CenterPane().PaneBorder(false));
        auto* home = new wxPanel(book_);
        auto* stack = new wxBoxSizer(wxVERTICAL);
        const auto pad = FromDIP(margin);
        title_ = new wxStaticText(home, wxID_ANY, "SCHUIMM DevKit");
        title_->SetFont(font(*home, Style::Heading));
        stack->Add(title_, 0, wxALL, pad);
        summary_ = new wxStaticText(home, wxID_ANY, "");
        stack->Add(summary_, 0, wxLEFT | wxRIGHT | wxBOTTOM, pad);
        for (const auto& [id, label] : std::initializer_list<std::pair<int, const char*>>{
                {wxID_NEW, "New Project…"}, {wxID_OPEN, "Open Project…"}, {Associate, "Associate Existing Game…"},
                {Preview, "Rendering Preview"}}) {
            auto* button = new wxButton(home, id, wxString::FromUTF8(label));
            stack->Add(button, 0, wxLEFT | wxBOTTOM, pad);
        }
        home->SetSizer(stack);
        book_->AddPage(home, "Overview");
        for (int i = 0; i < 4; ++i) {
            auto& panel = panes_[i];
            if (i == 0) panel = desk_ = new ResourceDesk(this, book_, prefs_);
            else if (i == 1) {
                panel = new wxPanel(this);
                panel->SetSizer(new wxBoxSizer(wxVERTICAL));
                panels_[i] = new wxTextCtrl(panel,wxID_ANY,"",wxDefaultPosition,wxDefaultSize,
                                            wxTE_READONLY | wxTE_MULTILINE | wxBORDER_NONE);
                panel->GetSizer()->Add(panels_[i],1,wxEXPAND);
            } else panel = panels_[i] = new wxTextCtrl(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize,
                                                     wxTE_READONLY | wxTE_MULTILINE | wxBORDER_NONE | (i == 3 ? wxTE_DONTWRAP : 0));
            auto info = wxAuiPaneInfo().Name(names[i]).Caption(names[i]).CloseButton().MinSize(FromDIP(wxSize(110, 75)));
            if (i == 0) info.Left().Caption("Explorers").MinSize(FromDIP(wxSize(175, 215))).BestSize(FromDIP(wxSize(258, 480)));
            else if (i == 1) info.Right().BestSize(FromDIP(wxSize(300, 360)));
            else info.Bottom().Position(i-2).BestSize(FromDIP(wxSize(380, 150)));
            manager_.AddPane(panel, info);
        }
        manager_.Update();
        desk_->connect(panels_[1], panels_[3], panels_[2]);
        Bind(wxEVT_ACTIVATE, [this](wxActivateEvent& e) { if (e.GetActive()) desk_->activated(); e.Skip(); });
        onAppearance(*panels_[3], [this, panel = panels_[3]] {
            // A project report can mix errors, warnings and informational rows.
            panel->SetForegroundColour(!workspace_.current() && !panel->IsEmpty()
                ? colour(Role::Error) : wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT));
        });
        defaults_ = manager_.SavePerspective();
        restore();
        updateProject();
        Bind(wxEVT_MENU, &Frame::command, this);
        Bind(wxEVT_BUTTON, &Frame::command, this);
        Bind(wxEVT_CLOSE_WINDOW, &Frame::shutdown, this);
        Bind(wxEVT_DISPLAY_CHANGED, [this](wxDisplayChangedEvent& e) {
            if (!IsMaximized()) SetSize(usable(GetRect()));
            recoverPanes();
            e.Skip();
        });
        rememberBounds();
        Bind(wxEVT_MOVE, [this](wxMoveEvent& e) { rememberBounds(); e.Skip(); });
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { rememberBounds(); e.Skip(); });
        if (prefs_.maximised) Maximize();
        if (!mode_.empty()) {
            Bind(wxEVT_TIMER, &Frame::testStep, this);
            timer_.Start(250);
        }
    }

    ~Frame() override { manager_.UnInit(); }

private:
    void menus()
    {
        auto* bar = new wxMenuBar;
        auto* file = new wxMenu;
        file->Append(wxID_NEW, "&New Project…\tCtrl+N");
        file->Append(wxID_OPEN, "&Open Project…\tCtrl+O");
        recent_ = new wxMenu;
        file->AppendSubMenu(recent_, "Open &Recent");
        bar->Append(file, "&File");
        ResourceDesk::menus(bar, file);
        file->Append(CloseProject, "Close Project");
        file->AppendSeparator();
        file->Append(wxID_EXIT);
        auto* view = new wxMenu;
        for (int i = 0; i < 4; ++i) {
            view->AppendCheckItem(Panel+i, i ? names[i] : "Explorers");
            Bind(wxEVT_UPDATE_UI, [this, i](wxUpdateUIEvent& e) {
                if (panes_[i]) e.Check(manager_.GetPane(panes_[i]).IsShown());
            }, Panel+i);
        }
        view->AppendSeparator();
        view->Append(ResetLayout, "Restore Default Layout");
        bar->Append(view, "&View");
        auto* project = new wxMenu;
        project->Append(Associate, "Associate Existing &Game…");
        bar->Append(project, "&Project");
        auto* build = new wxMenu;
        build->Append(ResourceDesk::BuildGame, "Build Game\tF7");
        build->Append(ResourceDesk::Rebuild, "Rebuild Game");
        build->Append(ResourceDesk::CancelBuild, "Cancel Build or Export");
        build->AppendSeparator();
        build->Append(ResourceDesk::RunGame, "Build and Run\tF5");
        build->Append(ResourceDesk::StopGame, "Stop Game\tShift+F5");
        build->AppendSeparator();
        build->Append(ResourceDesk::ReleaseSettings, "Export Settings…");
        build->Append(ResourceDesk::ExportGame, "Export Game…");
        build->Append(ResourceDesk::OpenExport, "Open Export Folder");
        build->AppendSeparator();
        build->Append(ResourceDesk::OpenData, "Open Playtesting Data");
        build->AppendSeparator();
        build->Append(ResourceDesk::Clean, "Clean Build Output…");
        build->AppendCheckItem(ResourceDesk::FollowOutput, "Follow Output")->Check();
        build->Append(ResourceDesk::ClearOutput, "Clear Output");
        bar->Append(build, "&Build");
        Bind(wxEVT_UPDATE_UI, [this](wxUpdateUIEvent& e) {
            e.Enable(desk_ && desk_->available(e.GetId()));
        }, ResourceDesk::BuildGame, ResourceDesk::ClearOutput);
        auto* tools = new wxMenu;
        tools->Append(Preview, "Rendering Preview");
        tools->Append(Gallery, "Component Gallery…");
        tools->AppendSeparator();
        tools->Append(wxID_PREFERENCES);
        bar->Append(tools, "&Tools");
        auto* help = new wxMenu;
        help->Append(wxID_ABOUT);
        bar->Append(help, "&Help");
        SetMenuBar(bar);
        auto* toolbar = CreateToolBar(wxTB_HORIZONTAL | wxTB_FLAT | wxTB_TEXT);
        toolbar->SetToolBitmapSize(FromDIP(wxSize(icon, icon)));
        toolbar->AddTool(wxID_NEW, "New", wxArtProvider::GetBitmapBundle(wxART_NEW, wxART_TOOLBAR), "Create project");
        toolbar->AddTool(wxID_OPEN, "Open", wxArtProvider::GetBitmapBundle(wxART_FILE_OPEN, wxART_TOOLBAR), "Open project");
        toolbar->AddSeparator();
        toolbar->AddTool(Preview, "Preview", wxArtProvider::GetBitmapBundle(wxART_FIND, wxART_TOOLBAR), "Rendering preview");
        toolbar->AddSeparator();
        toolbar->AddTool(ResourceDesk::BuildGame, "Build", wxArtProvider::GetBitmapBundle(wxART_EXECUTABLE_FILE, wxART_TOOLBAR), "Build Game (F7)");
        toolbar->AddTool(ResourceDesk::RunGame, "Run", wxArtProvider::GetBitmapBundle(wxART_GO_FORWARD, wxART_TOOLBAR), "Build and Run (F5)");
        toolbar->AddTool(ResourceDesk::CancelBuild, "Cancel", wxArtProvider::GetBitmapBundle(wxART_CROSS_MARK, wxART_TOOLBAR), "Cancel build");
        toolbar->AddTool(ResourceDesk::StopGame, "Stop", wxArtProvider::GetBitmapBundle(wxART_QUIT, wxART_TOOLBAR), "Stop game (Shift+F5)");
        toolbar->Realize();
    }

    void recoverPanes()
    {
        for (auto* panel : panes_) {
            auto& pane = manager_.GetPane(panel);
            if (pane.IsFloating()) {
                auto bounds = usable(wxRect(pane.floating_pos, pane.floating_size));
                if (bounds.width < 80 || bounds.height < 60) pane.Dock();
                else {
                    pane.FloatingPosition(bounds.GetPosition()).FloatingSize(bounds.GetSize());
                    if (pane.frame) pane.frame->SetSize(bounds);
                }
            }
        }
        manager_.Update();
    }

    void restore()
    {
        const auto saved = text(prefs_.layout);
        const bool complete = std::all_of(names.begin(), names.end(), [&](const char* name) {
            return saved.Contains("name=" + wxString(name) + ";");
        });
        if (!complete || !saved.Contains("name=Documents;") || !manager_.LoadPerspective(saved, false) ||
            !manager_.GetPane(book_).IsShown() || manager_.GetPane(book_).IsFloating())
            manager_.LoadPerspective(defaults_, false);
        manager_.GetPane(desk_).Caption("Explorers").MinSize(FromDIP(wxSize(175, 215)));
        recoverPanes();
        desk_->applySplit();
    }

    void updateProject()
    {
        const auto& project = workspace_.current();
        GetMenuBar()->Enable(CloseProject, project.has_value());
        const auto name = project ? text(path::fileName(project->descriptor)).BeforeLast('.').BeforeLast('.') : wxString();
        SetTitle(project ? name + " — SCHUIMM DevKit" : wxString("SCHUIMM DevKit"));
        title_->SetLabelText(project ? name : wxString("SCHUIMM DevKit"));
        summary_->SetLabelText(project ? text(project->game) : wxString("Create a game or open an existing project."));
        title_->SetToolTip(project ? text(project->descriptor) : wxString());
        title_->GetParent()->Layout();
        panels_[1]->ChangeValue(project ? "Asset root\n" + text(project->assetRoot()) : wxString());
        panels_[2]->ChangeValue(project ? "Opened " + text(project->descriptor) : wxString("Ready"));
        const bool invalid = project && project->gameError.has_value();
        panels_[3]->SetForegroundColour(invalid ? colour(Role::Error) : wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT));
        panels_[3]->ChangeValue(invalid ? "Error: " + text(project->gameError->message) : wxString());
        SetStatusText(project && project->gameError ? "Game definition needs attention" : "Ready");
        updateRecent();
    }

    void updateRecent()
    {
        while (recent_->GetMenuItemCount()) recent_->Destroy(recent_->FindItemByPosition(0));
        int id = Recent;
        for (const auto& pathName : prefs_.recent) {
            auto label = text(pathName);
            label.Replace("&", "&&");
            recent_->Append(id++, label);
        }
        if (id == Recent) recent_->Append(Recent, "No recent projects")->Enable(false);
    }

    bool open(Candidate candidate)
    {
        if (!candidate) return false;
        const auto failed = [&](const Error& error) {
            prefs_.pruneMissing();
            updateRecent();
            if (mode_.empty()) wxMessageBox(text(error.message), "Cannot open project", wxOK | wxICON_ERROR, this);
            else std::fprintf(stderr, "%s\n", error.message.c_str());
            return false;
        };
        if (!*candidate) return failed(candidate->error());
        const auto recovery = file_.empty() ? std::string{} : path::join(path::parent(file_), "Recovery");
        auto pending = std::make_unique<editor::Session>(**candidate, recovery);
        if (auto s = pending->refresh(); !s) return failed(s.error());
        if (!desk_->release()) return false;
        if (auto result = workspace_.replace(std::move(*candidate)); !result) return failed(result.error());
        prefs_.remember(workspace_.current()->descriptor);
        closePreview();
        updateProject();
        desk_->attach(std::move(pending));
        return true;
    }

    void closePreview()
    {
        canvas_ = nullptr;
        if (preview_) {
            book_->DeletePage(static_cast<std::size_t>(book_->FindPage(preview_)));
            preview_ = nullptr;
        }
    }

    bool closeProject()
    {
        if (!desk_->release()) return false;
        closePreview();
        workspace_.close();
        updateProject();
        return true;
    }

    struct FailureCase {
        const char* mode;
        PreviewFault fault;
        const char* expected;
    };
    static constexpr FailureCase failures[] = {
        {"--test-failure", PreviewFault::Unavailable, "OpenGL unavailable"},
        {"--test-backend", PreviewFault::Backend, "X11/Xwayland"},
#ifdef __WXGTK__
        // Opt-in check on a real Wayland display. No failure injection.
        {"--test-wayland", PreviewFault::Off, "X11/Xwayland"},
#endif
        {"--test-format", PreviewFault::Format, "display format"},
        {"--test-native", PreviewFault::Native, "native OpenGL canvas"},
        {"--test-context", PreviewFault::Context, "create an OpenGL"},
        {"--test-activation", PreviewFault::Activation, "activate the preview"},
        {"--test-device", PreviewFault::Device, "SCHUIMM graphics device"},
        {"--test-loss", PreviewFault::Loss, "activate OpenGL context"},
    };

    void preview()
    {
        if (preview_) {
            book_->SetSelection(static_cast<std::size_t>(book_->FindPage(preview_)));
            return;
        }
        auto* page = new wxPanel(book_);
        preview_ = page;
        auto* stack = new wxBoxSizer(wxVERTICAL);
        auto* status = new wxStaticText(page, wxID_ANY, "Initialising renderer…",
                                        wxDefaultPosition, wxDefaultSize, wxST_ELLIPSIZE_END);
        auto fault = PreviewFault::Off;
        for (const auto& test : failures)
            if (mode_ == test.mode) fault = test.fault;
        canvas_ = createCanvas(page, landscape, {!mode_.empty(), fault,
            [this, status](bool ok, const std::string& message) {
                status->SetLabelText(text(message));
                status->SetToolTip(text(message));
                if (ok) ++frames_;
                else {
                    failed_ = true;
                    onAppearance(*status, [status] { status->SetForegroundColour(colour(Role::Error)); });
                    if (panels_[3]->IsEmpty()) panels_[3]->SetForegroundColour(colour(Role::Error));
                    panels_[3]->AppendText("Preview: " + text(message) + "\n");
                }
                if (!mode_.empty()) std::fprintf(stderr, "Preview: %s\n", message.c_str());
            }});
        stack->Add(canvas_, 1, wxEXPAND);
        stack->Add(status, 0, wxALL, FromDIP(gap));
        page->SetSizer(stack);
        book_->AddPage(page, "Rendering Preview", true);
    }

    void command(wxCommandEvent& event)
    {
        const int id = event.GetId();
        if (id >= ResourceDesk::BuildGame && id <= ResourceDesk::ExportGame) {
            manager_.GetPane(panes_[2]).Show();
            manager_.GetPane(panes_[3]).Show();
            manager_.Update();
        }
        if (desk_->command(id)) return;
        // wxEVT_TOOL and wxEVT_MENU are the same command event in wx 3.2.
        if (id >= Panel && id < Panel+4) {
            manager_.GetPane(panes_[id-Panel]).Show(event.IsChecked());
            manager_.Update();
        } else if (id >= Recent && id < Recent + static_cast<int>(prefs_.recent.size())) {
            open(editor::loadProject(prefs_.recent[static_cast<std::size_t>(id-Recent)]));
        } else switch (id) {
            case wxID_NEW: open(newProject(this)); break;
            case Associate: open(associate(this)); break;
            case wxID_OPEN: {
                wxFileDialog dialog(this, "Open Project", "", "", "SCHUIMM projects|*.schuimm-project.json",
                                    wxFD_OPEN | wxFD_FILE_MUST_EXIST);
                if (dialog.ShowModal() == wxID_OK) open(editor::loadProject(utf8(dialog.GetPath())));
                break;
            }
            case CloseProject: closeProject(); break;
            case wxID_CLOSE: if (book_->GetCurrentPage() == preview_) closePreview(); break;
            case wxID_EXIT: Close(); break;
            case ResetLayout: prefs_.layout.clear(); prefs_.explorerPercent = 50; restore(); break;
            case wxID_PREFERENCES:
                if (preferences(this, prefs_)) {
                    prefs_.recent.clear();
                    updateRecent();
                }
                break;
            case Gallery: {
                wxDialog dialog(this, wxID_ANY, "Component Gallery");
                populateGallery(dialog);
                dialog.ShowModal();
                break;
            }
            case Preview: preview(); break;
            case wxID_ABOUT: wxMessageBox("SCHUIMM DevKit\nDevelopment Kit · Resource and Document Management\n" wxVERSION_STRING,
                                          "About SCHUIMM DevKit", wxOK, this); break;
            default: event.Skip();
        }
    }

    void rememberBounds()
    {
        if (IsIconized() || IsMaximized() || IsFullScreen()) return;
        const auto size = ToDIP(GetSize());
        prefs_.x = GetPosition().x;
        prefs_.y = GetPosition().y;
        prefs_.width = size.x;
        prefs_.height = size.y;
        prefs_.placed = true;
    }

    void shutdown(wxCloseEvent& event)
    {
        if (!closeProject()) { if (event.CanVeto()) event.Veto(); return; }
        timer_.Stop();
        if (mode_.empty() && !file_.empty()) {
            prefs_.maximised = IsMaximized();
            rememberBounds();
            prefs_.layout = utf8(manager_.SavePerspective());
            if (auto result = editor::savePreferences(file_, prefs_); !result)
                wxLogWarning("%s", text(result.error().message));
        }
        Destroy();
    }

    void testStep(wxTimerEvent&)
    {
        if (mode_ == "--test-export") {
            if (++ticks_ == 1) {
                timer_.Stop();
                if (wxTheApp->argc != 3) return finish(false);
                const auto folder = path::normalise(utf8(wxTheApp->argv[2]));
                if (!path::isAbsolute(folder) || !fs::createDirectory(folder,true)) return finish(false);
                prefs_.exportFolder = path::join(folder,"Releases");
                prefs_.exportTargets.clear();
                if (!fs::createDirectory(prefs_.exportFolder,true) ||
                    !open(editor::createProject({folder,"Harbour","keeper_game",640,360,true,true})) ||
                    !desk_->command(ResourceDesk::ReleaseSettings) || !desk_->command(ResourceDesk::ExportGame))
                    return finish(false);
                timer_.Start(250);
                return;
            }
            if (!desk_->available(ResourceDesk::ExportGame)) {
                if (ticks_ < 420) return;
                timer_.Stop();
                exitCode_ = 1;
                Destroy();
                return;
            }
            bool ok = desk_->available(ResourceDesk::OpenExport);
            for (auto target : editor::releaseTargets)
                ok = ok && fs::fileInfo(path::join(path::join(prefs_.exportFolder,target),"Release.json")).has_value();
            if (!ok) std::fprintf(stderr,"%s\n",utf8(panels_[2]->GetValue()).c_str());
            return finish(closeProject() && ok);
        }
        if (mode_ == "--test-build" || mode_ == "--test-compile" || mode_ == "--test-play-actor") {
            const bool actor = mode_ == "--test-play-actor";
            if (++ticks_ == 1) {
                if (actor ? (wxTheApp->argc < 3 || !open(editor::loadProject(utf8(wxTheApp->argv[2]))))
                          : !createTestProject()) return finish(false);
            }
            bool done = false;
            if (ticks_ > 420 || !desk_->buildSmoke(stage_, actor, mode_ == "--test-compile", done)) {
                std::fprintf(stderr, "Build workflow failed at stage %d\n%s\n", stage_, utf8(panels_[2]->GetValue()).c_str());
                // Test failures must not wait on a designer confirmation.
                exitCode_ = 1;
                timer_.Stop();
                Destroy();
                return;
            }
            if (done) finish(closeProject());
            return;
        }
        if (mode_ == "--test-composition") {
            if (++ticks_ == 1 && (wxTheApp->argc < 3 || !open(editor::loadProject(utf8(wxTheApp->argv[2])))))
                return finish(false);
            if (ticks_ > 110 || !desk_->compositionSmoke(stage_)) {
                std::fprintf(stderr,"Room preview failed at stage %d\\n",stage_);
                return finish(false);
            }
            if (stage_ == 32) finish(closeProject());
            return;
        }
        if (mode_ == "--test-design" || mode_ == "--test-design-failure") {
            if (++ticks_ == 1 && !createTestProject()) return finish(false);
            bool done = false;
            if (ticks_ > 100 || !desk_->designSmoke(stage_, mode_ == "--test-design-failure", done)) {
                std::fprintf(stderr, "Design workflow failed at stage %d\n", stage_);
                exitCode_ = 1;
                timer_.Stop();
                Destroy();
                return;
            }
            if (done) finish(closeProject());
            return;
        }
        if (mode_ == "--test-sheet" || mode_ == "--test-animation" || mode_ == "--test-rig") {
            if (++ticks_ == 1 && !createTestProject()) return finish(false);
            bool done = false;
            if (ticks_ > 100 || !(mode_ == "--test-sheet" ? desk_->sheetSmoke(stage_,done) :
                                  mode_ == "--test-rig" ? desk_->rigSmoke(stage_,done) : desk_->animationSmoke(stage_,done))) {
                std::fprintf(stderr,"Workflow %s failed at stage %d\n",utf8(mode_).c_str(),stage_);
                exitCode_ = 1;
                timer_.Stop();
                Destroy();
                return;
            }
            if (done) finish(closeProject());
            return;
        }
        if (++ticks_ > 100) {
            std::fprintf(stderr, "No preview paint at step %d (shown=%d, size=%dx%d)\n", stage_,
                         canvas_ && canvas_->IsShownOnScreen(), canvas_ ? canvas_->GetSize().x : 0,
                         canvas_ ? canvas_->GetSize().y : 0);
            return finish(false);
        }
        if (ticks_ == 1) {
            if (manager_.GetAllPanes().GetCount() != 5 || !book_->IsShownOnScreen()) return finish(false);
            if (mode_ == "--test-actor") {
                if (wxTheApp->argc < 3) return finish(false);
                return finish(open(editor::loadProject(utf8(wxTheApp->argv[2]))) && desk_->inspectDemo());
            }
            if (mode_ == "--test-scripts")
                return finish(createTestProject() && desk_->scriptSmoke() && closeProject());
            if (mode_ == "--test-documents") {
                if (!createTestProject() || !desk_->smoke()) return finish(false);
                preview();
                closePreview();
                return finish(closeProject());
            }
            if (mode_ == "--test-workspace") {
                auto& pane = manager_.GetPane(panes_[0]);
                pane.Hide();
                manager_.Update();
                prefs_.layout = utf8(manager_.SavePerspective());
                pane.Show();
                restore();
                if (manager_.GetPane(panes_[0]).IsShown()) return finish(false);
                prefs_.layout = "broken";
                restore();
                if (!manager_.GetPane(panes_[0]).IsShown()) return finish(false);
                return finish(checkProject());
            }
            if (mode_ == "--test-appearance" || mode_ == "--test-dark" || mode_ == "--test-system") {
                gallery_ = new wxDialog(this, wxID_ANY, "Component Gallery");
                populateGallery(*gallery_);
                gallery_->Show();
                diagnostic_ = wxWindow::FindWindowByLabel("Error", gallery_);
                if (!diagnostic_) return finish(false);
                panels_[3]->ChangeValue("Error");
                notifyAppearance();
            }
            if (mode_ == "--test-preview" && !createTestProject()) return finish(false);
            preview();
            return;
        }

        for (const auto& test : failures) {
            if (mode_ != test.mode) continue;
            if (!failed_) {
                verifyCanvasFrame(*canvas_);
                return;
            }
            return finish(book_->GetPageCount() == 2 && panels_[3]->GetValue().Contains(test.expected)
                          && (test.fault != PreviewFault::Loss || frames_ > 0) && checkProject());
        }
        if (failed_) return finish(false);
        if (stage_ == 2 || stage_ == 5 || stage_ == 7) {
            if (canvas_->IsShownOnScreen()) return finish(false);
            if (stage_ == 2) {
                book_->SetSelection(static_cast<std::size_t>(book_->FindPage(preview_)));
                canvas_->Refresh();
            } else if (stage_ == 5) {
                const auto descriptor = workspace_.current()->descriptor;
                if (!open(editor::loadProject(descriptor)) || canvas_) return finish(false);
                preview();
            } else {
                closeProject();
                if (canvas_ || workspace_.current()) return finish(false);
                preview();
            }
            ++stage_;
            frames_ = 0;
            return;
        }
        if (!frames_) {
            verifyCanvasFrame(*canvas_);
            return;
        }
        frames_ = 0;
        if (gallery_) return checkAppearance();
        switch (++stage_) {
            case 1: {
                SetSize(FromDIP(wxSize(850, 580)));
                auto* page = canvas_->GetParent();
                secondCanvas_ = createCanvas(page, landscape, {true, PreviewFault::Off,
                    [this](bool ok, const std::string& message) {
                        if (ok) ++secondFrames_;
                        else {
                            std::fprintf(stderr, "Second preview failed: %s\n", message.c_str());
                            failed_ = true;
                        }
                    }});
                page->GetSizer()->Insert(1, secondCanvas_, 1, wxEXPAND);
                page->Layout();
#ifdef __WXGTK__
                // Exercise capture between a GTK size request and its allocation.
                const auto original = canvas_->GetSize();
                canvas_->SetSize(1000,680);
                verifyCanvasFrame(*canvas_);
                canvas_->SetSize(original);
#endif
                break;
            }
            case 2:
                secondFrames_ = 0;
                verifyCanvasFrame(*canvas_);
                verifyCanvasFrame(*secondCanvas_);
                verifyCanvasFrame(*canvas_);
                if (failed_ || secondFrames_ != 1 || frames_ < 2) return finish(false);
                secondCanvas_ = nullptr; // The page owns both until close.
                book_->SetSelection(0);
                break;
            case 5: case 7: book_->SetSelection(0); break;
            case 4: closePreview(); preview(); break;
            default: finish(true); break;
        }
    }

    static double relativeLuminance(const wxColour& value)
    {
        const auto linear = [](double channel) {
            channel /= 255.0;
            return channel <= 0.04045 ? channel / 12.92 : std::pow((channel + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * linear(value.Red()) + 0.7152 * linear(value.Green()) + 0.0722 * linear(value.Blue());
    }

    void checkAppearance()
    {
        if (stage_ && mode_ == "--test-system" && previous_ == colour(Role::Canvas)) return;
        if (diagnostic_->GetForegroundColour() != colour(Role::Error) ||
            panels_[3]->GetForegroundColour() != colour(Role::Error)) return finish(false);
        for (const auto& [name, role] : std::initializer_list<std::pair<const char*, Role>>{
                 {"Canvas", Role::Canvas}, {"Selection", Role::Selection}, {"Focus", Role::Focus}}) {
            auto* swatch = wxWindow::FindWindowByName(name, gallery_);
            if (!swatch || swatch->GetBackgroundColour() != colour(role)) return finish(false);
            if (!stage_) swatch->SetBackgroundColour(*wxBLACK);
        }
        std::fprintf(stderr, "Gallery background %s, error %s, canvas %s\n",
                     utf8(gallery_->GetBackgroundColour().GetAsString(wxC2S_HTML_SYNTAX)).c_str(),
                     utf8(colour(Role::Error).GetAsString(wxC2S_HTML_SYNTAX)).c_str(),
                     utf8(colour(Role::Canvas).GetAsString(wxC2S_HTML_SYNTAX)).c_str());
        const double background = relativeLuminance(gallery_->GetBackgroundColour());
        for (const auto* name : {"Error", "Warning", "Success", "Modified *"}) {
            auto* label = wxWindow::FindWindowByLabel(name, gallery_);
            if (!label) return finish(false);
            const double ink = relativeLuminance(label->GetForegroundColour());
            const double ratio = (std::max(ink, background) + 0.05) / (std::min(ink, background) + 0.05);
            if (ratio < 4.5) {
                std::fprintf(stderr, "%s contrast too low (%.2f)\n", name, ratio);
                return finish(false);
            }
        }
        if (!stage_) {
            previous_ = colour(Role::Canvas);
            diagnostic_->SetForegroundColour(*wxBLACK);
            panels_[3]->SetForegroundColour(*wxBLACK);
            if (mode_ != "--test-system") applyAppearance(mode_ == "--test-dark" ? "light" : "dark");
            ++stage_;
            return;
        }
        if (supportsAppearance() && previous_ == colour(Role::Canvas)) return finish(false);
        closePreview();
        gallery_->Destroy();
        applyAppearance("system");
        return finish(true);
    }

    bool createTestProject()
    {
        const auto folder = utf8(wxStandardPaths::Get().GetTempDir());
        const auto token = std::chrono::steady_clock::now().time_since_epoch().count();
        auto created = editor::createProject({folder, "SCHUIMM-" + std::to_string(token), "test"});
        if (!created) return false;
        testProject_ = *created;
        return open(std::move(created));
    }

    bool checkProject()
    {
        if (!createTestProject()) return false;
        const auto pathName = workspace_.current()->descriptor;
        closeProject();
        const bool ok = open(editor::loadProject(pathName));
        closeProject();
        return ok && !workspace_.current() && !canvas_;
    }

    void finish(bool ok)
    {
        if (testProject_) {
            const auto root = path::parent(testProject_->descriptor);
            if (mode_ == "--test-scripts" && !fs::remove(path::join(root, "Assets/Scripts/Example file.sch")))
                ok = false;
            for (const auto& file : {testProject_->descriptor, testProject_->gameFile(), path::join(root, ".gitignore"),
                                    path::join(root, "Assets/Scripts/Game.sch"), path::join(root, "Assets/Rooms/Start.room.json"),
                                    path::join(root, "Assets/Scripts"), path::join(root, "Assets/Rooms"),
                                    testProject_->assetRoot(), root})
                if (auto removed = fs::remove(file); !removed) {
                    std::fprintf(stderr, "Fixture cleanup failed: %s\n", removed.error().message.c_str());
                    ok = false;
                }
        }
        exitCode_ = ok ? 0 : 1;
        Close();
    }

    editor::Workspace workspace_;
    editor::Preferences prefs_;
    std::string file_;
    wxString mode_;
    int& exitCode_;
    wxAuiManager manager_;
    wxTimer timer_;
    wxString defaults_;
    wxMenu* recent_ = nullptr;
    wxNotebook* book_ = nullptr;
    wxWindow* canvas_ = nullptr;
    wxStaticText *title_ = nullptr, *summary_ = nullptr;
    ResourceDesk* desk_ = nullptr;
    wxWindow* panes_[4]{};
    wxWindow* preview_ = nullptr;
    wxTextCtrl* panels_[4]{};
    int ticks_ = 0, frames_ = 0, stage_ = 0;
    bool failed_ = false;
    std::optional<editor::Project> testProject_;
    wxWindow* secondCanvas_ = nullptr;
    int secondFrames_ = 0;
    wxDialog* gallery_ = nullptr;
    wxWindow* diagnostic_ = nullptr;
    wxColour previous_;
};
} // namespace

class App final : public wxApp {
public:
    bool OnInit() override
    {
#ifdef __WXGTK__
        // wxGTK keeps the "C" locale, which drops labels with non-ASCII characters.
        std::setlocale(LC_CTYPE, "");
#endif
        SetAppName("SCHUIMM DevKit");
        const wxString mode = argc > 1 && wxString(argv[1]).StartsWith("--test-") ? wxString(argv[1]) : wxString();
        auto file = mode.empty() ? configFile() : std::string();
        auto prefs = editor::loadPreferences(file);
        if (mode == "--test-appearance") prefs.appearance = "light";
        if (mode == "--test-dark") prefs.appearance = "dark";
        applyAppearance(prefs.appearance);
        exitCode_ = mode.empty() ? 0 : 1;
        if (mode.empty() && file.empty()) wxLogWarning("Preferences directory unavailable. Changes will be temporary.");
        auto* frame = new Frame(std::move(prefs), std::move(file), mode, exitCode_);
        frame->Show();
        return true;
    }
    int OnRun() override
    {
        const int status = wxApp::OnRun();
        return status ? status : exitCode_;
    }
private:
    int exitCode_ = 0;
};
} // namespace kit

wxIMPLEMENT_APP(kit::App);
