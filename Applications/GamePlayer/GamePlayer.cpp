#include "GamePlayer.h"
#include "Core/Common/Crc32.h"

#include "Adventure/AdventureRuntime.h"
#include "Adventure/GameRecords.h"
#include "Resource/GameArchive.h"
#include "Adventure/GameResourceSources.h"
#include "Adventure/GameSession.h"
#include "Audio/Miniaudio/MiniaudioAudioDevice.h"
#include "Core/Application/Application.h"
#include "Core/Application/ApplicationListener.h"
#include "Core/Common/StringBuilder.h"
#include "Core/Image/Image.h"
#include "Core/Logging/Logger.h"
#include "Core/Logging/StandardSinks.h"
#include "Graphics/Interface/Color.h"
#include "Graphics/OpenGL/OpenGLGraphicsDevice.h"
#include "GraphicsResources/TextureCache.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Platform/NativePlatform.h"
#include "Resource/AssetLocator.h"
#include "Resource/Image/ImageLoader.h"
#include "Resource/ResourceCache.h"
#include "Script/Runtime/ScriptHost.h"

#include <charconv>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace schuimm::player {

namespace {

constexpr const char* category = "Player";

constexpr const char* usage =
    "Usage: %s [options]\n"
    "  --game FILE     run this game file (absolute) instead of the one beside the\n"
    "                  launcher (testing)\n"
    "  --save-dir DIR  where the saves go (absolute; default: the user's data directory)\n"
    "  --no-audio      run without opening an audio device\n"
    "  --frames N      quit after N frames (smoke tests)\n"
    "  --no-error-dialog\n"
    "                  report a launch error on the console and in the log only\n"
    "                  (automated runs)\n"
    "  --help          show this text\n";

struct Options {
    std::string gameFile;
    std::string saveDirectory;
    bool audio = true;
    std::uint64_t frames = 0;
    bool errorDialog = true;
    bool validateRelease = false;
    bool showHelp = false;
};

Result<Options> parseOptions(int argc, char** argv)
{
    Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string_view argument = argv[i];
        if (argument == "--help" || argument == "-h") {
            options.showHelp = true;
        } else if (argument == "--validate-release") {
            options.validateRelease = true;
            options.errorDialog = false;
        } else if (argument == "--no-error-dialog") {
            options.errorDialog = false;
        } else if (argument == "--no-audio") {
            options.audio = false;
        } else if ((argument == "--game" || argument == "--save-dir") && i + 1 < argc) {
            std::string& value = argument == "--game" ? options.gameFile : options.saveDirectory;
            value = argv[++i];
            if (!path::isAbsolute(value)) return makeError(ErrorCode::InvalidArgument, concat(argument, " needs an absolute path"));
        } else if (argument == "--frames" && i + 1 < argc) {
            const std::string_view value = argv[++i];
            const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), options.frames);
            if (error != std::errc{} || end != value.data() + value.size()) {
                return makeError(ErrorCode::InvalidArgument, concat("invalid frame count '", value, "'"));
            }
        } else if (argument.starts_with("-psn_")) {
            // macOS passes a process serial number to apps opened from the Finder on old systems.
        } else {
            return makeError(ErrorCode::InvalidArgument, concat("unknown or incomplete option '", argument, "'"));
        }
    }
    return options;
}

// Where the launcher's game file is: X.app/Contents/Resources/<file>.schuimm in a macOS bundle,
// otherwise <file>.schuimm beside the executable.
Result<std::string> defaultGameFile(std::string_view file)
{
    auto executable = fs::executablePath();
    if (!executable) return std::unexpected(executable.error());
    const std::string directory = path::parent(*executable);
    const std::string name = concat(file, ".schuimm");
    if (path::fileName(directory) == "MacOS" && path::fileName(path::parent(directory)) == "Contents") {
        return path::join(path::parent(directory), concat("Resources/", name));
    }
    return path::join(directory, name);
}

class PlayerListener final : public ApplicationListener {
public:
    PlayerListener(const AssetLocator& game, AssetPath definition, std::optional<std::string> saveDirectory,
                   std::uint64_t frames, bool (*stopRequested)())
        : game_(game)
        , definition_(std::move(definition))
        , saveDirectory_(std::move(saveDirectory))
        , frames_(frames)
        , stopRequested_(stopRequested)
    {
    }

    Status onInitialize(Application& app) override
    {
        if (app.scripts() == nullptr) return makeError(ErrorCode::InvalidArgument, "the player needs a ScriptHost");
        auto natives = adventure::AdventureNatives::bind(app.scripts()->natives());
        if (!natives) return std::unexpected(natives.error());
        natives_ = std::move(*natives);
        images_ = std::make_unique<ResourceCache<Image>>(game_, loadImage);
        textures_ = std::make_unique<TextureCache>(app.graphics().renderer(), *images_);
        auto session = adventure::GameSession::create({.host = app.scripts(),
                                                       .natives = &*natives_,
                                                       .assets = nullptr,
                                                       .compiledAssets = &game_,
                                                       .game = definition_,
                                                       .images = images_.get(),
                                                       .textures = textures_.get(),
                                                       .audio = app.audio(),
                                                       .window = &app.window(),
                                                       .presentation = app.graphics().presentation(),
                                                       .saveDirectory = saveDirectory_,
                                                       .discardElapsedTime = [&app](std::chrono::nanoseconds spent) {
                                                           app.discardElapsedTime(spent);
                                                       }});
        if (!session) return std::unexpected(session.error());
        session_ = std::move(*session);
        if (stopRequested_) std::puts("SCHUIMM-PLAYER-READY 1");
        if (session_->saves() != nullptr) app.logger().info(category, concat("Saves: ", session_->saves()->directory()));
        return {};
    }

    void onWindowEvent(Application&, const WindowEvent& event) override
    {
        if (session_) session_->collectInput(event);
    }

    void onUpdate(Application& app, double deltaSeconds) override
    {
        if (stopRequested_ && stopRequested_()) app.requestQuit();
        if (session_) {
            session_->update(deltaSeconds);
            if (session_->quitRequested()) app.requestQuit();
            if (session_->failure() && exitCode_ == 0) exitCode_ = 1; // Logged by the session.
        }
        if (frames_ != 0 && app.frameIndex() + 1 >= frames_) app.requestQuit();
    }

    void onRender(Application&, Renderer2D& renderer) override
    {
        if (session_) session_->serviceCaptures(renderer);
        renderer.clear(Color::black());
        if (!session_) return;
        if (auto status = session_->drawRoom(renderer); !status) exitCode_ = 1;
        if (auto status = session_->drawOverlay(renderer); !status) exitCode_ = 1;
    }

    void onShutdown(Application&) override
    {
        // The game ends before the textures and the graphics device go.
        if (session_) session_->releaseGraphics();
        session_.reset();
        textures_.reset();
        images_.reset();
    }

    [[nodiscard]] int exitCode() const noexcept { return exitCode_; }

private:
    const AssetLocator& game_;
    AssetPath definition_;
    std::optional<std::string> saveDirectory_;
    std::uint64_t frames_ = 0;
    bool (*stopRequested_)();
    std::unique_ptr<ResourceCache<Image>> images_;
    std::unique_ptr<TextureCache> textures_;
    std::optional<adventure::AdventureNatives> natives_;
    std::unique_ptr<adventure::GameSession> session_;
    int exitCode_ = 0;
};

struct Release {
    adventure::ExportSettings settings;
    std::string definition;
};

Result<Release> identify(const Options& options)
{
    auto executable = fs::executablePath();
    if (!executable) return std::unexpected(executable.error());
    std::string stem(path::fileName(*executable));
#ifdef _WIN32
    if (stem.size() > 4) stem.resize(stem.size() - 4);
#endif
    auto archive = defaultGameFile(stem);
    if (!archive) return std::unexpected(archive.error());
    if (!options.gameFile.empty()) *archive = options.gameFile;
    auto index = openGameArchive(*archive);
    if (!index) return std::unexpected(index.error());
    const GameArchiveEntry* record = nullptr;
    for (const auto& entry : (*index)->entries()) {
        if (!entry.path.view().ends_with(".gameb")) {
            if (options.validateRelease) {
                std::uint32_t crc = 0;
                for (std::uint64_t at=0; at<entry.size;) {
                    auto data = fs::readFileRange(*archive,entry.offset+at,std::min<std::uint64_t>(1<<20,entry.size-at));
                    if (!data || data->empty()) return makeError(ErrorCode::InvalidData,"Truncated archive.");
                    crc = crc32(*data,crc);
                    at += data->size();
                }
                if (crc != entry.crc) return makeError(ErrorCode::InvalidData,"Damaged release asset.");
            }
            continue;
        }
        if (record) return makeError(ErrorCode::InvalidData, "Ambiguous game definition.");
        record = &entry;
    }
    if (!record || record->size > adventure::maxCompiledGameBytes)
        return makeError(ErrorCode::InvalidData, "Missing or oversized compiled game definition.");
    auto bytes = readGameArchiveEntry(**index, *record);
    if (!bytes) return std::unexpected(bytes.error());
    auto game = adventure::decodeGameRecord(*bytes, record->path.view());
    if (!game) return std::unexpected(game.error());
    if (!game->exportSettings || game->exportSettings->file != stem)
        return makeError(ErrorCode::InvalidData, "The game does not match this launcher filename.");
    return Release{*game->exportSettings, std::string(record->path.view().substr(0, record->path.view().size() - 6)) + ".game.json"};
}

} // namespace

int runGamePlayer(int argc, char** argv, const PlayerIdentity& supplied)
{
    auto options = parseOptions(argc, argv);
    const char* program = argc > 0 ? argv[0] : "player";
    if (!options) {
        std::fprintf(stderr, "%s\n\n", options.error().message.c_str());
        std::fprintf(stderr, usage, program);
        return 2;
    }
    if (options->showHelp) {
        std::printf(usage, program);
        return 0;
    }

    if (options->validateRelease && (!supplied.game.empty() || !options->gameFile.empty())) return 2;
    auto identity = supplied;
    std::optional<Release> release;
    std::optional<Error> launchFailure;
    if (identity.game.empty()) {
        auto result = identify(*options);
        if (!result) {
            launchFailure = result.error();
            identity = {"SCHUIMM", "org.schuimm.launcher", {}, {}};
        } else {
            release = std::move(*result);
            const auto& settings = release->settings;
            identity = {settings.name, settings.identifier, settings.file, release->definition};
        }
    }

    Logger logger(LogLevel::Info);
    logger.addSink(std::make_unique<ConsoleSink>());
    // A release has no console: the log also goes to <user data>/<identifier>/Launcher.log.
    if (!identity.developmentLogs.empty()) {
        auto sink = FileSink::open(path::join(identity.developmentLogs, "Launcher.log"));
        if (!sink) {
            logger.error(category, describe(sink.error()));
            return 1;
        }
        logger.addSink(std::move(*sink));
    } else if (auto base = fs::userDataDirectory()) {
        const std::string directory = path::join(*base, identity.identifier);
        if (fs::createDirectories(directory)) {
            if (auto sink = FileSink::open(path::join(directory, "Launcher.log"))) logger.addSink(std::move(*sink));
        }
    }

    Result<std::unique_ptr<Platform>> platform{std::unique_ptr<Platform>{}};
    if (!options->validateRelease) {
        platform = createNativePlatform(logger);
        if (!platform) {
            logger.error(category, concat("Platform initialisation failed: ", describe(platform.error())));
            return 1;
        }
    }
    // A launch error: logged, and shown, since a player started from the desktop sees no console.
    const auto launchError = [&](std::string_view what, const Error& error) {
        const std::string message = concat(what, ": ", describe(error));
        logger.error(category, message);
        if (options->errorDialog) (void)(*platform)->showErrorMessage(concat(identity.name, " cannot start"), message);
        return 1;
    };

    if (launchFailure) return launchError("Cannot identify the exported game", *launchFailure);
    std::string gameFile = options->gameFile;
    if (gameFile.empty()) {
        auto found = defaultGameFile(identity.file);
        if (!found) return launchError("The game file could not be found", found.error());
        gameFile = std::move(*found);
    }
    auto game = AssetLocator::openArchive(gameFile);
    if (!game) return launchError("The game file could not be opened", game.error());
    auto definitionPath = AssetPath::parse(identity.game);
    if (!definitionPath) return launchError("The launcher names no valid game", definitionPath.error());
    auto definition = adventure::readGameDefinition(*game, *definitionPath, true);
    if (!definition) return launchError("The game could not be read", definition.error());
    if (release && definition->exportSettings != release->settings)
        return launchError("Game changed", Error{ErrorCode::InvalidData, "The release identity changed during startup."});
    logger.info(category, concat("Game file: ", gameFile));

    if (options->validateRelease) {
        logger.info(category,concat("Validated release without graphics: ",identity.identifier));
        return 0;
    }
    WindowDescription windowDescription;
    windowDescription.title = std::string(identity.name);
    windowDescription.applicationId = std::string(identity.identifier);
    windowDescription.size = {1280, 720};
    auto window = (*platform)->createWindow(windowDescription);
    if (!window) return launchError("The window could not be created", window.error());
    auto surface = (*window)->createOpenGLSurface(defaultOpenGLSurfaceDescription());
    if (!surface) return launchError("OpenGL could not be initialised", surface.error());
    GraphicsDeviceSettings graphicsSettings;
    graphicsSettings.presentation.virtualResolution = definition->resolution;
    graphicsSettings.presentation.scalingFilter = definition->pixelPerfect ? TextureFilter::Nearest : TextureFilter::Linear;
    auto graphics = createOpenGLGraphicsDevice(std::move(*surface), graphicsSettings, logger);
    if (!graphics) return launchError("Graphics could not be initialised", graphics.error());

    // Audio is optional: without an output device the game's sounds run silently.
    std::unique_ptr<AudioDevice> audio;
    if (options->audio) {
        if (auto device = createMiniaudioAudioDevice(AudioDeviceSettings{}, logger)) {
            audio = std::move(*device);
        } else {
            logger.warning(category, concat("Audio unavailable, continuing without sound: ", describe(device.error())));
        }
    }

    script::ScriptHost scripts(logger);
    int exitCode = 0;
    {
        std::optional<std::string> saves;
        if (!options->saveDirectory.empty()) saves = options->saveDirectory;
        PlayerListener listener(*game, *definitionPath, std::move(saves), options->frames, identity.stopRequested);
        ApplicationSettings settings;
        // A finite smoke run must finish even on an occluded CI desktop.
        settings.suspendWhenMinimized = options->frames == 0;
        Application application({logger, **platform, **window, **graphics, audio.get(), &scripts}, listener, settings);
        if (auto status = application.run(); !status) {
            exitCode = launchError("The game stopped", status.error());
        } else {
            exitCode = listener.exitCode();
        }
    }
    graphics->reset();
    window->reset();
    platform->reset();
    return exitCode;
}

} // namespace schuimm::player
