#pragma once
#include "Editor/Preview.h"

namespace schuimm::editor::visual {
struct EntryData {
    std::string collection;
    json::Json value;
};
using Clipboard = std::vector<EntryData>;
enum class Operation { Create, Paste, Update, Erase };

// A dialog can outlive a file refresh, undo, close or tab switch. Capture
// the exact source and selection it was opened against.
class Composition {
public:
    Composition(const Session&, const std::shared_ptr<Document>&, const Selection&);
    const Clipboard& copy() const { return entries; }
    std::string unique(const std::string& collection, std::string base) const;
    Result<Keys> apply(Session&, Operation, Clipboard additions = {}, const json::Json& changes = {}) const;
private:
    std::weak_ptr<Document> document;
    std::string path;
    Inputs inputs;
    Selection selection;
    json::Json root;
    Clipboard entries;
    Keys reserved;
};
} // namespace schuimm::editor::visual
