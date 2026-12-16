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
    const auto& appearance = (*doc)["appearance"];
    if (appearance == "dark" || appearance == "light") result.appearance = appearance.get<std::string>();
    const auto& recent = (*doc)["recent"];
    if (recent.is_array()) {
        for (auto it = recent.rbegin(); it != recent.rend(); ++it)
            if (it->is_string()) result.remember(it->get<std::string>());
    }
    result.pruneMissing();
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
    if (prefs.placed) data["window"] = {prefs.x, prefs.y, prefs.width, prefs.height, prefs.maximised};
    return publish(file, data.dump(2) + "\n", false);
}
} // namespace schuimm::editor
