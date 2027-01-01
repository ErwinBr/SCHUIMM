#pragma once
#include "Editor/Geometry.h"
#include <functional>
#include <set>

// Finds the uses of names that one resource defines (the sprites of a spritesheet, for example) in
// the resources that refer to it, before such a name is changed or removed.
namespace schuimm::editor::visual {
using Names=std::set<std::string,std::less<>>;
struct NamedUse { std::string path, pointer, name; };
// A resource whose references cannot all be read. `pointer` is the first part that cannot be
// checked, empty for the whole document.
struct UncheckedResource { std::string path, pointer; };
// A resource in none of these lists is known not to use the names.
struct ReferenceReport {
    std::vector<NamedUse> uses;
    std::vector<UncheckedResource> unreadable;
    std::vector<std::string> conflicts; // Open documents that are missing or differ from their file.
};

// One resource under inspection. The format's reader reports what it finds.
class ReferenceReader {
public:
    const std::string& path;
    const Kind kind;
    const json::Json& root;
    // What an alias in `group` ("spritesheets") stands for. Unknown: not declared, or not a path.
    enum class Alias { Target, Other, Unknown };
    Alias alias(const char* group,const json::Json& name) const;

    // A well-formed reference, whether or not it uses one of the names.
    void known(const std::string& pointer) { seen_.insert(pointer); }
    void use(const std::string& pointer,const std::string& name);
    // A part with an unexpected structure. It only counts when it spells one of the names:
    // otherwise it cannot use them.
    void unchecked(const std::string& pointer,const json::Json& part);
    // Reports every remaining member `key` that spells a name where the format has no reference.
    void stray(const char* key);

    ReferenceReader(const std::string& path,Kind kind,const json::Json& root,const std::string& target,
                    const Names& names,ReferenceReport& out);
private:
    const std::string& target_;
    const Names& names_;
    ReferenceReport& out_;
    std::set<std::string> seen_; // Pointers that were reported, or read as a reference.
    void note(const std::string& pointer);
    bool spells(const json::Json& part) const;
    void walk(const json::Json& part,const std::string& pointer,const char* key);
};
// Inspects every resource of these kinds, in the project or only in an open document: a missing
// file's document may still be restored. `read` is called for each readable one.
ReferenceReport findReferences(const Session&,const std::string& target,const Names&,std::initializer_list<Kind> kinds,
                               const std::function<void(ReferenceReader&)>& read);
// Scripts with a string literal that spells one of the names.
std::vector<NamedUse> spelledInScripts(const Session&,const Names&);
// "a.anim.json (/clips/walk), b.rig.json".
std::string describe(const std::vector<UncheckedResource>&);
std::string pointerToken(const std::string& key); // Escaped for a JSON pointer.
} // namespace schuimm::editor::visual
