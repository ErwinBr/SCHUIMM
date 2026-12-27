#include "Editor/Preferences.h"
#include "Editor/Storage.h"
#include "Platform/FileSystem/Path.h"

#include <algorithm>

namespace schuimm::editor {
using json::Json;

void Preferences::remember(std::string file)
{
    if (!path::isAbsolute(file) || file.find('\0') != std::string::npos) return;
    std::erase(recent, file);
    recent.insert(recent.begin(), std::move(file));
    if (recent.size() > 10) recent.pop_back();
}

void Preferences::pruneMissing()
{
    std::erase_if(recent, [](const auto& file) {
        auto info = fs::fileInfo(file);
        return !info || info->type != fs::FileType::Regular;
    });
}

namespace {
bool integer(const Json& value, int lo, int hi)
{
    return value.is_number_integer() && value.get<double>() >= lo && value.get<double>() <= hi;
}
} // namespace

Preferences loadPreferences(const std::string& file)
{
    Preferences result;
    if (file.empty()) return result;
    auto doc = readDocument(file);
    if (!doc || !doc->is_object() || !integer((*doc)["version"], 1, 1)) return result;
    if (const auto& destination = (*doc)["exportFolder"]; destination.is_string()) {
        auto folder = destination.get<std::string>();
        if (path::isAbsolute(folder) && !folder.contains('\0')) result.exportFolder = folder;
    }
    if (const auto& targets = (*doc)["exportTargets"]; targets.is_array() && targets.size() <= 4)
        for (const auto& t : targets) if (t.is_string()) result.exportTargets.push_back(t.get<std::string>());
    const auto& w = (*doc)["window"];
    if (w.is_array() && w.size() == 5 && integer(w[0], -100000, 100000) && integer(w[1], -100000, 100000) &&
        integer(w[2], 400, 16384) && integer(w[3], 300, 16384) && w[4].is_boolean()) {
        result.placed = true;
        result.x = w[0].get<int>();
        result.y = w[1].get<int>();
        result.width = w[2].get<int>();
        result.height = w[3].get<int>();
        result.maximised = w[4].get<bool>();
    }
    auto& source = (*doc)["source"];
    if (source.is_object()) {
        auto& p = result.source;
        if (integer(source["points"], 8, 36)) p.points = source["points"].get<int>();
        if (integer(source["tabs"], 1, 12)) p.tabs = source["tabs"].get<int>();
        auto flag = [&](const char* key, bool& value) {
            if (source[key].is_boolean()) value = source[key].get<bool>();
        };
        flag("numbers", p.numbers);
        flag("whitespace", p.whitespace);
        flag("current", p.current);
        flag("wrap", p.wrap);
        flag("folding", p.folding);
    }
    auto& visual = (*doc)["visual"];
    if (visual.is_object()) {
        if (visual["grid"].is_boolean()) result.visual.grid = visual["grid"].get<bool>();
        if (visual["snap"].is_boolean()) result.visual.snap = visual["snap"].get<bool>();
        if (integer(visual["spacing"],1,4096)) result.visual.spacing = visual["spacing"].get<int>();
    }
    const auto& appearance = (*doc)["appearance"];
    if (appearance == "dark" || appearance == "light") result.appearance = appearance.get<std::string>();
    const auto& recent = (*doc)["recent"];
    if (recent.is_array()) {
        for (auto it = recent.rbegin(); it != recent.rend(); ++it)
            if (it->is_string()) result.remember(it->get<std::string>());
    }
    result.pruneMissing();
    if (integer((*doc)["explorerPercent"], 1, 99)) result.explorerPercent = (*doc)["explorerPercent"].get<int>();
    const auto& layout = (*doc)["layout"];
    if (integer((*doc)["layoutVersion"], 1, 1) && layout.is_string()) {
        const auto& value = layout.get_ref<const std::string&>();
        if (value.starts_with("layout2|") && value.ends_with('|') && value.size() < 16384 &&
            (*doc)["checksum"] == std::to_string(fnv1a64(value))) result.layout = value;
    }
    return result;
}

Status savePreferences(const std::string& file, const Preferences& prefs)
{
    Json data{{"version", 1}, {"layoutVersion", 1}, {"layout", prefs.layout},
              {"checksum", std::to_string(fnv1a64(prefs.layout))},
              {"recent", prefs.recent}, {"appearance", prefs.appearance}};
    data["visual"] = {{"grid",prefs.visual.grid},{"snap",prefs.visual.snap},{"spacing",prefs.visual.spacing}};
    data["explorerPercent"] = prefs.explorerPercent;
    data["exportFolder"] = prefs.exportFolder;
    data["exportTargets"] = prefs.exportTargets;
    const auto& p = prefs.source;
    data["source"] = {{"points", p.points}, {"tabs", p.tabs}, {"numbers", p.numbers},
                      {"whitespace", p.whitespace}, {"current", p.current}, {"wrap", p.wrap}, {"folding", p.folding}};
    if (prefs.placed) data["window"] = {prefs.x, prefs.y, prefs.width, prefs.height, prefs.maximised};
    return publish(file, data.dump(2) + "\n", false);
}
} // namespace schuimm::editor
