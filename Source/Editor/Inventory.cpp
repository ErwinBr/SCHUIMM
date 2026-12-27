#include "Editor/Inventory.h"
#include "Core/Text/Utf8.h"
#include "Resource/Image/ImageDecoder.h"

#include <algorithm>
#include <set>

namespace schuimm::editor {
using fs::FileType;

bool excluded(std::string_view name)
{
    const auto lower = fold(name);
    for (auto reserved : {".git", ".schuimm", "build", "exports", "cache", "compiledassets", "compiled-assets", ".cache"})
        if (lower == reserved) return true;
    for (auto extension : {projectSuffix, std::string_view(".schuimm"), std::string_view(".schb")})
        if (lower.ends_with(extension)) return true;
    for (auto extension : {".gameb", ".roomb", ".actorb", ".itemb", ".interfaceb", ".spritesb", ".animb",
                           ".rigb", ".clipb", ".manifestb"})
        if (lower.ends_with(extension)) return true;
    return lower.starts_with(".tmp-");
}

Status checkChain(const std::string& base, std::string_view relative, bool absent)
{
    auto asset = AssetPath::parse(relative);
    if (!asset || asset->view() != relative) return makeError(ErrorCode::InvalidArgument, "Unsafe project path.");
    auto current = base;
    for (;;) {
        const auto at = relative.find('/');
        current = path::join(current, relative.substr(0, at));
        const auto info = fs::linkInfo(current);
        if (!info) {
            if (absent && info.error().code == ErrorCode::NotFound) return {};
            return std::unexpected(info.error());
        }
        if (info->type == FileType::Link || info->type == FileType::Other)
            return makeError(ErrorCode::InvalidArgument, "Links and special files are protected: " + current);
        if (at == relative.npos) return {};
        if (info->type != FileType::Directory) return makeError(ErrorCode::InvalidArgument, "Expected folder " + current);
        relative.remove_prefix(at + 1);
    }
}

Result<std::string> readText(const std::string& name, std::size_t limit)
{
    auto data = fs::readFile(name, limit);
    if (!data) return std::unexpected(data.error());
    if (data->empty()) return std::string{};
    return std::string(reinterpret_cast<const char*>(data->data()), data->size());
}

// A transaction guards directory membership as well as file contents. Never
// silently move a skipped subtree or clean up additions from an external tool.
std::uint64_t directoryDigest(const Manifest& entries)
{
    std::string manifest = "directory\n";
    for (const auto& [name, hash] : entries) manifest += name + '\0' + std::to_string(hash) + '\n';
    return fnv1a64(manifest);
}

Result<std::uint64_t> digest(const std::string& name, std::map<std::string, Manifest>* directories,
                             const std::string& relative, int depth, const std::atomic_bool* stop)
{
    auto info = fs::linkInfo(name);
    if (!info) return std::unexpected(info.error());
    if (info->type == FileType::Directory && depth < 128) {
        auto children = fs::listDirectory(name);
        if (!children) return std::unexpected(children.error());
        Manifest entries;
        for (const auto& child : *children) {
            if (excluded(child.name)) return makeError(ErrorCode::InvalidArgument, "Protected entry " + child.name);
            auto value = digest(path::join(name, child.name), directories,
                                relative.empty() ? child.name : relative + "/" + child.name, depth + 1, stop);
            if (!value) return std::unexpected(value.error());
            entries.emplace_back(child.name, *value);
        }
        const auto hash = directoryDigest(entries);
        if (directories) directories->emplace(relative, std::move(entries));
        return hash;
    }
    if (info->type != FileType::Regular) return makeError(ErrorCode::InvalidArgument, "Unsafe entry " + name);
    std::uint64_t hash = 14695981039346656037ull;
    for (std::uint64_t offset = 0; offset < info->size;) {
        if (stop && *stop) return makeError(ErrorCode::InvalidState,"Scan cancelled.");
        const auto bytes = fs::readFileRange(name, offset, 1024 * 1024);
        if (!bytes) return std::unexpected(bytes.error());
        if (bytes->empty()) return makeError(ErrorCode::IoFailure, "Changed while reading " + name);
        for (auto byte : *bytes) hash = (hash ^ std::to_integer<unsigned>(byte)) * 1099511628211ull;
        offset += bytes->size();
    }
    return hash;
}

Session::Session(Project project, std::string recoveryDirectory)
    : project_(std::move(project)), recovery_(std::move(recoveryDirectory))
{
    if (!recovery_.empty()) recovery_ = path::join(recovery_, std::to_string(fnv1a64(project_.descriptor)));
}

std::string Session::absolute(std::string_view relative) const { return path::join(project_.assetRoot(), relative); }

Status Session::guard() const
{
    if (blocked_) return makeError(ErrorCode::InvalidState, "Resolve the project problem and reopen before writing.");
    if (project_.assets != ".") {
        if (auto s = checkChain(path::parent(project_.descriptor), project_.assets); !s) return s;
    }
    auto root = fs::fileStamp(project_.assetRoot());
    if (!root || (root_.number && !root_.sameFile(*root)))
        return makeError(ErrorCode::InvalidState, "Asset directory missing or replaced. Reopen the project.");
    auto descriptor = fs::linkInfo(project_.descriptor);
    if (!descriptor || descriptor->type != FileType::Regular)
        return makeError(ErrorCode::InvalidState, "Project descriptor missing or linked.");
    auto data = readText(project_.descriptor);
    if (!data || (!descriptor_.empty() && *data != descriptor_))
        return makeError(ErrorCode::InvalidState, "Project descriptor changed. Reopen the project.");
    return {};
}

namespace {
Status collect(const Project& project, const Index& cached, Index& next, const std::string& folder,
               bool verify, int depth, const std::atomic_bool* stop = {}, bool metadataOnly = false)
{
    if (depth > 128) return makeError(ErrorCode::InvalidData, "Directory nesting exceeds 128 levels.");
    auto list = fs::listDirectory(folder.empty() ? project.assetRoot() : path::join(project.assetRoot(),folder));
    if (!list) return std::unexpected(list.error());
    for (const auto& item : *list) {
        if (stop && *stop) return makeError(ErrorCode::InvalidState,"Scan cancelled.");
        if (excluded(item.name)) continue;
        const auto name = folder.empty() ? item.name : folder + "/" + item.name;
        const auto file = path::join(project.assetRoot(),name);
        auto info = fs::linkInfo(file);
        if (!info || (info->type != FileType::Regular && info->type != FileType::Directory)) continue;
        auto stamp = fs::fileStamp(file);
        auto& e = next[name];
        e.kind = info->type == FileType::Directory ? Kind::Folder : classify(name);
        if (!stamp) { e.issue = stamp.error().message; continue; }
        e.stamp = *stamp;
        e.size = info->size;
        if (e.kind == Kind::Folder) {
            if (auto s = collect(project,cached,next,name,verify,depth+1,stop,metadataOnly); !s) return s;
            continue;
        }
        if (metadataOnly) continue;
        if (const auto old = cached.find(name); !verify && old != cached.end() &&
            old->second.stamp == e.stamp && old->second.size == e.size) {
            e = old->second;
            continue;
        }
        if (editable(name)) {
            auto text = readText(file);
            if (!text) { e.issue = text.error().message; continue; }
            e.disk = std::move(*text);
            e.fingerprint = fnv1a64(e.disk);
            e.saved = analyse(name, e.disk);
        } else {
            auto hash = digest(file,nullptr,{},0,stop);
            if (!hash) { e.issue = hash.error().message; continue; }
            e.fingerprint = *hash;
            if (e.kind == Kind::Image) {
                auto bytes = fs::readFileRange(file, 0, 1024 * 1024);
                if (!bytes) { e.issue = bytes.error().message; continue; }
                auto header = readImageInfo(*bytes, name);
                if (!header) e.issue = header.error().message;
                else {
                    e.dimensions = header->size;
                    e.details = std::to_string(e.dimensions.width) + " × " + std::to_string(e.dimensions.height);
                }
            }
            if (e.kind == Kind::Audio || e.kind == Kind::Font) {
                auto bytes = fs::readFileRange(file, 0, 12);
                if (!bytes || bytes->size() < 12) e.issue = "Missing media header.";
                else {
                    const std::string_view h(reinterpret_cast<const char*>(bytes->data()), 12);
                    const bool valid = e.kind == Kind::Audio ?
                        (fold(name).ends_with(".ogg") ? h.starts_with("OggS") :
                         h.starts_with("RIFF") && h.substr(8) == "WAVE") :
                        h.starts_with("OTTO") || h.starts_with("ttcf") || h.starts_with("true") ||
                        h.starts_with(std::string_view("\0\1\0\0", 4));
                    if (!valid) e.issue = "Unrecognised media header.";
                }
            }
        }
    }
    return {};
}
} // namespace

Status Session::unchangedTree(const std::string& root) const
{
    Index current;
    if (auto s = collect(project_,index_,current,{},true,0); !s) return s;
    if (current.size() != index_.size()) return makeError(ErrorCode::InvalidState, "Project changed. Refresh first.");
    for (const auto& [key, entry] : current) {
        auto old = index_.find(key);
        if (old == index_.end() || ((entry.kind <= Kind::Clip || within(key, root)) &&
            (entry.fingerprint != old->second.fingerprint || entry.stamp != old->second.stamp)))
            return makeError(ErrorCode::InvalidState, "Changed externally. Refresh first: " + key);
    }
    return {};
}

Status Session::refresh(bool verify, const std::vector<Relocation>& hints)
{
    cancelScan();
    if (auto status = guard(); !status) {
        blocked_ = true;
        validate();
        return status;
    }
    if (descriptor_.empty()) {
        auto descriptor = readText(project_.descriptor);
        auto stamp = fs::fileStamp(project_.assetRoot());
        if (!descriptor || !stamp) return makeError(ErrorCode::IoFailure, "Cannot identify project.");
        descriptor_ = std::move(*descriptor);
        root_ = *stamp;
        const auto local = absolute(".schuimm");
        if (auto info = fs::linkInfo(local); info && info->type == FileType::Directory) {
            if (auto list = fs::listDirectory(local)) {
                for (const auto& entry : *list) {
                    const auto name = path::join(local, entry.name);
                    if (!entry.name.starts_with("undo-")) continue;
                    auto folder = fs::linkInfo(name);
                    if (folder && folder->type == FileType::Directory && fs::linkInfo(path::join(name, "pending.json")))
                        return makeError(ErrorCode::InvalidState, "Interrupted operation. Inspect pending.json and backups in " + name);
                }
            }
        }
    }
    Index next;
    if (auto s = collect(project_,index_,next,{},verify,0); !s) return s;
    return applyInventory(std::move(next),verify,hints);
}

bool Session::startScan(bool verify, const std::vector<std::string>& dirty)
{
    if (scanning() || descriptor_.empty() || blocked_) return false;
    stopScan_ = std::make_shared<std::atomic_bool>(false);
    scanRevision_ = revision_;
    auto cache = verify ? Index{} : index_;
    for (const auto& name : dirty) cache.erase(name);
    scan_ = std::async(std::launch::async,
        [project=project_, cache=std::move(cache), verify, stop=stopScan_]() -> Result<Index> {
            Index next;
            auto status = collect(project,cache,next,{},verify,0,stop.get());
            if (!status) return std::unexpected(status.error());
            return next;
        });
    return true;
}

Status Session::pollScan(const std::vector<Relocation>& hints)
{
    if (!scanning() || scan_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return {};
    auto result = scan_.get();
    if (*stopScan_ || scanRevision_ != revision_) return {};
    if (auto s = guard(); !s) {
        blocked_ = true;
        validate();
        return s;
    }
    if (!result) return std::unexpected(result.error());
    // Reconcile only an unchanged snapshot. This pass never reads asset data.
    Index current;
    if (auto s = collect(project_,{},current,{},false,0,{},true); !s) return s;
    if (current.size() != result->size()) return {};
    for (const auto& [name, entry] : current) {
        auto it = result->find(name);
        if (it == result->end() || entry.stamp != it->second.stamp ||
            entry.size != it->second.size || entry.kind != it->second.kind) return {};
    }
    return applyInventory(std::move(*result),false,hints);
}

Status Session::applyInventory(Index next, bool verify, const std::vector<Relocation>& hints)
{
    bool changed = next.size() != index_.size();
    std::vector<Relocation> detected;
    for (const auto& [name, old] : index_) {
        if (auto it = next.find(name); it != next.end()) {
            if (it->second.fingerprint != old.fingerprint || it->second.stamp != old.stamp) changed = true;
            continue;
        }
        changed = true;
        if (committing_) continue;
        Relocation move{name, {}, false};
        std::vector<std::string> matches, identities;
        for (const auto& [candidate, item] : next) {
            if (item.kind != old.kind || index_.contains(candidate)) continue;
            if (item.stamp.sameFile(old.stamp) && (item.kind == Kind::Folder || old.stamp.links == 1)) identities.push_back(candidate);
            if (old.kind != Kind::Folder && item.size == old.size && item.fingerprint == old.fingerprint)
                matches.push_back(candidate);
        }
        if (identities.size() == 1) move = {name, identities.front(), true};
        else if (matches.size() == 1 && identities.empty() && std::ranges::count_if(index_, [&](const auto& previous) {
            return previous.second.kind == old.kind && previous.second.fingerprint == old.fingerprint;
        }) == 1) move.to = matches.front();
        for (const auto& hint : hints) {
            if (hint.from == name && hint.reliable && !index_.contains(hint.to) && next.contains(hint.to) &&
                next.at(hint.to).kind == old.kind) move = hint;
        }
        if (!move.to.empty() || docs_.contains(name) || !dependents(name).empty()) detected.push_back(move);
    }
    if (!changed && !verify) return {};
    for (const auto& move : detected) {
        if (std::ranges::any_of(detected, [&](const auto& parent) {
            return parent.from != move.from && parent.reliable && within(move.from, parent.from) &&
                   move.to == parent.to + move.from.substr(parent.from.size());
        })) continue;
        moves_.push_back(move);
    }
    index_ = std::move(next);
    std::erase_if(moves_, [&](const auto& m) { return index_.contains(m.from); });
    for (auto& [name, doc] : docs_) {
        auto it = index_.find(name);
        doc->missing = it == index_.end();
        if (doc->missing) continue;
        if (it->second.kind == Kind::Folder || !it->second.issue.empty()) { doc->conflict = true; continue; }
        const auto& e = it->second;
        if (!utf8::isValid(e.disk) || e.disk.find('\0') != e.disk.npos) { doc->conflict = true; continue; }
        if (doc->baseline == e.disk) { doc->conflict = false; continue; }
        if (doc->modified()) { doc->conflict = true; continue; }
        invalidate(name);
        doc->text = doc->baseline = e.disk;
        doc->model = e.saved;
        doc->conflict = false;
    }
    validate();
    return {};
}
} // namespace schuimm::editor
