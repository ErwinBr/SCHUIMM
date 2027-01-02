#include "Editor/Inventory.h"
#include "Editor/Storage.h"
#include "Core/Text/Utf8.h"

#include <algorithm>
#include <chrono>
#include <set>

namespace schuimm::editor {
namespace {
std::int64_t now()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}
}

Result<std::shared_ptr<Document>> Session::open(const std::string& path)
{
    auto asset = AssetPath::parse(path);
    if (!asset) return std::unexpected(asset.error());
    auto name = asset->string();
    if (docs_.contains(name)) return docs_.at(name);
    if (auto s = guard(); !s) return std::unexpected(s.error());
    if (auto s = checkChain(project_.assetRoot(), name); !s) return std::unexpected(s.error());
    auto stamp = fs::fileStamp(absolute(name));
    if (!stamp) return std::unexpected(stamp.error());
    if (!index_.contains(name)) {
        for (const auto& [key, e] : index_)
            if (stamp->sameFile(e.stamp)) { name = key; break; }
    }
    if (docs_.contains(name)) return docs_.at(name);
    if (!index_.contains(name) || !editable(name) || index_.at(name).kind == Kind::Folder)
        return makeError(ErrorCode::InvalidArgument, "Choose an indexed JSON or script document.");
    if (stamp->links > 1) return makeError(ErrorCode::InvalidState, "Hard-linked files are protected.");
    auto content = readText(absolute(name));
    if (!content) return std::unexpected(content.error());
    if (!utf8::isValid(*content) || content->find('\0') != content->npos)
        return makeError(ErrorCode::InvalidData, "Use a UTF-8 text file without embedded NUL.");
    auto doc = std::make_shared<Document>();
    doc->path = name;
    doc->text = doc->baseline = std::move(*content);
    doc->model = analyse(name, doc->text);
    docs_[name] = doc;
    if (classify(name) == Kind::Script) validateScripts();
    ++revision_;
    return doc;
}

void Session::invalidate(const std::string& path)
{
    if (committing_) return;
    using Affected = std::vector<std::shared_ptr<Document>>;
    // Dropping a grouped command also strands its other documents' commands
    // beyond it, because their text can no longer be reached.
    auto drop = [&](std::size_t i, Affected& affected) {
        const auto& c = history_[i];
        auto hit = [&](const auto& target) { return std::ranges::contains(affected,target.lock()); };
        if (!(c.document && hit(*c.document)) &&
            !std::ranges::any_of(c.buffers,[&](const auto& b){return hit(b.target);})) return false;
        for (const auto& b : c.buffers)
            if (auto doc = b.target.lock()) affected.push_back(std::move(doc));
        history_.erase(history_.begin() + static_cast<std::ptrdiff_t>(i));
        return true;
    };
    Affected redone{docs_.at(path)}, undone{docs_.at(path)};
    for (auto i = cursor_; i < history_.size();) if (!drop(i,redone)) ++i;
    for (auto i = cursor_; i-- > 0;) if (drop(i,undone)) --cursor_;
    typed_ = 0;
}

Status Session::close(const std::string& path, bool discard)
{
    if (!docs_.contains(path)) return {};
    if (!discard && (docs_.at(path)->modified() || docs_.at(path)->missing || docs_.at(path)->conflict))
        return makeError(ErrorCode::InvalidState, "Save or discard changes to " + path);
    if (checkpoints_.contains(path)) {
        if (auto s = forget(path); !s) return s;
    }
    invalidate(path);
    docs_.erase(path);
    validate();
    return {};
}

void Session::record(Command command)
{
    history_.resize(cursor_);
    history_.push_back(std::move(command));
    std::size_t bytes = 0;
    auto weight=[](const Command& c) {
        auto n=c.before.size()+c.after.size();
        for (const auto& b : c.buffers) n+=b.before.size()+b.after.size();
        return n;
    };
    for (const auto& c : history_) bytes+=weight(c);
    while (history_.size() > 1 && (history_.size() > 128 || bytes > 32 * 1024 * 1024)) {
        bytes-=weight(history_.front());
        history_.erase(history_.begin());
    }
    cursor_ = history_.size();
    typed_ = 0;
    prune();
}

Status Session::replaceAll(const std::string& path, std::string_view term, std::string_view replacement)
{
    if (!docs_.contains(path) || term.empty())
        return makeError(ErrorCode::InvalidArgument, "Choose an open document and enter search text.");
    std::string_view remaining = docs_.at(path)->text;
    std::string result;
    for (;;) {
        const auto pos = remaining.find(term);
        const auto prefix = remaining.substr(0, pos);
        if (prefix.size() > textLimit - result.size() ||
            (pos != remaining.npos && replacement.size() > textLimit - result.size() - prefix.size()))
            return makeError(ErrorCode::InvalidArgument, "Replacement would exceed the 8 MiB document limit.");
        result.append(prefix);
        if (pos == remaining.npos) break;
        result.append(replacement);
        remaining.remove_prefix(pos + term.size());
    }
    return edit(path, std::move(result));
}

Status Session::edit(const std::string& path, std::string text, bool typing)
{
    if (!docs_.contains(path)) return makeError(ErrorCode::InvalidState, "Open the document first.");
    auto& doc = *docs_.at(path);
    if (doc.text == text) return {};
    if (text.size() > textLimit || !utf8::isValid(text) || text.find('\0') != text.npos)
        return makeError(ErrorCode::InvalidArgument, "Use UTF-8 text up to 8 MiB without NUL.");
    const auto time = now();
    if (typing && typed_ && time - typed_ < 650 && cursor_ && cursor_ == history_.size() &&
        history_.back().document && history_.back().document->lock() == docs_.at(path)) {
        history_.back().after = text;
    } else {
        Command command;
        command.document = docs_.at(path);
        command.before = doc.text;
        command.after = text;
        record(std::move(command));
    }
    typed_ = typing ? time : 0;
    std::erase_if(problems_, [&](const auto& issue) { return issue.path == path && issue.revision.has_value(); });
    doc.text = std::move(text);
    doc.model = analyse(path, doc.text);
    ++revision_;
    return {};
}

Status Session::property(const std::string& path, std::size_t field, Change action,
                         const std::string& value, const std::string& key)
{
    auto updated = changeField(source(path), model(path), field, action, value, key);
    if (!updated) return std::unexpected(updated.error());
    const auto& target = model(path).fields[field];
    if (action == Change::Set && namesEntity(classify(path), target.pointer)) {
        const auto id = json::Json::parse(value);
        if (id.is_string() && fieldValue(target, source(path)) != id.get<std::string>())
            if (auto problem = entityNameProblem(id.get<std::string>()); !problem.empty())
                return makeError(ErrorCode::InvalidArgument, std::move(problem));
    }
    return edit(path, std::move(*updated));
}

Status Session::save(const std::string& path)
{
    if (!docs_.contains(path)) return makeError(ErrorCode::InvalidState, "Document is closed.");
    auto& doc = *docs_.at(path);
    if (doc.missing || doc.conflict)
        return makeError(ErrorCode::InvalidState, "Resolve the conflict or save a separate copy of " + path);
    if (!doc.modified()) { endTyping(); return {}; }
    auto unchanged = [&]() -> Status {
        if (auto s = guard(); !s) return s;
        if (auto s = checkChain(project_.assetRoot(), path); !s) {
            doc.missing = true;
            return s;
        }
        auto stamp = fs::fileStamp(absolute(path));
        auto disk = readText(absolute(path));
        if (!disk || !stamp || stamp->links > 1 || *disk != doc.baseline) {
            doc.conflict = true;
            return makeError(ErrorCode::InvalidState, "Changed externally. Resolve before saving " + path);
        }
        return {};
    };
    if (auto s = unchanged(); !s) return s;
    fs::AtomicWriteOptions options;
    options.verify = [&](std::string_view) { return unchanged(); };
    auto write = fs::writeFileAtomically(absolute(path), std::as_bytes(std::span(doc.text)), options);
    if (!write) return std::unexpected(write.error());
    if (classify(path) == Kind::Script) savedScript(path, fnv1a64(doc.baseline), fnv1a64(doc.text));
    doc.baseline = doc.text;
    doc.missing = doc.conflict = false;
    typed_ = 0;
    auto& entry = index_[path];
    entry.disk = doc.text;
    entry.saved = doc.model;
    entry.size = doc.text.size();
    entry.fingerprint = fnv1a64(doc.text);
    if (auto stamp = fs::fileStamp(absolute(path))) entry.stamp = *stamp;
    validate();
    if (write->durabilityWarning) return std::unexpected(*write->durabilityWarning);
    return checkpoints_.contains(path) ? forget(path) : Status{};
}

Status Session::saveAll()
{
    std::string errors;
    for (const auto& [name, doc] : docs_)
        if (auto s = save(name); !s) errors += name + ": " + s.error().message + "\n";
    if (!errors.empty()) return makeError(ErrorCode::IoFailure, errors);
    return {};
}

Status Session::resolve(const std::string& path, bool keepMine)
{
    if (!docs_.contains(path)) return makeError(ErrorCode::InvalidState, "Document is closed.");
    if (auto s = guard(); !s) return s;
    if (auto s = checkChain(project_.assetRoot(), path); !s) return s;
    auto data = readText(absolute(path));
    if (!data) return std::unexpected(data.error());
    if (!utf8::isValid(*data) || data->find('\0') != data->npos)
        return makeError(ErrorCode::InvalidData, "Invalid UTF-8 on disk.");
    auto& doc = *docs_.at(path);
    invalidate(path);
    doc.baseline = *data;
    if (!keepMine) doc.text = *data;
    doc.conflict = doc.missing = false;
    doc.model = analyse(path, doc.text);
    if (auto s = refresh(); !s) return s;
    if (keepMine) return recovery_.empty() ? Status{} : checkpointOne(doc);
    return checkpoints_.contains(path) ? forget(path) : Status{};
}

std::string Session::historyLabel(bool forward) const
{
    if (forward ? cursor_ == history_.size() : cursor_ == 0) return {};
    const auto& c = history_[forward ? cursor_ : cursor_ - 1];
    if (c.document)
        if (auto doc = c.document->lock()) return "Edit " + doc->path;
    return c.label;
}

Status Session::applyBuffers(Command& c,bool forward)
{
    for (const auto& b : c.buffers) {
        auto d=b.target.lock();
        if (!d || d->missing || d->conflict || d->text!=(forward ? b.before : b.after))
            return makeError(ErrorCode::InvalidState,"A related document changed. Resolve conflicts first.");
    }
    if (!c.steps.empty()) if (auto result=apply(c,forward); !result) return result;
    for (const auto& b : c.buffers) {
        auto d=b.target.lock();
        d->text=forward ? b.after : b.before;
        d->model=analyse(d->path,d->text);
    }
    validate();
    return {};
}

Status Session::editTogether(const std::map<std::string,std::string>& changes,
                             const std::map<std::string,std::string>& created)
{
    Command command;
    command.label="Edit related resources";
    // Checked before a document is opened or a file is staged.
    std::set<std::string> names;
    for (const auto& [path,value] : created) {
        const auto kind=classify(path);
        if ((kind!=Kind::Script && kind!=Kind::Clip) || value.size()>textLimit || !utf8::isValid(value) || !names.insert(fold(path)).second)
            return makeError(ErrorCode::InvalidArgument,"Choose a new name for "+path+".");
        if (auto result=destination(path); !result) return result;
    }
    for (const auto& [path,value] : changes) {
        const auto& original=source(path);
        if (value==original) continue;
        if (value.size()>textLimit || !utf8::isValid(value) || value.contains('\0'))
            return makeError(ErrorCode::InvalidData,"Invalid or oversized document.");
        auto doc=open(path);
        if (!doc) return std::unexpected(doc.error());
        if ((*doc)->text!=original || (*doc)->conflict || (*doc)->missing)
            return makeError(ErrorCode::InvalidState,"Refresh or resolve changes to "+path);
        command.buffers.push_back({*doc,original,value});
    }
    for (const auto& [path,value] : created) {
        if (auto result=prepare(); !result) return result;
        if (auto result=stage(command,path,value); !result) return result;
    }
    if (command.buffers.empty()) return command.steps.empty() ? Status{} : commit(std::move(command));
    if (auto result=applyBuffers(command,true); !result) return result;
    record(std::move(command));
    return {};
}

Status Session::travel(bool forward)
{
    typed_ = 0;
    if (historyLabel(forward).empty()) return makeError(ErrorCode::InvalidState, "No command available.");
    auto& c = history_[forward ? cursor_ : cursor_ - 1];
    if (!c.buffers.empty()) {
        if (auto result=applyBuffers(c,forward); !result) return result;
    } else if (!c.document) {
        if (auto s = apply(c, forward); !s) return s;
    } else {
        auto target = c.document->lock();
        if (!target) return makeError(ErrorCode::InvalidState, "Document is closed.");
        auto& doc = *target;
        if (doc.text != (forward ? c.before : c.after))
            return makeError(ErrorCode::InvalidState, "Document changed since this edit.");
        doc.text = forward ? c.after : c.before;
        doc.model = analyse(doc.path, doc.text);
        validate();
    }
    if (forward) ++cursor_;
    else --cursor_;
    return {};
}

Status Session::undo() { return travel(false); }
Status Session::redo() { return travel(true); }

Status Session::forget(const std::string& path)
{
    auto it = checkpoints_.find(path);
    if (it == checkpoints_.end()) return {};
    auto removed = fs::remove(it->second.file);
    if (!removed && removed.error().code != ErrorCode::NotFound) return removed;
    checkpoints_.erase(it);
    return {};
}

Status Session::checkpointOne(const Document& doc)
{
    const auto& name = doc.path;
    if (!doc.modified() && !doc.missing && !doc.conflict) return forget(name);
    const auto key = fnv1a64(doc.text) ^ fnv1a64(doc.baseline);
    const auto current = checkpoints_.find(name);
    const bool create = current == checkpoints_.end();
    if (!create && current->second.key == key) {
        auto info = fs::linkInfo(current->second.file);
        if (info && info->type == fs::FileType::Regular) return {};
    }
    if (auto s = ensureDataDirectory(recovery_); !s) return s;
    // A previous instance's record stays deferred. Never publish over it.
    const auto prefix = path::join(recovery_, std::to_string(fnv1a64(name)));
    auto file = create ? prefix + ".recovery" : current->second.file;
    if (create && fs::linkInfo(file)) {
        auto id = now();
        do {
            file = prefix + "." + std::to_string(id++) + ".recovery";
        } while (fs::linkInfo(file));
    }
    json::Json record{{"version", 1}, {"project", project_.descriptor}, {"path", name},
                      {"baseline", doc.baseline}, {"text", doc.text}, {"time", now()}};
    if (auto s = publish(file, record.dump(), create); !s) return s;
    checkpoints_[name] = {file, key};
    return {};
}

Status Session::checkpoint()
{
    if (recovery_.empty()) return makeError(ErrorCode::InvalidState, "No recovery directory configured.");
    std::string errors;
    for (const auto& [name, doc] : docs_) {
        if (auto s = checkpointOne(*doc); !s) errors += name + ": " + s.error().message + "\n";
    }
    if (!errors.empty()) return makeError(ErrorCode::IoFailure, errors);
    // A move may have changed a document's path. Retire its old recovery file
    // only after replacement copies have been published successfully.
    for (auto it = checkpoints_.begin(); it != checkpoints_.end();) {
        const auto old = (it++)->first;
        if (!docs_.contains(old)) {
            if (auto s = forget(old); !s) return s;
        }
    }
    return {};
}

Result<std::vector<Recovery>> Session::recoveries(bool deferredOnly) const
{
    std::vector<Recovery> result;
    if (recovery_.empty()) return result;
    auto list = fs::listDirectory(recovery_);
    if (!list && list.error().code == ErrorCode::NotFound) return result;
    if (!list) return std::unexpected(list.error());
    std::size_t total = 0;
    for (const auto& file : *list) {
        if (!file.name.ends_with(".recovery")) continue;
        const auto name = path::join(recovery_, file.name);
        if (deferredOnly && std::ranges::any_of(checkpoints_, [&](const auto& c) { return c.second.file == name; }))
            continue;
        auto info = fs::linkInfo(name);
        if (!info || info->type != fs::FileType::Regular || info->size > 100 * 1024 * 1024 ||
            info->size > 256 * 1024 * 1024 - total) {
            result.push_back({name, {}, {}, {}, 0});
            continue;
        }
        total += info->size;
        auto data = fs::readFile(name);
        if (!data) { result.push_back({name, {}, {}, {}, 0}); continue; }
        auto r = json::Decoder(name).parse(*data);
        if (!r || !r->is_object() || !r->contains("version") || r->at("version") != 1 ||
            !r->contains("project") || r->at("project") != project_.descriptor ||
            !(*r)["path"].is_string() || !(*r)["text"].is_string() || !(*r)["baseline"].is_string() ||
            !(*r)["time"].is_number_integer()) {
            result.push_back({name, {}, {}, {}, 0});
            continue;
        }
        Recovery copy{name, r->at("path").get<std::string>(), r->at("text").get<std::string>(),
                      r->at("baseline").get<std::string>(), r->at("time").get<std::int64_t>()};
        auto asset = AssetPath::parse(copy.path);
        const auto prefix = std::to_string(fnv1a64(copy.path)) + ".";
        if (!asset || asset->string() != copy.path || !file.name.starts_with(prefix) || copy.text.size() > textLimit ||
            copy.baseline.size() > textLimit || !editable(copy.path) ||
            copy.text.find('\0') != copy.text.npos) copy.path.clear();
        result.push_back(std::move(copy));
    }
    return result;
}

Status Session::verifyRecovery(const Recovery& record) const
{
    auto deferred = recoveries(true);
    if (!deferred) return std::unexpected(deferred.error());
    for (const auto& candidate : *deferred) {
        if (!candidate.path.empty() && candidate.record == record.record && candidate.path == record.path &&
            candidate.text == record.text && candidate.baseline == record.baseline && candidate.timestamp == record.timestamp)
            return {};
    }
    return makeError(ErrorCode::InvalidState, "Recovery copy changed. Review the recovery list again.");
}

Status Session::discardRecovery(const Recovery& record)
{
    if (auto s = verifyRecovery(record); !s) return s;
    return fs::remove(record.record);
}

Status Session::recover(const Recovery& record, bool replaceOpen)
{
    if (auto s = verifyRecovery(record); !s) return s;
    const auto& name = record.path;
    if (auto s = checkChain(project_.assetRoot(), name, true); !s) return s;
    auto doc = std::make_shared<Document>();
    if (docs_.contains(name)) {
        if (!replaceOpen) return makeError(ErrorCode::InvalidState, "Confirm replacement of the open document.");
        doc = docs_.at(name);
        // Detach the current checkpoint so the displaced buffer remains reviewable.
        if (auto s = checkpointOne(*doc); !s) return s;
        invalidate(name);
    }
    doc->path = name;
    doc->baseline = record.baseline;
    doc->text = record.text;
    doc->model = analyse(name, doc->text);
    doc->missing = !index_.contains(name);
    doc->conflict = !doc->missing && index_.at(name).disk != doc->baseline;
    docs_[name] = doc;
    checkpoints_[name] = {record.record, fnv1a64(doc->text) ^ fnv1a64(doc->baseline)};
    validate();
    return {};
}
} // namespace schuimm::editor
