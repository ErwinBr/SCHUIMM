#include "Adventure/GameBuild.h"
#include "Resource/Json/JsonDecoder.h"
#include <cstdio>

namespace {
using namespace schuimm;
using json::Json;

void send(Json event)
{
    event["version"] = 1;
    auto line = event.dump(-1, ' ', false, Json::error_handler_t::replace);
    if (line.size() > 65536) {
        line = R"({"version":1,"event":"diagnostic","severity":"error","message":"Compiler event exceeds 64 KiB"})";
    }
    std::puts(line.c_str());
    std::fflush(stdout);
}

int complete(bool success, int code)
{
    send({{"event", "complete"}, {"success", success}});
    return code;
}

int failure(const Error& error, int code = 1)
{
    const auto& at = error.location;
    Json event{{"event", "diagnostic"}, {"severity", "error"}, {"code", toString(error.code)},
               {"message", error.message}, {"path", at.asset}, {"property", at.property}};
    if (at.line) { event["line"] = at.line; event["column"] = at.column; }
    if (at.revision) event["revision"] = *at.revision;
    send(std::move(event));
    return complete(false, code);
}
} // namespace

int gameEvents(int argc, char** argv)
{
    send({{"event", "start"}, {"compatibility", SCHUIMM_COMPAT}});
    std::map<std::string, std::string> flags;
    for (int i = 2; i + 1 < argc; i += 2) flags.emplace(argv[i], argv[i + 1]);
    const bool restricted = flags.contains("--inputs");
    if (argc != (restricted ? 12 : 10) || flags.size() != (restricted ? 5u : 4u) || !flags.contains("--game") || !flags.contains("--assets") ||
        !flags.contains("--compiled-assets") || !flags.contains("--archive"))
        return failure({ErrorCode::InvalidArgument, "Expected --game, --assets, --compiled-assets and --archive"}, 2);
    auto game = AssetPath::parse(flags.at("--game"));
    auto locator = AssetLocator::create(flags.at("--assets"));
    if (!game || !locator) return failure(!game ? game.error() : locator.error());
    if (restricted) {
        const auto& file = flags.at("--inputs");
        auto bytes = fs::readFile(file);
        if (!bytes) return failure(bytes.error());
        auto inventory = json::Decoder(file).parse(*bytes);
        if (!inventory || !inventory->is_object()) return failure({ErrorCode::InvalidData, "Invalid project inventory"});
        AssetLocator::Inputs allowed;
        for (const auto& [name, hash] : inventory->items()) {
            if (!hash.is_number_unsigned()) return failure({ErrorCode::InvalidData, "Invalid project input fingerprint"});
            allowed.emplace(name, hash.get<std::uint64_t>());
        }
        locator->restrictInputs(std::move(allowed));
    }
    send({{"event", "info"}, {"message", "Opening incremental cache"}});
    auto cache = adventure::CompiledAssetCache::open(flags.at("--compiled-assets"));
    if (!cache) return failure(cache.error());
    if (auto status = cache->publishArchive(flags.at("--archive")); !status) return failure(status.error(), 2);
    send({{"event", "phase"}, {"message", "Discovering resources and compiling scripts"}});
    AssetLocator::Inputs revisions;
    cache->onSource = [&](const AssetPath& source, std::uint64_t revision) { revisions[source.string()] = revision; };
    cache->onResource = [](const AssetPath& resource, bool converted) {
        send({{"event", "progress"}, {"message", (converted ? "Converted " : "Reused ") + resource.string()}});
    };
    auto built = adventure::compileGame(*locator, *game, true, &*cache);
    if (!built) {
        auto error = cache->conversionFailure().value_or(built.error());
        auto& at = error.location;
        if (auto it = revisions.find(at.asset); !at.revision && it != revisions.end()) at.revision = it->second;
        return failure(error);
    }
    const auto& build = **built;
    for (const auto& issue : build.result.diagnostics.all()) {
        Json event{{"event", "diagnostic"}, {"severity", script::toString(issue.severity)},
                   {"phase", script::toString(issue.phase)}, {"notes", issue.notes}, {"message", issue.message}};
        const auto& at = issue.range.begin;
        for (const auto& file : build.sources.files) {
            if (file->id() != issue.range.file || !at.line) continue;
            event["path"] = file->name();
            event["line"] = at.line;
            event["column"] = at.column;
            event["length"] = issue.range.end >= at.offset ? issue.range.end - at.offset : 0;
            event["revision"] = fnv1a64(file->text());
            break;
        }
        send(std::move(event));
    }
    if (!build.result.success || !build.manifest) return complete(false, 1);
    const auto& report = cache->report();
    send({{"event", "progress"}, {"message", "Resources ready"}, {"count", report.converted + report.reused}});
    send({{"event", "phase"}, {"message", "Publishing runtime manifest and archive"}});
    if (auto status = cache->commit(); !status) return failure(status.error());
    if (report.leftover) send({{"event", "diagnostic"}, {"severity", "warning"},
                               {"message", "Previous output retained for cleanup on the next build"}});
    send({{"event", "statistics"}, {"scripts", build.sources.files.size()}, {"converted", report.converted},
          {"reused", report.reused}, {"removed", report.removedFiles.size()}, {"published", report.archivePublished},
          {"bytes", report.archiveBytes}, {"fingerprint", report.archiveFingerprint}});
    return complete(true, 0);
}
