#pragma once
#include "Editor/Sheets.h"
#include <optional>
#include <string>
#include <wx/window.h>

namespace kit {
// A valid page name made from the image's file name.
std::string pageNameFor(const std::string& image);
struct NewGrid { schuimm::editor::visual::GridPatch shape; schuimm::Vec2 pivotFraction{}; };
std::optional<NewGrid> askGrid(wxWindow* parent, schuimm::Extent2D page, const schuimm::editor::visual::GridPatch& initial);
// Names for the cells, previewed before anything changes.
std::optional<std::map<int,std::string>> askNames(wxWindow* parent, const schuimm::editor::visual::Sheet& sheet,
                                                  int grid, const std::set<int>& cells);
// Confirms the removal of `lost` and asks for a replacement of every sprite still in use.
bool resolveRemoval(wxWindow* parent, const std::vector<std::string>& lost, const schuimm::editor::visual::SpriteUses& uses,
                    std::vector<std::string> remaining, schuimm::editor::visual::SheetResolution& how);
// A rename leaves names in scripts alone. False when the designer decides against it.
bool confirmScripts(wxWindow* parent, const schuimm::editor::visual::SpriteUses& uses);
// The JSON of a new spritesheet, with the first page when an image is chosen. Empty when cancelled.
std::optional<std::string> createSheet(wxWindow* parent, const schuimm::editor::Session& owner);
} // namespace kit
