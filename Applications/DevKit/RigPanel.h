#pragma once
#include "DesignView.h"
#include "Editor/Rigs.h"
#include "ToolRow.h"
#include <map>
#include <optional>

namespace kit {
struct Inspector;
// The design view of a rig. Its nodes are rows of Project Explorer and are edited in Properties. Every
// authored change is one RigEdit. The view never touches the document.
class RigPanel final : public DesignView {
public:
    using Document = schuimm::editor::Document;
    using Session = schuimm::editor::Session;
    using Keys = visual::Keys;
    RigPanel(wxWindow* parent, Session& owner, std::shared_ptr<Document> doc,
             std::function<void()> changed, std::function<void()> picked);
    void sync(bool readOnly) override;
    void suspend() override {}
    void resume() override { refresh(); }
    void cancel() override {}
    void select(const std::string& key, bool toggle = false) override;
    const Keys& selected() const override { return selected_; }
    std::string primary() const override { return primary_; }
    std::string nodeKey() const override { return primary_; }
    bool treeKey(int key, bool command) override;
    bool navigateGeometry(const std::string& pointer) override;
    ChangeField inspect(wxPropertyGrid& grid) override;
    std::uint64_t revision() const override { return generation_; }
    wxString properties() const override;
    bool canModifyEntries() const override { return !readOnly_ && view_.readable; }
    bool describesResource() const override { return true; }
    bool ownsFocus() const override;
    bool selectAll() override;
    void menu(wxMenu& target, std::string group = {}) override;
    bool drop(const std::string& path, wxPoint screen, std::uint64_t revision) override;
    std::vector<schuimm::editor::Problem> diagnostics() const override;
    bool unavailable() const override { return false; }
    // Native smoke test.
    Commands commands(); // For the selection.
    bool smoke(int& stage);
private:
    using Indices = visual::Indices;
    using Json = schuimm::json::Json;
    struct Selection { Keys keys; std::string primary; };
    void refresh();
    void showStatus();
    wxString describe(const std::string& key) const;
    const visual::ArtworkAlias* alias(const std::string& key) const;
    Indices chosen() const;                      // The selected nodes.
    const visual::RigNodeView* single() const;   // The only selected node.
    const visual::Sheet* sheetOf(const visual::RigNodeView& node) const;
    void choose(Keys keys, std::string primary = {}); // Selects and tells the desk.
    void chooseNodes(const Indices& nodes);
    Selection followed(const visual::RoomTree& next) const;

    using Change = std::function<schuimm::Status(visual::RigEdit&)>;
    bool apply(const Change& change); // The selection follows.
    bool place(const std::function<schuimm::Result<Indices>(visual::RigEdit&)>& change); // Selects the nodes that it returns.
    visual::RigEdit begin() const { return {owner_,doc_,sheets_}; }
    void addNode(std::optional<int> parent);
    void renameEntry();
    bool rename(const std::string& key, const std::string& next);
    void duplicate(bool branches);
    void removeEntry();
    void removeNodes();
    void chooseSprite();
    void openSprite();
    void addSheet(const std::string& sheet = {});
    void replaceSheet();
    using Fixed = std::function<void(const char*,const wxString&,const wxString&)>;
    void inspectNodes(Inspector& form, const Fixed& fixed, const Indices& picked) const;
    void inspectArtwork(Inspector& form, const Fixed& fixed, const visual::RigNodeView& node, const Json& entry) const;
    void change(const std::string& key, const std::string& name, const Json& value);
    bool changeNodes(const std::string& name, const Json& value);
    bool changeArtwork(const visual::RigNodeView& node, const std::string& name, const Json& value);
    void warn(const std::string& message);

    Session& owner_;
    std::shared_ptr<Document> doc_;
    std::function<void()> changed_, picked_;
    std::shared_ptr<visual::SheetStore> sheets_;
    visual::RigView view_;
    visual::RoomTree tree_;
    Keys selected_;
    std::string primary_; // The one that was selected last.
    std::map<std::uint64_t,Selection> past_; // By the text that it was made in, so that undo brings it back.
    std::map<std::string,std::uint64_t> inputs_;
    std::uint64_t shown_ = 0, synced_ = 0, generation_ = 0;
    bool readOnly_ = false, applying_ = false;
    wxStaticText *hint_ = nullptr, *status_ = nullptr;
    std::unique_ptr<ActionRow> actions_;
};
} // namespace kit
