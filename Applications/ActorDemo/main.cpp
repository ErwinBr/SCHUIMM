// ActorDemo: composition root. Wires the native platform, OpenGL and a ScriptHost together and
// runs ActorDemoListener.

#include "ActorDemo.h"
#include "Adventure/GameResourceSources.h"
#include "Audio/Miniaudio/MiniaudioAudioDevice.h"
#include "Core/Application/Application.h"
#include "Core/Common/StringBuilder.h"
#include "Core/Logging/Logger.h"
#include "Core/Logging/StandardSinks.h"
#include "Graphics/OpenGL/OpenGLGraphicsDevice.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Platform/NativePlatform.h"
#include "Resource/AssetLocator.h"
#include "Script/Runtime/ScriptHost.h"

#include <charconv>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string_view>

using namespace schuimm;

namespace {

constexpr const char* usage =
    "Usage: ActorDemo [options]\n"
    "  --frames N      quit after N frames\n"
    "  --unattended   continue the test when the window is hidden\n"
    "  --auto          start the game's auto_tour() (a scripted tour of the game)\n"
    "  --assets PATH   asset root (default: next to the executable)\n"
    "  --compiled-assets PATH\n"
    "                  compiled game (schuimmc --compiled-assets output): the whole\n"
    "                  game loads from it, no asset root needed (default: a\n"
    "                  deployed CompiledAssets next to the asset root, if any)\n"
    "  --game FILE     run the game file FILE (absolute; schuimmc --archive output):\n"
    "                  the whole game loads from it, no asset root needed\n"
    "  --json-resources\n"
    "                  load the JSON files even if compiled resources are deployed\n"
    "  --screenshot F  with --frames: save the last frame as a PPM image\n"
    "  --no-audio      run without opening an audio device\n"
    "  --save-dir PATH where the game's saves go (default: the user's data directory)\n"
    "  --load ID       load this save right after starting\n"
    "  --help          show this text\n";

Result<actordemo::Options> parseOptions(int argc, char** argv)
{
    actordemo::Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string_view argument = argv[i];
        if (argument == "--help" || argument == "-h") {
            options.showHelp = true;
        } else if (argument == "--unattended") {
            options.unattended = true;
        } else if (argument == "--auto") {
            options.automatic = true;
        } else if (argument == "--no-audio") {
            options.audio = false;
        } else if (argument == "--json-resources") {
            options.jsonResources = true;
        } else if (argument == "--compiled-assets" && i + 1 < argc) {
            options.compiledRoot = argv[++i];
        } else if (argument == "--game" && i + 1 < argc) {
            options.gameFile = argv[++i];
            if (!path::isAbsolute(options.gameFile)) {
                return makeError(ErrorCode::InvalidArgument, "--game needs an absolute path");
            }
        } else if ((argument == "--save-dir" || argument == "--load") && i + 1 < argc) {
            (argument == "--save-dir" ? options.saveDirectory : options.loadSave) = argv[++i];
            if (argument == "--save-dir" && !path::isAbsolute(options.saveDirectory)) {
                return makeError(ErrorCode::InvalidArgument, "--save-dir needs an absolute path");
            }
        } else if ((argument == "--frames" || argument == "--assets" || argument == "--screenshot") && i + 1 < argc) {
            const std::string_view value = argv[++i];
            if (argument == "--assets") {
                options.assetRoot = std::string(value);
                continue;
            }
            if (argument == "--screenshot") {
                options.screenshotPath = std::string(value);
                continue;
            }
            const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), options.frames);
            if (error != std::errc{} || end != value.data() + value.size()) {
                return makeError(ErrorCode::InvalidArgument, concat("invalid frame count '", value, "'"));
            }
        } else {
            return makeError(ErrorCode::InvalidArgument, concat("unknown or incomplete option '", argument, "'"));
        }
    }
    return options;
}

} // namespace

int main(int argc, char** argv)
{
    auto options = parseOptions(argc, argv);
    if (!options) {
        std::fprintf(stderr, "%s\n\n%s", options.error().message.c_str(), usage);
        return 2;
    }
    if (options->showHelp) {
        std::fputs(usage, stdout);
        return 0;
    }

    Logger logger(LogLevel::Info);
    logger.addSink(std::make_unique<ConsoleSink>());

    if (static_cast<int>(!options->compiledRoot.empty()) + static_cast<int>(!options->gameFile.empty()) +
            static_cast<int>(options->jsonResources) > 1) {
        std::fprintf(stderr, "--game, --compiled-assets and --json-resources exclude each other\n\n%s", usage);
        return 2;
    }
    // Where the asset root is (or would be): --assets, or next to the executable / in the bundle.
    std::vector<std::string> candidates;
    if (!options->assetRoot.empty()) {
        candidates.push_back(options->assetRoot);
    } else if (auto executable = fs::executablePath()) {
        candidates = defaultAssetRootCandidates(*executable);
    } else {
        logger.error("ActorDemo", concat("Assets not found: ", describe(executable.error())));
        return 1;
    }
    // The game's files: an explicit game file or compiled root; else a compiled output deployed beside the
    // asset root by a build with SCHUIMM_ACTORDEMO_COMPILED_ASSETS (a complete game: the asset
    // root need not exist); else the authored asset root. Never looked up in the working
    // directory.
    bool compiled = false;
    std::optional<AssetLocator> root;
    if (!options->gameFile.empty()) {
        // One game file: validated now, so an unsupported or damaged file stops here.
        auto locator = AssetLocator::openArchive(options->gameFile);
        if (!locator) {
            logger.error("ActorDemo", concat("Game file could not be opened: ", describe(locator.error())));
            return 1;
        }
        root = std::move(*locator);
        compiled = true;
    } else if (!options->compiledRoot.empty()) {
        auto locator = AssetLocator::create(options->compiledRoot);
        if (!locator) {
            logger.error("ActorDemo", concat("Compiled assets not found: ", describe(locator.error())));
            return 1;
        }
        root = std::move(*locator);
        compiled = true;
    } else if (!options->jsonResources) {
        for (const std::string& candidate : candidates) {
            const std::string deployed = path::join(path::parent(candidate), "CompiledAssets");
            if (auto info = fs::fileInfo(deployed); info && info->type == fs::FileType::Directory) {
                if (auto locator = AssetLocator::create(deployed)) {
                    root = std::move(*locator);
                    compiled = true;
                    break;
                }
            }
        }
    }
    if (!root) {
        auto assets = locateAssetRoot(candidates);
        if (!assets) {
            logger.error("ActorDemo", concat("Assets not found: ", describe(assets.error())));
            return 1;
        }
        root = std::move(*assets);
    }

    // The game's virtual resolution and scaling come from its definition.
    auto definition = adventure::readGameDefinition(*root, AssetPath::parse("ActorDemo.game.json").value(), compiled);
    if (!definition) {
        logger.error("ActorDemo", concat("The game definition could not be read: ", describe(definition.error())));
        return 1;
    }

    auto platform = createNativePlatform(logger);
    if (!platform) {
        logger.error("ActorDemo", concat("Platform initialisation failed: ", describe(platform.error())));
        return 1;
    }
    WindowDescription windowDescription;
    windowDescription.title = "SCHUIMM ActorDemo";
    windowDescription.size = {1280, 720};
    auto window = (*platform)->createWindow(windowDescription);
    if (!window) {
        logger.error("ActorDemo", concat("Window creation failed: ", describe(window.error())));
        return 1;
    }
    auto surface = (*window)->createOpenGLSurface(defaultOpenGLSurfaceDescription());
    if (!surface) {
        logger.error("ActorDemo", concat("OpenGL context creation failed: ", describe(surface.error())));
        return 1;
    }
    GraphicsDeviceSettings graphicsSettings;
    graphicsSettings.presentation.virtualResolution = definition->resolution;
    graphicsSettings.presentation.scalingFilter = definition->pixelPerfect ? TextureFilter::Nearest : TextureFilter::Linear;
    auto graphics = createOpenGLGraphicsDevice(std::move(*surface), graphicsSettings, logger);
    if (!graphics) {
        logger.error("ActorDemo", concat("Graphics initialisation failed: ", describe(graphics.error())));
        return 1;
    }

    // Audio is optional: without an output device the game's sounds run silently.
    std::unique_ptr<AudioDevice> audio;
    if (options->audio) {
        if (auto device = createMiniaudioAudioDevice(AudioDeviceSettings{}, logger)) {
            audio = std::move(*device);
        } else {
            logger.warning("ActorDemo", concat("Audio unavailable, continuing without sound: ", describe(device.error())));
        }
    }

    // One scheduler for room, actor, item, interface and global scripts.
    script::ScriptHost scripts(logger);

    int exitCode = 0;
    {
        actordemo::ActorDemoListener listener(*options, *root, compiled);
        // Occluded Mac windows normally suspend. Unattended smoke runs must still advance.
        ApplicationSettings settings;
        settings.suspendWhenMinimized = !options->automatic && !options->unattended && !options->frames;
        Application application({logger, **platform, **window, **graphics, audio.get(), &scripts}, listener, settings);
        if (auto status = application.run(); !status) {
            logger.error("ActorDemo", concat("Application failed: ", describe(status.error())));
            exitCode = 1;
        } else {
            exitCode = listener.exitCode();
        }
    }
    graphics->reset();
    window->reset();
    platform->reset();
    return exitCode;
}
