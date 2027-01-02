#include "ArtworkDialog.h"
#include "Design.h"
#include "Properties.h"
#include "Thumbnails.h"
#include <algorithm>
#include <cmath>
#include <wx/choicdlg.h>
#include <wx/choice.h>
#include <wx/srchctrl.h>
#include <wx/vlbox.h>

namespace kit {
using namespace schuimm::editor;
using namespace schuimm::editor::visual;
namespace {
constexpr int pictureSize=40;
// A virtual list: a spritesheet may have thousands of sprites.
class ArtworkList final : public wxVListBox {
public:
    ArtworkList(wxWindow* parent, const Session& owner, bool several)
        : wxVListBox(parent,wxID_ANY,wxDefaultPosition,wxDefaultSize,(several ? wxLB_MULTIPLE : 0) | wxBORDER_SUNKEN),
          pictures_(owner,int(std::lround(parent->FromDIP(pictureSize)*parent->GetContentScaleFactor())),parent->GetContentScaleFactor(),
                    [this] { RefreshAll(); })
    {
        SetName("Artwork list");
    }
    void show(std::vector<ArtworkChoice> choices)
    {
        choices_=std::move(choices);
        if (HasMultipleSelection()) DeselectAll();
        else SetSelection(wxNOT_FOUND);
        SetItemCount(choices_.size());
        if (!choices_.empty()) ScrollToRow(0);
        RefreshAll();
    }
    std::vector<const ArtworkChoice*> chosen() const
    {
        std::vector<const ArtworkChoice*> out;
        for (std::size_t i=0;i<choices_.size();++i) if (IsSelected(i)) out.push_back(&choices_[i]);
        return out;
    }
    const std::vector<ArtworkChoice>& choices() const { return choices_; }
private:
    wxCoord OnMeasureItem(std::size_t) const override { return FromDIP(pictureSize+6); }
    // One colour with and without focus, so that the text on it can always be read.
    void OnDrawBackground(wxDC& dc, const wxRect& area, std::size_t i) const override
    {
        if (!IsSelected(i)) return;
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(colour(Role::Selection)));
        dc.DrawRectangle(area);
    }
    void OnDrawItem(wxDC& dc, const wxRect& area, std::size_t i) const override
    {
        const auto& item=choices_[i];
        const int pad=FromDIP(3),size=FromDIP(pictureSize);
        pictures_.draw(dc,{area.x+pad,area.y+pad,size,size},item.drawing);
        dc.SetFont(GetFont());
        dc.SetTextForeground(wxSystemSettings::GetColour(IsSelected(i) ? wxSYS_COLOUR_HIGHLIGHTTEXT : wxSYS_COLOUR_LISTBOXTEXT));
        const auto info=item.drawing ? wxString::Format("    %d x %d",item.drawing->source.width,item.drawing->source.height) : wxString("    Needs repair");
        dc.DrawLabel(text(item.name)+info,{area.x+size+3*pad,area.y,area.width-size-3*pad,area.height},wxALIGN_LEFT | wxALIGN_CENTRE_VERTICAL);
    }
    mutable Thumbnails pictures_;
    std::vector<ArtworkChoice> choices_;
};
} // namespace

std::optional<ChosenArtwork> chooseArtwork(wxWindow* parent, const Session& owner, SheetStore& sheets, const std::string& start,
                                           const std::vector<std::string>& preferred, bool several, const wxString& title)
{
    std::vector<std::string> sources;
    for (const auto& sheet : preferred) if (!std::ranges::contains(sources,sheet) && sheets.find(owner,sheet)) sources.push_back(sheet);
    for (const auto& sheet : owner.choices(Kind::Sheet)) if (!std::ranges::contains(sources,sheet)) sources.push_back(sheet);
    sources.emplace_back(); // The PNG images.
    wxDialog dialog(parent,wxID_ANY,!title.empty() ? title : several ? wxString("Add Artwork") : wxString("Replace Artwork"),wxDefaultPosition,wxDefaultSize,wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    auto* layout=new wxBoxSizer(wxVERTICAL);
    const int pad=dialog.FromDIP(margin);
    auto* fields=new wxFlexGridSizer(2,dialog.FromDIP(gap),pad);
    fields->AddGrowableCol(1);
    auto* from=new wxChoice(&dialog,wxID_ANY);
    from->SetName("From");
    for (const auto& sheet : sources) from->Append(sheet.empty() ? wxString("PNG images") : text(sheet));
    property(fields,from,"From");
    auto* search=new wxSearchCtrl(&dialog,wxID_ANY);
    property(fields,search,"Search");
    layout->Add(fields,0,wxEXPAND | wxALL,pad);
    auto* list=new ArtworkList(&dialog,owner,several);
    list->SetMinSize(dialog.FromDIP(wxSize(460,300)));
    layout->Add(list,1,wxEXPAND | wxLEFT | wxRIGHT,pad);
    auto* note=new wxStaticText(&dialog,wxID_ANY,"");
    layout->Add(note,0,wxEXPAND | wxLEFT | wxRIGHT | wxTOP,pad);
    auto* options=new wxFlexGridSizer(2,dialog.FromDIP(gap),pad);
    options->AddGrowableCol(1);
    auto* hold=numericField(&dialog,"1");
    hold->SetName("Hold");
    hold->SetToolTip("How many timeline frames each drawing is shown");
    if (several) property(options,hold,"Hold");
    else hold->Hide();
    auto* pivot=new wxChoice(&dialog,wxID_ANY);
    for (const char* label : {"Bottom centre","Centre","Top left"}) pivot->Append(label);
    pivot->SetSelection(0);
    pivot->SetToolTip("Sprites of a spritesheet have their own pivot");
    property(options,pivot,"Pivot of images");
    layout->Add(options,0,wxEXPAND | wxALL,pad);
    layout->Add(dialog.CreateSeparatedButtonSizer(wxOK | wxCANCEL),0,wxEXPAND | wxALL,dialog.FromDIP(gap));
    std::vector<ArtworkChoice> all;
    ChosenArtwork result;
    auto source=[&]() -> const std::string& { return sources.at(std::size_t(std::max(0,from->GetSelection()))); };
    auto check=[&] {
        const auto chosen=list->chosen();
        long frames=1;
        const bool timed=!several || (hold->GetValue().ToCLong(&frames) && frames>=1 && frames<=long(schuimm::animation::maxClipLength));
        const bool usable=std::ranges::all_of(chosen,[](const auto* c) { return c->drawing.has_value(); });
        wxString message;
        if (list->choices().empty()) message=all.empty() ? (source().empty() ? "This project has no PNG images yet." : "This spritesheet has no named sprites yet.") :
            "Nothing matches the search.";
        else if (!timed) message="Enter a hold of at least 1 timeline frame.";
        else if (!usable) message="A selected drawing needs repair first.";
        else if (several) message=chosen.empty() ? wxString("Shift and Cmd/Ctrl select several drawings.") :
            wxString::Format("%zu selected, added from top to bottom.",chosen.size());
        note->SetLabelText(message);
        dialog.FindWindow(wxID_OK)->Enable(!chosen.empty() && timed && usable);
        result.hold=int(frames);
    };
    auto filter=[&] {
        auto shown=all;
        const auto wanted=search->GetValue().Lower();
        if (!wanted.empty()) std::erase_if(shown,[&](const auto& c) { return !text(c.name).Lower().Contains(wanted); });
        list->show(std::move(shown));
        check();
    };
    auto load=[&] {
        all=artworkChoices(owner,sheets,source());
        pivot->Enable(source().empty());
        filter();
    };
    const bool image=classify(start)==Kind::Image;
    const auto first=std::ranges::find(sources,image ? std::string{} : start);
    from->SetSelection(first==sources.end() || (start.empty() && sources.size()>1) ? 0 : int(first-sources.begin()));
    from->Bind(wxEVT_CHOICE,[&](wxCommandEvent&) { load(); });
    search->Bind(wxEVT_TEXT,[&](wxCommandEvent&) { filter(); });
    hold->Bind(wxEVT_TEXT,[&](wxCommandEvent&) { check(); });
    list->Bind(wxEVT_LISTBOX,[&](wxCommandEvent&) { check(); });
    list->Bind(wxEVT_LISTBOX_DCLICK,[&](wxCommandEvent&) {
        check();
        if (dialog.FindWindow(wxID_OK)->IsEnabled()) dialog.EndModal(wxID_OK);
    });
    load();
    dialog.SetSizerAndFit(layout);
    if (image) for (std::size_t i=0;i<all.size();++i) if (all[i].name==start) { list->SetSelection(int(i)); check(); }
    if (dialog.ShowModal()!=wxID_OK) return {};
    check();
    for (const auto* choice : list->chosen()) {
        static constexpr schuimm::Vec2 fractions[]{{.5f,1},{.5f,.5f},{0,0}};
        result.items.push_back(choice->art.image.empty() ? choice->art : wholeImage(owner,choice->art.image,fractions[std::max(0,pivot->GetSelection())]));
    }
    return result;
}

std::optional<NewSheet> askSheet(wxWindow* parent, const Session& owner, const SheetWords& words,
                                 const std::vector<ArtworkAlias>& aliases, const std::string& sheet)
{
    NewSheet out{sheet,{}};
    if (sheet.empty()) {
        const auto choices=owner.choices(Kind::Sheet);
        if (choices.empty()) {
            wxMessageBox("This project has no spritesheets yet. Create one with New Resource first.",words.title,wxOK | wxICON_WARNING,parent);
            return {};
        }
        const auto picked=pickResource(parent,choices,"Add Spritesheet");
        if (!picked) return {};
        out.path=*picked;
    }
    const auto used=std::ranges::find(aliases,out.path,&ArtworkAlias::path);
    if (used!=aliases.end() && wxMessageBox(wxString("This ")+words.resource+" already uses this spritesheet as "+text(used->name)+
            ". Add it again under another name?",words.title,wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION,parent)!=wxYES) out.existing=used->key;
    return out;
}
std::optional<std::string> askReplacement(wxWindow* parent, const SheetWords& words, const std::vector<ArtworkAlias>& aliases, const ArtworkAlias& alias)
{
    wxArrayString names, paths;
    for (const auto& other : aliases) if (other.name!=alias.name) {
        names.Add(text(other.name));
        paths.Add(text(other.name+"   "+other.path));
    }
    const auto used=alias.uses==1 ? wxString("One ")+words.one+" uses " : wxString::Format("%zu %s use ",alias.uses,words.many);
    if (names.empty()) {
        wxMessageBox(used+text(alias.name)+". Add the spritesheet that replaces it first, or remove these "+words.many+".","Remove Spritesheet",
                     wxOK | wxICON_WARNING,parent);
        return {};
    }
    const int chosen=wxGetSingleChoiceIndex(used+text(alias.name)+". Choose the spritesheet that replaces it.\n"
        "It must have sprites with the same names.","Remove Spritesheet",paths,parent);
    if (chosen<0) return {};
    return utf8(names[std::size_t(chosen)]);
}
} // namespace kit
