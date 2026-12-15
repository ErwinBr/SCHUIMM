#pragma once

// Exporting a game as a branded release (Milestone 5, Phase 4; Releasing.md): what the export
// needs besides the game file, made from the game definition's export settings
// (GameResource::exportSettings). The CMake export (cmake/SchuimmExport.cmake) runs it through
// schuimmc --export-icons.

#include "Adventure/GameResource.h"
#include "Core/Common/Error.h"
#include "Resource/AssetLocator.h"
#include "Resource/AssetPath.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace schuimm::adventure {

// That `icon` is a square PNG of at least minIconSourceSize pixels (only its header is read).
[[nodiscard]] Status checkExportIconImage(const AssetLocator& locator, const AssetPath& icon);

struct ExportIconsReport {
    std::vector<std::string> written;   // Files whose bytes changed (absolute paths), in order.
    std::vector<std::string> unchanged; // Files left as they were.
};

// Writes the application icons of `settings` into `directory` (absolute):
//   <file>.ico                                  Windows (16 to 256 pixels)
//   <file>.icns                                 macOS (16 to 1024 pixels)
//   hicolor/<n>x<n>/apps/<identifier>.png       a Linux icon theme, one per size
// Each file is written atomically, and only when its bytes change.
[[nodiscard]] Result<ExportIconsReport> exportIcons(const AssetLocator& locator, const ExportSettings& settings,
                                                    std::string_view directory);

} // namespace schuimm::adventure
