#include "Editor/Export.h"
#include "Editor/Brand.h"
#include "Editor/Inventory.h"
#include "Editor/Storage.h"
#include "Adventure/GameRecords.h"
#include "Core/Common/Sha256.h"
#include "Platform/FileSystem/Transfer.h"
#include "Resource/AssetLocator.h"
#include "ReleaseTemplates.h"
#include <algorithm>
#include <cstring>

namespace schuimm::editor {
namespace {
using json::Json;
using adventure::ExportSettings;
using path::join;
auto invalid(std::string reason) { return makeError(ErrorCode::InvalidData, std::move(reason)); }
std::string minimum(const std::string& target)
{
    if (target == "macOS-x64") return "10.13";
    if (target == "macOS-arm64") return "11.0";
    if (target == "Windows-x64") return "7";
    return "Linux X11, glibc 2.38, GLIBCXX 3.4.31, CXXABI 1.3.15";
}

bool regular(const std::string& file)
{
    auto info = fs::linkInfo(file);
    auto stamp = fs::fileStamp(file);
    return info && info->type == fs::FileType::Regular && stamp && stamp->links == 1;
}

Status safeFolder(std::string folder)
{
    if (!path::isAbsolute(folder) || folder != path::normalise(folder) || folder.contains('\0'))
        return invalid("Select an absolute folder with no traversal.");
    for (;;) {
        auto info = fs::linkInfo(folder);
        if (!info || info->type != fs::FileType::Directory) return invalid("Missing or linked directory: " + folder);
        auto parent = path::parent(folder);
        if (parent == folder) return {};
        folder = parent;
    }
}

struct Runtime { Bytes player, notices; };

Result<Runtime> package(const std::string& packages, const std::string& target)
{
    if (std::ranges::find(releaseTargets, target) == std::end(releaseTargets)) return invalid("Unknown target.");
    const auto root = join(packages,target);
    if (auto s = safeFolder(root); !s) return std::unexpected(s.error());
    auto files = fs::listDirectory(root);
    if (!files || files->size() != 3 || !regular(join(root,"Package.json")) ||
        !regular(join(root,"Player")) || !regular(join(root,"Notices.txt"))) return invalid("Incomplete runtime package.");
    auto doc = readDocument(join(root,"Package.json"));
    auto bytes = fs::readFile(join(root,"Player"),128u<<20);
    auto notices = fs::readFile(join(root,"Notices.txt"),4u<<20);
    if (!doc || !bytes || bytes->size() < 512 || !notices || notices->empty()) return invalid("Cannot read runtime files.");
    if (!doc->is_object() || !(*doc)["toolchain"].is_string() || !(*doc)["requirements"].is_string())
        return invalid("Missing package provenance.");
    const auto compiler = (*doc)["toolchain"].get<std::string>();
    const auto requirements = (*doc)["requirements"].get<std::string>();
    const bool linuxTarget = target == "Linux-x64";
    if (compiler.empty() || compiler.size()>96 ||
        (linuxTarget ? (!requirements.starts_with("GLIBC_") || !requirements.contains(" GLIBCXX_") ||
                        !requirements.contains(" CXXABI_") || !requirements.contains("libX11.so.6") ||
                        !requirements.contains("libGLX.so.0") || requirements.size()>512)
                     : requirements != (target == "Windows-x64" ? "static-crt" : "system")))
        return invalid("Unsupported runtime requirements.");
    const auto build = toHex(Sha256::of(SCHUIMM_PROVENANCE "|" + target + "|Release|" + compiler +
                                         "|" + minimum(target) + "|" + requirements));
    const Json expected{{"format",2},{"build",build},{"source",SCHUIMM_PROVENANCE},{"configuration","Release"},
        {"toolchain",compiler},{"requirements",requirements},{"target",target},{"minimum",minimum(target)},{"engine",SCHUIMM_VERSION},
        {"compatibility",SCHUIMM_COMPAT},{"archive",1},{"gameRecord",2},
        {"files",{{"Player",{{"role","launcher"},{"mode",493},{"sha256",toHex(Sha256::of(*bytes))}}},
                  {"Notices.txt",{{"role","notices"},{"mode",420},{"sha256",toHex(Sha256::of(*notices))}}}}}};
    if (*doc != expected) return invalid("Damaged or incompatible package. Restore the matching runtime from this DevKit build.");
    const auto* b = bytes->data();
    const auto number = [&](std::size_t offset) {
        std::uint32_t n = 0;
        for (int i=0; i<4; ++i) n |= std::to_integer<std::uint32_t>(b[offset+i]) << (8*i);
        return n;
    };
    if (target == "Windows-x64") {
        if (auto s = windowsBrand(*bytes,nullptr,nullptr); !s) return std::unexpected(s.error());
    } else if (target == "Linux-x64") {
        if (std::memcmp(b,"\177ELF\2\1\1",7) || (number(16) != 0x3e0003 && number(16) != 0x3e0002) ||
            number(20) != 1 || number(32) != 64 || number(36) != 0 || !number(56))
            return invalid("Expected an x86-64 ELF player.");
    } else {
        const bool arm = target == "macOS-arm64";
        if (number(0) != 0xfeedfacf || number(4) != (arm ? 0x100000cu : 0x1000007u) ||
            number(12) != 2 || number(20) > bytes->size()-32) return invalid("Incorrect Mach-O architecture.");
        std::size_t offset = 32;
        bool signature = false, version = false;
        for (unsigned i=0; i<number(16); ++i) {
            if (offset+8 > bytes->size()) return invalid("Truncated load commands.");
            const auto code = number(offset), size = number(offset+4);
            if (size < 8 || offset+size > 32ull+number(20)) return invalid("Invalid Mach-O command.");
            if (code == 0x1d && size == 16 && number(offset+12) &&
                std::size_t(number(offset+8))+number(offset+12) <= bytes->size()) signature = true;
            if (code == 0x24 && size >= 16 && !arm) version = number(offset+8) == 0xa0d00;
            if (code == 0x32 && size >= 24 && number(offset+8) == 1)
                version = number(offset+12) == (arm ? 0xb0000u : 0xa0d00u);
            offset += size;
        }
        if (!version || (arm && !signature)) return invalid("Unexpected macOS deployment target or missing ARM signature.");
    }
    return Runtime{std::move(*bytes),std::move(*notices)};
}

Result<ExportSettings> settings(const std::string& game)
{
    auto resource = adventure::decodeGameResource(std::as_bytes(std::span(game)), "Game.game.json");
    if (!resource) return std::unexpected(resource.error());
    if (!resource->exportSettings) return invalid("Configure the name, identifier, filename and square PNG in Export Settings.");
    const auto& value = *resource->exportSettings;
    for (const auto& name : {value.file, value.identifier+".desktop.in"}) {
        if (auto s = validatePortableFilename(name); !s) return std::unexpected(s.error());
    }
    if (fold(value.file) == "icons" || value.name.contains("\xef\xbf\xbe") || value.name.contains("\xef\xbf\xbf"))
        return invalid("Invalid or reserved release name.");
    return value;
}

void substitute(std::string& text, std::string_view token, std::string_view value)
{
    std::size_t at = 0;
    while ((at=text.find(token,at)) != text.npos) {
        text.replace(at,token.size(),value);
        at += value.size();
    }
}

std::string fill(std::string text, const ExportSettings& game, const std::string& target)
{
    substitute(text,"@SCHUIMM_EXPORT_FILE@",game.file);
    substitute(text,"@SCHUIMM_EXPORT_IDENTIFIER@",game.identifier);
    substitute(text,"@SCHUIMM_EXPORT_VERSION@",SCHUIMM_VERSION);
    substitute(text,"@CMAKE_OSX_DEPLOYMENT_TARGET@",minimum(target));
    auto name = game.name;
    if (target == "Linux-x64") {
        substitute(name,"\\","\\\\");
        substitute(text,"@SCHUIMM_EXPORT_NAME_DESKTOP@",name);
    } else {
        substitute(name,"&","&amp;");
        substitute(name,"<","&lt;");
        substitute(name,">","&gt;");
        substitute(text,"@SCHUIMM_EXPORT_NAME_XML@",name);
    }
    return text;
}

using Files = std::map<std::string,Bytes>;
Bytes contents(std::string_view text)
{
    auto span = std::as_bytes(std::span(text));
    return {span.begin(),span.end()};
}

struct Layout {
    Files files;
    std::string program, archive;
};
using Exporter = Status (*)(Layout&, Bytes, const ExportSettings&, const IconSet&, const std::string&);

Status windows(Layout& out, Bytes player, const ExportSettings& game, const IconSet& icons, const std::string&)
{
    if (auto s = windowsBrand(player,&game,&icons); !s) return s;
    out.program = game.file + ".exe";
    out.files[out.program] = std::move(player);
    out.archive = game.file + ".schuimm";
    return {};
}

Status mac(Layout& out, Bytes player, const ExportSettings& game, const IconSet& icons, const std::string& target)
{
    const auto base = game.file + ".app/Contents/";
    out.program = base + "MacOS/" + game.file;
    out.files[out.program] = std::move(player);
    out.files[base+"Info.plist"] = contents(fill(plistTemplate,game,target));
    out.files[base+"Resources/"+game.file+".icns"] = encodeIcns(icons);
    out.archive = base+"Resources/"+game.file+".schuimm";
    return {};
}

Status linuxRelease(Layout& out, Bytes player, const ExportSettings& game, const IconSet& icons, const std::string& target)
{
    out.program = game.file;
    out.files[out.program] = std::move(player);
    out.archive = game.file+".schuimm";
    out.files[game.identifier+".desktop.in"] = contents(fill(desktopTemplate,game,target));
    out.files["install-desktop-entry.sh"] = contents(fill(installTemplate,game,target));
    for (const auto& image : icons.images) {
        const auto size = std::to_string(image.size);
        out.files["icons/hicolor/"+size+"x"+size+"/apps/"+game.identifier+".png"] = image.png;
    }
    return {};
}

Exporter exporter(const std::string& target)
{
    if (target == "Windows-x64") return windows;
    if (target == "Linux-x64") return linuxRelease;
    return mac;
}


using Stop = std::function<bool()>;
Result<std::string> checksum(const std::string& file, const Stop& stop, std::uint64_t* fingerprint = nullptr)
{
    auto info = fs::linkInfo(file);
    if (!info || !regular(file)) return invalid("Unsafe release file " + file);
    Sha256 hash;
    std::uint64_t value = 14695981039346656037ull;
    for (std::uint64_t offset=0; offset<info->size;) {
        if (stop()) return invalid("Export cancelled.");
        auto bytes = fs::readFileRange(file,offset,4*1024*1024);
        if (!bytes || bytes->empty() || bytes->size() > info->size-offset) return invalid("Cannot verify " + file);
        hash.update(*bytes);
        if (fingerprint) for (auto byte : *bytes) value = (value ^ std::to_integer<unsigned>(byte))*1099511628211ull;
        offset += bytes->size();
    }
    if (fingerprint) *fingerprint = value;
    return toHex(hash.finish());
}

// Derive the inventory from the filesystem. Never use a receipt as a list of paths to follow or delete.
Result<std::string> verify(const std::string& folder, const std::string& target, const Stop& stop)
{
    if (auto s=safeFolder(folder); !s) return std::unexpected(s.error());
    const auto marker = join(folder,"Release.json");
    if (!regular(marker)) return invalid("No SCHUIMM release receipt in " + folder);
    auto receipt = readDocument(marker);
    if (!receipt || !receipt->is_object()) return invalid("Damaged release receipt in " + folder);
    Json files = Json::object();
    const auto walk = [&](auto& self, const std::string& relative, int depth) -> Status {
        const auto directory = join(folder,relative);
        auto list = fs::listDirectory(directory);
        if (!list || list->empty() || depth>8 || list->size()>64) return invalid("Unexpected directory " + directory);
        for (const auto& entry : *list) {
            const auto key = relative.empty() ? entry.name : relative+"/"+entry.name;
            if (key == "Release.json") continue;
            const auto file = join(folder,key);
            auto info = fs::linkInfo(file);
            if (!info || files.size()>64 || !validatePortableFilename(entry.name)) return invalid("Unexpected entry " + file);
            if (entry.name == ".DS_Store" || entry.name == "desktop.ini" || entry.name == "Thumbs.db") {
                if (!regular(file)) return invalid("Unsafe metadata " + file);
                continue;
            }
            if (info->type == fs::FileType::Directory) {
                const auto before = files.size();
                if (auto s=self(self,key,depth+1); !s) return s;
                if (before == files.size()) return invalid("Unexpected directory " + file);
            } else {
                auto hash = checksum(file,stop);
                if (!hash) return std::unexpected(hash.error());
                files[key] = *hash;
            }
        }
        return {};
    };
    if (auto s=walk(walk,"",0); !s) return std::unexpected(s.error());
    const Json expected{{"schuimmRelease",1},{"target",target},{"files",files}};
    if (*receipt != expected || !files.contains("Notices.txt") || files.size()<3)
        return invalid("Unrecognised or modified release. Choose another destination: " + folder);
    return expected.dump();
}
} // namespace

Status checkRuntime(const std::string& packages, const std::string& target)
{
    auto result = package(packages,target);
    if (!result) return invalid(target+": "+result.error().message);
    return {};
}

Result<std::string> releaseStem(const std::string& game)
{
    auto value = settings(game);
    if (!value) return std::unexpected(value.error());
    return value->file;
}

ExportJob::ExportJob(ExportPlan plan, Project project, std::string packages, std::string local)
    : plan_(std::move(plan)), project_(std::move(project)), packages_(std::move(packages)), local_(std::move(local)) {}

ExportJob::~ExportJob()
{
    cancel();
    if (task_.valid()) task_.wait();
}

void ExportJob::log(std::string text)
{
    std::lock_guard guard(mutex_);
    log_ += text+"\n";
}

std::string ExportJob::output()
{
    std::lock_guard guard(mutex_);
    return std::exchange(log_,{});
}

std::optional<Status> ExportJob::poll()
{
    if (task_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return {};
    try { return task_.get(); }
    catch (const std::exception& e) { return invalid(e.what()); }
}

void ExportJob::preflight(const std::string& game)
{
    game_ = game;
    task_ = std::async(std::launch::async,[this] { return inspect(); });
}

Status ExportJob::inspect()
{
    const auto& dest = plan_.destination;
    if (plan_.targets.empty()) return invalid("Select at least one target.");
    if (auto s=safeFolder(dest); !s) return s;
    if (auto value=settings(game_); !value) return std::unexpected(value.error());
    const std::string stamp = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    std::set<std::string> unique;
    for (const auto& name : plan_.targets) {
        log("Checking " + name);
        if (!unique.insert(name).second) return invalid("Repeated export target.");
        if (auto s=checkRuntime(packages_,name); !s) return s;
        const auto folder = join(dest,name);
        for (const auto& protectedPath : {path::parent(project_.descriptor),path::parent(packages_),local_}) {
            if (within(fold(dest),fold(protectedPath)) || within(fold(protectedPath),fold(folder)))
                return invalid("Choose a destination outside the project, DevKit and development data.");
        }
        targets_.push_back({name,folder,join(dest,".preparing-"+name+"-"+stamp),folder+".previous-"+stamp,{},{}});
    }
    auto lockPath = join(dest,".schuimm-export.lock");
    if (auto info=fs::linkInfo(lockPath); info && !regular(lockPath)) return invalid("Unsafe destination lock.");
    if (!lock_.acquire(lockPath)) return invalid("Destination in use or not writable: "+dest);
    for (auto& t : targets_) {
        auto existing = fs::linkInfo(t.folder);
        if (!existing && existing.error().code == ErrorCode::NotFound) continue;
        if (!plan_.replace.contains(t.name)) return invalid("Confirm replacement of "+t.folder);
        auto previous = verify(t.folder,t.name,[this] { return cancelled(); });
        if (!previous) return std::unexpected(previous.error());
        t.previous = std::move(*previous);
    }
    return {};
}

void ExportJob::prepare(std::string archive, std::uint64_t size, std::uint64_t fingerprint,
                        std::map<std::string,std::uint64_t> inputs)
{
    task_ = std::async(std::launch::async,[this,archive=std::move(archive),size,fingerprint,inputs=std::move(inputs)]() -> Status {
        const auto stop = [this] { return cancelled(); };
        std::uint64_t actual = 0;
        auto hash = checksum(archive,stop,&actual);
        if (!hash || actual != fingerprint) return invalid("Verified archive changed.");
        auto game = settings(game_);
        if (!game) return std::unexpected(game.error());
        auto locator = AssetLocator::openArchive(archive);
        auto definition = AssetPath::parse(project_.game);
        if (!locator || !definition) return invalid("Cannot open compiled game.");
        auto record = adventure::compiledGamePath(*definition);
        if (!record) return std::unexpected(record.error());
        auto bytes = locator->readBytes(*record,adventure::maxCompiledGameBytes);
        if (!bytes) return std::unexpected(bytes.error());
        auto compiled = adventure::decodeGameRecord(*bytes,project_.game);
        if (!compiled || compiled->exportSettings != *game) return invalid("Release settings changed. Export again.");
        auto assets = AssetLocator::create(project_.assetRoot());
        if (!assets) return std::unexpected(assets.error());
        assets->restrictInputs({inputs.begin(),inputs.end()});
        auto png = assets->readBytes(game->icon,64u<<20);
        if (!png) return std::unexpected(png.error());
        auto icons = makeIconSet(*png,game->icon.view());
        if (!icons) return std::unexpected(icons.error());
        for (auto& t : targets_) {
            if (stop()) return invalid("Cancelled.");
            log("Preparing "+t.name+" in "+t.staging);
            auto runtime = package(packages_,t.name);
            if (!runtime) return invalid(t.name+": "+runtime.error().message);
            Layout layout;
            layout.files["Notices.txt"] = std::move(runtime->notices);
            if (auto s=exporter(t.name)(layout,std::move(runtime->player),*game,*icons,t.name); !s) return s;
            if (auto s=safeFolder(plan_.destination); !s) return s;
            if (auto s=fs::createDirectory(t.staging,true); !s) return s;
            Json files = Json::object();
            for (const auto& [key, data] : layout.files) {
                if (stop()) return invalid("Cancelled.");
                const auto file = join(t.staging,key);
                if (auto s=fs::createDirectories(path::parent(file)); !s) return s;
                if (auto s=safeFolder(path::parent(file)); !s) return s;
                fs::AtomicWriteOptions options;
                options.createOnly = true;
                if (auto s=fs::writeFileAtomically(file,data,options); !s) return std::unexpected(s.error());
                if (key == layout.program || key == "install-desktop-entry.sh") {
                    if (auto mode=fs::executable(file); !mode) return std::unexpected(mode.error());
                    else if (!*mode && key == layout.program && t.name != "Windows-x64")
                        log(t.name+": before signing or distributing, run in the target folder: chmod +x "+
                            key+(t.name == "Linux-x64" ? " install-desktop-entry.sh" : ""));
                }
                files[key] = toHex(Sha256::of(data));
            }
            if (auto s=fs::copyNew(archive,join(t.staging,layout.archive),size,stop); !s) return s;
            files[layout.archive] = *hash;
            const auto receipt = Json{{"schuimmRelease",1},{"target",t.name},{"files",files}}.dump();
            if (auto s=publish(join(t.staging,"Release.json"),receipt,true); !s) return s;
            log("Verifying "+t.name);
            auto checked = verify(t.staging,t.name,stop);
            if (!checked || *checked != receipt) return invalid("Release verification failed for "+t.name);
            t.prepared = receipt;
        }
        return {};
    });
}

void ExportJob::commit()
{
    task_ = std::async(std::launch::async,[this] { return publishAll(); });
}

std::string ExportJob::unpublished() const
{
    std::string result;
    if (published_) result = "Published " + std::to_string(published_) + " of " + std::to_string(plan_.targets.size()) + " releases.\n";
    for (auto i=published_; i<plan_.targets.size(); ++i) result += plan_.targets[i]+": not published.\n";
    return result;
}

Status ExportJob::publishAll()
{
    const auto stop = [this] { return cancelled(); };
    for (const auto& t : targets_) {
        auto check = verify(t.staging,t.name,stop);
        if (!check || *check != t.prepared) return invalid("Staged release changed: "+t.name);
        if (!t.previous.empty()) {
            auto old = verify(t.folder,t.name,stop);
            if (!old || *old != t.previous) return invalid("Destination changed: "+t.folder);
        }
        if (stop()) return invalid("Cancelled.");
        log("Publishing "+t.name);
        if (!t.previous.empty()) {
            if (auto s=fs::rename(t.folder,t.backup); !s) return s;
            log("Previous release retained at "+t.backup);
        }
        if (auto s=fs::rename(t.staging,t.folder); !s) {
            if (!t.previous.empty() && !fs::rename(t.backup,t.folder)) log("Restore manually from "+t.backup);
            return s;
        }
        ++published_;
        log("Published "+t.folder);

    }
    return {};
}
} // namespace schuimm::editor
