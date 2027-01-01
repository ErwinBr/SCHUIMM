#pragma once
#include "Editor/References.h"
#include <string>
#include <vector>
#include <wx/window.h>

namespace kit {
// The words for the names that one kind of resource defines.
struct NameWords {
    const char *title, *one, *many;
    const char* users;  // The resources that refer to these names.
    const char* inUse;  // The title of the replacement dialog.
};
inline constexpr NameWords spriteWords{"Spritesheet","sprite","sprites","Animations, rigs or clips","Sprites in Use"};
inline constexpr NameWords clipWords{"Animation","clip","clips","Actors, rooms, interfaces, items or cursors","Clips in Use"};

// Everything the designer has to decide before an edit that renames or removes names: confirms the
// removal of `lost`, asks for a replacement (one of `remaining`) of every name still in use, and
// warns about scripts and about resources that cannot be checked. False when the edit is called off.
bool settleReferences(wxWindow* parent, const NameWords& words, const std::vector<std::string>& lost,
                      const schuimm::editor::visual::NameUses& uses, std::vector<std::string> remaining,
                      schuimm::editor::visual::NameResolution& how);
} // namespace kit
