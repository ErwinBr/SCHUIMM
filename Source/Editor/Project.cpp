#include "Editor/Project.h"
#include "Editor/Starter.h"

#include "Resource/ResourceName.h"
#include "Adventure/GameResource.h"
#include "Core/Text/Utf8.h"
#include "Editor/Storage.h"
#include "Platform/FileSystem/Path.h"

namespace schuimm::editor {
Status ensureDataDirectory(const std::string& directory)
{
    if (!path::isAbsolute(directory) || path::normalise(directory) != directory)
        return makeError(ErrorCode::InvalidArgument,"Expected absolute data directory.");
    std::vector<std::string> chain;
    for (auto current=directory;;current=path::parent(current)) {
        chain.push_back(current);
        if (path::parent(current)==current) break;
    }
    for (auto i=chain.rbegin(); i!=chain.rend(); ++i) {
        auto info = fs::linkInfo(*i);
        if (!info && info.error().code == ErrorCode::NotFound) {
            auto result = fs::createDirectory(*i,true);
            if (!result && result.error().code != ErrorCode::AlreadyExists) return result;
            info = fs::linkInfo(*i);
        }
        if (!info) return std::unexpected(info.error());
        if (info->type != fs::FileType::Directory)
            return makeError(ErrorCode::InvalidState,"Unsafe data directory " + *i);
    }
    return {};
}

namespace {
using json::Json;

Status validate(const Project& project)
{
    if (!path::isAbsolute(project.descriptor) || !project.descriptor.ends_with(projectSuffix))
        return makeError(ErrorCode::InvalidArgument, "Choose an absolute .schuimm-project.json file.");
    if (!hasResourceSuffix(project.game, ".game.json"))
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
    if (auto result = validatePortableFilename(path::fileName(descriptor)); !result)
        return std::unexpected(result.error());
    Project project{std::move(descriptor), std::move(assets), std::move(game), {}};
    if (auto result = writeDescriptor(project, true); !result) return std::unexpected(result.error());
    return loadProject(project.descriptor);
}

Status validatePortableFilename(std::string_view name)
{
    if (name.empty() || name == "." || name == "..")
        return makeError(ErrorCode::InvalidArgument, "Enter a filename other than . or ..");
    if (!utf8::isValid(name)) return makeError(ErrorCode::InvalidArgument, "Filename must be valid UTF-8.");
    if (name.size() > 255) return makeError(ErrorCode::InvalidArgument, "Filename exceeds 255 UTF-8 bytes.");
    if (name.find_first_of("<>:\"/\\|?*") != std::string_view::npos)
        return makeError(ErrorCode::InvalidArgument, "Filenames cannot contain < > : \" / \\ | ? *");
    if (name.back() == '.' || name.back() == ' ')
        return makeError(ErrorCode::InvalidArgument, "Filenames cannot end with a space or period.");
    auto remaining = name;
    char32_t cp = 0;
    while (utf8::decodeNext(remaining, cp)) {
        if (cp < 32 || (cp >= 127 && cp <= 159))
            return makeError(ErrorCode::InvalidArgument, "Filenames cannot contain control characters.");
    }

    // Win32 resolves devices before extensions, including superscript port numbers.
    // Compare the ASCII portion without applying locale conversions to UTF-8.
    std::string stem(name.substr(0, name.find('.')));
    while (!stem.empty() && stem.back() == ' ') stem.pop_back();
    for (char& ch : stem)
        if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
    const bool port = stem.starts_with("COM") || stem.starts_with("LPT");
    const auto number = port ? std::string_view(stem).substr(3) : std::string_view{};
    if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL" || stem == "CONIN$" ||
        stem == "CONOUT$" || (number.size() == 1 && number[0] >= '1' && number[0] <= '9') ||
        number == "¹" || number == "²" || number == "³")
        return makeError(ErrorCode::InvalidArgument, "Reserved Windows device name: " + stem);
    return {};
}

Result<Project> createProject(const NewProject& options)
{
    const auto& name = options.name;
    if (!path::isAbsolute(options.parent))
        return makeError(ErrorCode::InvalidArgument, "Choose an absolute parent folder.");
    const auto file = name + ".game.json";
    const auto descriptor = name + std::string(projectSuffix);
    for (const auto* part : {&name, &file, &descriptor}) {
        if (auto result = validatePortableFilename(*part); !result) return std::unexpected(result.error());
    }
    if (!isValidIdentifier(options.id))
        return makeError(ErrorCode::InvalidArgument, "Use letters A-Z, a-z, digits and _ for the ID. Do not start with a digit.");
    const Json size{{"width", options.width}, {"height", options.height}};
    Json game{{"version", 1}, {"id", options.id}, {"resolution", size}, {"pixel_perfect", options.pixelPerfect},
                    {"program", "Scripts/Game.schb"}, {"global_scripts", {"Scripts/Game.sch"}},
                    {"rooms", {"Rooms/Start.room.json"}}};
    Json room{{"version", 1}, {"id", "start"}, {"size", size}};
    std::map<std::string,std::string> files{{"Scripts/Game.sch","func start_game():\n\tchange_room(start)\n"}};
    if (options.adventure) {
        if (auto result = starter(options, game, room, files); !result) return std::unexpected(result.error());
    }
    const auto text = game.dump(2) + "\n";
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
    files[file] = text;
    files["Rooms/Start.room.json"] = room.dump(2) + "\n";
    const auto ignore = path::join(root, ".gitignore");
    if (auto s=publish(ignore,"/Build/\n/Exports/\n.schuimm/\n",true); !s) return fail(s.error());
    created.push_back(ignore);
    for (const auto& [relative, contents] : files) {
        const auto dest = path::join(root, "Assets/" + relative);
        if (auto result = publish(dest, contents, true); !result) return fail(result.error());
        created.push_back(dest);
    }
    Project project{path::join(root, descriptor), "Assets", file, {}};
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
