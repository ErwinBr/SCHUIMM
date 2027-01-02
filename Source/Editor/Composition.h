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
    // An identifier for a new element: the file name of its artwork or actor, or a neutral name
    // without one. Scripts can use it, and nothing else in the game has it.
    std::string suggest(const Session&, const std::string& collection, Form form, const std::string& source = {}) const;
    Result<Keys> apply(Session&, Operation, Clipboard additions = {}, const json::Json& changes = {}) const;
private:
    std::weak_ptr<Document> document;
    std::string path;
    Inputs inputs;
    Selection selection;
    json::Json root;
    Clipboard entries;
};
} // namespace schuimm::editor::visual
