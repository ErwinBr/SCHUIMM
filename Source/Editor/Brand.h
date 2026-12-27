#pragma once
#include "Adventure/GameResource.h"
#include "Resource/Image/IconSet.h"

namespace schuimm::editor {
using Bytes = std::vector<std::byte>;
// Null settings validate the unmodified template.
Status windowsBrand(Bytes& player, const adventure::ExportSettings* settings, const IconSet* icons);
}
