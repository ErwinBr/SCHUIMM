#include "SheetDialogs.h"
#include "Fields.h"
#include "Properties.h"
#include "Animation/SpriteSheet.h"
#include "Platform/FileSystem/Path.h"
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/listbox.h>
#include <wx/scrolwin.h>

namespace kit {
using namespace schuimm;
using namespace schuimm::editor;
using namespace schuimm::editor::visual;

namespace {
bool readInteger(wxTextCtrl* field, int minimum, int maximum, int& out)
{
    long value=0;
    if (!field->GetValue().ToCLong(&value) || value<minimum || value>maximum) return false;
    out=int(value);
    return true;
}
wxString listed(const std::vector<std::string>& names, std::size_t most=6)
{
    wxString out;
    for (std::size_t i=0;i<names.size() && i<most;++i) out+=(i ? ", " : "")+text(names[i]);
    if (names.size()>most) out+=wxString::Format(" and %zu more",names.size()-most);
    return out;
}
wxString scriptWarning(const SpriteUses& uses)
{
    if (uses.scripts.empty()) return {};
    Keys files;
    for (const auto& use : uses.scripts) files.insert(use.path);
    return "\n\nThese scripts contain such a name as text and are not changed: "+
        listed({files.begin(),files.end()})+".";
}
} // namespace

std::string pageNameFor(const std::string& image)
{
    auto value=path::fileName(image);
    value.resize(value.size()-path::extension(image).size());
    for (auto& c : value) {
        const bool allowed=(c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') || c=='_';
        if (!allowed) c='_';
    }
    if (!value.empty() && value.front()>='0' && value.front()<='9') value.insert(0,"_");
    return value.find_first_not_of('_')!=value.npos ? value : "page";
}

std::optional<NewGrid> askGrid(wxWindow* parent, Extent2D page, const GridPatch& initial)
{
    wxDialog dialog(parent,wxID_ANY,"New Grid",wxDefaultPosition,wxDefaultSize,wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    auto* layout=new wxBoxSizer(wxVERTICAL);
    const int pad=dialog.FromDIP(margin);
    auto* grid=new wxFlexGridSizer(2,dialog.FromDIP(gap),pad);
    grid->AddGrowableCol(1);
    auto field=[&](const char* label,int value) {
        auto* control=numericField(&dialog,std::to_string(value));
        property(grid,control,label);
        return control;
    };
    const auto at=initial.origin.value_or(std::array{0,0}),size=initial.cell.value_or(std::array{32,32});
    const auto apart=initial.spacing.value_or(std::array{0,0});
    // Designers know how many drawings a sheet has, not how many pixels each one takes.
    auto* layoutBy=new wxChoice(&dialog,wxID_ANY);
    layoutBy->Append("Number of drawings");
    layoutBy->Append("Cell size in pixels");
    layoutBy->SetSelection(initial.cell || page.isEmpty() ? 1 : 0);
    layoutBy->Enable(!page.isEmpty());
    property(grid,layoutBy,"Divide by");
    auto* columns=field("Columns",initial.columns.value_or(1));
    columns->SetToolTip("Drawings next to each other");
    auto* rows=field("Rows",initial.rows.value_or(1));
    rows->SetToolTip("Drawings below each other");
    auto* width=field("Cell width",size[0]);
    auto* height=field("Cell height",size[1]);
    auto* x=field("Origin X",at[0]);
    auto* y=field("Origin Y",at[1]);
    auto* gapX=field("Spacing X",apart[0]);
    auto* gapY=field("Spacing Y",apart[1]);
    auto* pivot=new wxChoice(&dialog,wxID_ANY);
    for (auto label : {"Bottom centre","Centre","Top left"}) pivot->Append(label);
    pivot->SetSelection(0);
    property(grid,pivot,"Default pivot");
    layout->Add(grid,0,wxEXPAND | wxALL,pad);
    auto* note=new wxStaticText(&dialog,wxID_ANY,"");
    layout->Add(note,0,wxEXPAND | wxLEFT | wxRIGHT,pad);
    auto* hint=new wxStaticText(&dialog,wxID_ANY,"Each cell holds one drawing. Use Name Cells afterwards: a cell becomes a sprite when it has a name.");
    hint->Wrap(dialog.FromDIP(340));
    layout->Add(hint,0,wxEXPAND | wxLEFT | wxRIGHT | wxTOP,pad);
    auto* fill=new wxButton(&dialog,wxID_ANY,"Fill Page");
    fill->SetToolTip("Use as many whole columns and rows as fit the page");
    layout->Add(fill,0,wxALL,pad);
    layout->Add(dialog.CreateSeparatedButtonSizer(wxOK | wxCANCEL),0,wxEXPAND | wxALL,dialog.FromDIP(gap));
    NewGrid result;
    auto divided=[&] { return layoutBy->GetSelection()==0; };
    auto read=[&] {
        std::array<int,2> origin{},cell{},spacing{},count{};
        constexpr int most=Image::maxDimension,cells=int(animation::maxSpritesPerSheet);
        const bool counts=readInteger(columns,1,cells,count[0]) && readInteger(rows,1,cells,count[1]);
        const bool places=readInteger(x,0,most,origin[0]) && readInteger(y,0,most,origin[1]) &&
            readInteger(gapX,0,most,spacing[0]) && readInteger(gapY,0,most,spacing[1]);
        bool sizes=true;
        if (divided()) {
            if (counts && places) cell=dividedCell(page,origin,count,spacing);
        } else sizes=readInteger(width,1,most,cell[0]) && readInteger(height,1,most,cell[1]);
        result.shape={origin,cell,spacing,count[0],count[1]};
        return counts && places && sizes;
    };
    auto check=[&] {
        wxString message;
        const bool numbers=read();
        const auto& cell=*result.shape.cell;
        const int across=*result.shape.columns,down=*result.shape.rows;
        bool ok=numbers;
        if (divided()) {
            width->ChangeValue(cell[0] ? std::to_string(cell[0]) : "");
            height->ChangeValue(cell[1] ? std::to_string(cell[1]) : "");
        }
        if (!numbers) message="Enter whole numbers. Sizes and counts start at 1.";
        else if (std::int64_t(across)*down>std::int64_t(animation::maxSpritesPerSheet)) {
            ok=false;
            message=wxString::Format("A grid has at most %d cells.",int(animation::maxSpritesPerSheet));
        } else if (divided()) {
            ok=cell[0]>0;
            if (!ok) message="The cells do not fit on this page.";
            else {
                const auto used=[&](std::size_t i,int count) { return (*result.shape.origin)[i]+count*cell[i]+(count-1)*(*result.shape.spacing)[i]; };
                const int right=page.width-used(0,across),bottom=page.height-used(1,down);
                message=wxString::Format("Page %d x %d. ",page.width,page.height)+(right || bottom ?
                    wxString::Format("Unused: %d right, %d below.",right,bottom) : wxString("The cells fill it exactly."));
            }
        } else if (!page.isEmpty()) {
            const auto most=fittingCells(page,*result.shape.origin,cell,*result.shape.spacing);
            ok=across<=most[0] && down<=most[1];
            message=wxString::Format("Page %d x %d. Up to %d columns and %d rows fit.",page.width,page.height,most[0],most[1]);
        }
        note->SetLabelText(message);
        dialog.FindWindow(wxID_OK)->Enable(ok);
    };
    auto fillPage=[&] {
        (void)read();
        const auto most=fittingCells(page,*result.shape.origin,*result.shape.cell,*result.shape.spacing);
        if (!most[0]) return;
        columns->ChangeValue(std::to_string(most[0]));
        rows->ChangeValue(std::to_string(most[1]));
        check();
    };
    auto change=[&] {
        for (auto* control : {width,height}) control->Enable(!divided());
        fill->Enable(!divided() && !page.isEmpty());
        check();
    };
    fill->Bind(wxEVT_BUTTON,[&](wxCommandEvent&) { fillPage(); });
    layoutBy->Bind(wxEVT_CHOICE,[&](wxCommandEvent&) { change(); });
    dialog.Bind(wxEVT_TEXT,[&](wxCommandEvent&) { check(); });
    note->SetMinSize(dialog.FromDIP(wxSize(340,18)));
    change();
    if (!divided()) fillPage();
    dialog.SetSizerAndFit(layout);
    columns->SetFocus();
    columns->SelectAll();
    if (dialog.ShowModal()!=wxID_OK || !read()) return {};
    result.pivotFraction=pivot->GetSelection()==0 ? Vec2{.5f,1} : pivot->GetSelection()==1 ? Vec2{.5f,.5f} : Vec2{};
    return result;
}

std::optional<std::map<int,std::string>> askNames(wxWindow* parent, const Sheet& sheet, int index, const std::set<int>& cells)
{
    const auto& grid=sheet.grids.at(std::size_t(index));
    std::set<int> unnamed;
    for (int cell : cells) if (grid.names.at(std::size_t(cell)).empty()) unnamed.insert(cell);
    wxDialog dialog(parent,wxID_ANY,"Name Cells",wxDefaultPosition,wxDefaultSize,wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    auto* layout=new wxBoxSizer(wxVERTICAL);
    const int pad=dialog.FromDIP(margin);
    auto* fields=new wxFlexGridSizer(2,dialog.FromDIP(gap),pad);
    fields->AddGrowableCol(1);
    auto* prefix=new wxTextCtrl(&dialog,wxID_ANY,"sprite_");
    property(fields,prefix,"Prefix");
    auto* first=numericField(&dialog,"1");
    property(fields,first,"First number");
    auto* digits=numericField(&dialog,cells.size()>99 ? "3" : "2");
    property(fields,digits,"Digits");
    layout->Add(fields,0,wxEXPAND | wxALL,pad);
    auto* keep=new wxCheckBox(&dialog,wxID_ANY,"Keep existing names");
    keep->SetValue(!unnamed.empty());
    keep->Enable(!unnamed.empty() && unnamed.size()!=cells.size());
    layout->Add(keep,0,wxLEFT | wxRIGHT,pad);
    auto* preview=new wxListBox(&dialog,wxID_ANY);
    preview->SetMinSize(dialog.FromDIP(wxSize(380,220)));
    layout->Add(preview,1,wxEXPAND | wxALL,pad);
    auto* note=new wxStaticText(&dialog,wxID_ANY,"");
    layout->Add(note,0,wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM,pad);
    layout->Add(dialog.CreateSeparatedButtonSizer(wxOK | wxCANCEL),0,wxEXPAND | wxALL,dialog.FromDIP(gap));
    std::vector<CellName> names;
    auto update=[&] {
        int start=0,width=0;
        const bool numbers=readInteger(first,0,1000000000,start) && readInteger(digits,1,9,width);
        names=numbers ? sequentialNames(sheet,index,keep->GetValue() ? unnamed : cells,utf8(prefix->GetValue()),start,width) :
            std::vector<CellName>{};
        std::size_t bad=0;
        wxArrayString rows;
        for (const auto& name : names) {
            bad+=!name.issue.empty();
            const auto& old=grid.names.at(std::size_t(name.cell));
            // A long sheet only needs its first rows and every problem.
            if (rows.size()>=500 && name.issue.empty()) continue;
            rows.Add(wxString::Format("Row %d, column %d   ",name.cell/grid.columns+1,name.cell%grid.columns+1)+
                (old.empty() ? wxString() : text(old)+text(" → "))+text(name.name)+(name.issue.empty() ? wxString() : "   "+text(name.issue)));
        }
        preview->Set(rows);
        note->SetLabelText(!numbers ? wxString("Enter a first number from 0 and 1 to 9 digits.") :
            bad ? wxString::Format("%zu of %zu names cannot be used.",bad,names.size()) : wxString::Format("%zu cells",names.size()));
        dialog.FindWindow(wxID_OK)->Enable(numbers && !bad && !names.empty());
    };
    dialog.Bind(wxEVT_TEXT,[&](wxCommandEvent&) { update(); });
    keep->Bind(wxEVT_CHECKBOX,[&](wxCommandEvent&) { update(); });
    update();
    dialog.SetSizerAndFit(layout);
    prefix->SelectAll();
    if (dialog.ShowModal()!=wxID_OK) return {};
    std::map<int,std::string> out;
    for (auto& name : names) out[name.cell]=std::move(name.name);
    return out;
}

bool resolveRemoval(wxWindow* parent, const std::vector<std::string>& lost, const SpriteUses& uses,
                    std::vector<std::string> remaining, SheetResolution& how)
{
    how.remove=true;
    std::map<std::string,std::vector<std::string>> used;
    for (const auto& use : uses.uses) {
        if (!std::ranges::binary_search(lost,use.name)) continue;
        auto& files=used[use.name];
        if (!std::ranges::contains(files,use.path)) files.push_back(use.path);
    }
    if (used.empty())
        return wxMessageBox((lost.size()==1 ? "Remove sprite "+text(lost.front())+"?" :
            wxString::Format("Remove %zu sprites? ",lost.size())+listed(lost))+scriptWarning(uses),
            "Spritesheet",wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION,parent)==wxYES;
    constexpr std::size_t mostRows=200;
    if (remaining.empty() || used.size()>mostRows) {
        wxMessageBox((remaining.empty() ? wxString("Animations, rigs or clips still use these sprites, and no other sprite remains to replace them: ") :
            wxString::Format("%zu of these sprites are still used. Remove or replace fewer at a time: ",used.size()))+listed(lost),
            "Spritesheet",wxOK | wxICON_WARNING,parent);
        return false;
    }
    std::ranges::sort(remaining);
    wxArrayString options;
    options.Add("Choose a replacement...");
    for (const auto& name : remaining) options.Add(text(name));
    wxDialog dialog(parent,wxID_ANY,"Sprites in Use",wxDefaultPosition,wxDefaultSize,wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    auto* layout=new wxBoxSizer(wxVERTICAL);
    const int pad=dialog.FromDIP(margin);
    auto* message=new wxStaticText(&dialog,wxID_ANY,"Animations, rigs or clips still use the sprites below. Choose the sprite that "
        "replaces each of them. The replacement and the removal are one undo step."+scriptWarning(uses));
    message->Wrap(dialog.FromDIP(460));
    layout->Add(message,0,wxEXPAND | wxALL,pad);
    auto* body=new wxScrolledWindow(&dialog,wxID_ANY);
    body->SetScrollRate(0,dialog.FromDIP(gap));
    auto* grid=new wxFlexGridSizer(2,dialog.FromDIP(gap),pad);
    grid->AddGrowableCol(1);
    std::map<std::string,wxChoice*> choices;
    for (const auto& [name,files] : used) {
        auto* choice=new wxChoice(body,wxID_ANY,wxDefaultPosition,wxDefaultSize,options);
        choice->SetSelection(0);
        choice->SetToolTip("Used by "+listed(files));
        property(grid,choice,text(name)+" ("+listed(files,1)+")");
        choices[name]=choice;
    }
    body->SetSizer(grid);
    body->SetMinSize({std::max(grid->GetMinSize().x,dialog.FromDIP(460)),std::min(grid->GetMinSize().y+pad,dialog.FromDIP(320))});
    layout->Add(body,1,wxEXPAND | wxLEFT | wxRIGHT,pad);
    layout->Add(dialog.CreateSeparatedButtonSizer(wxOK | wxCANCEL),0,wxEXPAND | wxALL,dialog.FromDIP(gap));
    auto update=[&] {
        dialog.FindWindow(wxID_OK)->Enable(std::ranges::all_of(choices,[](const auto& entry){return entry.second->GetSelection()>0;}));
    };
    dialog.Bind(wxEVT_CHOICE,[&](wxCommandEvent& event) {
        // The first choice is a sensible start for the others.
        auto* changed=dynamic_cast<wxChoice*>(event.GetEventObject());
        if (changed) for (const auto& [name,choice] : choices) if (choice->GetSelection()==0) choice->SetSelection(changed->GetSelection());
        update();
    });
    update();
    dialog.SetSizerAndFit(layout);
    if (dialog.ShowModal()!=wxID_OK) return false;
    for (const auto& [name,choice] : choices) how.replace[name]=utf8(choice->GetStringSelection());
    return true;
}

bool confirmScripts(wxWindow* parent, const SpriteUses& uses)
{
    return wxMessageBox("Rename the sprite?"+scriptWarning(uses),"Spritesheet",wxYES_NO | wxICON_QUESTION,parent)==wxYES;
}

std::optional<std::string> createSheet(wxWindow* parent, const Session& owner)
{
    auto root=roomSource(initialSource(Kind::Sheet,""));
    const auto images=owner.choices(Kind::Image);
    if (!images.empty()) {
        const auto answer=wxMessageBox("Choose the first texture page now? You can also add pages later in Design.",
                                       "New Spritesheet",wxYES_NO | wxCANCEL,parent);
        if (answer==wxCANCEL) return {};
        if (answer==wxYES) {
            const auto image=pickResource(parent,images,"First Texture Page");
            if (!image) return {};
            root["pages"][pageNameFor(*image)]=*image;
        }
    }
    return root.dump(2)+"\n";
}
} // namespace kit
