#include "Adventure/GameExport.h"

#include "Core/Common/StringBuilder.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Resource/Image/IconSet.h"
#include "Resource/Image/PngDecoder.h"

#include <algorithm>
#include <utility>

namespace schuimm::adventure {

namespace {

constexpr std::uint64_t maxIconBytes = 64u << 20;

Status writeIfChanged(const std::string& file, std::span<const std::byte> bytes, ExportIconsReport& report)
{
    if (auto existing = fs::readFile(file, bytes.size() + 1); existing && std::ranges::equal(*existing, bytes)) {
        report.unchanged.push_back(file);
        return {};
    }
    if (auto status = fs::createDirectories(path::parent(file)); !status) return status;
    if (auto written = fs::writeFileAtomically(file, bytes); !written) return std::unexpected(written.error());
    report.written.push_back(file);
    return {};
}

} // namespace

Status checkExportIconImage(const AssetLocator& locator, const AssetPath& icon)
{
    auto bytes = locator.readBytes(icon, maxIconBytes);
    if (!bytes) return std::unexpected(bytes.error());
    auto size = detail::readPngSize(*bytes, icon.view());
    if (!size) return std::unexpected(size.error());
    if (size->width != size->height || size->width < minIconSourceSize) {
        return makeError(ErrorCode::InvalidData, concat("'", icon.view(), "': an icon is a square PNG of at least ",
                                                        minIconSourceSize, " x ", minIconSourceSize, " pixels, found ",
                                                        size->width, " x ", size->height));
    }
    return {};
}

Result<ExportIconsReport> exportIcons(const AssetLocator& locator, const ExportSettings& settings, std::string_view directory)
{
    if (!path::isAbsolute(directory)) {
        return makeError(ErrorCode::InvalidArgument, concat("the icon directory '", directory, "' is not an absolute path"));
    }
    auto bytes = locator.readBytes(settings.icon, maxIconBytes);
    if (!bytes) return std::unexpected(bytes.error());
    auto icons = makeIconSet(*bytes, settings.icon.view());
    if (!icons) return std::unexpected(icons.error());
    ExportIconsReport report;
    const std::string root = path::normalise(directory);
    if (auto status = writeIfChanged(path::join(root, concat(settings.file, ".ico")), encodeIco(*icons), report); !status) {
        return std::unexpected(status.error());
    }
    if (auto status = writeIfChanged(path::join(root, concat(settings.file, ".icns")), encodeIcns(*icons), report); !status) {
        return std::unexpected(status.error());
    }
    for (const IconImage& image : icons->images) {
        const std::string file = path::join(root, concat("hicolor/", image.size, "x", image.size, "/apps/", settings.identifier, ".png"));
        if (auto status = writeIfChanged(file, image.png, report); !status) return std::unexpected(status.error());
    }
    return report;
}

} // namespace schuimm::adventure
