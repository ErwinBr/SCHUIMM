#include "Editor/Project.h"

#include "Adventure/GameResource.h"
#include "Editor/Storage.h"
#include "Platform/FileSystem/Path.h"

namespace schuimm::editor {
namespace {
using json::Json;

Status validate(const Project& project)
{
    if (!path::isAbsolute(project.descriptor) || !project.descriptor.ends_with(projectSuffix))
        return makeError(ErrorCode::InvalidArgument, "Choose an absolute .schuimm-project.json file.");
    if (!project.game.ends_with(".game.json"))
        return makeError(ErrorCode::InvalidData, "Expected a .game.json definition under the asset root.");
    for (const auto* field : {&project.assets, &project.game}) {
        if (field == &project.assets && *field == ".") continue;
        auto parsed = AssetPath::parse(*field);
        if (!parsed) return std::unexpected(parsed.error());
        if (parsed->string() != *field)
            return makeError(ErrorCode::InvalidData, "Use a normalised relative path: " + *field);
    }
    auto root = fs::fileInfo(project.assetRoot());
    if (!root || root->type != fs::FileType::Directory)
        return makeError(ErrorCode::NotFound, "Missing asset directory: " + project.assetRoot());
    auto game = fs::fileInfo(project.gameFile());
    if (!game || game->type != fs::FileType::Regular)
        return makeError(ErrorCode::NotFound, "Missing game file: " + project.gameFile());
    return {};
}

Status writeDescriptor(const Project& project, bool createOnly)
{
    if (auto result = validate(project); !result) return result;
    Json data{{"version", 1}, {"assets", project.assets}, {"game", project.game}};
    return publish(project.descriptor, data.dump(2) + "\n", createOnly);
}
} // namespace

std::string Project::assetRoot() const { return path::join(path::parent(descriptor), assets); }
std::string Project::gameFile() const { return path::join(assetRoot(), game); }

Result<Project> loadProject(std::string descriptor)
{
    if (!path::isAbsolute(descriptor)) return makeError(ErrorCode::InvalidArgument, "Expected an absolute project path.");
    auto data = readDocument(descriptor);
    if (!data) return std::unexpected(data.error());
    const auto& doc = *data;
    if (!doc.contains("version") || !doc.at("version").is_number_integer() || doc.at("version") != 1)
        return makeError(ErrorCode::Incompatible, "Missing or unsupported project version in " + descriptor);
    if (doc.size() != 3 || !doc.contains("assets") || !doc.at("assets").is_string() ||
        !doc.contains("game") || !doc.at("game").is_string())
        return makeError(ErrorCode::InvalidData, "Expected only version, assets and game in " + descriptor);
    Project project{std::move(descriptor), doc.at("assets").get<std::string>(), doc.at("game").get<std::string>(), {}};
    if (auto status = validate(project); !status) return std::unexpected(status.error());

    // Only the descriptor and file locations gate opening. The definition may be mid-edit.
    auto bytes = fs::readFile(project.gameFile(), adventure::maxGameDefinitionBytes);
    if (!bytes) project.gameError = bytes.error();
    else if (auto game = adventure::decodeGameResource(*bytes, project.game); !game) project.gameError = game.error();
    return project;
}

Status saveProject(const Project& project) { return writeDescriptor(project, false); }

Result<Project> associateGame(std::string descriptor, std::string assets, std::string game)
{
    Project project{std::move(descriptor), std::move(assets), std::move(game), {}};
    if (auto result = writeDescriptor(project, true); !result) return std::unexpected(result.error());
    return loadProject(project.descriptor);
}

Result<Project> createProject(const NewProject& options)
{
    const auto& name = options.name;
    auto component = AssetPath::parse(name);
    if (!path::isAbsolute(options.parent) || !component || component->fileName() != name ||
        name.find_first_of("<>\"|?*") != std::string::npos || name.back() == '.' || name.back() == ' ')
        return makeError(ErrorCode::InvalidArgument, "Choose a parent folder and a valid game folder name.");
    if (!isValidIdentifier(options.id))
        return makeError(ErrorCode::InvalidArgument, "Use letters A-Z, a-z, digits and _ for the ID. Do not start with a digit.");
    const Json size{{"width", options.width}, {"height", options.height}};
    const Json game{{"version", 1}, {"id", options.id}, {"resolution", size}, {"pixel_perfect", options.pixelPerfect},
                    {"program", "Scripts/Game.schb"}, {"global_scripts", {"Scripts/Game.sch"}},
                    {"rooms", {"Rooms/Start.room.json"}}};
    const auto text = game.dump(2) + "\n";
    const auto file = name + ".game.json";
    if (auto check = adventure::decodeGameResource(std::as_bytes(std::span(text)), file); !check)
        return std::unexpected(check.error());

    const auto root = path::join(options.parent, name);
    std::vector<std::string> created;
    const auto fail = [&](const Error& error) -> Result<Project> {
        // Never recurse into an unknown tree. Non-empty directories survive cleanup.
        for (auto it = created.rbegin(); it != created.rend(); ++it) (void)fs::remove(*it);
        return std::unexpected(error);
    };
    for (const auto* relative : {"", "Assets", "Assets/Scripts", "Assets/Rooms"}) {
        const auto dir = path::join(root, relative);
        if (auto result = fs::createDirectory(dir, true); !result) return fail(result.error());
        created.push_back(dir);
    }
    const Json room{{"version", 1}, {"id", "start"}, {"size", size}};
    for (const auto& [relative, contents] : std::vector<std::pair<std::string, std::string>>{
             {".gitignore", "/Build/\n/Exports/\n/.schuimm/\n"},
             {"Assets/" + file, text},
             {"Assets/Rooms/Start.room.json", room.dump(2) + "\n"},
             {"Assets/Scripts/Game.sch", "func start_game():\n\tchange_room(start)\n"}}) {
        const auto dest = path::join(root, relative);
        if (auto result = publish(dest, contents, true); !result) return fail(result.error());
        created.push_back(dest);
    }
    Project project{path::join(root, name + std::string(projectSuffix)), "Assets", file, {}};
    if (auto result = writeDescriptor(project, true); !result) return fail(result.error());
    return project;
}

Status Workspace::replace(Result<Project> candidate)
{
    if (!candidate) return std::unexpected(candidate.error());
    current_ = std::move(*candidate);
    return {};
}

} // namespace schuimm::editor
