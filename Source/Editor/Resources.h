#pragma once

#include "Editor/Project.h"
#include "Core/Common/Geometry.h"
#include "Platform/FileSystem/FileStamp.h"

#include <functional>
#include <future>
#include <atomic>
#include <map>
#include <optional>
#include <memory>
#include <vector>

namespace schuimm::editor {
enum class Kind { Game, Room, Actor, Item, Interface, Sheet, Animation, Rig, Clip, Script, Image, Audio, Font, Other, Folder };
std::string fold(std::string_view path);
std::vector<std::string> valueChoices(std::string_view property);
Kind classify(std::string_view path);
std::string suffix(Kind kind);
std::string category(Kind kind);
std::string registration(Kind kind);
std::string initialSource(Kind kind, const std::string& id);
std::string quote(const std::string& value);
bool within(std::string_view path, std::string_view folder);
Status portablePath(std::string_view relative);
// Whether scripts name an entity by this identifier field of a resource: a room, item, interface,
// or a placed layer, object or actor. Other identifiers, such as those of areas and actor
// resources, may use any name.
bool namesEntity(Kind kind, std::string_view pointer);
// Why the game compiler would refuse the identifier of such an entity, for the designer. Empty if
// the name can be used. It does not look for other entities with the same name.
std::string entityNameProblem(const std::string& id);

enum class Value { Object, Array, String, Number, Boolean, Null };
struct Field {
    std::string pointer, name;
    Value type = Value::Null;
    std::size_t parent = 0, start = 0, begin = 0, end = 0;
    Kind picker = Kind::Other;
};
struct Reference {
    std::string pointer, target;
    Kind expected;
};
struct Analysis {
    std::vector<Field> fields;
    std::vector<Reference> references;
    std::vector<std::pair<std::string, std::string>> declarations;
    std::string id, syntax;
    bool supported = false;
};
Analysis analyse(const std::string& path, const std::string& source, Kind kind = Kind::Other);
std::string fieldValue(const Field& field, const std::string& source);
enum class Change { Set, Append, Remove, Up, Down };
Result<std::string> changeField(const std::string& source, const Analysis& tree, std::size_t field,
                                Change action, const std::string& json = {}, const std::string& key = {});

struct Entry {
    Kind kind = Kind::Other;
    fs::FileStamp stamp;
    std::uint64_t size = 0, fingerprint = 0;
    std::string disk, issue, details;
    Extent2D dimensions;
    Analysis saved;
    bool registered = false, reachable = false;
};
enum class Origin { Resource, Lexer, Compiler, Search };
enum class Severity { Error, Warning, Info };
struct Problem {
    std::string path, message, pointer;
    // One-based UTF-8 byte columns and lines. Length is in bytes.
    int line = 0, column = 0;
    Origin origin = Origin::Resource;
    Severity severity = Severity::Error;
    std::size_t length = 0;
    std::optional<std::uint64_t> revision{};
    std::optional<std::uint64_t> build{};
    std::string property{}; // Decoder path, resolved against matching input only.
    bool hasTrustedLocation() const { return origin != Origin::Compiler || revision.has_value(); }
};
std::string diagnosticPointer(const Analysis& model, std::string_view location);
bool editable(std::string_view path);
std::uint64_t sourceRevision(std::string_view text);
std::optional<std::size_t> sourceOffset(std::string_view text, const Problem& problem);

enum class Ink { Plain, Keyword, Type, Number, String, Comment, Operator, Declaration, Literal, Native };
struct Span { int begin, end; Ink ink; };
struct Symbol {
    std::string kind, name;
    int line, offset, parent;
};
struct FoldLine { int level = 0; bool header = false; };
struct ScriptInfo {
    std::optional<std::uint64_t> revision;
    std::vector<Span> spans;
    std::vector<FoldLine> folds;
    std::vector<Symbol> outline;
    std::vector<Problem> issues;
};
ScriptInfo inspectScript(const std::string& path, const std::string& text);
std::vector<std::string> suggestions(const ScriptInfo& info, std::string_view prefix);
std::string signatures(std::string_view name);
std::string nextIndent(std::string_view line);

struct Document {
    std::string path, text, baseline;
    Analysis model;
    ScriptInfo script;
    bool conflict = false, missing = false;
    bool modified() const { return text != baseline; }
};
struct Relocation {
    std::string from, to;
    bool reliable = false;
};
struct Recovery {
    std::string record, path, text, baseline;
    std::int64_t timestamp = 0;
};
using Index = std::map<std::string, Entry>;
using Documents = std::map<std::string, std::shared_ptr<Document>>;

class Session {
public:
    explicit Session(Project project, std::string recoveryDirectory = {});
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    const Project& project() const { return project_; }
    const Index& index() const { return index_; }
    const Documents& documents() const { return docs_; }
    const std::vector<Problem>& problems() const { return problems_; }
    const std::vector<Relocation>& moves() const { return moves_; }
    std::string absolute(std::string_view relative) const;
    const Analysis& model(const std::string& path) const;
    const std::string& source(const std::string& path) const;
    std::vector<std::string> dependents(const std::string& path) const;
    std::vector<std::string> choices(Kind kind) const;
    std::uint64_t revision() const { return revision_; }
    // Hints only. A complete inventory also covers lost notifications.
    // A single detached inventory result belongs to this session only.
    bool scanning() const { return scan_.valid(); }
    void cancelScan() { if (stopScan_) *stopScan_ = true; }
    bool startScan(bool verify, const std::vector<std::string>& dirty = {});
    Status pollScan(const std::vector<Relocation>& hints = {});
    Status refresh(bool verify = true, const std::vector<Relocation>& hints = {});
    void validate();
    void validateScripts();
    void setCompilerProblems(std::uint64_t build, std::vector<Problem> reports);
    std::optional<Severity> severity(const std::string& path) const;
    bool needsSaveConfirmation(const Document& doc) const;
    std::vector<Problem> search(std::string term, bool matchCase, bool wholeWord,
                                const std::function<bool()>& cancel = {}) const;
    Result<std::shared_ptr<Document>> open(const std::string& path);
    Status close(const std::string& path, bool discard = false);
    Status replaceAll(const std::string& path, std::string_view term, std::string_view replacement);
    void endTyping() { typed_ = 0; }
    Status edit(const std::string& path, std::string text, bool typing = false);
    // Publish related buffer edits together, optionally creating new scripts and keyframe clips.
    Status editTogether(const std::map<std::string,std::string>& changes,
                        const std::map<std::string,std::string>& created={});
    Status property(const std::string& path, std::size_t field, Change action,
                    const std::string& json = {}, const std::string& key = {});
    Status save(const std::string& path);
    Status saveAll();
    Status resolve(const std::string& path, bool keepMine);
    Status checkpoint();
    Result<std::vector<Recovery>> recoveries(bool deferredOnly = false) const;
    Status recover(const Recovery& record, bool replaceOpen = false);
    Status discardRecovery(const Recovery& record);
    Status create(const std::string& path, std::string contents, bool enrol = false);
    Status folder(const std::string& path);
    Status import(const std::vector<std::pair<std::string, std::string>>& files);
    Status duplicate(const std::string& from, const std::string& to, const std::string& id = {});
    Status enrol(const std::string& path, bool add);
    Status confirmRelocation(std::string from, std::string to);
    Status move(std::string from, std::string to, bool external = false);
    Status erase(const std::string& path, bool confirmed = false);
    Status undo();
    Status redo();
    std::string historyLabel(bool forward) const;
    std::function<bool(std::size_t)> failStep; // deterministic transaction failure seam

private:
    struct Step { std::string from, to; std::uint64_t digest = 0; };
    struct BufferEdit {
        std::weak_ptr<Document> target;
        std::string before,after;
    };
    struct Command {
        std::vector<BufferEdit> buffers{};
        std::string label, before, after, from, to;
        std::optional<std::weak_ptr<Document>> document;
        std::map<std::string, std::vector<std::pair<std::string, std::uint64_t>>> directories;
        std::vector<Step> steps;
    };
    Project project_;
    std::string recovery_, descriptor_, store_;
    fs::FileStamp root_;
    Index index_;
    std::future<Result<Index>> scan_;
    std::shared_ptr<std::atomic_bool> stopScan_;
    std::uint64_t scanRevision_ = 0;
    Status applyInventory(Index next, bool verify, const std::vector<Relocation>& hints);
    Documents docs_;
    std::vector<Problem> problems_;
    std::vector<Relocation> moves_;
    std::vector<Command> history_;
    std::size_t cursor_ = 0, serial_ = 0;
    std::uint64_t revision_ = 0, compilerBuild_ = 0;
    std::int64_t typed_ = 0;
    bool blocked_ = false, committing_ = false, createdStoreParent_ = false;
    struct Checkpoint { std::string file; std::uint64_t key; };
    std::map<std::string, Checkpoint> checkpoints_;
    std::map<std::string, std::uint64_t> slots_;
    Status guard() const;
    Status destination(const std::string& path, const std::string& replacing = {}) const;
    Status unchangedTree(const std::string& path) const;
    Status ready(const std::string& path, bool moving = false) const;
    Status stage(Command& command, const std::string& path, const std::string& data, const std::string& original = {});
    Status registrationStep(Command& command, const std::string& path, bool add);
    Status prepare();
    std::string slot();
    Status commit(Command command);
    Status apply(Command& command, bool forward);
    Status applyBuffers(Command&,bool);
    Status travel(bool forward);
    void record(Command command);
    void savedScript(const std::string& path, std::uint64_t before, std::uint64_t after);
    void invalidate(const std::string& path);
    void remap(const std::string& from, const std::string& to);
    void prune();
    Status checkpointOne(const Document& doc);
    Status forget(const std::string& path);
    Status verifyRecovery(const Recovery& record) const;
};
} // namespace schuimm::editor
