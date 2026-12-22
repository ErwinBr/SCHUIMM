#include "Editor/Build.h"
#include "Resource/Json/JsonDecoder.h"
#include <climits>

namespace schuimm::editor {
namespace {
using json::Json;
constexpr std::size_t maxLine = 65536;
bool shallow(std::string_view text)
{
    bool quoted = false, escaped = false;
    int depth = 0;
    for (char c : text) {
        if (escaped) { escaped = false; continue; }
        if (quoted && c == '\\') { escaped = true; continue; }
        if (c == '"') quoted = !quoted;
        if (quoted) continue;
        if ((c == '[' || c == '{') && ++depth > 16) return false;
        if (c == ']' || c == '}') --depth;
    }
    return true;
}
}

void Events::consume(std::string_view chunk)
{
    while (!chunk.empty() && error.empty()) {
        const auto end = chunk.find('\n');
        const auto fragment = chunk.substr(0, end);
        if (fragment.size() > maxLine + 1 - pending.size()) { error = "Oversized compiler event"; return; }
        pending.append(fragment);
        if (end == chunk.npos) return;
        if (pending.ends_with('\r')) pending.pop_back();
        if (pending.size() > maxLine) { error = "Oversized compiler event"; return; }
        line(pending);
        pending.clear();
        chunk.remove_prefix(end + 1);
    }
}

void Events::line(std::string_view text)
{
    error = "Invalid compiler event";
    if (completed || !shallow(text)) return;
    auto parsed = json::Decoder("compiler event").parse(std::as_bytes(std::span(text)));
    if (!parsed || !parsed->is_object()) return;
    auto& j = *parsed;
    if (j["version"] != 1) { error = "Unsupported compiler protocol. Reinstall matching host tools."; return; }
    try {
        const auto kind = j.at("event").get<std::string>();
        if (started == (kind == "start")) return;
        if (!started) { started = true; compatibility = j.value("compatibility", ""); }
        else if (kind == "complete") {
            success = j.at("success").get<bool>();
            completed = true;
        } else if (kind == "statistics") {
            if (statistics) return;
            for (auto key : {"bytes", "fingerprint", "scripts", "converted", "reused", "removed"})
                if (!j[key].is_number_unsigned()) return;
            statistics = true;
            bytes = j["bytes"].get<std::uint64_t>();
            fingerprint = j["fingerprint"].get<std::uint64_t>();
            converted = j["converted"].get<std::uint64_t>();
            reused = j["reused"].get<std::uint64_t>();
            published = j.at("published").get<bool>();
            log += j["scripts"].dump() + " scripts, " + j["converted"].dump() + " converted, " +
                   j["reused"].dump() + " reused, " + j["removed"].dump() + " removed. Archive " +
                   (published ? "published" : "reused") + " (" + j["bytes"].dump() + " bytes)\n";
        } else if (kind == "diagnostic") {
            retained += text.size();
            if (reports.size() >= 512 || retained > 1024 * 1024) { error = "Compiler diagnostic limit exceeded"; return; }
            Problem p;
            p.origin = Origin::Compiler;
            p.path = j.value("path", "");
            p.message = j.at("message").get<std::string>();
            p.property = j.value("property", "");
            const auto code = j.value("code", j.value("phase", ""));
            if (!code.empty()) p.message = "[" + code + "] " + p.message;
            if (j.contains("notes")) {
                if (!j.at("notes").is_array()) return;
                for (const auto& note : j["notes"]) p.message += "  Note: " + note.get<std::string>();
            }
            const auto severity = j.at("severity").get<std::string>();
            if (severity == "error") failed = true;
            else if (severity == "warning") p.severity = Severity::Warning;
            else if (severity == "info") p.severity = Severity::Info;
            else return;
            for (auto key : {"line", "column", "length"})
                if (j.contains(key) && (!j[key].is_number_unsigned() || j[key] > INT_MAX)) return;
            p.line = j.value("line", 0);
            p.column = j.value("column", 0);
            p.length = j.value("length", 0u);
            if (j.contains("revision")) {
                if (!j["revision"].is_number_unsigned()) return;
                p.revision = j["revision"].get<std::uint64_t>();
            }
            log += severity + " " + p.path + "  " + p.message + "\n";
            reports.push_back(std::move(p));
        } else if (kind == "phase" || kind == "progress" || kind == "info") {
            log += j.at("message").get<std::string>();
            if (j.contains("count") && j["count"].is_number_unsigned()) log += " " + j["count"].dump();
            log += "\n";
        } else return;
        if (log.size() > 262144) log.erase(0, log.find('\n', log.size() - 262144) + 1);
        error.clear();
    } catch (const Json::exception&) {
        // A missing or wrongly typed field invalidates the entire operation.
    }
}

bool Events::successful(int exit) const
{
    return exit == 0 && error.empty() && pending.empty() && completed && success && !failed && statistics && bytes;
}
} // namespace schuimm::editor
