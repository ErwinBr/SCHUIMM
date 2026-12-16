#pragma once

#include "Core/Common/Error.h"
#include <vector>

namespace schuimm::editor {

struct Preferences {
    int x = 0, y = 0, width = 1180, height = 780;
    bool placed = false, maximised = false;
    std::string appearance = "system";
    std::vector<std::string> recent;
    std::string layout;

    void remember(std::string file);
    void pruneMissing();
};

[[nodiscard]] Preferences loadPreferences(const std::string& file);
[[nodiscard]] Status savePreferences(const std::string& file, const Preferences& prefs);

} // namespace schuimm::editor
