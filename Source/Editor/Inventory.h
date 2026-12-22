#pragma once
#include "Editor/Resources.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Resource/AssetPath.h"

namespace schuimm::editor {
inline constexpr std::size_t textLimit = 8 * 1024 * 1024;
bool excluded(std::string_view name);
Status checkChain(const std::string& base, std::string_view relative, bool absent = false);
Result<std::string> readText(const std::string& path, std::size_t limit = textLimit);
using Manifest = std::vector<std::pair<std::string, std::uint64_t>>;
std::uint64_t directoryDigest(const Manifest& entries);
Result<std::uint64_t> digest(const std::string& path, std::map<std::string, Manifest>* directories = nullptr,
                             const std::string& relative = {}, int depth = 0, const std::atomic_bool* stop = {});
} // namespace schuimm::editor
