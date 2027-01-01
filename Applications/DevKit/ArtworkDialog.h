#pragma once
#include "Editor/Animations.h"
#include <optional>
#include <string>
#include <vector>
#include <wx/window.h>

namespace kit {
struct ChosenArtwork {
    std::vector<schuimm::editor::visual::Artwork2D> items; // In the order of the list.
    int hold = 1;
};
// Chooses sprites of a spritesheet or PNG images. Without `several` exactly one, and no hold.
// `start` is the spritesheet or image to begin with, `preferred` the spritesheets to list first.
std::optional<ChosenArtwork> chooseArtwork(wxWindow* parent, const schuimm::editor::Session& owner,
                                           schuimm::editor::visual::SheetStore& sheets, const std::string& start,
                                           const std::vector<std::string>& preferred, bool several);
} // namespace kit
