#include "Resource/AssetLocator.h"

#include "Core/Common/StringBuilder.h"
#include "Resource/GameArchive.h"
#include "Platform/FileSystem/Path.h"

namespace schuimm {

Result<AssetLocator> AssetLocator::create(std::string_view root, std::string_view baseDirectory)
{
    if (root.empty()) {
        return makeError(ErrorCode::InvalidArgument, "asset root is empty");
    }
    std::string absolute = path::makeAbsolute(root, baseDirectory);
    if (absolute.empty()) {
        return makeError(ErrorCode::InvalidArgument,
                         concat("asset root '", root, "' is relative and the base directory '", baseDirectory,
                                "' is not absolute; the current working directory is never used"));
    }
    auto info = fs::fileInfo(absolute);
    if (!info) {
        return makeError(info.error().code, concat("asset root '", absolute, "' is not accessible: ", info.error().message));
    }
    if (info->type != fs::FileType::Directory) {
        return makeError(ErrorCode::InvalidArgument, concat("asset root '", absolute, "' is not a directory"));
    }
    return AssetLocator(std::move(absolute));
}

Result<AssetLocator> AssetLocator::openArchive(std::string_view file)
{
    auto index = openGameArchive(file);
    if (!index) return std::unexpected(index.error());
    std::string root = (*index)->file();
    return AssetLocator(std::move(root), std::move(*index));
}

AssetLocator::AssetLocator(std::string root, std::shared_ptr<const GameArchiveIndex> archive)
    : root_(std::move(root))
    , archive_(std::move(archive))
{
}

std::string AssetLocator::resolve(const AssetPath& asset) const
{
    if (archive_) return concat(root_, ":", asset.view());
    // AssetPath is relative and cannot contain "..": the result always stays below the root.
    return path::join(root_, asset.view());
}

Error AssetLocator::describeFailure(const AssetPath& asset, const Error& error) const
{
    const char* what = error.code == ErrorCode::NotFound ? "not found" : "cannot be read";
    return Error{error.code, concat("asset '", asset.string(), "' ", what, " (", archive_ ? "game file '" : "asset root '",
                                    root_, "'): ", error.message)};
}

Status AssetLocator::checkInput(const AssetPath& asset) const
{
    if (!inputs_) return {};
    auto reject = [&]() -> Status {
        return std::unexpected(Error{ErrorCode::InvalidData,
            concat("Missing or excluded project input '", asset.view(),
                   "'. Use an indexed regular file outside reserved folders and check spelling, case and links."),
            {asset.string()}});
    };
    if (!inputs_->contains(asset.view())) return reject();
    auto remaining = asset.view();
    auto current = root_;
    for (;;) {
        const auto slash = remaining.find('/');
        current = path::join(current, remaining.substr(0, slash));
        auto entry = fs::linkInfo(current);
        const bool last = slash == remaining.npos;
        if (!entry || entry->type != (last ? fs::FileType::Regular : fs::FileType::Directory)) return reject();
        if (last) return {};
        remaining.remove_prefix(slash + 1);
    }
}

Result<fs::FileInfo> AssetLocator::info(const AssetPath& asset) const
{
    if (archive_) {
        const GameArchiveEntry* entry = archive_->find(asset);
        if (entry == nullptr) {
            return std::unexpected(describeFailure(asset, Error{ErrorCode::NotFound, "no such entry in the archive"}));
        }
        return fs::FileInfo{fs::FileType::Regular, entry->size};
    }
    if (auto status = checkInput(asset); !status) return std::unexpected(status.error());
    auto info = fs::fileInfo(resolve(asset));
    if (!info) {
        return std::unexpected(describeFailure(asset, info.error()));
    }
    return info;
}

bool AssetLocator::exists(const AssetPath& asset) const
{
    if (archive_) return archive_->find(asset) != nullptr;
    const auto info = this->info(asset);
    return info.has_value() && info->type == fs::FileType::Regular;
}

Result<std::vector<std::byte>> AssetLocator::readBytes(const AssetPath& asset, std::uint64_t maxBytes) const
{
    if (archive_) {
        const GameArchiveEntry* entry = archive_->find(asset);
        if (entry == nullptr) {
            return std::unexpected(describeFailure(asset, Error{ErrorCode::NotFound, "no such entry in the archive"}));
        }
        if (entry->size > maxBytes) {
            return std::unexpected(describeFailure(
                asset, Error{ErrorCode::InvalidData, concat("the entry has ", entry->size, " bytes, more than the limit of ", maxBytes)}));
        }
        auto data = readGameArchiveEntry(*archive_, *entry);
        if (!data) return std::unexpected(describeFailure(asset, data.error()));
        return data;
    }
    if (auto status = checkInput(asset); !status) return std::unexpected(status.error());
    auto data = fs::readFile(resolve(asset), maxBytes);
    if (!data) {
        return std::unexpected(describeFailure(asset, data.error()));
    }
    if (inputs_ && fnv1a64({reinterpret_cast<const char*>(data->data()), data->size()}) != inputs_->at(asset.string()))
        return std::unexpected(Error{ErrorCode::InvalidData,
            concat("Project input changed during compilation: ", asset.view(), ". Refresh and build again."), {asset.string()}});
    return data;
}

std::vector<std::string> defaultAssetRootCandidates(std::string_view executablePath)
{
    std::vector<std::string> candidates;
    const std::string directory = path::parent(executablePath);
    // X.app/Contents/MacOS/<binary>: bundle resources live in X.app/Contents/Resources.
    const std::string contents = path::parent(directory);
    if (path::fileName(directory) == "MacOS" && path::fileName(contents) == "Contents" &&
        path::extension(path::parent(contents)) == ".app") {
        candidates.push_back(path::join(contents, "Resources/Assets"));
    }
    candidates.push_back(path::join(directory, "Assets"));
    return candidates;
}

Result<AssetLocator> locateAssetRoot(const std::vector<std::string>& candidates)
{
    std::string tried;
    for (const std::string& candidate : candidates) {
        auto locator = AssetLocator::create(candidate);
        if (locator) {
            return locator;
        }
        tried += concat("\n  ", candidate, ": ", locator.error().message);
    }
    return makeError(ErrorCode::NotFound, concat("no asset root found; tried:", tried.empty() ? " (no candidates)" : tried));
}

} // namespace schuimm
