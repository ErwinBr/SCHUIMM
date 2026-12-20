#include "Editor/Inventory.h"
#include "Editor/Storage.h"
#include "Core/Text/Utf8.h"

#include <algorithm>
#include <chrono>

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
    if (!index_.contains(name) || !fold(name).ends_with(".json") || index_.at(name).kind == Kind::Folder)
        return makeError(ErrorCode::InvalidArgument, "Choose an indexed JSON document.");
    if (stamp->links > 1) return makeError(ErrorCode::InvalidState, "Hard-linked files are protected.");
    auto content = readText(absolute(name));
    if (!content) return std::unexpected(content.error());
    if (!utf8::isValid(*content) || content->find('\0') != content->npos)
        return makeError(ErrorCode::InvalidData, "Use a UTF-8 text file without embedded NUL.");
    auto doc = std::make_shared<Document>();
    doc->path = name;
    doc->text = doc->baseline = std::move(*content);
    doc->model = parseDocument(name, doc->text);
    docs_[name] = doc;
    ++revision_;
    return doc;
}

void Session::invalidate(const std::string& path)
{
    if (committing_) return;
    for (auto i = history_.size(); i-- > 0;) {
        if (history_[i].path == path) {
            history_.erase(history_.begin() + i);
            if (i < cursor_) --cursor_;
        }
    }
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
    for (const auto& c : history_) bytes += c.before.size() + c.after.size();
    while (history_.size() > 1 && (history_.size() > 128 || bytes > 32 * 1024 * 1024)) {
        bytes -= history_.front().before.size() + history_.front().after.size();
        history_.erase(history_.begin());
    }
    cursor_ = history_.size();
    typed_ = 0;
    prune();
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
        history_.back().path == path && doc.modified()) {
        history_.back().after = text;
    } else {
        Command command;
        command.path = path;
        command.label = "Edit " + path;
        command.before = doc.text;
        command.after = text;
        record(std::move(command));
    }
    typed_ = typing ? time : 0;
    doc.text = std::move(text);
    doc.model = parseDocument(path, doc.text);
    ++revision_;
    return {};
}

Status Session::property(const std::string& path, std::size_t field, Change action,
                         const std::string& value, const std::string& key)
{
    auto updated = changeField(source(path), model(path), field, action, value, key);
    if (!updated) return std::unexpected(updated.error());
    return edit(path, std::move(*updated));
}

Status Session::save(const std::string& path)
{
    if (!docs_.contains(path)) return makeError(ErrorCode::InvalidState, "Document is closed.");
    auto& doc = *docs_.at(path);
    if (doc.missing || doc.conflict)
        return makeError(ErrorCode::InvalidState, "Resolve the conflict or save a separate copy of " + path);
    if (!doc.modified()) return {};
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
    doc.model = parseDocument(path, doc.text);
    if (auto s = refresh(); !s) return s;
    if (keepMine) return recovery_.empty() ? Status{} : checkpoint();
    return checkpoints_.contains(path) ? forget(path) : Status{};
}

std::string Session::historyLabel(bool forward) const
{
    if (forward ? cursor_ == history_.size() : cursor_ == 0) return {};
    return history_[forward ? cursor_ : cursor_ - 1].label;
}

Status Session::travel(bool forward)
{
    typed_ = 0;
    if (historyLabel(forward).empty()) return makeError(ErrorCode::InvalidState, "No command available.");
    auto& c = history_[forward ? cursor_ : cursor_ - 1];
    if (c.path.empty()) {
        if (auto s = apply(c, forward); !s) return s;
    } else {
        if (!docs_.contains(c.path)) return makeError(ErrorCode::InvalidState, "Reopen " + c.path);
        auto& doc = *docs_.at(c.path);
        if (doc.text != (forward ? c.before : c.after))
            return makeError(ErrorCode::InvalidState, "Document changed since this edit.");
        doc.text = forward ? c.after : c.before;
        doc.model = parseDocument(c.path, doc.text);
        validate();
    }
    if (forward) ++cursor_;
    else --cursor_;
    return {};
}

Status Session::undo() { return travel(false); }
Status Session::redo() { return travel(true); }

std::string Session::recoveryFile(const std::string& path) const
{
    return path::join(recovery_, std::to_string(fnv1a64(path)) + ".recovery");
}

Status Session::forget(const std::string& path)
{
    if (recovery_.empty()) return {};
    auto removed = fs::remove(recoveryFile(path));
    if (!removed && removed.error().code != ErrorCode::NotFound) return removed;
    checkpoints_.erase(path);
    return {};
}

Status Session::checkpoint()
{
    if (recovery_.empty()) return makeError(ErrorCode::InvalidState, "No recovery directory configured.");
    for (const auto& [name, doc] : docs_) {
        if (!doc->modified() && !doc->missing) {
            if (checkpoints_.contains(name)) {
                if (auto s = forget(name); !s) return s;
            }
            continue;
        }
        const auto key = fnv1a64(doc->text) ^ fnv1a64(doc->baseline);
        if (checkpoints_.contains(name) && checkpoints_.at(name) == key) continue;
        if (auto s = fs::createDirectories(recovery_); !s) return s;
        if (!checkpoints_.contains(name) && fs::linkInfo(recoveryFile(name)))
            return makeError(ErrorCode::InvalidState, "Review the deferred recovery copy before editing " + name);
        json::Json record{{"version", 1}, {"project", project_.descriptor}, {"path", name},
                          {"baseline", doc->baseline}, {"text", doc->text}, {"time", now()}};
        if (auto s = publish(recoveryFile(name), record.dump(), false); !s) return s;
        checkpoints_[name] = key;
    }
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

Result<std::vector<Recovery>> Session::recoveries() const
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
        auto info = fs::linkInfo(name);
        if (!info || info->type != fs::FileType::Regular || info->size > 100 * 1024 * 1024 ||
            (total += info->size) > 256 * 1024 * 1024) return makeError(ErrorCode::InvalidData, "Inspect recovery folder " + recovery_);
        auto data = fs::readFile(name);
        if (!data) return std::unexpected(data.error());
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
        if (!asset || asset->string() != copy.path || recoveryFile(copy.path) != name || copy.text.size() > textLimit ||
            copy.baseline.size() > textLimit || !fold(copy.path).ends_with(".json") ||
            copy.text.find('\0') != copy.text.npos) copy.path.clear();
        result.push_back(std::move(copy));
    }
    return result;
}

Status Session::recover(const Recovery& record)
{
    const auto& name = record.path;
    if (name.empty() || docs_.contains(name) || recoveryFile(name) != record.record)
        return makeError(ErrorCode::InvalidState, "Invalid recovery or document already open.");
    if (auto s = checkChain(project_.assetRoot(), name, true); !s) return s;
    auto doc = std::make_shared<Document>();
    doc->path = name;
    doc->baseline = record.baseline;
    doc->text = record.text;
    doc->model = parseDocument(name, doc->text);
    doc->missing = !index_.contains(name);
    doc->conflict = !doc->missing && index_.at(name).disk != doc->baseline;
    docs_[name] = doc;
    checkpoints_[name] = fnv1a64(doc->text) ^ fnv1a64(doc->baseline);
    validate();
    return {};
}
} // namespace schuimm::editor
