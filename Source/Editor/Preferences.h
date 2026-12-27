#pragma once

#include "Core/Common/Error.h"
#include <vector>

namespace schuimm::editor {

struct SourcePreferences {
    int points = 12, tabs = 4;
    bool numbers = true, whitespace = false, current = true, wrap = false, folding = true;
};

struct VisualPreferences {
    bool grid = false, snap = false;
    int spacing = 16;
};

struct Preferences {
    VisualPreferences visual;
    SourcePreferences source;
    int x = 0, y = 0, width = 1180, height = 780;
    bool placed = false, maximised = false;
    std::string appearance = "system";
    std::vector<std::string> recent;
    std::string layout;
    int explorerPercent = 50;
    std::string exportFolder;
    std::vector<std::string> exportTargets;

    void remember(std::string file);
    void pruneMissing();
};

[[nodiscard]] Preferences loadPreferences(const std::string& file);
[[nodiscard]] Status savePreferences(const std::string& file, const Preferences& prefs);

} // namespace schuimm::editor
