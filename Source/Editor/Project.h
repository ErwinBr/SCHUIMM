#pragma once

#include "Core/Common/Error.h"

#include <optional>
#include <string>
#include <string_view>

namespace schuimm::editor {
Status ensureDataDirectory(const std::string& directory);

inline constexpr std::string_view projectSuffix = ".schuimm-project.json";

struct Project {
    std::string descriptor; // Absolute host path. Only the two relative paths are persisted.
    std::string assets;
    std::string game;
    std::optional<Error> gameError;

    [[nodiscard]] std::string assetRoot() const;
    [[nodiscard]] std::string gameFile() const;
};

// Authoring policy for a single new component. Existing assets keep runtime rules.
[[nodiscard]] Status validatePortableFilename(std::string_view name);

struct NewProject {
    std::string parent;
    std::string name;
    std::string id;
    int width = 640;
    int height = 360;
    bool pixelPerfect = true;
    bool adventure = false;
};

[[nodiscard]] Result<Project> loadProject(std::string descriptor);
[[nodiscard]] Status saveProject(const Project& project);
[[nodiscard]] Result<Project> createProject(const NewProject& options);
[[nodiscard]] Result<Project> associateGame(std::string descriptor, std::string assets, std::string game);

class Workspace {
public:
    [[nodiscard]] Status replace(Result<Project> candidate);
    void close() { current_.reset(); }
    const std::optional<Project>& current() const { return current_; }

private:
    std::optional<Project> current_;
};

} // namespace schuimm::editor
