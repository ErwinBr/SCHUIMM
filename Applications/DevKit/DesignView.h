#pragma once
#include "Editor/Animations.h"
#include "Editor/Geometry.h"
#include "Editor/Visual.h"
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include <wx/event.h>
#include <wx/panel.h>

class wxMenu;
class wxPropertyGrid;
class wxVariant;
namespace kit {
namespace visual = schuimm::editor::visual;
struct RoomClipboard;
// Zooms at the cursor, or pans for touch surfaces and horizontal wheels. False for an event without
// movement. `unit` is one DIP in render-target pixels.
bool wheelNavigation(const wxMouseEvent& event, visual::Viewport& view, schuimm::Vec2 cursor, float unit);
// The Design mode of a document tab. The desk synchronises its selection with Project Explorer and
// Properties through this interface, whatever kind of resource the view edits.
class DesignView : public wxPanel {
public:
    using ChangeField = std::function<void(const std::string&,const wxVariant&)>;
    using wxPanel::wxPanel;
    std::function<void(const std::string&)> openAsset, behaviour;
    // Opens a resource at one of its parts.
    std::function<void(const std::string& file,const std::string& pointer)> openPart;
    std::shared_ptr<RoomClipboard> clipboard;
    std::shared_ptr<visual::ExposureClipboard> copiedExposures; // Shared by the animations of a project.

    // Follows the document, the project and the read-only state. Cancels stale gestures.
    virtual void sync(bool readOnly) = 0;
    virtual void suspend() = 0;
    virtual void resume() = 0;
    virtual void cancel() = 0;
    // Stop a pointer gesture without discarding a shape being drawn.
    virtual void interrupt() { cancel(); }
    virtual bool drawing() const { return false; }
    virtual void undoPoint() {}

    // Keys are explorer keys: JSON pointers and editor-only nodes.
    virtual void select(const std::string& key, bool toggle = false) = 0;
    virtual const visual::Keys& selected() const = 0;
    virtual std::string primary() const = 0;
    virtual std::string nodeKey() const = 0;
    virtual bool treeKey(int key, bool command) = 0;
    virtual bool navigateGeometry(const std::string& pointer) = 0;

    // Properties. The revision changes whenever the shown fields may be out of date.
    virtual ChangeField inspect(wxPropertyGrid& grid) = 0;
    virtual std::uint64_t revision() const = 0;
    virtual wxString properties() const = 0;
    virtual bool canModifyEntries() const = 0;

    // Definitions (actors, items and the game) edit one subject instead of placed elements.
    virtual bool specialised() const { return false; }
    // The view has something to show in Properties when the resource itself is selected.
    virtual bool describesResource() const { return specialised(); }
    virtual void inspectMedia(const std::string&) {}
    virtual bool canEdit() const { return false; }
    virtual void edit() {}
    virtual int flag(const std::string&, bool) const { return -1; }
    virtual void toggleFlag(const std::string&, bool) {}
    virtual bool ownsFocus() const = 0;
    virtual void transfer(bool) {}
    virtual bool selectAll() { return false; }
    virtual void menu(wxMenu& target, std::string group = {}) = 0;
    virtual bool drop(const std::string& path, wxPoint screen, std::uint64_t revision) = 0;
    // Rows of the resource itself that can be dragged onto another one of its rows in Project Explorer.
    virtual bool carries(const std::string&) const { return false; }
    virtual void carry(const std::string& key, const std::string& target) { (void)key; (void)target; }
    virtual std::vector<schuimm::editor::Problem> diagnostics() const = 0;
    virtual bool unavailable() const = 0;
};
} // namespace kit
