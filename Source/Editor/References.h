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
struct NameUses : ReferenceReport {
    std::vector<NamedUse> scripts; // String literals that spell a name. Never rewritten.
};
// How a commit treats names that disappear. A name that is still used always needs a replacement:
// a commit never leaves a dangling structured reference.
struct NameResolution {
    bool remove=false;                         // Names may disappear.
    std::map<std::string,std::string> replace; // Removed name -> one that stays in the resource.
    bool ignoreUnreadable=false;               // Resources that cannot be checked are accepted.
};

// One resource under inspection. The format's reader reports what it finds.
class ReferenceReader {
public:
    const std::string& path;
    const Kind kind;
    const json::Json& root;
    // What an alias in `group` ("spritesheets") stands for. Unknown: not declared, or not a path.
    enum class Alias { Target, Other, Unknown };
    Alias alias(const char* group,const json::Json& name) const { return alias(root,group,name); }
    // The same for a part of the resource with aliases of its own, such as a room object.
    Alias alias(const json::Json& owner,const char* group,const json::Json& name) const;
    bool targets(const json::Json& asset) const; // A path, however it is written.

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
// The same for references without a path: only resources with one of `words` in their text are of interest.
ReferenceReport inspectResources(const Session&,const std::vector<std::string>& words,const Names&,std::initializer_list<Kind> kinds,
                                 const std::function<void(ReferenceReader&)>& read,const std::string& target={});
// Scripts with a string literal that spells one of the names.
std::vector<NamedUse> spelledInScripts(const Session&,const Names&);
// Refuses an edit whose effects on other resources cannot be known.
Status checkReferences(const ReferenceReport&,bool ignoreUnreadable);
// The text of a resource, or of its open document, with this value.
Result<std::string> editedResource(const Session&,const std::string& path,const json::Json& value);
// Publishes `text` as the resource at `path` and changes the member `key` of every use to its new
// name, as one undo step. A use without a new name refuses the edit.
Status publishRenamed(Session&,const std::string& path,std::string text,const ReferenceReport&,
                      const std::map<std::string,std::string>& next,const char* key);
std::string joined(const std::vector<std::string>& list,std::size_t most=4); // "a, b and 3 more"
// "a.anim.json (/clips/walk), b.rig.json".
std::string describe(const std::vector<UncheckedResource>&);
std::string pointerToken(const std::string& key); // Escaped for a JSON pointer.
} // namespace schuimm::editor::visual
