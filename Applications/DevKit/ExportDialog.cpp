#include "ResourceDesk.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include <wx/filepicker.h>
#include <algorithm>

namespace kit {
using namespace schuimm;
using namespace schuimm::editor;

void ResourceDesk::exportDialog(bool settings)
{
    const bool smoke = wxTheApp->argc == 3 && wxString(wxTheApp->argv[1]) == "--test-export";
    const auto name = session_->project().game;
    if (!show(name)) return;
    session_->endTyping();
    const auto& source = session_->source(name);
    auto stem = releaseStem(source);
    if (!settings && !stem) {
        wxMessageBox(text(stem.error().message), "Export Settings", wxOK | wxICON_INFORMATION, this);
        settings = true;
    }
    wxDialog dialog(this, wxID_ANY, settings ? "Export Settings" : "Export Game",
                    wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    const int pad = dialog.FromDIP(margin);
    auto* layout = new wxBoxSizer(wxVERTICAL);
    auto* fields = new wxFlexGridSizer(2,dialog.FromDIP(gap),pad);
    fields->AddGrowableCol(1);
    layout->Add(fields,1,wxALL | wxEXPAND,pad);
    auto finish = [&](const wxString& action) {
        layout->Add(dialog.CreateButtonSizer(wxOK | wxCANCEL),0,wxLEFT | wxRIGHT | wxBOTTOM | wxEXPAND,pad);
        dialog.FindWindow(wxID_OK)->SetLabel(action);
        dialog.SetSizerAndFit(layout);
    };
    if (settings) {
        const auto& model = session_->model(name);
        auto field = [&](const std::string& pointer) {
            return std::ranges::find_if(model.fields,[&](const auto& f){return f.pointer == pointer;});
        };
        auto input = [&](const std::string& key, const wxString& label) {
            auto f = field("/export/"+key);
            auto* control = new wxTextCtrl(&dialog,wxID_ANY,
                f != model.fields.end() && f->type == Value::String ? text(fieldValue(*f,source)) : wxString{});
            control->SetMinSize(dialog.FromDIP(wxSize(340,-1)));
            property(fields,control,label);
            return control;
        };
        auto* title = input("name","Display name");
        auto* identifier = input("identifier","Identifier");
        identifier->SetHint("org.example.adventure");
        auto* file = input("file","Filename stem");
        file->SetHint("MyAdventure");
        auto* iconField = input("icon","Icon path");
        auto* browse = new wxButton(&dialog,wxID_ANY,"Choose project image…");
        property(fields,browse,"");
        browse->Bind(wxEVT_BUTTON,[&](wxCommandEvent&) {
            if (auto image = pickResource(&dialog,session_->choices(Kind::Image),"Choose a square PNG"))
                iconField->ChangeValue(text(*image));
        });
        layout->Add(new wxStaticText(&dialog,wxID_ANY,
            "All fields are required. Use a square PNG of at least 256 × 256 pixels.\nApply edits the game document. Export saves all changes."),
            0,wxLEFT | wxRIGHT | wxBOTTOM,pad);
        finish("Apply");
        if (smoke) dialog.CallAfter([&dialog,title] {
            title->ChangeValue("Harbour & Lights");
            dialog.EndModal(wxID_OK);
        });
        while (dialog.ShowModal() == wxID_OK) {
            const auto iconPath = utf8(iconField->GetValue());
            const auto data = "{\"name\":"+quote(utf8(title->GetValue()))+",\"identifier\":"+quote(utf8(identifier->GetValue()))+
                ",\"file\":"+quote(utf8(file->GetValue()))+",\"icon\":"+quote(iconPath)+"}";
            const auto existing = field("/export");
            auto changed = existing == model.fields.end() ? changeField(source,model,0,Change::Append,data,"export") :
                changeField(source,model,static_cast<std::size_t>(existing-model.fields.begin()),Change::Set,data);
            if (!changed) { wxMessageBox(text(changed.error().message),"Export Settings",wxOK,this); return; }
            const auto valid = releaseStem(*changed);
            auto iconEntry = session_->index().find(iconPath);
            if (!valid || iconEntry == session_->index().end() || iconEntry->second.dimensions.width < 256 ||
                iconEntry->second.dimensions.width != iconEntry->second.dimensions.height) {
                wxMessageBox(valid ? wxString("Select a square project PNG of at least 256 × 256 pixels.") :
                    text(valid.error().message),"Export Settings",wxOK,this);
                continue;
            }
            report(session_->edit(name,std::move(*changed)));
            return;
        }
        return;
    }

    auto bin = fs::executableDirectory();
    if (!bin) { wxMessageBox(text(bin.error().message),"Export Game",wxOK,this); return; }
    auto* folder = new wxDirPickerCtrl(&dialog,wxID_ANY,text(prefs_.exportFolder),"Select an existing output folder");
    folder->SetMinSize(dialog.FromDIP(wxSize(400,-1)));
    property(fields,folder,"Destination");
    std::vector<wxCheckBox*> choices;
    for (const auto& target : releaseTargets) {
        auto* choice = new wxCheckBox(&dialog,wxID_ANY,text(std::string(target)+"/"+*stem+
            (std::string_view(target).starts_with("macOS") ? ".app" : std::string_view(target)=="Windows-x64" ? ".exe" : "")));
        choice->SetValue(prefs_.exportTargets.empty() || std::ranges::find(prefs_.exportTargets,target)!=prefs_.exportTargets.end());
        property(fields,choice,"");
        choices.push_back(choice);
    }
    auto* status = new wxStaticText(&dialog,wxID_ANY,"Checking installed players…");
    layout->Add(status,0,wxLEFT | wxRIGHT | wxBOTTOM,pad);
    finish("Save and Export");
    auto* submit = dialog.FindWindow(wxID_OK);
    submit->Disable();
    auto checks = std::async(std::launch::async,[packages=path::join(*bin,"Runtimes")] {
        std::vector<std::string> errors;
        for (const auto& target : releaseTargets) {
            auto result = checkRuntime(packages,target);
            errors.push_back(result ? "" : result.error().message);
        }
        return errors;
    });
    wxTimer timer(&dialog);
    dialog.Bind(wxEVT_TIMER,[&](wxTimerEvent&) {
        if (!checks.valid() || checks.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        timer.Stop();
        auto errors = checks.get();
        bool availableTarget = false;
        for (std::size_t i=0;i<choices.size();++i) {
            if (errors[i].empty()) { availableTarget = true; continue; }
            choices[i]->SetValue(false);
            choices[i]->Disable();
            choices[i]->SetLabel(choices[i]->GetLabel()+" (unavailable)");
            choices[i]->SetToolTip(text(errors[i]));
        }
        status->SetLabel(availableTarget ? "Choose one or more targets. Export saves all modified documents." :
                                          "No compatible players installed. Restore the DevKit runtime packages.");
        submit->Enable(availableTarget);
        dialog.Fit();
        if (smoke) dialog.EndModal(availableTarget ? wxID_OK : wxID_CANCEL);
    });
    timer.Start(60);
    while (dialog.ShowModal() == wxID_OK) {
        ExportPlan plan;
        plan.destination = path::normalise(utf8(folder->GetPath()));
        wxString existing;
        for (std::size_t i=0;i<choices.size();++i) if (choices[i]->GetValue()) {
            auto target = releaseTargets[i];
            plan.targets.emplace_back(target);
            auto dir = path::join(plan.destination,target);
            if (fs::linkInfo(dir)) {
                existing += "\n" + text(dir);
                plan.replace.insert(target);
            }
        }
        if (plan.targets.empty() || !path::isAbsolute(plan.destination)) {
            wxMessageBox("Select a destination and at least one target.","Export Game",wxOK,this);
            continue;
        }
        if (!existing.empty() && wxMessageBox("Replace these releases? Previous versions will be retained.\n"+existing,
                "Replace Releases",wxYES_NO | wxNO_DEFAULT,this) != wxYES) continue;
        prefs_.exportFolder = plan.destination;
        prefs_.exportTargets = plan.targets;
        report(build_->exportGame(std::move(plan)));
        return;
    }
}
} // namespace kit
