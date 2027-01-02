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
                                           const std::vector<std::string>& preferred, bool several,
                                           const wxString& title = {});

// The words for a resource that refers to spritesheets by a local name, and for its parts that have artwork.
struct SheetWords { const char *title, *resource, *one, *many; };
inline constexpr SheetWords exposureWords{"Animation","animation","exposure","exposures"};
inline constexpr SheetWords nodeWords{"Rig","rig","node","nodes"};
struct NewSheet {
    std::string path;
    std::string existing; // Not wanted again: the key of the name that it has already.
};
// The spritesheet to add to the resource: `sheet`, or one that the designer chooses. Empty when cancelled.
std::optional<NewSheet> askSheet(wxWindow* parent, const schuimm::editor::Session& owner, const SheetWords& words,
                                 const std::vector<schuimm::editor::visual::ArtworkAlias>& aliases, const std::string& sheet = {});
// The name that takes the place of `alias`. Empty when cancelled or when there is none.
std::optional<std::string> askReplacement(wxWindow* parent, const SheetWords& words,
                                          const std::vector<schuimm::editor::visual::ArtworkAlias>& aliases,
                                          const schuimm::editor::visual::ArtworkAlias& alias);
} // namespace kit
