// The native smoke test of the spritesheet editor (DevKit --test-sheet).
#include "Editor/Sheets.h"
#include "ResourceDesk.h"
#include "SheetDialogs.h"
#include "SheetPanel.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Resource/Image/ImageEncoder.h"
#include <cstdio>
#include <wx/choice.h>
#include <wx/modalhook.h>
#include <wx/propgrid/propgrid.h>
#include <wx/stopwatch.h>

namespace kit {
using namespace schuimm;
using namespace schuimm::editor;
using namespace schuimm::editor::visual;
using schuimm::json::Json;
namespace {
const std::string sheetFile="Art/Test.sprites.json", animationFile="Art/Test.anim.json", rigFile="Art/Test.rig.json";
// Answers every dialog. A removal gets the first replacement for each sprite.
struct Answers final : wxModalDialogHook {
    int answer=wxID_CANCEL, seen=0;
    bool usable=false; // Whether New Grid could be confirmed.
    wxString title;
    std::vector<wxString> names; // For text prompts.
    std::vector<wxString> typed; // For the first number fields of New Grid.
    Answers() { Register(); }
    ~Answers() override { Unregister(); }
    int Enter(wxDialog* dialog) override
    {
        ++seen;
        title=dialog->GetTitle();
        if (answer==wxID_OK && title=="Sprites in Use") {
            std::vector<wxWindow*> open{dialog};
            while (!open.empty()) {
                auto* window=open.back();
                open.pop_back();
                if (auto* choice=dynamic_cast<wxChoice*>(window)) choice->SetSelection(1);
                for (auto* child : window->GetChildren()) open.push_back(child);
            }
        }
        if (title=="New Grid") {
            std::size_t next=0;
            for (auto* child : dialog->GetChildren())
                if (auto* field=dynamic_cast<wxTextCtrl*>(child); field && next<typed.size()) field->SetValue(typed[next++]);
            usable=dialog->FindWindow(wxID_OK)->IsEnabled();
            return usable ? answer : wxID_CANCEL;
        }
        if (auto* entry=dynamic_cast<wxTextEntryDialog*>(dialog); entry && !names.empty()) {
            entry->SetValue(names.front());
            names.erase(names.begin());
            return wxID_OK;
        }
        return answer==wxID_OK && title=="Spritesheet" ? wxID_YES : answer;
    }
};
// A dialog that nobody expects must not block the test.
struct Unexpected final : wxModalDialogHook {
    Unexpected() { Register(); }
    ~Unexpected() override { Unregister(); }
    int Enter(wxDialog* dialog) override
    {
        auto* message=dynamic_cast<wxMessageDialog*>(dialog);
        std::fprintf(stderr,"Unexpected dialog: %s: %s\n",utf8(dialog->GetTitle()).c_str(),message ? utf8(message->GetMessage()).c_str() : "");
        return wxID_CANCEL;
    }
};
bool writeImage(const std::string& file, int width, int height, unsigned char tone)
{
    auto image=Image::create({width,height});
    if (!image) return false;
    auto data=image->pixels();
    for (std::size_t i=0;i<data.size();i+=4) {
        data[i]=tone;
        data[i+1]=data[i+2]=90;
        data[i+3]=(i/16)%3 ? 255 : 0;
    }
    const auto png=encodePng(*image);
    return png && fs::writeFileAtomically(file,*png);
}
} // namespace

bool SheetPanel::smoke(int& stage)
{
    auto failure=[&](int at) {
        std::fprintf(stderr,"Spritesheet interaction failed at line %d, %s, %s\n%s\n",at,utf8(status_->GetLabel()).c_str(),
                     primary().c_str(),doc_->text.c_str());
        return false;
    };
    if (failed_) return failure(__LINE__);
    if (stage==0) {
        Answers answers;
        answers.names={"front","back"};
        addPage("Art/Front.png");
        addPage("Art/Back.png");
        ++stage;
        return true;
    }
    verifyCanvasFrame(*canvas_);
    if (stage==4) {
        // The other page, with its own image.
        if (page_!="back") { choose({"/pages/back"}); return true; }
        if (drawn_!="Art/Back.png") return true;
        ++stage;
        return true;
    }
    if (page_!="front") { choose({"/pages/front"}); return true; }
    if (drawn_!="Art/Front.png") return true;

    auto event=[&](wxEventType type, Vec2 p) {
        const auto v=view_.view().apply(p);
        const auto scale=canvas_->GetContentScaleFactor();
        wxMouseEvent e(type);
        e.SetPosition({wxRound(double(v.x)/scale),wxRound(double(v.y)/scale)});
        return e;
    };
    auto drag=[&](Vec2 from, Vec2 to) {
        auto press=event(wxEVT_LEFT_DOWN,from);
        down(press);
        auto move=event(wxEVT_MOTION,to);
        motion(move);
        auto release=event(wxEVT_LEFT_UP,to);
        up(release);
    };
    auto pressKey=[&](int code) { wxKeyEvent e(wxEVT_KEY_DOWN); e.m_keyCode=code; key(e); };
    auto action=[&](const wxString& title) {
        const auto& list=actions_->commands();
        const auto found=std::ranges::find(list,title,&Command::label);
        if (found==list.end() || !found->enabled) return false;
        auto* button=actions_->button(std::size_t(found-list.begin()));
        wxCommandEvent click(wxEVT_BUTTON,button->GetId());
        click.SetEventObject(button);
        button->GetEventHandler()->ProcessEvent(click);
        return true;
    };
    auto source=[&](const std::string& name) {
        const auto* sprite=sheet_.named(name);
        return sprite && sprite->source ? *sprite->source : RectI{};
    };
    auto undo=[&] {
        if (!owner_.undo()) return false;
        sync(false);
        return true;
    };
    if (stage==1) {
        // Navigation is not an edit.
        if (doc_->modified() || !actions_->reachable()) return failure(__LINE__);
        fit_=true;
        fitView();
        const auto text=doc_->text;
        // Draw a sprite over whole pixels. Escape leaves no trace.
        tool_=Tool::Create;
        refresh();
        {
            auto press=event(wxEVT_LEFT_DOWN,{40.5f,2.5f});
            down(press);
            auto move=event(wxEVT_MOTION,{50.5f,9.5f});
            motion(move);
            if (rects_.empty()) return failure(__LINE__);
            pressKey(WXK_ESCAPE);
            auto release=event(wxEVT_LEFT_UP,{50.5f,9.5f});
            up(release);
            if (doc_->text!=text || canvas_->HasCapture()) return failure(__LINE__);
        }
        drag({40.5f,2.5f},{49.5f,13.5f});
        if (source("sprite")!=RectI{40,2,10,12} || primary()!="/sprites/sprite") return failure(__LINE__);
        tool_=Tool::Select;
        refresh();
        // Move, then resize with the bottom right handle. Each drag is one undo step.
        drag({45.f,5.f},{47.f,6.f});
        if (source("sprite")!=RectI{42,3,10,12}) return failure(__LINE__);
        drag({52.f,15.f},{55.f,17.f});
        if (source("sprite")!=RectI{42,3,13,14}) return failure(__LINE__);
        if (!undo() || source("sprite")!=RectI{42,3,10,12} || primary()!="/sprites/sprite") return failure(__LINE__);
        // The page is the limit.
        drag({45.f,5.f},{200.f,5.f});
        if (source("sprite")!=RectI{54,3,10,12} || !undo()) return failure(__LINE__);
        // The pivot starts at the top left and may leave the sprite.
        drag({42.f,3.f},{38.f,8.f});
        if (sheet_.named("sprite")->pivot!=Vec2{-4,5}) return failure(__LINE__);
        const auto* target=sheet_.sprite(primary());
        if (!target || !action("Pivot Bottom Centre") || sheet_.named("sprite")->pivot!=Vec2{5,12}) return failure(__LINE__);
        pressKey(WXK_RIGHT);
        if (source("sprite").x!=43) return failure(__LINE__);
        ++stage;
        return true;
    }
    if (stage==2) {
        // A grid on the page that already has a manual sprite.
        choose({"/pages/front"});
        if (!createGrid({std::array{0,0},std::array{8,8},std::array{0,0},4,2},{4,8}) || primary()!="/grids/0") return failure(__LINE__);
        if (!apply([](SheetEdit& edit) { return edit.nameCells(0,{{0,"walk_01"},{1,"walk_02"},{2,"walk_03"},{5,"turn"}}); })) return failure(__LINE__);
        drag({12,4},{12,4});
        if (primary()!="/grids/0/names/1" || selected_.size()!=1) return failure(__LINE__);
        // An unused cell can be selected. Its explorer row is the grid.
        drag({28,4},{28,4});
        if (primary()!="/grids/0/names/3" || nodeKey()!="/grids/0" || pivotKeys().size()) return failure(__LINE__);
        // A marquee takes the first two columns of both rows.
        drag({30,14},{34,20});
        choose({});
        drag({36,20},{2,2});
        if (selected_.size()!=8) return failure(__LINE__);
        choose({"/grids/0/names/0","/grids/0/names/1"});
        if (!action("Pivot Centre") || !sheet_.named("walk_01")->ownPivot || sheet_.named("walk_02")->pivot!=Vec2{4,4} ||
            sheet_.named("walk_03")->ownPivot || sheet_.named("walk_03")->pivot!=Vec2{4,8}) return failure(__LINE__);
        choose({"/grids/0/names/1"});
        if (!action("Reset Pivot") || sheet_.named("walk_02")->ownPivot) return failure(__LINE__);
        // The grid's pivot reaches the cells that inherit it, and only those.
        choose({"/grids/0"});
        drag({4,8},{6,8});
        if (sheet_.grids[0].pivot!=Vec2{6,8} || sheet_.named("walk_02")->pivot!=Vec2{6,8} ||
            sheet_.named("walk_01")->pivot!=Vec2{4,4}) return failure(__LINE__);
        // Cell size, position, number of columns.
        drag({8,8},{9,10});
        if (sheet_.grids[0].cell!=std::array{9,10} || !undo()) return failure(__LINE__);
        drag({20,12},{23,14});
        if (sheet_.grids[0].origin!=std::array{3,2} || primary()!="/grids/0" || !undo()) return failure(__LINE__);
        const float away=dip(10)/view_.zoom;
        drag({32+away,16+away},{40+away,16+away});
        if (sheet_.grids[0].columns!=5 || sheet_.named("turn")->cell!=6 || !undo()) return failure(__LINE__);
        // One sprite on its own, with its pivot outside the frame of the page view.
        choose({"/grids/0/names/0"});
        isolated_=true;
        fit_=true;
        fitView();
        if (!subject() || view_.zoom<=2) return failure(__LINE__);
        drag({4,4},{2,6});
        if (sheet_.named("walk_01")->pivot!=Vec2{2,6} || !undo()) return failure(__LINE__);
        isolated_=false;
        fitView();
        pressKey(WXK_ESCAPE);
        if (primary()!="/grids/0") return failure(__LINE__);
        {
            // New Grid divides the page over the typed columns and rows, and refuses what cannot fit.
            // Name Cells proposes names for the unused cells.
            Answers answers;
            answers.answer=wxID_OK;
            choose({"/pages/front"});
            answers.typed={"65","1"};
            addGrid();
            if (answers.usable || sheet_.grids.size()!=1) return failure(__LINE__);
            answers.typed={"2","1"};
            addGrid();
            if (answers.title!="New Grid" || sheet_.grids.size()!=2 || sheet_.grids[1].cell!=std::array{32,32} ||
                sheet_.grids[1].columns!=2 || sheet_.grids[1].pivot!=Vec2{16,32} || !undo()) return failure(__LINE__);
            choose({"/grids/0"});
            nameCells(0);
            if (answers.title!="Name Cells" || !sheet_.named("sprite_04") || !sheet_.named("walk_03") || !undo()) return failure(__LINE__);
            answers.answer=wxID_NO;
            const auto fresh=createSheet(this,owner_);
            if (!fresh || !roomSource(*fresh).is_object()) return failure(__LINE__);
        }
        ++stage;
        return true;
    }
    return true;
}

bool ResourceDesk::sheetSmoke(int& stage, bool& done)
{
    const Unexpected guard;
    auto fail=[&](int at) { std::fprintf(stderr,"Spritesheet desk failed at line %d\n",at); return false; };
    auto* page=active();
    auto* panel=page ? dynamic_cast<SheetPanel*>(page->visual) : nullptr;
    auto refresh=[&] { update(); updateTree(); };
    auto row=[&](const std::string& key) {
        const Target target{sheetFile,key};
        if (!project_.rows.contains(target)) return false;
        choose(project_,project_.rows.at(target));
        return page->visual->nodeKey()==key;
    };
    auto set=[&](const char* name, const wxString& value) {
        const bool changed=fields_->GetPropertyByName(name) && fields_->ChangePropertyValue(name,wxVariant(value));
        inspect();
        return changed;
    };
    auto read=[&](const std::string& file) { return roomSource(session_->source(file)); };
    if (stage==0) {
        if (!session_->folder("Art") ||
            !writeImage(session_->absolute("Art/Front.png"),64,32,200) || !writeImage(session_->absolute("Art/Back.png"),40,40,20) ||
            !session_->refresh()) return fail(__LINE__);
        // An unfinished sheet opens in Design and can be completed there.
        if (!session_->create(sheetFile,initialSource(Kind::Sheet,""),false)) return fail(__LINE__);
        update();
        page=show(sheetFile);
        panel=page ? dynamic_cast<SheetPanel*>(page->visual) : nullptr;
        if (!panel || !page->designing() || page->doc->modified()) return fail(__LINE__);
        visualSelection();
        if (!fields_->IsShown() || !fields_->GetPropertyByName("incomplete")) return fail(__LINE__);
        if (!panel->smoke(stage) || read(sheetFile).at("pages").size()!=2 || !session_->save(sheetFile)) return fail(__LINE__);
        refresh();
        // Rows are there before anything uses the sheet.
        if (!project_.rows.contains({sheetFile,"/pages/front"})) return fail(__LINE__);
        // They stay when the sheet is closed. Otherwise saved work looks lost.
        if (!closePages(true)) return fail(__LINE__);
        update();
        if (!project_.rows.contains({sheetFile,""}) || !project_.rows.contains({sheetFile,"/pages/front"})) return fail(__LINE__);
        select(sheetFile);
        if (source_!=&project_) return fail(__LINE__);
        page=show(sheetFile);
        if (!page || !page->designing()) return fail(__LINE__);
        refresh();
        return true;
    }
    if (!panel) return fail(__LINE__);
    if (stage==1 || stage==2 || stage==4) return panel->smoke(stage);
    if (stage==3) {
        // Explorer rows: page, grid, cell and manual sprite. Properties follow each of them.
        {
            // An animation, a rig and a room use the sheet from here on.
            if (!session_->create(animationFile,R"({"version":1,"spritesheets":{"art":"Art/Test.sprites.json"},"clips":{"walk":{"fps":8,"loop":true,
                "frames":[{"sheet":"art","sprite":"walk_01"},{"sheet":"art","sprite":"walk_02"}]}}})",false) ||
                !session_->create(rigFile,R"({"version":1,"spritesheets":{"art":"Art/Test.sprites.json"},
                "nodes":[{"name":"root"},{"name":"body","parent":"root","sprite":{"sheet":"art","sprite":"turn"}}]})",false))
                return fail(__LINE__);
            Json start=read("Rooms/Start.room.json");
            start["objects"]=Json::array({Json{{"id","walker"},{"animation_resources",{{"main",animationFile}}},
                {"animations",{{"walk",{{"resource","main"},{"clip","walk"}}}}},{"default_animation","walk"},{"position",{8,8}}}});
            if (!session_->open("Rooms/Start.room.json") || !session_->edit("Rooms/Start.room.json",start.dump(2)) ||
                !session_->saveAll()) return fail(__LINE__);
            refresh();
            page=show(sheetFile);
        }
        if (!row("/pages/front") || !fields_->GetPropertyByName("image")) return fail(__LINE__);
        if (!row("/grids/0") || !set("sx","1") || read(sheetFile)["grids"][0]["spacing"]!=Json{1,0} || !session_->undo()) return fail(__LINE__);
        refresh();
        if (!row("/grids/0/names/1") || !set("px","1.5") || !set("py","-2") ||
            read(sheetFile)["grids"][0]["pivots"]["walk_02"]!=Json{1.5,-2}) return fail(__LINE__);
        refresh();
        if (!row("/sprites/sprite") || !set("w","9") || read(sheetFile)["sprites"]["sprite"]["source"][2]!=9) return fail(__LINE__);
        // A rename reaches the animation, in one undo step with the sheet, and keeps the pivot.
        if (!row("/grids/0/names/1") || !set("name","stride")) return fail(__LINE__);
        refresh();
        if (read(animationFile)["clips"]["walk"]["frames"][1]["sprite"]!="stride" ||
            !read(sheetFile)["grids"][0]["pivots"].contains("stride") || panel->nodeKey()!="/grids/0/names/1") return fail(__LINE__);
        if (!session_->undo()) return fail(__LINE__);
        refresh();
        if (read(animationFile)["clips"]["walk"]["frames"][1]["sprite"]!="walk_02" || !read(sheetFile)["grids"][0]["pivots"].contains("walk_02") ||
            !session_->redo()) return fail(__LINE__);
        refresh();
        page=show(sheetFile);
        {
            // A used sprite asks for a replacement. Cancel changes nothing.
            const auto before=page->doc->text;
            Answers answers;
            choose(project_,project_.rows.at({sheetFile,"/grids/0/names/1"}));
            if (!page->visual->treeKey(WXK_DELETE,false) || answers.title!="Sprites in Use" || page->doc->text!=before) return fail(__LINE__);
            answers.answer=wxID_OK;
            if (!page->visual->treeKey(WXK_DELETE,false) || page->doc->text==before) return fail(__LINE__);
        }
        refresh();
        if (read(animationFile)["clips"]["walk"]["frames"][1]["sprite"]!="sprite" || read(sheetFile)["grids"][0]["pivots"].contains("stride") ||
            !session_->undo()) return fail(__LINE__);
        refresh();
        page=show(sheetFile);
        // Modes share one document and one selection.
        page->showSource(false);
        if (page->designing()) return fail(__LINE__);
        page->showSource(true);
        if (!page->editor()->GetText().Contains("stride")) return fail(__LINE__);
        auto edited=read(sheetFile);
        edited["sprites"]["sprite"]["pivot"]={3,4};
        if (!session_->edit(sheetFile,edited.dump(2))) return fail(__LINE__);
        refresh();
        page->design();
        if (!row("/sprites/sprite") || fields_->GetPropertyValueAsString("px")!="3") return fail(__LINE__);
        if (!session_->saveAll()) return fail(__LINE__);
        refresh();
        // The edited sheet, its animation and the room that shows it build as they are.
        if (!command(BuildGame)) return fail(__LINE__);
        stage=7;
        return true;
    }
    if (stage==7) {
        if (build_->active()) return true;
        if (build_->state()!=State::Succeeded || !build_->clean()) {
            std::fprintf(stderr,"%s\n",utf8(output_->GetValue()).c_str());
            return fail(__LINE__);
        }
        page=show(sheetFile);
        stage=4;
        return true;
    }
    if (stage==5) {
        // Saved, closed and opened again.
        const auto saved=session_->source(sheetFile);
        if (!closePages(true)) return fail(__LINE__);
        page=show(sheetFile);
        panel=page ? dynamic_cast<SheetPanel*>(page->visual) : nullptr;
        if (!panel || !page->designing() || page->doc->text!=saved || page->doc->modified()) return fail(__LINE__);
        // A smaller image keeps the sprites that no longer fit, and says so.
        if (!writeImage(session_->absolute("Art/Front.png"),32,16,200) || !session_->refresh()) return fail(__LINE__);
        refresh();
        auto reported=[&](const std::string& key) {
            return std::ranges::any_of(panel->diagnostics(),[&](const auto& p) { return p.pointer==key && p.severity==Severity::Error; });
        };
        if (page->doc->text!=saved || !reported("/sprites/sprite") || !row("/sprites/sprite")) return fail(__LINE__);
        // It is repaired in steps, also while the other page has no image.
        if (!fs::remove(session_->absolute("Art/Back.png")) || !session_->refresh()) return fail(__LINE__);
        refresh();
        if (!reported("/pages/back") || !row("/sprites/sprite") || !set("x","20")) return fail(__LINE__);
        refresh();
        if (!row("/sprites/sprite") || !set("w","8")) return fail(__LINE__);
        refresh();
        if (read(sheetFile)["sprites"]["sprite"]["source"][0]!=20) return fail(__LINE__);
        // Properties shows each value as it is written, and changes only the edited one.
        auto broken=read(sheetFile);
        broken["sprites"]["sprite"]["source"]={20,1,"invalid",4};
        broken["sprites"]["sprite"]["pivot"]={"left",3};
        broken["grids"][0]["origin"]={nullptr,2};
        if (!session_->edit(sheetFile,broken.dump(2))) return fail(__LINE__);
        refresh();
        auto shown=[&](const char* name,const char* value) {
            const auto* property=fields_->GetPropertyByName(name);
            return property && property->GetValueAsString()==value;
        };
        if (!row("/sprites/sprite") || !shown("x","20") || !shown("w","invalid") || !shown("h","4") || !shown("px","left") || !shown("py","3"))
            return fail(__LINE__);
        if (!set("w","8") || read(sheetFile)["sprites"]["sprite"]["source"]!=Json({20,1,8,4})) return fail(__LINE__);
        refresh();
        if (!row("/sprites/sprite") || !set("py","2") || read(sheetFile)["sprites"]["sprite"]["pivot"]!=Json({"left",2})) return fail(__LINE__);
        refresh();
        if (!row("/grids/0") || !shown("ox","") || !shown("oy","2") || !set("oy","1") ||
            read(sheetFile)["grids"][0]["origin"]!=Json({nullptr,1})) return fail(__LINE__);
        ++stage;
        return true;
    }
    if (stage==6 || stage==8) {
        // The largest sheet, with everything selected. Painted between the two stages.
        constexpr int side=128;
        wxStopWatch watch;
        auto lap=[&](const char* what) { std::printf("Largest sheet: %s %ld ms\n",what,watch.Time()); watch.Start(); };
        if (stage==6) {
            Json names=Json::array();
            for (int i=0;i<side*side;++i) names.push_back("c"+std::to_string(i));
            const Json large{{"version",1},{"pages",{{"front","Art/Front.png"}}},{"grids",{{{"page","front"},{"origin",{0,0}},
                {"cell_size",{4,4}},{"columns",side},{"rows",side},{"names",names}}}}};
            if (!writeImage(session_->absolute("Art/Front.png"),side*4,side*4,200) || !session_->refresh() ||
                !session_->edit(sheetFile,large.dump())) return fail(__LINE__);
            watch.Start();
            refresh();
            lap("open");
            if (!row("/grids/0")) return fail(__LINE__);
            lap("select grid");
            if (!panel->selectCells(0) || panel->selected().size()!=std::size_t(side*side)) return fail(__LINE__);
            lap("select every cell");
            stage=8;
            return true;
        }
        if (panel->overlayTime()<0) return true; // Not painted yet.
        std::printf("Largest sheet: paint overlay %ld ms\n",panel->overlayTime());
        watch.Start();
        if (!set("px","2")) return fail(__LINE__);
        lap("change every pivot");
        refresh();
        if (panel->selected().size()!=std::size_t(side*side) || read(sheetFile)["grids"][0]["pivots"].size()!=std::size_t(side*side))
            return fail(__LINE__);
        lap("refresh");
        if (!command(wxID_UNDO)) return fail(__LINE__);
        lap("undo");
        stage=9;
        return true;
    }
    if (!session_->saveAll() || !closePages(true)) return fail(__LINE__);
    for (const auto* file : {"Art/Front.png",sheetFile.c_str(),animationFile.c_str(),rigFile.c_str(),"Art"})
        if (auto removed=fs::remove(session_->absolute(file)); !removed) return fail(__LINE__);
    done=true;
    return true;
}
} // namespace kit
