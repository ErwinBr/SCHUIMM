#include "../../Applications/ToolMain.h"
#include "Editor/Build.h"
#include "Editor/Inventory.h"
#include "Platform/FileSystem/FileSystem.h"
#include <cstdio>
#include <cstring>
#include "Core/Common/Sha256.h"
#ifndef _WIN32
#include <unistd.h>
#include <cerrno>
#endif
#include <thread>

using namespace schuimm;
using namespace schuimm::editor;
#define REQUIRE_EXPORT(expr) do { if (!(expr)) { std::fprintf(stderr,"Export test failed at %d: %s\n",__LINE__,#expr); return 1; } } while(false)

int toolMain(int argc, char** argv)
{
    if (argc != 4) return 2;
    const auto tools = HostTools::beside(argv[1]);
    const auto root = path::normalise(argv[2]);
    REQUIRE_EXPORT(fs::createDirectory(root,true));
    const auto local = path::join(root,"Local");
    auto starter = createProject({root,"Port & Café","harbour",640,360,true,true});
    if (!starter) std::puts(starter.error().message.c_str());
    REQUIRE_EXPORT(starter && !createProject({root,"Port & Café","harbour"}));
    auto empty = createProject({root,"Minimal","minimal"});
    auto actor = loadProject(path::normalise(argv[3]));
    REQUIRE_EXPORT(empty && actor);
    {
        Session sample(*starter);
        REQUIRE_EXPORT(sample.refresh());
        auto moved = sample.move("Rooms","Scenes");
        if (!moved) std::fprintf(stderr,"Move: %s\n",moved.error().message.c_str());
        REQUIRE_EXPORT(moved);
        REQUIRE_EXPORT(sample.undo());
        auto script = sample.open("Scripts/Game.sch");
        REQUIRE_EXPORT(script);
        REQUIRE_EXPORT(sample.edit("Scripts/Game.sch",(*script)->text+"\n"));
        REQUIRE_EXPORT(sample.save("Scripts/Game.sch"));
    }
    const auto runtimes = path::join(argv[1],"Runtimes");
    REQUIRE_EXPORT(!checkRuntime(runtimes,"../Windows-x64"));
    for (const auto* name : releaseTargets) {
        auto check = checkRuntime(runtimes,name);
        if (!check) std::puts(check.error().message.c_str());
        REQUIRE_EXPORT(check);
    }
    // Work on a private copy when injecting corrupt files. Recompute the digest
    // for architecture damage to exercise the parser independently of hashing.
    const std::string windows = "Windows-x64";
    const auto broken = path::join(root,windows);
    REQUIRE_EXPORT(fs::createDirectory(broken,true));
    REQUIRE_EXPORT(!checkRuntime(root,windows));
    const auto original = path::join(runtimes,windows);
    for (auto file : {"Notices.txt","Player","Package.json"}) {
        auto bytes = fs::readFile(path::join(original,file));
        REQUIRE_EXPORT(bytes && fs::writeFile(path::join(broken,file),*bytes));
    }
    REQUIRE_EXPORT(checkRuntime(root,windows));
    const auto metadata = path::join(broken,"Package.json");
    auto manifest = readText(metadata);
    REQUIRE_EXPORT(manifest);
    auto malformed = *manifest;
    auto revision = malformed.find("compatibility");
    REQUIRE_EXPORT(revision != std::string::npos);
    malformed[revision] = 'X';
    REQUIRE_EXPORT(fs::writeFile(metadata,std::as_bytes(std::span(malformed))) && !checkRuntime(root,windows));
    for (std::string_view key : {"\"build\": \"","\"toolchain\": \"","\"source\": \"","\"configuration\": \"","\"requirements\": \"","\"format\": ","\"archive\": ","\"compatibility\": \""}) {
        malformed = *manifest;
        const auto start = malformed.find(key);
        REQUIRE_EXPORT(start != std::string::npos);
        auto& byte = malformed.at(start + key.size());
        byte = byte == '9' ? '8' : '9';
        REQUIRE_EXPORT(fs::writeFile(metadata,std::as_bytes(std::span(malformed))) && !checkRuntime(root,windows));
    }
    auto player = fs::readFile(path::join(broken,"Player"));
    REQUIRE_EXPORT(player && player->size() > 512);
    auto digest = toHex(Sha256::of(*player));
    const auto at = manifest->find(digest);
    REQUIRE_EXPORT(at != std::string::npos);
    REQUIRE_EXPORT(fs::writeFile(metadata,std::as_bytes(std::span(*manifest))));
    for (auto offset : {60u,0u}) {
        (*player)[offset] ^= std::byte{1};
        REQUIRE_EXPORT(fs::writeFile(path::join(broken,"Player"),*player) && !checkRuntime(root,windows));
        manifest->replace(at,64,toHex(Sha256::of(*player)));
        REQUIRE_EXPORT(fs::writeFile(metadata,std::as_bytes(std::span(*manifest))) && !checkRuntime(root,windows));
        (*player)[offset] ^= std::byte{1};
    }
    REQUIRE_EXPORT(checkRuntime(runtimes,windows));
    for (const auto* target : {"macOS-x64","macOS-arm64","Linux-x64"}) {
        const auto source = path::join(runtimes,target);
        const auto copy = path::join(root,target);
        auto binary = fs::readFile(path::join(source,"Player"));
        auto notices = fs::readFile(path::join(source,"Notices.txt"));
        auto doc = readText(path::join(source,"Package.json"));
        REQUIRE_EXPORT(binary && binary->size()>512 && notices && doc && fs::createDirectory(copy,true));
        const auto index = doc->find(toHex(Sha256::of(*binary)));
        REQUIRE_EXPORT(index != std::string::npos);
        (*binary)[std::string_view(target) == "Linux-x64" ? 18 : 4] ^= std::byte{1};
        doc->replace(index,64,toHex(Sha256::of(*binary)));
        REQUIRE_EXPORT(fs::writeFile(path::join(copy,"Player"),*binary) &&
                       fs::writeFile(path::join(copy,"Notices.txt"),*notices) &&
                       fs::writeFile(path::join(copy,"Package.json"),std::as_bytes(std::span(*doc))));
        REQUIRE_EXPORT(!checkRuntime(root,target));
    }
    for (const auto* project : {&*starter,&*empty,&*actor}) {
        Session session(*project);
        REQUIRE_EXPORT(session.refresh());
        auto game = session.open(project->game);
        REQUIRE_EXPORT(game);
        if (project == &*empty) {
            REQUIRE_EXPORT(!releaseStem((*game)->text) && !session.index().contains("Beacon.png"));
            auto png = fs::readFile(path::join(starter->assetRoot(),"Beacon.png"));
            REQUIRE_EXPORT(png && fs::writeFile(session.absolute("Beacon.png"),*png));
            auto text = (*game)->text;
            text.insert(1,R"("export":{"name":"A < B & 星","identifier":"org.example.minimal","icon":"Beacon.png","file":"Minimal"},)");
            REQUIRE_EXPORT(session.edit(project->game,text));
        }
        const auto dest = path::join(root,project == &*empty ? "Bare" : project == &*starter ? "Starter" : "Demo");
        REQUIRE_EXPORT(fs::createDirectory(dest,true));
        Build build(session,tools,local);
        ExportPlan plan{dest,{std::begin(releaseTargets),std::end(releaseTargets)},{}};
        auto wait = [&] {
            auto until = std::chrono::steady_clock::now()+std::chrono::seconds(120);
            while (build.active() && std::chrono::steady_clock::now()<until) {
                build.tick();
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            auto output = build.takeOutput();
            std::puts(output.c_str());
            return build.state() == State::Succeeded;
        };
        REQUIRE_EXPORT(session.startScan(true));
        REQUIRE_EXPORT(build.exportGame(plan) && !build.clean() && wait() && build.id() == 1 && !(*game)->modified());
        auto stem = releaseStem((*game)->text);
        auto archive = fs::readFile(build.archive());
        REQUIRE_EXPORT(stem && archive);
        const auto verified = toHex(Sha256::of(*archive));
        REQUIRE_EXPORT(fs::writeFile(path::join(dest,"Archive.sha256"),std::as_bytes(std::span(verified))));
        for (const auto& target : plan.targets) {
            const auto directory = path::join(dest,target);
            const auto prefix = target.starts_with("macOS") ? *stem+".app/Contents/Resources/" : "";
            auto data = fs::readFile(path::join(directory,prefix+*stem+".schuimm"));
            REQUIRE_EXPORT(data && *data == *archive);
        }
        if (project == &*empty) {
            for (const auto* target : {"macOS-x64","macOS-arm64"}) {
                const auto bundle = path::join(path::join(dest,target),"Minimal.app/Contents");
                auto plist = readText(path::join(bundle,"Info.plist"));
                REQUIRE_EXPORT(plist && plist->contains("org.example.minimal") &&
                    plist->contains("A &lt; B &amp; 星") && plist->contains("Minimal.icns") &&
                    plist->contains(std::string_view(target) == "macOS-x64" ? ">10.13<" : ">11.0<"));
                auto icon = fs::readFile(path::join(bundle,"Resources/Minimal.icns"));
                REQUIRE_EXPORT(icon && icon->size()>8 && std::memcmp(icon->data(),"icns",4)==0);
#ifndef _WIN32
                REQUIRE_EXPORT(::access(path::join(bundle,"MacOS/Minimal").c_str(),X_OK)==0);
#endif
            }
            const auto linuxDir = path::join(dest,"Linux-x64");
            auto desktop = readText(path::join(linuxDir,"org.example.minimal.desktop.in"));
            REQUIRE_EXPORT(desktop && desktop->contains("A < B & 星") && desktop->contains("Icon=org.example.minimal"));
            REQUIRE_EXPORT(fs::fileInfo(path::join(linuxDir,"icons/hicolor/256x256/apps/org.example.minimal.png")));
#ifndef _WIN32
            REQUIRE_EXPORT(::access(path::join(linuxDir,"Minimal").c_str(),X_OK)==0);
            REQUIRE_EXPORT(::access(path::join(linuxDir,"install-desktop-entry.sh").c_str(),X_OK)==0);
#endif
        }
        if (project != &*starter) continue;
        plan.targets = {"Linux-x64"};
        REQUIRE_EXPORT(build.exportGame(plan) && !wait());
        plan.replace.insert("Linux-x64");
        const auto folder = path::join(dest,"Linux-x64");
        for (auto file : {".DS_Store","desktop.ini","icons/hicolor/Thumbs.db"})
            REQUIRE_EXPORT(fs::writeFile(path::join(folder,file),{}));
        REQUIRE_EXPORT(build.exportGame(plan) && wait());
        const auto unsafe = path::join(folder,".DS_Store");
        REQUIRE_EXPORT(fs::createDirectory(unsafe,true));
        REQUIRE_EXPORT(build.exportGame(plan) && !wait() && fs::remove(unsafe));
        const auto hidden = path::join(folder,".DS_Store.mine");
        REQUIRE_EXPORT(fs::writeFile(hidden,{}) && build.exportGame(plan) && !wait() && fs::remove(hidden));
        const auto program = path::join(folder,*stem);
#ifndef _WIN32
        if (::symlink(program.c_str(),unsafe.c_str())==0) {
            REQUIRE_EXPORT(build.exportGame(plan) && !wait() && ::unlink(unsafe.c_str())==0);
        } else REQUIRE_EXPORT(errno == ENOTSUP || errno == EOPNOTSUPP);
        if (::link(program.c_str(),unsafe.c_str())==0) {
            REQUIRE_EXPORT(build.exportGame(plan) && !wait() && ::unlink(unsafe.c_str())==0);
        } else REQUIRE_EXPORT(errno == ENOTSUP || errno == EOPNOTSUPP);
#endif
        auto saved = fs::readFile(program);
        REQUIRE_EXPORT(saved && fs::writeFile(program,{}) && build.exportGame(plan) && !wait());
        REQUIRE_EXPORT(fs::writeFile(program,*saved));
        REQUIRE_EXPORT(build.exportGame(plan) && wait());
        REQUIRE_EXPORT(build.exportGame(plan));
        build.cancel();
        REQUIRE_EXPORT(!wait() && build.state() == State::Cancelled);
        const auto extra = path::join(dest,"Linux-x64/mine");
        REQUIRE_EXPORT(fs::writeFile(extra,{}));
        REQUIRE_EXPORT(build.exportGame(plan) && !wait() && fs::fileInfo(extra));
        REQUIRE_EXPORT(fs::remove(extra));
        auto script = session.open("Scripts/Game.sch");
        REQUIRE_EXPORT(script);
        const auto good = (*script)->text;
        const auto receipt = path::join(dest,"Linux-x64/Release.json");
        auto before = readText(receipt);
        REQUIRE_EXPORT(before && session.edit("Scripts/Game.sch","func start_game():\n\tbroken()\n"));
        REQUIRE_EXPORT(build.exportGame(plan) && !wait() && readText(receipt).value_or("") == *before);
        REQUIRE_EXPORT(session.edit("Scripts/Game.sch",good));
        {
            Lease competing;
            REQUIRE_EXPORT(competing.acquire(path::join(dest,".schuimm-export.lock")));
            REQUIRE_EXPORT(build.exportGame(plan) && !wait() && readText(receipt).value_or("") == *before);
        }
        // Simulate interruption between backup and publication. A later export
        // must never remove the previous release or claim another job's staging.
        const auto old = path::join(dest,"Linux-x64.previous-interrupted");
        const auto abandoned = path::join(dest,".preparing-Linux-x64-interrupted");
        REQUIRE_EXPORT(fs::rename(path::join(dest,"Linux-x64"),old) && fs::createDirectory(abandoned,true));
        REQUIRE_EXPORT(build.exportGame(plan) && wait() && fs::linkInfo(abandoned));
        REQUIRE_EXPORT(readText(path::join(old,"Release.json")).value_or("") == *before);
        before = readText(receipt);
        REQUIRE_EXPORT(before);
        // An external writer arriving after preflight must block replacement.
        REQUIRE_EXPORT(build.exportGame(plan));
        for (int i=0; i<6000 && build.active() && build.state()!=State::Exporting; ++i) {
            build.tick();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        REQUIRE_EXPORT(build.state() == State::Exporting && fs::writeFile(extra,{}));
        REQUIRE_EXPORT(!wait() && fs::fileInfo(extra) && readText(receipt).value_or("") == *before);
        REQUIRE_EXPORT(fs::remove(extra));
        REQUIRE_EXPORT(build.exportGame(plan));
        for (int i=0; i<6000 && build.active() && build.state()!=State::Exporting; ++i) {
            build.tick();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        REQUIRE_EXPORT(build.state() == State::Exporting && !build.clean());
        build.cancel();
        REQUIRE_EXPORT(!wait() && build.state() == State::Cancelled && readText(receipt).value_or("") == *before);
#ifndef _WIN32
        auto linked = path::join(root,"Link");
        if (::symlink(dest.c_str(),linked.c_str()) == 0) {
            plan.destination = linked;
            REQUIRE_EXPORT(build.exportGame(plan) && !wait());
            REQUIRE_EXPORT(::unlink(linked.c_str()) == 0);
        } else REQUIRE_EXPORT(errno == ENOTSUP || errno == EOPNOTSUPP);
#endif
        plan.destination = project->assetRoot();
        REQUIRE_EXPORT(build.exportGame(plan) && !wait());
    }
    return 0;
}
