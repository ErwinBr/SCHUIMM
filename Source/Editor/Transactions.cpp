#include "Editor/Inventory.h"
#include "Editor/Storage.h"

#include <algorithm>
#include <chrono>
#include <set>

namespace schuimm::editor {
namespace {
auto invalid(std::string message) { return makeError(ErrorCode::InvalidState, std::move(message)); }

bool protectedPath(const std::string& path)
{
    std::string_view remaining(path);
    for (;;) {
        const auto end = remaining.find('/');
        if (excluded(remaining.substr(0, end))) return true;
        if (end == remaining.npos) return false;
        remaining.remove_prefix(end + 1);
    }
}

Status removeOwned(const std::string& file)
{
    auto info = fs::linkInfo(file);
    if (!info) return std::unexpected(info.error());
    if (info->type == fs::FileType::Directory) {
        auto list = fs::listDirectory(file);
        if (!list) return std::unexpected(list.error());
        for (const auto& entry : *list)
            if (auto s = removeOwned(path::join(file, entry.name)); !s) return s;
    } else if (info->type != fs::FileType::Regular) return invalid("Unexpected link in undo storage.");
    return fs::remove(file);
}
} // namespace

Session::~Session()
{
    cancelScan();
    history_.clear();
    prune();
    if (!blocked_ && !store_.empty() && guard() && checkChain(project_.assetRoot(), store_)) {
        if (fs::remove(absolute(store_)) && createdStoreParent_)
            (void)fs::remove(absolute(".schuimm")); // Empty only.
    }
}

void Session::prune()
{
    if (store_.empty() || blocked_ || !guard()) return;
    std::set<std::string> keep;
    for (const auto& c : history_) {
        for (const auto& step : c.steps) {
            keep.insert(step.from);
            keep.insert(step.to);
        }
    }
    std::erase_if(slots_, [&](const auto& item) {
        if (keep.contains(item.first)) return false;
        if (checkChain(project_.assetRoot(), item.first)) {
            const auto file = absolute(item.first);
            if (auto hash = digest(file); hash && *hash == item.second) (void)removeOwned(file);
        }
        return true;
    });
}

Status Session::prepare()
{
    if (auto s = guard(); !s) return s;
    if (!index_.contains(project_.game) || index_.at(project_.game).kind != Kind::Game)
        return invalid("Restore the configured game definition and refresh first.");
    if (!store_.empty()) return checkChain(project_.assetRoot(), store_);
    if (auto s = checkChain(project_.assetRoot(), ".schuimm", true); !s) return s;
    auto created = fs::createDirectory(absolute(".schuimm"), true);
    if (!created && created.error().code != ErrorCode::AlreadyExists) return created;
    createdStoreParent_ = created.has_value();
    if (auto s = checkChain(project_.assetRoot(), ".schuimm"); !s) return s;
    const auto id = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto name = ".schuimm/undo-" + std::to_string(id);
    if (auto s = fs::createDirectory(absolute(name), true); !s) return s;
    store_ = name;
    return {};
}

std::string Session::slot() { return store_ + "/" + std::to_string(++serial_); }

Status Session::destination(const std::string& name, const std::string& replacing) const
{
    if (auto s = portablePath(name); !s) return s;
    if (protectedPath(name)) return invalid("Protected or generated path: " + name);
    if (auto s = checkChain(project_.assetRoot(), name, true); !s) return s;
    const auto parent = path::parent(name);
    if (!parent.empty() && parent != "." && (!index_.contains(parent) || index_.at(parent).kind != Kind::Folder))
        return invalid("Choose an existing folder with exact spelling.");
    for (const auto& [key, entry] : index_)
        if (key != replacing && fold(key) == fold(name)) return invalid("Name already in use: " + key);
    if (auto info = fs::linkInfo(absolute(name)); info) {
        auto stamp = fs::fileStamp(absolute(name));
        if (replacing.empty() || !stamp || !stamp->sameFile(index_.at(replacing).stamp) ||
            fold(name) != fold(replacing)) return invalid("Destination exists: " + name);
    } else if (info.error().code != ErrorCode::NotFound) return std::unexpected(info.error());
    return {};
}

Status Session::ready(const std::string& path, bool moving) const
{
    for (const auto& [name, doc] : docs_) {
        if (!within(name, path)) continue;
        // Script moves transfer the saved file verbatim. Keep unsaved source
        // in the same document, including when undo reverses the move.
        if (moving && classify(name) == Kind::Script && !doc->missing && !doc->conflict &&
            index_.contains(name) && index_.at(name).disk == doc->baseline) continue;
        if (doc->modified() || doc->conflict || doc->missing)
            return invalid("Save or resolve the affected document first: " + name);
    }
    return {};
}

Status Session::stage(Command& c, const std::string& name, const std::string& data, const std::string& original)
{
    if (!original.empty()) {
        if (auto s = ready(original); !s) return s;
        const auto& entry = index_.at(original);
        if (entry.stamp.links > 1 || !entry.issue.empty()) return invalid("Cannot replace " + original);
        c.steps.push_back({name, slot(), entry.fingerprint});
    }
    const auto temp = slot();
    if (auto s = publish(absolute(temp), data, true); !s) return s;
    slots_[temp] = fnv1a64(data);
    c.steps.push_back({temp, name, slots_[temp]});
    return {};
}

// Follow the saved script backwards through applied moves and forwards through
// redoable ones. Rehash only recorded ancestors, never adopt other disk changes.
void Session::savedScript(const std::string& path, std::uint64_t before, std::uint64_t after)
{
    for (bool forward : {false, true}) {
        auto name = path;
        for (auto i = cursor_; forward ? i < history_.size() : i > 0;) {
            auto& c = history_[forward ? i++ : --i];
            const auto& root = forward ? c.from : c.to;
            if (root.empty() || !within(name, root)) {
                // A create, delete or replacement ends this file's lineage.
                if (std::ranges::any_of(c.steps, [&](const Step& step) {
                    return within(name, step.from) || within(name, step.to);
                })) break;
                continue;
            }
            auto expected = before, updated = after;
            auto relative = name == root ? std::string{} : name.substr(root.size() + 1);
            while (!relative.empty()) {
                const auto slash = relative.rfind('/');
                const auto parent = slash == relative.npos ? std::string{} : relative.substr(0, slash);
                auto directory = c.directories.find(parent);
                if (directory == c.directories.end()) break;
                auto& entries = directory->second;
                const auto leaf = relative.substr(slash + 1);
                auto child = std::ranges::find_if(entries, [&](const auto& e) { return e.first == leaf; });
                if (child == entries.end() || child->second != expected) break;
                expected = directoryDigest(entries);
                child->second = updated;
                updated = directoryDigest(entries);
                relative = parent;
            }
            if (!relative.empty() || c.steps.front().digest != expected) break;
            // A move stages the tree and then publishes it before reference edits.
            c.steps[0].digest = c.steps[1].digest = updated;
            name = (forward ? c.to : c.from) + name.substr(root.size());
        }
    }
}

void Session::remap(const std::string& from, const std::string& to)
{
    Documents result;
    for (const auto& [name, doc] : docs_) {
        if (within(name, from)) {
            doc->path = to + name.substr(from.size());
            doc->model = analyse(doc->path, doc->text);
        }
        result[doc->path] = doc;
    }
    docs_.swap(result);
}

// Each step is an exclusive same-volume rename. The inverse sequence also
// undoes the committed prefix of a failed operation. A crash leaves the plan
// and originals in place for inspection, never a speculative replay.
Status Session::apply(Command& c, bool forward)
{
    if (auto s = prepare(); !s) return s;
    const auto& fromPath = forward ? c.from : c.to;
    const auto& toPath = forward ? c.to : c.from;
    if (!fromPath.empty()) {
        for (const auto& [name, doc] : docs_)
            if (within(name, fromPath) && docs_.contains(toPath + name.substr(fromPath.size())))
                return invalid("Close the destination document before moving " + name);
    }
    std::vector<Step> steps = c.steps;
    if (!forward) {
        std::reverse(steps.begin(), steps.end());
        for (auto& step : steps) std::swap(step.from, step.to);
    }
    json::Json journal = json::Json::array();
    for (const auto& step : steps) {
        if (auto s = ready(step.from, !fromPath.empty() && step.from == fromPath); !s) return s;
        if (auto s = ready(step.to); !s && !within(step.to, store_)) {
            // An unmodified tab may outlive deletion and be restored by Undo.
            for (const auto& [name, doc] : docs_)
                if (within(name, step.to) && (!doc->missing || doc->modified())) return s;
        }
        journal.push_back({{"from", step.from}, {"to", step.to}, {"hash", step.digest}});
    }
    const auto pending = absolute(store_ + "/pending.json");
    if (auto s = publish(pending, journal.dump(2), true); !s) return s;
    auto run = [&](const std::string& from, const std::string& to, std::uint64_t expected) -> Status {
        if (auto s = guard(); !s) return s;
        if (auto s = checkChain(project_.assetRoot(), from); !s) return s;
        if (auto s = checkChain(project_.assetRoot(), to, true); !s) return s;
        auto hash = digest(absolute(from));
        if (!hash || *hash != expected) return invalid("Changed externally. Cannot move " + from);
        if (auto s = fs::rename(absolute(from), absolute(to)); !s) return s;
        if (within(to, store_)) slots_[to] = expected;
        return {};
    };
    for (std::size_t n = 0; n < steps.size(); ++n) {
        const auto& step = steps[n];
        auto status = failStep && failStep(n) ? Status(invalid("Interrupted transaction")) :
                      run(step.from, step.to, step.digest);
        if (status) continue;
        if (status.error().code != ErrorCode::AlreadyExists && fs::linkInfo(absolute(step.to))) {
            blocked_ = true;
            validate();
            return invalid(status.error().message + ". Inspect interrupted move and backups in " + pending);
        }
        while (n > 0) {
            const auto& undo = steps[--n];
            if (auto s = run(undo.to, undo.from, undo.digest); !s) {
                blocked_ = true;
                validate();
                return invalid(s.error().message + ". Rollback incomplete. Inspect " + pending);
            }
        }
        if (auto s = fs::remove(pending); !s) return s;
        return status;
    }
    if (auto s = fs::remove(pending); !s) {
        blocked_ = true;
        return invalid("Changes published. Inspect " + pending + " before reopening.");
    }
    const bool relocateRecovery = !fromPath.empty() && std::ranges::any_of(checkpoints_,
        [&](const auto& entry) { return within(entry.first, fromPath); });
    if (!fromPath.empty()) remap(fromPath, toPath);
    committing_ = true;
    auto status = refresh();
    committing_ = false;
    // Leave the previous checkpoint intact on failure. The periodic pass retries
    // and reports recovery failures independently of the committed transaction.
    if (status && relocateRecovery) (void)checkpoint();
    if (!status) {
        blocked_ = true;
        return invalid("Changes published. Reopen to refresh. " + status.error().message);
    }
    return {};
}

Status Session::commit(Command command)
{
    if (auto s = apply(command, true); !s) return s;
    if (!command.steps.empty()) record(std::move(command));
    return {};
}

Status Session::registrationStep(Command& c, const std::string& name, bool add)
{
    const auto key = registration(index_.contains(name) ? index_.at(name).kind : classify(name));
    const auto& game = project_.game;
    if (key.empty() || !index_.contains(game)) return invalid("No game registration for this resource type.");
    const auto& entry = index_.at(game);
    const auto& tree = entry.saved;
    if (!tree.supported || tree.fields.empty()) return invalid("Repair the game definition first.");
    std::size_t array = 0, match = 0;
    for (std::size_t i = 1; i < tree.fields.size(); ++i) {
        const auto& f = tree.fields[i];
        if (f.pointer == "/" + key) array = i;
        if (array && f.parent == array && f.type == Value::String) {
            auto asset = AssetPath::parse(fieldValue(f, entry.disk));
            if (asset && asset->view() == name) match = i;
        }
    }
    if (add == (match != 0)) return invalid(add ? "Already registered." : "No existing registration.");
    if (array && tree.fields[array].type != Value::Array && tree.fields[array].type != Value::Null)
        return invalid("Repair the declaration list first.");
    auto text = !add ? changeField(entry.disk, tree, match, Change::Remove) :
        array && tree.fields[array].type == Value::Array ?
            changeField(entry.disk, tree, array, Change::Append, quote(name)) :
            changeField(entry.disk, tree, array, array ? Change::Set : Change::Append, "[" + quote(name) + "]", key);
    if (!text) return std::unexpected(text.error());
    return stage(c, game, *text, game);
}

Status Session::enrol(const std::string& name, bool add)
{
    if (auto s = prepare(); !s) return s;
    if (!index_.contains(name) || index_.at(name).kind == Kind::Folder) return invalid("Select an existing file.");
    Command c;
    c.label = (add ? "Register " : "Unregister ") + name;
    if (auto s = registrationStep(c, name, add); !s) return s;
    return commit(std::move(c));
}

Status Session::create(const std::string& name, std::string data, bool add)
{
    if (auto s = destination(name); !s) return s;
    if (auto s = prepare(); !s) return s;
    Command c;
    c.label = "Create " + name;
    if (auto s = stage(c, name, data); !s) return s;
    if (add) {
        if (auto s = registrationStep(c, name, true); !s) return s;
    }
    return commit(std::move(c));
}

Status Session::folder(const std::string& name)
{
    if (auto s = destination(name); !s) return s;
    if (auto s = prepare(); !s) return s;
    auto temp = slot();
    if (auto s = fs::createDirectory(absolute(temp), true); !s) return s;
    Command c;
    c.label = "Create folder " + name;
    slots_[temp] = fnv1a64("directory\n");
    c.steps.push_back({temp, name, slots_.at(temp)});
    return commit(std::move(c));
}

Status Session::import(const std::vector<std::pair<std::string, std::string>>& files)
{
    // Discover the entire selection before creating staging files. Never
    // descend into a link or merge two source directories implicitly.
    std::set<std::string> names;
    std::vector<std::pair<std::string, std::string>> plan;
    auto visit = [&](auto& recurse, const std::string& external, const std::string& name, int depth) -> Status {
        if (depth > 128 || !path::isAbsolute(external)) return invalid("Invalid import path " + external);
        if (auto s = portablePath(name); !s) return s;
        if (protectedPath(name) || !names.insert(fold(name)).second) return invalid("Protected or duplicate destination " + name);
        auto info = fs::linkInfo(external);
        if (!info) return std::unexpected(info.error());
        if (info->type == fs::FileType::Directory) {
            auto entries = fs::listDirectory(external);
            if (!entries) return std::unexpected(entries.error());
            plan.emplace_back("", name);
            for (const auto& file : *entries) {
                if (excluded(file.name)) continue;
                if (auto s = recurse(recurse, path::join(external, file.name), name + "/" + file.name, depth + 1); !s)
                    return s;
            }
        } else {
            if (info->type != fs::FileType::Regular || classify(name) == Kind::Other || classify(external) != classify(name))
                return invalid("Unsupported import " + external);
            plan.emplace_back(external, name);
        }
        return {};
    };
    for (const auto& [external, name] : files) {
        if (auto s = destination(name); !s) return s;
        if (auto s = visit(visit, external, name, 0); !s) return s;
    }
    if (auto s = prepare(); !s) return s;
    Command c;
    c.label = "Import files";
    for (const auto& [external, name] : plan) {
        if (external.empty()) {
            auto temp = slot();
            if (auto s = fs::createDirectory(absolute(temp), true); !s) return s;
            slots_[temp] = fnv1a64("directory\n");
            c.steps.push_back({temp, name, slots_.at(temp)});
            continue;
        }
        auto data = readText(external, 256 * 1024 * 1024);
        if (!data) return std::unexpected(data.error());
        if (auto s = stage(c, name, *data); !s) return s;
    }
    return commit(std::move(c));
}

Status Session::duplicate(const std::string& from, const std::string& to, const std::string& id)
{
    if (auto s = guard(); !s) return s;
    if (auto s = ready(from); !s) return s;
    if (!index_.contains(from) || classify(to) != index_.at(from).kind) return invalid("Keep the file type.");
    if (auto s = checkChain(project_.assetRoot(), from); !s) return s;
    auto data = readText(absolute(from), 256 * 1024 * 1024);
    if (!data) return std::unexpected(data.error());
    if (fnv1a64(*data) != index_.at(from).fingerprint) return invalid("Source changed. Refresh first.");
    const auto& tree = index_.at(from).saved;
    if (!tree.id.empty()) {
        if (!isValidIdentifier(id)) return invalid("Choose a valid new identifier.");
        if (namesEntity(classify(to), "/id"))
            if (auto problem = entityNameProblem(id); !problem.empty()) return invalid(problem);
        for (const auto& [key, item] : index_)
            if (item.kind == classify(to) && model(key).id == id) return invalid("Identifier in use: " + id);
        for (const auto& f : tree.fields)
            if (f.pointer == "/id") data->replace(f.begin, f.end - f.begin, quote(id));
    }
    return create(to, std::move(*data));
}

Status Session::erase(const std::string& name, bool confirmed)
{
    if (!index_.contains(name) || within(project_.game, name)) return invalid("Protected or missing path.");
    if (!confirmed && !dependents(name).empty()) return invalid("Referenced resource. Confirm deletion first.");
    if (auto s = prepare(); !s) return s;
    if (auto s = checkChain(project_.assetRoot(), name); !s) return s;
    auto hash = digest(absolute(name));
    if (!hash) return std::unexpected(hash.error());
    if (auto s = unchangedTree(name); !s) return s;
    Command c;
    c.label = "Delete " + name;
    c.steps.push_back({name, slot(), *hash});
    return commit(std::move(c));
}

// The physical move is already complete. Rebind the shared tabs before any
// reference transaction so a conflict can be resolved at the new location.
Status Session::confirmRelocation(std::string from, std::string to)
{
    if (!portablePath(from) || protectedPath(from) || within(project_.game, from) ||
        index_.contains(from) || !index_.contains(to) || !portablePath(to) || protectedPath(to))
        return invalid("Refresh and select an existing replacement.");
    if (auto s = guard(); !s) return s;
    if (auto s = unchangedTree(to); !s) return s;
    bool open = false;
    for (const auto& [key, doc] : docs_) {
        if (!within(key, from)) continue;
        open = true;
        const auto replacement = to + key.substr(from.size());
        const auto found = index_.find(replacement);
        if (!doc->missing || found == index_.end() || docs_.contains(replacement) ||
            found->second.kind != classify(key) || found->second.stamp.links > 1 ||
            (classify(key) == Kind::Other && !fold(replacement).ends_with(".json")))
            return invalid("Incompatible or open replacement: " + replacement);
    }
    if (!open) return {};
    remap(from, to);
    for (auto& hint : moves_)
        if (within(hint.from, from)) hint.to = to + hint.from.substr(from.size());
    // Normal refresh reloads clean buffers and flags diverged dirty buffers.
    if (auto s = refresh(); !s) return s;
    if (!recovery_.empty()) return checkpoint();
    return {};
}

Status Session::move(std::string from, std::string to, bool external)
{
    if (!portablePath(from) || protectedPath(from) || within(project_.game, from) || (within(fold(to), fold(from)) && fold(to) != fold(from)))
        return invalid("Cannot move this path.");
    if (external) {
        if (auto s = confirmRelocation(from, to); !s) return s;
    } else {
        if (!index_.contains(from)) return invalid("Source missing.");
        if (auto s = destination(to, from); !s) return s;
        if (index_.at(from).kind != Kind::Folder && classify(to) != classify(from)) return invalid("Keep the resource type.");
    }
    if (auto s = prepare(); !s) return s;
    Command c;
    c.label = (external ? "Repair references to " : "Move ") + from;
    if (!external) {
        c.from = from;
        c.to = to;
        if (auto s = checkChain(project_.assetRoot(), from); !s) return s;
        auto hash = digest(absolute(from), &c.directories);
        if (!hash) return std::unexpected(hash.error());
        if (auto s = unchangedTree(from); !s) return s;
        const auto temp = slot();
        c.steps.push_back({from, temp, *hash});
        c.steps.push_back({temp, to, *hash});
    }
    for (const auto& [key, doc] : docs_) {
        if (external && within(key, to) && (doc->conflict || doc->missing))
            return invalid("Resolve the relocated document first: " + key);
        if (classify(key) <= Kind::Clip && (!doc->model.supported || doc->conflict || doc->missing))
            return invalid("Resolve or repair " + key + " first.");
        for (const auto& ref : doc->model.references)
            if (within(ref.target, from) && doc->modified()) return invalid("Save affected document first: " + key);
    }
    for (const auto& [key, entry] : index_) {
        if (entry.kind > Kind::Clip) continue;
        const auto& a = entry.saved;
        if (!a.supported || !a.syntax.empty()) return invalid("Cannot safely inspect references in " + key);
        std::string updated = entry.disk;
        for (auto r = a.references.rbegin(); r != a.references.rend(); ++r) {
            if (!within(r->target, from)) continue;
            const auto target = to + r->target.substr(from.size());
            if (external && (!index_.contains(target) || index_.at(target).kind != r->expected))
                return invalid("Incompatible replacement: " + target);
            for (const auto& f : a.fields)
                if (f.pointer == r->pointer) updated.replace(f.begin, f.end - f.begin, quote(target));
        }
        if (updated != entry.disk) {
            const auto dest = !external && within(key, from) ? to + key.substr(from.size()) : key;
            if (auto s = stage(c, dest, updated, key); !s) return s;
        }
    }
    if (external) {
        if (auto s = unchangedTree(to); !s) return s;
    }
    if (auto s = commit(std::move(c)); !s) return s;
    std::erase_if(moves_, [&](const auto& m) { return within(m.from, from); });
    return {};
}
} // namespace schuimm::editor
